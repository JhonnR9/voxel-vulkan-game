#include "inventory.h"
#include "game/data_paths.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <unordered_map>

namespace vox {

Inventory::Inventory(std::shared_ptr<const BlockRegistry> reg) : reg_(std::move(reg)) {
    reset_defaults();
}

void Inventory::reset_defaults() {
    clear_all();

    const uint16_t defaults[HOTBAR_SIZE] = {
        voxel::block_ids::grass,
        voxel::block_ids::dirt,
        voxel::block_ids::stone,
        voxel::block_ids::oak_log,
        voxel::block_ids::oak_planks,
        voxel::block_ids::sand,
        voxel::block_ids::oak_leaves,
        voxel::block_ids::torch,
        voxel::block_ids::water
    };
    for (int i = 0; i < HOTBAR_SIZE; ++i) {
        hotbar_[i] = {block_item_id(defaults[i]), 64, -1};
    }
    selected_hotbar = 0;
}

void Inventory::reset_survival_defaults() {
    clear_all();
    hotbar_[0] = {item_ids::apple, 3, -1};
    hotbar_[1] = {block_item_id(voxel::block_ids::torch), 4, -1};
    selected_hotbar = 0;
}

void Inventory::clear_all() {
    for (auto& s : hotbar_) s.clear();
    for (auto& s : backpack_) s.clear();
}

void Inventory::load_from_save(WorldSaveService& save) {
    std::vector<SavedInventorySlot> hb(HOTBAR_SIZE), bp(BACKPACK_SIZE);
    if (!save.load_inventory(hb, bp)) {
        reset_defaults();
        return;
    }
    for (int i = 0; i < HOTBAR_SIZE; ++i) {
        int dur = -1;
        if (is_item_id(hb[i].item_id) && get_item_def(hb[i].item_id).max_durability > 0) {
            const int max_dur = get_item_def(hb[i].item_id).max_durability;
            dur = hb[i].durability > 0 ? std::clamp(hb[i].durability, 1, max_dur) : max_dur;
        }
        uint16_t id = hb[i].item_id;
        if (id < ITEM_ID_BASE && id < reg_->blocks.size() && !reg_->get(id).name.empty()) id = block_item_id(id);
        hotbar_[i] = {id, std::min(hb[i].count, item_max_stack(id)), dur};
    }
    for (int i = 0; i < BACKPACK_SIZE; ++i) {
        int dur = -1;
        if (is_item_id(bp[i].item_id) && get_item_def(bp[i].item_id).max_durability > 0) {
            const int max_dur = get_item_def(bp[i].item_id).max_durability;
            dur = bp[i].durability > 0 ? std::clamp(bp[i].durability, 1, max_dur) : max_dur;
        }
        uint16_t id = bp[i].item_id;
        if (id < ITEM_ID_BASE && id < reg_->blocks.size() && !reg_->get(id).name.empty()) id = block_item_id(id);
        backpack_[i] = {id, std::min(bp[i].count, item_max_stack(id)), dur};
    }
}

void Inventory::save_to(WorldSaveService& save) const {
    std::vector<SavedInventorySlot> hb(HOTBAR_SIZE), bp(BACKPACK_SIZE);
    for (int i = 0; i < HOTBAR_SIZE; ++i) hb[i] = {hotbar_[i].item_id, hotbar_[i].count, hotbar_[i].durability};
    for (int i = 0; i < BACKPACK_SIZE; ++i) bp[i] = {backpack_[i].item_id, backpack_[i].count, backpack_[i].durability};
    save.save_inventory(hb, bp);
}

uint16_t Inventory::selected_block_id() const {
    if (selected_hotbar < 0 || selected_hotbar >= HOTBAR_SIZE) return 0;
    const auto& s = hotbar_[selected_hotbar];
    return s.empty() ? 0 : s.item_id;
}

uint16_t Inventory::selected_placed_block_id() const {
    return item_placed_block(selected_block_id());
}

int Inventory::selected_durability() const {
    if (selected_hotbar < 0 || selected_hotbar >= HOTBAR_SIZE) return -1;
    const auto& slot = hotbar_[selected_hotbar];
    return slot.empty() ? -1 : slot.durability;
}

bool Inventory::add_item(uint16_t id, int count, int durability) {
    if (id == 0 || count <= 0) return false;
    const auto hotbar_before = hotbar_;
    const auto backpack_before = backpack_;
    if (add_item_count(id, count, durability) == count) return true;
    hotbar_ = hotbar_before;
    backpack_ = backpack_before;
    return false;
}

int Inventory::add_item_count(uint16_t id, int count, int durability) {
    if (id == 0 || count <= 0) return 0;
    const int max_st = std::max(1, item_max_stack(id));
    int default_dur = -1;
    if (is_item_id(id) && get_item_def(id).max_durability > 0) {
        default_dur = (durability >= 0) ? durability : get_item_def(id).max_durability;
    }

    int remaining = count;

    auto try_merge = [&](auto& arr) {
        if (max_st <= 1) return false;
        for (auto& s : arr) {
            if (s.item_id == id && s.count < max_st) {
                int add = std::min(remaining, max_st - s.count);
                s.count += add;
                remaining -= add;
                if (remaining == 0) return true;
            }
        }
        return false;
    };

    auto try_empty = [&](auto& arr) {
        for (auto& s : arr) {
            if (s.empty()) {
                int add = std::min(remaining, max_st);
                s.item_id = id;
                s.count = add;
                s.durability = default_dur;
                remaining -= add;
                if (remaining == 0) return true;
            }
        }
        return false;
    };

    if (try_merge(hotbar_)) return count - remaining;
    if (try_merge(backpack_)) return count - remaining;
    if (try_empty(hotbar_)) return count - remaining;
    if (try_empty(backpack_)) return count - remaining;
    return count - remaining;
}

InventorySlot& Inventory::slot_mut(bool is_hotbar, int idx) {
    if (is_hotbar) return hotbar_[std::clamp(idx, 0, HOTBAR_SIZE - 1)];
    return backpack_[std::clamp(idx, 0, BACKPACK_SIZE - 1)];
}

void Inventory::set_slot(bool is_hotbar, int idx, uint16_t id, int count, int durability) {
    auto& s = slot_mut(is_hotbar, idx);
    if (id == 0 || count <= 0) s.clear();
    else {
        int max_st = std::max(1, item_max_stack(id));
        s.item_id = id;
        s.count = std::min(count, max_st);
        if (is_item_id(id) && get_item_def(id).max_durability > 0) {
            s.durability = (durability >= 0) ? durability : get_item_def(id).max_durability;
        } else {
            s.durability = -1;
        }
    }
}

void Inventory::swap_or_merge(bool a_hotbar, int a_idx, bool b_hotbar, int b_idx) {
    if (a_hotbar == b_hotbar && a_idx == b_idx) return;
    InventorySlot& a = slot_mut(a_hotbar, a_idx);
    InventorySlot& b = slot_mut(b_hotbar, b_idx);
    if (a.empty()) return;

    int max_st = item_max_stack(a.item_id);
    if (!b.empty() && b.item_id == a.item_id && b.count < max_st) {
        int move = std::min(a.count, max_st - b.count);
        b.count += move;
        a.count -= move;
        if (a.count <= 0) a.clear();
        return;
    }
    std::swap(a, b);
}

bool Inventory::quick_move(bool from_hotbar, int idx) {
    InventorySlot& src = slot_mut(from_hotbar, idx);
    if (src.empty()) return false;
    int max_st = item_max_stack(src.item_id);

    auto move_into = [&](auto& dst) {
        if (max_st > 1) {
            for (auto& s : dst) {
                if (!s.empty() && s.item_id == src.item_id && s.count < max_st) {
                    int m = std::min(src.count, max_st - s.count);
                    s.count += m;
                    src.count -= m;
                    if (src.count <= 0) {
                        src.clear();
                        return true;
                    }
                }
            }
        }
        for (auto& s : dst) {
            if (s.empty()) {
                s = src;
                src.clear();
                return true;
            }
        }
        return false;
    };

    if (from_hotbar) return move_into(backpack_);
    return move_into(hotbar_);
}

bool Inventory::damage_selected_tool() {
    if (selected_hotbar < 0 || selected_hotbar >= HOTBAR_SIZE) return false;
    auto& s = hotbar_[selected_hotbar];
    if (s.empty() || !is_item_id(s.item_id)) return false;
    const auto& def = get_item_def(s.item_id);
    if (def.max_durability <= 0 || def.category == ItemCategory::ARMOR) return false;
    if (s.durability < 0) s.durability = def.max_durability;
    --s.durability;
    if (s.durability <= 0) {
        s.clear();
        return true;
    }
    return false;
}

void Inventory::consume_selected_one() {
    if (selected_hotbar < 0 || selected_hotbar >= HOTBAR_SIZE) return;
    auto& s = hotbar_[selected_hotbar];
    if (s.empty()) return;
    --s.count;
    if (s.count <= 0) s.clear();
}

int Inventory::count_item(uint16_t id) const {
    if (id == 0) return 0;
    int total = 0;
    for (const auto& s : hotbar_) if (s.item_id == id) total += s.count;
    for (const auto& s : backpack_) if (s.item_id == id) total += s.count;
    return total;
}

bool Inventory::consume_item(uint16_t id, int count) {
    if (count_item(id) < count) return false;
    int rem = count;
    for (auto& s : backpack_) {
        if (s.item_id == id) {
            int take = std::min(rem, s.count);
            s.count -= take;
            rem -= take;
            if (s.count <= 0) s.clear();
            if (rem == 0) return true;
        }
    }
    for (auto& s : hotbar_) {
        if (s.item_id == id) {
            int take = std::min(rem, s.count);
            s.count -= take;
            rem -= take;
            if (s.count <= 0) s.clear();
            if (rem == 0) return true;
        }
    }
    return true;
}

std::vector<uint16_t> Inventory::creative_items_for_tab(CreativeTab tab, const std::string& search) const {
    std::vector<uint16_t> out;
    if (tab == CreativeTab::SURVIVAL_INV) return out;

    std::string needle;
    needle.reserve(search.size());
    for (char c : search) needle.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));

    for (size_t id = 1; id < reg_->blocks.size(); ++id) {
        const auto& def = reg_->blocks[id];
        if (def.id == 0 || def.name.empty()) continue;

        const std::string& cat = def.category;
        bool match = false;
        if (tab == CreativeTab::SEARCH) {
            if (needle.empty()) {
                match = true;
            } else {
                std::string hay;
                for (char c : def.display_name) hay.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
                std::string hay_id;
                for (char c : def.name) hay_id.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
                match = (hay.find(needle) != std::string::npos) || (hay_id.find(needle) != std::string::npos);
            }
        } else if (tab == CreativeTab::BUILDING) {
            match = (cat == "terrain" || cat == "building" || cat == "wood" || cat == "stone" ||
                     def.name.find("planks") != std::string::npos ||
                     def.name.find("terracotta") != std::string::npos ||
                     def.name.find("sandstone") != std::string::npos ||
                     def.name == "oak_wood" || def.name == "obsidian" || def.name == "deepslate" ||
                     def.name == "stone" || def.name == "dirt" || def.name == "sand" ||
                     def.name == "red_sand" || def.name == "snow" || def.name == "ice" ||
                     def.name == "podzol" || def.name == "mud" || def.name == "moss_block");
        } else if (tab == CreativeTab::NATURAL) {
            match = (cat == "foliage" || cat == "plants" || cat == "ore" || cat == "liquid" ||
                     def.name == "grass" || def.name == "cactus" || def.name == "bedrock");
        } else if (tab == CreativeTab::FUNCTIONAL) {
            match = (def.emissive || cat == "lighting" || cat == "utility" ||
                     def.name == "torch" || def.name == "water" || def.name == "lava" ||
                     def.name == "bedrock" || def.name == "obsidian");
        }

        if (match) out.push_back(block_item_id(static_cast<uint16_t>(id)));
    }

    // Also include essential items in Functional/Misc and Search tabs
    if (tab == CreativeTab::FUNCTIONAL || tab == CreativeTab::SEARCH) {
        for (const auto& idef : all_items()) {
            if (idef.block_id != 0) continue; // placeable blocks were already filtered through BlockRegistry
            if (tab == CreativeTab::SEARCH && !needle.empty()) {
                std::string hay;
                for (char c : idef.display_name) hay.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
                if (hay.find(needle) == std::string::npos && idef.name.find(needle) == std::string::npos) continue;
            }
            out.push_back(idef.id);
        }
    }
    return out;
}

