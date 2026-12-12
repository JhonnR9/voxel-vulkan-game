#include "studio_data.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <unordered_set>

namespace fs = std::filesystem;

namespace studio {

namespace {

void add_unique_str(std::vector<std::string>& vec, const std::string& s) {
    if (s.empty()) return;
    if (std::find(vec.begin(), vec.end(), s) == vec.end()) {
        vec.push_back(s);
    }
}

std::string timestamp_folder_name() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &tt);
#else
    localtime_r(&tt, &tm_buf);
#endif
    std::ostringstream oss;
    oss << std::put_time(&tm_buf, "%Y%m%d_%H%M%S");
    return oss.str();
}

std::string tex_name_from_path(const std::string& p) {
    if (p.empty()) return "";
    std::string name = fs::path(p).stem().string();
    return name;
}

} // namespace

bool StudioBlock::has_flag(const std::string& f) const {
    return std::find(flags.begin(), flags.end(), f) != flags.end();
}

void StudioBlock::set_flag(const std::string& f, bool enabled) {
    auto it = std::find(flags.begin(), flags.end(), f);
    if (enabled && it == flags.end()) flags.push_back(f);
    else if (!enabled && it != flags.end()) flags.erase(it);
}

StudioPaths StudioDataStore::default_paths(const std::string& assets_dir) {
    // Fixed paths configured directly in code (source repository assets/data preferred when present)
    std::string data_root = std::string(GAME_ASSETS_DIR) + "/data";
    if (!fs::exists(data_root + "/items.json")) {
        data_root = assets_dir + "/data";
    }
    StudioPaths p;
    p.orig_items   = data_root + "/items.json";
    p.orig_recipes = data_root + "/recipes.json";
    p.orig_blocks  = data_root + "/block_registry.json";

    p.out_items    = data_root + "/studio_output/items.json";
    p.out_recipes  = data_root + "/studio_output/recipes.json";
    p.out_blocks   = data_root + "/studio_output/block_registry.json";

    p.backup_root  = data_root + "/backups";
    return p;
}

bool StudioDataStore::load_all(const std::string& assets_dir, std::string& out_error) {
    return load_from_paths(default_paths(assets_dir), assets_dir, out_error);
}

