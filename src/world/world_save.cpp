#include "world_save.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>

namespace vox {
namespace fs = std::filesystem;

std::string WorldSaveService::saves_root() {
#ifdef _WIN32
    const char* appdata = std::getenv("LOCALAPPDATA");
    if (!appdata) appdata = std::getenv("APPDATA");
    if (!appdata) appdata = std::getenv("USERPROFILE");
    std::string base = appdata ? std::string(appdata) + "/vulkan-voxel-game/worlds"
                               : "./saves";
#else
    const char* home = std::getenv("HOME");
    std::string base = home ? std::string(home) + "/.local/share/vulkan-voxel-game/worlds"
                            : "./saves";
#endif
    fs::create_directories(base);
    return base;
}

int64_t WorldSaveService::now_unix_seconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string WorldSaveService::format_last_saved(int64_t epoch_sec) {
    if (epoch_sec <= 0) return "Unknown";
    std::time_t tt = static_cast<std::time_t>(epoch_sec);
    std::tm tm_local{};
#ifdef _WIN32
    localtime_s(&tm_local, &tt);
#else
    localtime_r(&tt, &tm_local);
#endif
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%02d/%02d/%04d %02d:%02d",
                  tm_local.tm_mday,
                  tm_local.tm_mon + 1,
                  tm_local.tm_year + 1900,
                  tm_local.tm_hour,
                  tm_local.tm_min);
    return std::string(buf);
}

std::vector<WorldInfo> WorldSaveService::list_worlds() {
    std::vector<WorldInfo> out;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(saves_root(), ec)) {
        if (!entry.is_directory()) continue;
        WorldInfo info;
        info.id = entry.path().filename().string();
        WorldSaveService svc(info.id);
        if (svc.load_meta(info)) {
            out.push_back(std::move(info));
        }
    }
    std::sort(out.begin(), out.end(), [](const WorldInfo& a, const WorldInfo& b) {
        if (a.last_saved != b.last_saved) return a.last_saved > b.last_saved;
        return a.id > b.id;
    });
    return out;
}

WorldInfo WorldSaveService::create_world(const std::string& name, int32_t seed, bool creative_mode) {
    auto now = std::chrono::system_clock::now().time_since_epoch().count();
    std::string id = "world_" + std::to_string(now);
    WorldInfo info;
    info.id = id;
    info.name = name.empty() ? "New World" : name;
    info.seed = seed;
    info.creative_mode = creative_mode;
    info.last_saved = now_unix_seconds();
    WorldSaveService svc(id);
    svc.save_meta(info);
    return info;
}

void WorldSaveService::delete_world(const std::string& id) {
    std::error_code ec;
    fs::remove_all(fs::path(saves_root()) / id, ec);
}

WorldSaveService::WorldSaveService(std::string world_id)
    : world_dir_((fs::path(saves_root()) / world_id).string()) {
    fs::create_directories(world_dir_);
}

static int64_t file_mtime_unix(const std::string& path) {
    std::error_code ec;
    auto ftime = fs::last_write_time(path, ec);
    if (ec) return 0;
    auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        ftime - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
    return std::chrono::duration_cast<std::chrono::seconds>(sctp.time_since_epoch()).count();
}