static std::vector<RecipeInfo>& recipe_storage() { static std::vector<RecipeInfo> recipes; return recipes; }

bool load_recipe_registry(const std::string& assets_dir) {
    std::ifstream file(runtime_data_file(assets_dir, "recipes.json"));
    if (!file) { std::cerr << "Warning: recipes.json missing; crafting recipes disabled\n"; return false; }
    auto root = nlohmann::json::parse(file, nullptr, false);
    if (!root.is_object() || !root.contains("recipes") || !root["recipes"].is_array()) {
        std::cerr << "Warning: invalid recipes.json; crafting recipes disabled\n"; return false;
    }
    std::vector<RecipeInfo> loaded;
    for (const auto& row : root["recipes"]) {
        if (!row.is_object()) continue;
        RecipeInfo recipe;
        int output = row.value("output_item_id", 0);
        recipe.output_count = row.value("output_count", 1);
        if (output < ITEM_ID_BASE || output > 4095 || recipe.output_count <= 0 || !is_item_id(static_cast<uint16_t>(output))) continue;
        recipe.output_id = static_cast<uint16_t>(output);
        if (!row.contains("ingredients") || !row["ingredients"].is_array()) continue;
        bool valid = true;
        bool used[9]{};
        std::unordered_map<uint16_t, int> totals;
        for (const auto& cell : row["ingredients"]) {
            int x = cell.value("x", -1), y = cell.value("y", -1), id = cell.value("item_id", 0), count = cell.value("count", 1);
            if (x < 0 || x > 2 || y < 0 || y > 2 || id < ITEM_ID_BASE || id > 4095 || count <= 0 || !is_item_id(static_cast<uint16_t>(id))) { valid = false; break; }
            const int pos = y * 3 + x;
            if (used[pos]) { valid = false; break; }
            used[pos] = true;
            recipe.cells.push_back({x, y, static_cast<uint16_t>(id), count});
            totals[static_cast<uint16_t>(id)] += count;
            recipe.requires_crafting_table = recipe.requires_crafting_table || x > 1 || y > 1;
        }
        if (!valid || recipe.cells.empty()) continue;
        for (const auto& [id, count] : totals) recipe.ingredients.emplace_back(id, count);
        loaded.push_back(std::move(recipe));
    }
    if (loaded.empty()) { std::cerr << "Warning: no valid recipes found in recipes.json\n"; return false; }
    recipe_storage() = std::move(loaded);
    return true;
}