bool StudioDataStore::load_from_paths(const StudioPaths& paths, const std::string& assets_dir, std::string& out_error) {
    paths_ = paths;
    assets_dir_ = assets_dir;
    items_.clear();
    recipes_.clear();
    blocks_.clear();
    dirty_items = false;
    dirty_recipes = false;
    dirty_blocks = false;

    // 1. Load Items, preferring the latest Studio output when present.
    {
        const std::string items_path = fs::exists(paths_.out_items) ? paths_.out_items : paths_.orig_items;
        std::ifstream f(items_path);
        if (!f.is_open()) {
            out_error = "Failed to open items JSON: " + items_path;
            return false;
        }
        auto root = nlohmann::json::parse(f, nullptr, false);
        if (!root.is_object() || !root.contains("items") || !root["items"].is_array()) {
            out_error = "Invalid items JSON format in: " + items_path;
            return false;
        }
        for (const auto& row : root["items"]) {
            if (!row.is_object()) continue;
            StudioItem it;
            it.id = static_cast<uint16_t>(row.value("id", 0));
            it.name = row.value("name", std::string{});
            it.display_name = row.value("display_name", it.name);
            it.texture = row.value("texture", std::string{});
            it.max_stack = row.value("max_stack", 64);
            it.type = row.value("type", std::string("material"));
            it.tool_type = row.value("tool_type", std::string("none"));
            it.tool_tier = row.value("tool_tier", std::string("none"));
            it.mining_speed = row.value("mining_speed", 0.0f);
            it.attack_damage = row.value("attack_damage", 0.0f);
            it.max_durability = row.value("max_durability", 0);
            it.food_points = row.value("food_points", 0);
            it.armor_slot = row.value("armor_slot", 0);
            it.armor_points = row.value("armor_points", 0);
            it.saturation_restore = row.value("saturation_restore", 0.0f);
            if (row.contains("block_id") && row["block_id"].is_number_integer()) {
                it.has_block_id = true;
                it.block_id = static_cast<uint16_t>(row["block_id"].get<int>());
            } else {
                it.has_block_id = false;
                it.block_id = 0;
            }
            items_.push_back(std::move(it));
        }
        std::sort(items_.begin(), items_.end(), [](const StudioItem& a, const StudioItem& b) { return a.id < b.id; });
    }

    // 2. Load Recipes, preferring the latest Studio output when present.
    {
        const std::string recipes_path = fs::exists(paths_.out_recipes) ? paths_.out_recipes : paths_.orig_recipes;
        std::ifstream f(recipes_path);
        if (!f.is_open()) {
            out_error = "Failed to open recipes JSON: " + recipes_path;
            return false;
        }
        auto root = nlohmann::json::parse(f, nullptr, false);
        if (!root.is_object() || !root.contains("recipes") || !root["recipes"].is_array()) {
            out_error = "Invalid recipes JSON format in: " + recipes_path;
            return false;
        }
        for (const auto& row : root["recipes"]) {
            if (!row.is_object()) continue;
            StudioRecipe r;
            r.output_item_id = static_cast<uint16_t>(row.value("output_item_id", 0));
            r.output_count = row.value("output_count", 1);
            r.requires_crafting_table = row.value("requires_crafting_table", false);
            if (row.contains("ingredients") && row["ingredients"].is_array()) {
                for (const auto& c : row["ingredients"]) {
                    if (!c.is_object()) continue;
                    StudioRecipeCell cell;
                    cell.x = c.value("x", 0);
                    cell.y = c.value("y", 0);
                    cell.item_id = static_cast<uint16_t>(c.value("item_id", 0));
                    cell.count = c.value("count", 1);
                    r.ingredients.push_back(cell);
                }
            }
            recipes_.push_back(std::move(r));
        }
    }

    // 3. Load Blocks, preferring the latest Studio output when present.
    {
        const std::string blocks_path = fs::exists(paths_.out_blocks) ? paths_.out_blocks : paths_.orig_blocks;
        std::ifstream f(blocks_path);
        if (!f.is_open()) {
            out_error = "Failed to open block registry JSON: " + blocks_path;
            return false;
        }
        auto root = nlohmann::json::parse(f, nullptr, false);
        if (!root.is_object() || !root.contains("blocks") || !root["blocks"].is_array()) {
            out_error = "Invalid block registry JSON format in: " + blocks_path;
            return false;
        }
        for (const auto& row : root["blocks"]) {
            if (!row.is_object()) continue;
            StudioBlock b;
            b.id = static_cast<uint16_t>(row.value("id", 0));
            b.name = row.value("name", std::string{});
            b.display_name = row.value("display_name", b.name);
            b.category = row.value("category", std::string("terrain"));
            if (row.contains("flags") && row["flags"].is_array()) {
                for (const auto& fl : row["flags"]) {
                    if (fl.is_string()) b.flags.push_back(fl.get<std::string>());
                }
            }
            if (row.contains("textures") && row["textures"].is_object()) {
                const auto& t = row["textures"];
                b.tex_top = t.value("top", std::string{});
                b.tex_bottom = t.value("bottom", std::string{});
                b.tex_side = t.value("side", std::string{});
            }
            if (row.contains("texture_paths") && row["texture_paths"].is_object()) {
                const auto& tp = row["texture_paths"];
                b.path_top = tp.value("top", std::string{});
                b.path_bottom = tp.value("bottom", std::string{});
                b.path_side = tp.value("side", std::string{});
            }
            if (row.contains("tint") && row["tint"].is_array() && row["tint"].size() == 4) {
                for (size_t i = 0; i < 4; ++i) b.tint[i] = row["tint"][i].get<float>();
            }
            b.durability = row.value("durability", row.value("hardness", 1.0f));
            b.drops_when_hand_broken = row.value("drops_when_hand_broken", true);
            b.drop_item_id = static_cast<uint16_t>(row.value("drop_item_id", 0));
            b.drop_chance = row.value("drop_chance", 1.0f);
            b.drop_min_count = row.value("drop_min_count", 1);
            b.drop_max_count = row.value("drop_max_count", b.drop_min_count);
            b.break_sound = row.value("break_sound", std::string{});
            b.step_sound = row.value("step_sound", std::string{});
            blocks_.push_back(std::move(b));
        }
        std::sort(blocks_.begin(), blocks_.end(), [](const StudioBlock& a, const StudioBlock& b) { return a.id < b.id; });
    }

    refresh_texture_lists(assets_dir_);
    rebuild_categories();
    return true;
}