bool WorldSaveService::load_meta(WorldInfo& info) {
    const std::string meta_path = world_dir_ + "/meta.json";
    std::ifstream f(meta_path);
    if (!f.is_open()) return false;
    nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
    if (!j.is_object()) return false;
    info.name = j.value("name", info.id);
    info.seed = j.value("seed", 1337);
    info.player_pos.x = j.value("px", 0.0f);
    info.player_pos.y = j.value("py", 60.0f);
    info.player_pos.z = j.value("pz", 0.0f);
    info.player_yaw = j.value("yaw", 0.0f);
    info.player_pitch = j.value("pitch", 0.0f);
    info.player_hp = std::clamp(j.value("hp", 20), 0, 20);
    info.time_hour = j.value("hour", 8.0f);
    info.creative_mode = j.value("creative_mode", false);
    info.player_hunger = j.value("hunger", 20.0f);
    info.player_saturation = j.value("saturation", 5.0f);
    info.player_oxygen = j.value("oxygen", 10.0f);
    info.player_poison = std::max(0.0f, j.value("poison", 0.0f));
    info.player_experience = j.value("experience", 0);
    info.stats_blocks_mined = j.value("stats_blocks_mined", uint64_t(0));
    info.stats_blocks_placed = j.value("stats_blocks_placed", uint64_t(0));
    info.stats_mobs_killed = j.value("stats_mobs_killed", uint64_t(0));
    info.stats_deaths = j.value("stats_deaths", uint64_t(0));
    info.stats_damage_taken = j.value("stats_damage_taken", uint64_t(0));
    info.stats_play_time_seconds = std::max(0.0, j.value("stats_play_time_seconds", 0.0));
    info.time_scale = j.value("time_scale", 1.0f);
    info.difficulty = j.value("difficulty", 2);
    if (j.contains("armor") && j["armor"].is_array()) info.armor = j["armor"].get<std::array<uint16_t,4>>();
    if (j.contains("armor_durability") && j["armor_durability"].is_array())
        info.armor_durability = j["armor_durability"].get<std::array<int,4>>();
    info.keep_inventory = j.value("keep_inventory", false);
    info.has_spawn_point = j.value("has_spawn_point", false);
    info.player_spawn_pos.x = j.value("spawn_x", 0.5f);
    info.player_spawn_pos.y = j.value("spawn_y", 60.0f);
    info.player_spawn_pos.z = j.value("spawn_z", 0.5f);
    info.last_saved = j.value("last_saved", int64_t(0));
    if (info.last_saved <= 0) {
        int64_t t_meta = file_mtime_unix(meta_path);
        int64_t t_edits = file_mtime_unix(world_dir_ + "/edits.bin");
        info.last_saved = std::max(t_meta, t_edits);
    }
    return true;
}

void WorldSaveService::save_meta(const WorldInfo& info) {
    const int64_t ts = info.last_saved > 0 ? info.last_saved : now_unix_seconds();
    nlohmann::json j{
        {"name", info.name},
        {"seed", info.seed},
        {"px", info.player_pos.x},
        {"py", info.player_pos.y},
        {"pz", info.player_pos.z},
        {"yaw", info.player_yaw},
        {"pitch", info.player_pitch},
        {"hp", info.player_hp},
        {"hour", info.time_hour},
        {"creative_mode", info.creative_mode},
        {"hunger", info.player_hunger},
        {"saturation", info.player_saturation},
        {"oxygen", info.player_oxygen},
        {"poison", info.player_poison},
        {"experience", info.player_experience},
        {"stats_blocks_mined", info.stats_blocks_mined},
        {"stats_blocks_placed", info.stats_blocks_placed},
        {"stats_mobs_killed", info.stats_mobs_killed},
        {"stats_deaths", info.stats_deaths},
        {"stats_damage_taken", info.stats_damage_taken},
        {"stats_play_time_seconds", info.stats_play_time_seconds},
        {"time_scale", info.time_scale},
        {"difficulty", info.difficulty},
        {"armor", info.armor},
        {"armor_durability", info.armor_durability},
        {"keep_inventory", info.keep_inventory},
        {"has_spawn_point", info.has_spawn_point},
        {"spawn_x", info.player_spawn_pos.x},
        {"spawn_y", info.player_spawn_pos.y},
        {"spawn_z", info.player_spawn_pos.z},
        {"last_saved", ts}
    };
    std::ofstream f(world_dir_ + "/meta.json");
    if (f.is_open()) f << j.dump(2);
}

void WorldSaveService::save_inventory(const std::vector<SavedInventorySlot>& hotbar,
                                      const std::vector<SavedInventorySlot>& backpack) {
    nlohmann::json j;
    j["hotbar"] = nlohmann::json::array();
    for (const auto& s : hotbar) j["hotbar"].push_back({{"id", s.item_id}, {"count", s.count}, {"durability", s.durability}});
    j["backpack"] = nlohmann::json::array();
    for (const auto& s : backpack) j["backpack"].push_back({{"id", s.item_id}, {"count", s.count}, {"durability", s.durability}});
    std::ofstream f(world_dir_ + "/inventory.json");
    if (f.is_open()) f << j.dump(2);
}