CraftingResult Inventory::evaluate_crafting(const std::array<InventorySlot, 9>& grid) const {
    for (const auto& recipe : recipe_storage()) {
        if (recipe.cells.empty()) continue;
        for (int oy = 0; oy <= 2; ++oy) for (int ox = 0; ox <= 2; ++ox) {
            bool used[9]{};
            bool fits = true;
            for (const auto& cell : recipe.cells) {
                const int x = ox + cell.x, y = oy + cell.y;
                if (x >= 3 || y >= 3) { fits = false; break; }
                const int pos = y * 3 + x;
                const auto& slot = grid[pos];
                if (slot.empty() || slot.item_id != cell.item_id || slot.count < cell.count) { fits = false; break; }
                used[pos] = true;
            }
            if (fits) {
                for (int i = 0; i < 9; ++i) if (!grid[i].empty() && !used[i]) { fits = false; break; }
            }
            if (fits) return {recipe.output_id, recipe.output_count};
        }
    }
    return {};
}

const std::vector<RecipeInfo>& Inventory::all_recipes() const {
    return recipe_storage();
}

bool Inventory::can_craft_recipe(const RecipeInfo& r) const {
    for (const auto& [ing_id, req] : r.ingredients) {
        if (count_item(ing_id) < req) return false;
    }
    return true;
}

bool Inventory::craft_recipe(const RecipeInfo& r) {
    if (!can_craft_recipe(r)) return false;
    const auto hotbar_before = hotbar_;
    const auto backpack_before = backpack_;
    for (const auto& [ing_id, req] : r.ingredients) {
        consume_item(ing_id, req);
    }
    if (!add_item(r.output_id, r.output_count)) {
        hotbar_ = hotbar_before;
        backpack_ = backpack_before;
        return false;
    }
    return true;
}

} // namespace vox