void StudioDataStore::refresh_texture_lists(const std::string& assets_dir) {
    item_textures_.clear();
    block_textures_.clear();

    auto scan_dir = [](const std::string& dir, const std::string& prefix, std::vector<std::string>& out) {
        std::error_code ec;
        if (!fs::exists(dir, ec)) return;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file()) continue;
            std::string ext = entry.path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (ext == ".png") {
                out.push_back(prefix + entry.path().filename().string());
            }
        }
        std::sort(out.begin(), out.end());
    };

    scan_dir(assets_dir + "/textures/items", "assets/textures/items/", item_textures_);
    scan_dir(assets_dir + "/textures/blocks", "assets/textures/blocks/", block_textures_);
}

void StudioDataStore::rebuild_categories() {
    item_categories_ = {"material", "food", "tool", "weapon", "armor", "block"};
    for (const auto& it : items_) add_unique_str(item_categories_, it.type);

    block_categories_ = {"empty", "terrain", "ore", "foliage", "fluid", "building", "lighting", "plants", "liquid", "functional"};
    for (const auto& b : blocks_) add_unique_str(block_categories_, b.category);
}

void StudioDataStore::register_item_category(const std::string& cat) {
    add_unique_str(item_categories_, cat);
}

void StudioDataStore::register_block_category(const std::string& cat) {
    add_unique_str(block_categories_, cat);
}

const StudioItem* StudioDataStore::find_item(uint16_t id) const {
    for (const auto& it : items_) if (it.id == id) return &it;
    return nullptr;
}

StudioItem* StudioDataStore::find_item_mut(uint16_t id) {
    for (auto& it : items_) if (it.id == id) return &it;
    return nullptr;
}

const StudioBlock* StudioDataStore::find_block(uint16_t id) const {
    for (const auto& b : blocks_) if (b.id == id) return &b;
    return nullptr;
}

StudioBlock* StudioDataStore::find_block_mut(uint16_t id) {
    for (auto& b : blocks_) if (b.id == id) return &b;
    return nullptr;
}

uint16_t StudioDataStore::next_free_item_id() const {
    uint16_t max_id = 255;
    for (const auto& it : items_) max_id = std::max(max_id, it.id);
    return static_cast<uint16_t>(std::min<int>(4095, int(max_id) + 1));
}

uint16_t StudioDataStore::next_free_block_id() const {
    uint16_t max_id = 0;
    for (const auto& b : blocks_) max_id = std::max(max_id, b.id);
    return static_cast<uint16_t>(std::min<int>(1023, int(max_id) + 1));
}