bool WorldSaveService::load_inventory(std::vector<SavedInventorySlot>& hotbar,
                                      std::vector<SavedInventorySlot>& backpack) {
    std::ifstream f(world_dir_ + "/inventory.json");
    if (!f.is_open()) return false;
    nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
    if (!j.is_object()) return false;
    auto read_arr = [](const nlohmann::json& arr, std::vector<SavedInventorySlot>& out) {
        if (!arr.is_array()) return;
        for (size_t i = 0; i < std::min(arr.size(), out.size()); ++i) {
            out[i].item_id = static_cast<uint16_t>(arr[i].value("id", 0));
            out[i].count = arr[i].value("count", 0);
            out[i].durability = arr[i].value("durability", -1);
        }
    };
    read_arr(j.value("hotbar", nlohmann::json::array()), hotbar);
    read_arr(j.value("backpack", nlohmann::json::array()), backpack);
    return true;
}

void WorldSaveService::save_chests(const std::vector<SavedChest>& chests) {
    nlohmann::json data = nlohmann::json::array();
    for (const auto& chest : chests) {
        nlohmann::json slots = nlohmann::json::array();
        for (const auto& slot : chest.slots)
            slots.push_back({{"id", slot.item_id}, {"count", slot.count}, {"durability", slot.durability}});
        data.push_back({
            {"x", chest.position.x}, {"y", chest.position.y}, {"z", chest.position.z},
            {"slots", std::move(slots)}
        });
    }
    std::ofstream f(world_dir_ + "/chests.json");
    if (f.is_open()) f << data.dump(2);
}

bool WorldSaveService::load_chests(std::vector<SavedChest>& chests) {
    chests.clear();
    std::ifstream f(world_dir_ + "/chests.json");
    if (!f.is_open()) return false;
    nlohmann::json data = nlohmann::json::parse(f, nullptr, false);
    if (!data.is_array()) return false;
    for (const auto& item : data) {
        if (!item.is_object() || !item.contains("slots") || !item["slots"].is_array()) continue;
        SavedChest chest;
        chest.position = IVec3(item.value("x", 0), item.value("y", 0), item.value("z", 0));
        for (const auto& slot : item["slots"]) {
            if (!slot.is_object()) continue;
            chest.slots.push_back({
                static_cast<uint16_t>(slot.value("id", 0)),
                slot.value("count", 0),
                slot.value("durability", -1)
            });
            if (chest.slots.size() >= 27) break;
        }
        chest.slots.resize(27);
        chests.push_back(std::move(chest));
    }
    return true;
}

void WorldSaveService::save_furnaces(const std::vector<SavedFurnace>& furnaces) {
    nlohmann::json data = nlohmann::json::array();
    auto slot_json = [](const SavedInventorySlot& slot) {
        return nlohmann::json{{"id", slot.item_id}, {"count", slot.count}, {"durability", slot.durability}};
    };
    for (const auto& furnace : furnaces) {
        data.push_back({
            {"x", furnace.position.x}, {"y", furnace.position.y}, {"z", furnace.position.z},
            {"input", slot_json(furnace.input)}, {"fuel", slot_json(furnace.fuel)},
            {"output", slot_json(furnace.output)}, {"cook_progress", furnace.cook_progress},
            {"burn_time", furnace.burn_time}, {"burn_total", furnace.burn_total}
        });
    }
    std::ofstream f(world_dir_ + "/furnaces.json");
    if (f.is_open()) f << data.dump(2);
}

bool WorldSaveService::load_furnaces(std::vector<SavedFurnace>& furnaces) {
    furnaces.clear();
    std::ifstream f(world_dir_ + "/furnaces.json");
    if (!f.is_open()) return false;
    nlohmann::json data = nlohmann::json::parse(f, nullptr, false);
    if (!data.is_array()) return false;
    auto read_slot = [](const nlohmann::json& value) {
        SavedInventorySlot slot;
        if (value.is_object()) {
            slot.item_id = static_cast<uint16_t>(value.value("id", 0));
            slot.count = value.value("count", 0);
            slot.durability = value.value("durability", -1);
        }
        return slot;
    };
    for (const auto& item : data) {
        if (!item.is_object()) continue;
        SavedFurnace furnace;
        furnace.position = IVec3(item.value("x", 0), item.value("y", 0), item.value("z", 0));
        furnace.input = read_slot(item.value("input", nlohmann::json::object()));
        furnace.fuel = read_slot(item.value("fuel", nlohmann::json::object()));
        furnace.output = read_slot(item.value("output", nlohmann::json::object()));
        furnace.cook_progress = std::clamp(item.value("cook_progress", 0.0f), 0.0f, 4.0f);
        furnace.burn_time = std::max(0.0f, item.value("burn_time", 0.0f));
        furnace.burn_total = std::max(0.0f, item.value("burn_total", 0.0f));
        furnaces.push_back(furnace);
    }
    return true;
}