ValidationResult StudioDataStore::validate_all() const {
    ValidationResult res;
    if (items_.empty()) res.errors.push_back("Items list cannot be empty.");
    if (blocks_.empty()) res.errors.push_back("Blocks list cannot be empty.");

    std::unordered_set<uint16_t> block_ids;
    for (size_t i = 0; i < blocks_.size(); ++i) {
        const auto& b = blocks_[i];
        if (!block_ids.insert(b.id).second) {
            res.errors.push_back("Duplicate Block ID: " + std::to_string(b.id));
        }
        if (b.id >= 1024) {
            res.errors.push_back("Block ID out of range (0..1023): " + std::to_string(b.id));
        }
        if (b.name.empty()) {
            res.errors.push_back("Block #" + std::to_string(b.id) + " has empty internal name.");
        }
        if (b.display_name.empty()) {
            res.errors.push_back("Block #" + std::to_string(b.id) + " has empty display name.");
        }
        if (b.durability < 0.0f) {
            res.errors.push_back("Block '" + b.name + "' has negative durability.");
        }
        if (b.drop_min_count < 0 || b.drop_max_count < b.drop_min_count) {
            res.errors.push_back("Block '" + b.name + "' has invalid drop min/max counts.");
        }
    }

    std::unordered_set<uint16_t> item_ids;
    for (size_t i = 0; i < items_.size(); ++i) {
        const auto& it = items_[i];
        if (!item_ids.insert(it.id).second) {
            res.errors.push_back("Duplicate Item ID: " + std::to_string(it.id));
        }
        if (it.id < 256 || it.id > 4095) {
            res.errors.push_back("Item ID out of range (256..4095): " + std::to_string(it.id));
        }
        if (it.name.empty()) {
            res.errors.push_back("Item #" + std::to_string(it.id) + " has empty internal name.");
        }
        if (it.display_name.empty()) {
            res.errors.push_back("Item #" + std::to_string(it.id) + " has empty display name.");
        }
        if (it.max_stack < 1 || it.max_stack > 999) {
            res.errors.push_back("Item '" + it.name + "' has invalid max_stack.");
        }
        if (it.has_block_id && block_ids.find(it.block_id) == block_ids.end()) {
            res.errors.push_back("Item '" + it.name + "' references unknown block_id " + std::to_string(it.block_id));
        }
    }

    for (size_t i = 0; i < recipes_.size(); ++i) {
        const auto& r = recipes_[i];
        if (item_ids.find(r.output_item_id) == item_ids.end()) {
            res.errors.push_back("Recipe #" + std::to_string(i + 1) + " references unknown output_item_id " + std::to_string(r.output_item_id));
        }
        if (r.output_count <= 0) {
            res.errors.push_back("Recipe #" + std::to_string(i + 1) + " must have output_count >= 1.");
        }
        if (r.ingredients.empty()) {
            res.errors.push_back("Recipe #" + std::to_string(i + 1) + " has no ingredients.");
        }
        bool used[9]{};
        for (const auto& c : r.ingredients) {
            if (c.x < 0 || c.x > 2 || c.y < 0 || c.y > 2) {
                res.errors.push_back("Recipe #" + std::to_string(i + 1) + " has cell out of 3x3 bounds.");
                break;
            }
            if (used[c.y * 3 + c.x]) {
                res.errors.push_back("Recipe #" + std::to_string(i + 1) + " has duplicate grid cell (" + std::to_string(c.x) + "," + std::to_string(c.y) + ").");
                break;
            }
            used[c.y * 3 + c.x] = true;
            if (c.count <= 0) {
                res.errors.push_back("Recipe #" + std::to_string(i + 1) + " has ingredient count <= 0.");
                break;
            }
            if (item_ids.find(c.item_id) == item_ids.end()) {
                res.errors.push_back("Recipe #" + std::to_string(i + 1) + " references unknown ingredient item_id " + std::to_string(c.item_id));
                break;
            }
        }
    }

    res.ok = res.errors.empty();
    return res;
}

std::string StudioDataStore::serialize_items_json() const {
    nlohmann::json root;
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& it : items_) {
        nlohmann::json row;
        row["id"] = it.id;
        row["name"] = it.name;
        row["display_name"] = it.display_name;
        row["texture"] = it.texture;
        row["max_stack"] = it.max_stack;
        row["type"] = it.type;
        row["tool_type"] = it.tool_type;
        row["tool_tier"] = it.tool_tier;
        row["mining_speed"] = it.mining_speed;
        row["attack_damage"] = it.attack_damage;
        row["max_durability"] = it.max_durability;
        row["food_points"] = it.food_points;
        row["armor_slot"] = it.armor_slot;
        row["armor_points"] = it.armor_points;
        row["saturation_restore"] = it.saturation_restore;
        if (it.has_block_id) row["block_id"] = it.block_id;
        else row["block_id"] = nullptr;
        arr.push_back(std::move(row));
    }
    root["items"] = std::move(arr);
    return root.dump(2) + "\n";
}

std::string StudioDataStore::serialize_recipes_json() const {
    nlohmann::json root;
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& r : recipes_) {
        nlohmann::json row;
        row["output_item_id"] = r.output_item_id;
        row["output_count"] = r.output_count;
        nlohmann::json ings = nlohmann::json::array();
        for (const auto& c : r.ingredients) {
            ings.push_back({
                {"x", c.x},
                {"y", c.y},
                {"item_id", c.item_id},
                {"count", c.count}
            });
        }
        row["ingredients"] = std::move(ings);
        row["requires_crafting_table"] = r.requires_crafting_table;
        arr.push_back(std::move(row));
    }
    root["recipes"] = std::move(arr);
    return root.dump(2) + "\n";
}

std::string StudioDataStore::serialize_blocks_json() const {
    nlohmann::json root;
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& b : blocks_) {
        nlohmann::json row;
        row["category"] = b.category;
        row["display_name"] = b.display_name;
        row["flags"] = b.flags;
        row["id"] = b.id;
        row["name"] = b.name;

        nlohmann::json tex = nlohmann::json::object();
        const std::string t_bot = !b.tex_bottom.empty() ? b.tex_bottom : tex_name_from_path(b.path_bottom);
        const std::string t_side = !b.tex_side.empty() ? b.tex_side : tex_name_from_path(b.path_side);
        const std::string t_top = !b.tex_top.empty() ? b.tex_top : tex_name_from_path(b.path_top);
        if (!t_bot.empty()) tex["bottom"] = t_bot;
        if (!t_side.empty()) tex["side"] = t_side;
        if (!t_top.empty()) tex["top"] = t_top;
        row["textures"] = std::move(tex);

        row["tint"] = {b.tint[0], b.tint[1], b.tint[2], b.tint[3]};
        row["durability"] = b.durability;
        row["drops_when_hand_broken"] = b.drops_when_hand_broken;
        row["drop_item_id"] = b.drop_item_id;
        row["drop_chance"] = b.drop_chance;
        row["break_sound"] = b.break_sound;
        row["step_sound"] = b.step_sound;

        nlohmann::json tpaths = nlohmann::json::object();
        if (!b.path_bottom.empty()) tpaths["bottom"] = b.path_bottom;
        if (!b.path_side.empty()) tpaths["side"] = b.path_side;
        if (!b.path_top.empty()) tpaths["top"] = b.path_top;
        row["texture_paths"] = std::move(tpaths);

        row["drop_min_count"] = b.drop_min_count;
        row["drop_max_count"] = b.drop_max_count;
        arr.push_back(std::move(row));
    }
    root["blocks"] = std::move(arr);
    return root.dump(2) + "\n";
}

bool StudioDataStore::write_json_atomic(const std::string& path, const std::string& content, std::string& out_err) {
    std::error_code ec;
    fs::path p(path);
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path(), ec);
        if (ec) {
            out_err = "Failed to create directory '" + p.parent_path().string() + "': " + ec.message();
            return false;
        }
    }
    const std::string tmp_path = path + ".tmp";
    {
        std::ofstream f(tmp_path, std::ios::binary | std::ios::trunc);
        if (!f.is_open()) {
            out_err = "Failed to open temporary file for writing: " + tmp_path;
            return false;
        }
        f.write(content.data(), static_cast<std::streamsize>(content.size()));
        f.flush();
        if (!f.good()) {
            out_err = "Write error on temporary file: " + tmp_path;
            return false;
        }
    }
    fs::rename(tmp_path, p, ec);
    if (ec) {
        fs::copy_file(tmp_path, p, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            out_err = "Failed to finalize JSON file '" + path + "': " + ec.message();
            return false;
        }
        fs::remove(tmp_path, ec);
    }
    return true;
}