void WorldSaveService::save_entities(const std::vector<SavedEntity>& entities) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::filesystem::create_directories(world_dir_);
    std::ofstream f(world_dir_ + "/entities.dat", std::ios::binary | std::ios::trunc);
    if (!f.is_open()) return;
    constexpr uint32_t ENT_MAGIC = 0x32544E45u; // "ENT2"
    const uint32_t count = static_cast<uint32_t>(entities.size());
    f.write(reinterpret_cast<const char*>(&ENT_MAGIC), sizeof(ENT_MAGIC));
    f.write(reinterpret_cast<const char*>(&count), sizeof(count));
    for (const auto& e : entities) {
        f.write(reinterpret_cast<const char*>(&e.type), sizeof(e.type));
        f.write(reinterpret_cast<const char*>(&e.position), sizeof(e.position));
        f.write(reinterpret_cast<const char*>(&e.yaw), sizeof(e.yaw));
        f.write(reinterpret_cast<const char*>(&e.tint), sizeof(e.tint));
        f.write(reinterpret_cast<const char*>(&e.item_id), sizeof(e.item_id));
        f.write(reinterpret_cast<const char*>(&e.item_count), sizeof(e.item_count));
    }
}

bool WorldSaveService::load_entities(std::vector<SavedEntity>& out_entities) {
    std::lock_guard<std::mutex> lock(mutex_);
    out_entities.clear();
    std::ifstream f(world_dir_ + "/entities.dat", std::ios::binary);
    if (!f.is_open()) return false;
    constexpr uint32_t ENT_MAGIC_V1 = 0x31544E45u, ENT_MAGIC_V2 = 0x32544E45u;
    uint32_t magic = 0, count = 0;
    f.read(reinterpret_cast<char*>(&magic), sizeof(magic));
    f.read(reinterpret_cast<char*>(&count), sizeof(count));
    if (!f.good() || (magic != ENT_MAGIC_V1 && magic != ENT_MAGIC_V2)) return false;
    out_entities.reserve(std::min<uint32_t>(count, 1024));
    for (uint32_t i = 0; i < count && f.good(); ++i) {
        SavedEntity e{};
        f.read(reinterpret_cast<char*>(&e.type), sizeof(e.type));
        f.read(reinterpret_cast<char*>(&e.position), sizeof(e.position));
        f.read(reinterpret_cast<char*>(&e.yaw), sizeof(e.yaw));
        f.read(reinterpret_cast<char*>(&e.tint), sizeof(e.tint));
        if (magic == ENT_MAGIC_V2) {
            f.read(reinterpret_cast<char*>(&e.item_id), sizeof(e.item_id));
            f.read(reinterpret_cast<char*>(&e.item_count), sizeof(e.item_count));
        }
        if (f.good()) out_entities.push_back(e);
    }
    return true;
}

namespace {
constexpr uint32_t EDITS_V2_MAGIC = 0x32444556u; // "VED2" (world-space coordinates)
int32_t fdiv_save(int32_t a, int32_t b) {
    int32_t q = a / b;
    int32_t r = a % b;
    if (r != 0 && ((r < 0) != (b < 0))) --q;
    return q;
}
} // namespace