bool StudioDataStore::save_all(SaveMode mode, std::string& out_summary, std::string& out_error) {
    ValidationResult val = validate_all();
    if (!val.ok) {
        out_error = "Validation failed (" + std::to_string(val.errors.size()) + " errors): " + val.errors.front();
        return false;
    }

    const std::string items_str = serialize_items_json();
    const std::string recipes_str = serialize_recipes_json();
    const std::string blocks_str = serialize_blocks_json();
    auto sync_runtime_output = [&](const std::string& output_path, const std::string& filename,
                                   const std::string& content) {
        const fs::path local_path = fs::path(assets_dir_) / "data" / "studio_output" / filename;
        if (fs::absolute(local_path).lexically_normal() == fs::absolute(output_path).lexically_normal()) return true;
        return write_json_atomic(local_path.string(), content, out_error);
    };

    if (mode == SaveMode::GENERATE_NEW) {
        if (!write_json_atomic(paths_.out_items, items_str, out_error) ||
            !write_json_atomic(paths_.out_recipes, recipes_str, out_error) ||
            !write_json_atomic(paths_.out_blocks, blocks_str, out_error) ||
            !sync_runtime_output(paths_.out_items, "items.json", items_str) ||
            !sync_runtime_output(paths_.out_recipes, "recipes.json", recipes_str) ||
            !sync_runtime_output(paths_.out_blocks, "block_registry.json", blocks_str)) {
            return false;
        }
        dirty_items = dirty_recipes = dirty_blocks = false;
        out_summary = "Gerados 3 JSONs ativos no estúdio e no jogo em " + fs::path(paths_.out_items).parent_path().string();
        return true;
    }

    // Overwrite Originals: create timestamped backup first
    std::error_code ec;
    const std::string bdir = paths_.backup_root + "/" + timestamp_folder_name();
    fs::create_directories(bdir, ec);
    if (ec) {
        out_error = "Failed to create backup directory '" + bdir + "': " + ec.message();
        return false;
    }
    auto backup_one = [&](const std::string& src, const char* name) -> bool {
        if (!fs::exists(src, ec)) return true;
        fs::copy_file(src, bdir + "/" + name, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            out_error = "Backup failed for " + src + ": " + ec.message();
            return false;
        }
        return true;
    };
    if (!backup_one(paths_.orig_items, "items.json") ||
        !backup_one(paths_.orig_recipes, "recipes.json") ||
        !backup_one(paths_.orig_blocks, "block_registry.json")) {
        return false;
    }

    if (!write_json_atomic(paths_.orig_items, items_str, out_error) ||
        !write_json_atomic(paths_.orig_recipes, recipes_str, out_error) ||
        !write_json_atomic(paths_.orig_blocks, blocks_str, out_error) ||
        !write_json_atomic(paths_.out_items, items_str, out_error) ||
        !write_json_atomic(paths_.out_recipes, recipes_str, out_error) ||
        !write_json_atomic(paths_.out_blocks, blocks_str, out_error)) {
        return false;
    }

    auto sync_local = [&](const std::string& source, const std::string& filename, const std::string& content) {
        const fs::path local_path = fs::path(assets_dir_) / "data" / filename;
        if (fs::absolute(local_path).lexically_normal() == fs::absolute(source).lexically_normal() ||
            !fs::exists(local_path)) {
            return true;
        }
        return write_json_atomic(local_path.string(), content, out_error);
    };
    if (!sync_local(paths_.orig_items, "items.json", items_str) ||
        !sync_local(paths_.orig_recipes, "recipes.json", recipes_str) ||
        !sync_local(paths_.orig_blocks, "block_registry.json", blocks_str) ||
        !sync_runtime_output(paths_.out_items, "items.json", items_str) ||
        !sync_runtime_output(paths_.out_recipes, "recipes.json", recipes_str) ||
        !sync_runtime_output(paths_.out_blocks, "block_registry.json", blocks_str)) {
        return false;
    }

    dirty_items = dirty_recipes = dirty_blocks = false;
    out_summary = "Originais substituidos com sucesso (backup em " + bdir + ")";
    return true;
}

std::shared_ptr<const vox::BlockRegistry> StudioDataStore::build_runtime_block_registry(const std::string& assets_dir) const {
    auto reg = std::make_shared<vox::BlockRegistry>();
    // Load base texture mapping from disk first
    {
        std::ifstream f(assets_dir + "/textures/block_mapping.json");
        if (f.is_open()) {
            nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
            if (j.is_object()) {
                int max_idx = -1;
                for (auto it = j.begin(); it != j.end(); ++it) {
                    int idx = it.value().get<int>();
                    reg->texture_mapping[it.key()] = idx;
                    max_idx = std::max(max_idx, idx);
                }
                if (max_idx >= 0) {
                    reg->texture_names.resize(static_cast<size_t>(max_idx + 1));
                    reg->texture_paths.resize(static_cast<size_t>(max_idx + 1));
                    for (const auto& [name, idx] : reg->texture_mapping) {
                        if (idx >= 0 && idx < int(reg->texture_names.size())) {
                            reg->texture_names[size_t(idx)] = name;
                            reg->texture_paths[size_t(idx)] = "textures/blocks/" + name + ".png";
                        }
                    }
                }
            }
        }
    }

    auto resolve_layer = [&](const std::string& key_or_path, const std::string& fallback_name) -> int {
        std::string raw = !key_or_path.empty() ? key_or_path : fallback_name;
        if (raw.empty()) return -1;
        std::string key = raw;
        std::string configured_path;
        if (key.find('/') != std::string::npos || key.find('\\') != std::string::npos) {
            configured_path = key;
            if (configured_path.rfind("assets/", 0) == 0) configured_path.erase(0, 7);
            key = fs::path(key).stem().string();
        }
        auto found = reg->texture_mapping.find(key);
        if (found == reg->texture_mapping.end()) {
            int idx = int(reg->texture_names.size());
            reg->texture_mapping[key] = idx;
            reg->texture_names.push_back(key);
            reg->texture_paths.push_back(configured_path.empty() ? "textures/blocks/" + key + ".png" : configured_path);
            return idx;
        }
        if (!configured_path.empty() && found->second >= 0 && found->second < int(reg->texture_paths.size())) {
            reg->texture_paths[size_t(found->second)] = configured_path;
        }
        return found->second;
    };

    for (const auto& sb : blocks_) {
        if (sb.id >= reg->blocks.size()) continue;
        vox::BlockDef& def = reg->blocks[sb.id];
        def.id = sb.id;
        def.name = sb.name;
        def.display_name = sb.display_name;
        def.category = sb.category;
        def.hardness = sb.durability;
        def.drops_when_hand_broken = sb.drops_when_hand_broken;
        def.drop_item_id = sb.drop_item_id;
        def.drop_chance = sb.drop_chance;
        def.drop_min_count = sb.drop_min_count;
        def.drop_max_count = sb.drop_max_count;
        def.break_sound = sb.break_sound;
        def.step_sound = sb.step_sound;
        def.tint = {sb.tint[0], sb.tint[1], sb.tint[2], sb.tint[3]};
        def.solid = sb.has_flag("solid");
        def.transparent = sb.has_flag("transparent");
        def.cutout = sb.has_flag("cutout");
        def.crossed = sb.has_flag("crossed");
        def.emissive = sb.has_flag("emissive");

        int side = resolve_layer(sb.path_side, sb.tex_side);
        int top = resolve_layer(sb.path_top, sb.tex_top);
        int bottom = resolve_layer(sb.path_bottom, sb.tex_bottom);
        if (top < 0) top = side;
        if (bottom < 0) bottom = side;
        if (side >= 0) {
            def.tex_layers[size_t(vox::CubeFace::F)] = side;
            def.tex_layers[size_t(vox::CubeFace::B)] = side;
            def.tex_layers[size_t(vox::CubeFace::L)] = side;
            def.tex_layers[size_t(vox::CubeFace::R)] = side;
        }
        if (top >= 0) def.tex_layers[size_t(vox::CubeFace::U)] = top;
        if (bottom >= 0) def.tex_layers[size_t(vox::CubeFace::D)] = bottom;

        if (sb.id != voxel::block_ids::air && sb.id != voxel::block_ids::water && sb.id != voxel::block_ids::bedrock) {
            reg->placeable_ids.push_back(sb.id);
        }
    }

    if (auto it = reg->texture_mapping.find("iron_ore"); it != reg->texture_mapping.end()) reg->iron_ore_layer = it->second;
    if (auto it = reg->texture_mapping.find("diamond_ore"); it != reg->texture_mapping.end()) reg->diamond_ore_layer = it->second;
    if (auto it = reg->texture_mapping.find("torch"); it != reg->texture_mapping.end()) reg->torch_layer = it->second;
    if (auto it = reg->texture_mapping.find("lava"); it != reg->texture_mapping.end()) reg->lava_layer = it->second;
    if (auto it = reg->texture_mapping.find("water_still"); it != reg->texture_mapping.end()) reg->water_still_layer = it->second;
    return reg;
}

} // namespace studio