void WorldSaveService::ensure_edits_loaded() {
    if (loaded_edits_) return;
    loaded_edits_ = true;
    std::ifstream f(world_dir_ + "/edits.bin", std::ios::binary);
    if (!f.is_open()) return;
    uint32_t header = 0;
    f.read(reinterpret_cast<char*>(&header), sizeof(header));
    if (!f.good()) return;

    if (header == EDITS_V2_MAGIC) {
        uint32_t total_blocks = 0;
        f.read(reinterpret_cast<char*>(&total_blocks), sizeof(total_blocks));
        for (uint32_t i = 0; i < total_blocks && f.good(); ++i) {
            IVec3 wp{};
            voxel::Block blk = 0;
            f.read(reinterpret_cast<char*>(&wp), sizeof(wp));
            f.read(reinterpret_cast<char*>(&blk), sizeof(blk));
            if (!f.good()) break;
            const IVec3 cp{fdiv_save(wp.x, Chunk::SIZE_X), fdiv_save(wp.y, Chunk::SIZE_Y), fdiv_save(wp.z, Chunk::SIZE_Z)};
            const int lx = wp.x - cp.x * Chunk::SIZE_X;
            const int ly = wp.y - cp.y * Chunk::SIZE_Y;
            const int lz = wp.z - cp.z * Chunk::SIZE_Z;
            edits_[cp][pack_local(lx, ly, lz)] = blk;
        }
        return;
    }

    // Legacy v1 chunk-indexed format
    const uint32_t chunk_count = header;
    for (uint32_t i = 0; i < chunk_count && f.good(); ++i) {
        IVec3 cpos{};
        uint32_t count = 0;
        f.read(reinterpret_cast<char*>(&cpos), sizeof(cpos));
        f.read(reinterpret_cast<char*>(&count), sizeof(count));
        auto& cmap = edits_[cpos];
        for (uint32_t k = 0; k < count && f.good(); ++k) {
            uint16_t local = 0;
            voxel::Block blk = 0;
            f.read(reinterpret_cast<char*>(&local), sizeof(local));
            f.read(reinterpret_cast<char*>(&blk), sizeof(blk));
            int x, y, z;
            unpack_legacy16(local, x, y, z);
            if (x >= 0 && x < Chunk::SIZE_X && y >= 0 && y < Chunk::SIZE_Y && z >= 0 && z < Chunk::SIZE_Z) {
                cmap[pack_local(x, y, z)] = blk;
            }
        }
    }
}

void WorldSaveService::record_edit(const IVec3& chunk_pos, int lx, int ly, int lz, voxel::Block block) {
    if (lx < 0 || lx >= Chunk::SIZE_X || ly < 0 || ly >= Chunk::SIZE_Y || lz < 0 || lz >= Chunk::SIZE_Z) return;
    std::lock_guard lock(mutex_);
    ensure_edits_loaded();
    edits_[chunk_pos][pack_local(lx, ly, lz)] = block;
}

void WorldSaveService::apply_edits(const IVec3& chunk_pos, Chunk& chunk) {
    std::lock_guard lock(mutex_);
    ensure_edits_loaded();
    auto it = edits_.find(chunk_pos);
    if (it == edits_.end()) return;
    for (const auto& [packed, blk] : it->second) {
        int x, y, z;
        unpack_local(packed, x, y, z);
        if (x >= 0 && x < Chunk::SIZE_X && y >= 0 && y < Chunk::SIZE_Y && z >= 0 && z < Chunk::SIZE_Z) {
            chunk.set_block(x, y, z, blk);
        }
    }
}

std::vector<BlockEditEntry> WorldSaveService::export_all_edits() {
    std::lock_guard lock(mutex_);
    ensure_edits_loaded();
    std::vector<BlockEditEntry> out;
    size_t total = 0;
    for (const auto& [cpos, cmap] : edits_) total += cmap.size();
    out.reserve(total);
    for (const auto& [cpos, cmap] : edits_) {
        for (const auto& [local, blk] : cmap) {
            int lx, ly, lz;
            unpack_local(local, lx, ly, lz);
            out.push_back({
                cpos.x * Chunk::SIZE_X + lx,
                cpos.y * Chunk::SIZE_Y + ly,
                cpos.z * Chunk::SIZE_Z + lz,
                blk
            });
        }
    }
    return out;
}

void WorldSaveService::flush_edits() {
    std::lock_guard lock(mutex_);
    ensure_edits_loaded();
    std::ofstream f(world_dir_ + "/edits.bin", std::ios::binary | std::ios::trunc);
    if (!f.is_open()) return;

    uint32_t total_blocks = 0;
    for (const auto& [cpos, cmap] : edits_) {
        total_blocks += static_cast<uint32_t>(cmap.size());
    }
    const uint32_t magic = EDITS_V2_MAGIC;
    f.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
    f.write(reinterpret_cast<const char*>(&total_blocks), sizeof(total_blocks));
    for (const auto& [cpos, cmap] : edits_) {
        for (const auto& [local, blk] : cmap) {
            int lx, ly, lz;
            unpack_local(local, lx, ly, lz);
            const IVec3 wp{cpos.x * Chunk::SIZE_X + lx,
                           cpos.y * Chunk::SIZE_Y + ly,
                           cpos.z * Chunk::SIZE_Z + lz};
            f.write(reinterpret_cast<const char*>(&wp), sizeof(wp));
            f.write(reinterpret_cast<const char*>(&blk), sizeof(blk));
        }
    }
}

} // namespace vox
