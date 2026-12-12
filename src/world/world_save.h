#pragma once

#include "../core/types.h"
#include "chunk.h"
#include <filesystem>
#include <array>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace vox {

struct WorldInfo {
    std::string id;
    std::string name;
    int32_t seed = 1337;
    Vec3 player_pos{0.0f, 60.0f, 0.0f};
    float player_yaw = 0.0f;
    float player_pitch = 0.0f;
    int player_hp = 20;
    float time_hour = 8.0f;
    bool creative_mode = false;
    float player_hunger = 20.0f;
    float player_saturation = 5.0f;
    float player_oxygen = 10.0f;
    float player_poison = 0.0f;
    int player_experience = 0;
    uint64_t stats_blocks_mined = 0;
    uint64_t stats_blocks_placed = 0;
    uint64_t stats_mobs_killed = 0;
    uint64_t stats_deaths = 0;
    uint64_t stats_damage_taken = 0;
    double stats_play_time_seconds = 0.0;
    float time_scale = 1.0f;
    int difficulty = 2;
    std::array<uint16_t,4> armor{};
    std::array<int,4> armor_durability{{-1,-1,-1,-1}};
    bool keep_inventory = false;
    bool has_spawn_point = false;
    Vec3 player_spawn_pos{0.5f,60.0f,0.5f};
    int64_t last_saved = 0; // Unix epoch seconds
};

struct BlockEditEntry {
    int32_t wx = 0;
    int32_t wy = 0;
    int32_t wz = 0;
    voxel::Block block = 0;
};

struct SavedInventorySlot {
    uint16_t item_id = 0;
    int count = 0;
    int durability = -1;
};

struct SavedChest {
    IVec3 position{0};
    std::vector<SavedInventorySlot> slots;
};

struct SavedFurnace {
    IVec3 position{0};
    SavedInventorySlot input;
    SavedInventorySlot fuel;
    SavedInventorySlot output;
    float cook_progress = 0.0f;
    float burn_time = 0.0f;
    float burn_total = 0.0f;
};

struct SavedEntity {
    uint8_t type = 0;
    uint16_t item_id = 0;
    uint16_t item_count = 0;
    Vec3 position{0.0f};
    float yaw = 0.0f;
    Vec4 tint{1.0f};
    float health = 0.0f;
    float age_seconds = 0.0f;
    std::string active_behavior_type;
    float active_behavior_elapsed = 0.0f;
    bool has_remembered_target = false;
    Vec3 remembered_target_position{0.0f};
    float target_memory_remaining = 0.0f;
};

class WorldSaveService {
public:
    static std::string saves_root();
    static std::vector<WorldInfo> list_worlds();
    static WorldInfo create_world(const std::string& name, int32_t seed, bool creative_mode = false);
    static void delete_world(const std::string& id);
    static int64_t now_unix_seconds();
    static std::string format_last_saved(int64_t epoch_sec);

    explicit WorldSaveService(std::string world_id);

    bool load_meta(WorldInfo& info);
    void save_meta(const WorldInfo& info);

    void save_inventory(const std::vector<SavedInventorySlot>& hotbar,
                        const std::vector<SavedInventorySlot>& backpack);
    bool load_inventory(std::vector<SavedInventorySlot>& hotbar,
                        std::vector<SavedInventorySlot>& backpack);

    void save_chests(const std::vector<SavedChest>& chests);
    bool load_chests(std::vector<SavedChest>& chests);
    void save_furnaces(const std::vector<SavedFurnace>& furnaces);
    bool load_furnaces(std::vector<SavedFurnace>& furnaces);

    bool save_entities(const std::vector<SavedEntity>& entities, std::string& out_error);
    bool load_entities(std::vector<SavedEntity>& out_entities);

    void record_edit(const IVec3& chunk_pos, int lx, int ly, int lz, voxel::Block block);
    void apply_edits(const IVec3& chunk_pos, Chunk& chunk);
    std::vector<BlockEditEntry> export_all_edits();
    void flush_edits();

private:
    std::string world_dir_;
    std::mutex mutex_;
    // chunk_pos -> (30-bit local_index -> block), supports any chunk size up to 1024^3
    std::unordered_map<IVec3, std::unordered_map<uint32_t, voxel::Block>, IVec3Hash> edits_;
    bool loaded_edits_ = false;

    void ensure_edits_loaded();
    static uint32_t pack_local(int x, int y, int z) {
        return (static_cast<uint32_t>(x) & 1023u) |
               ((static_cast<uint32_t>(z) & 1023u) << 10) |
               ((static_cast<uint32_t>(y) & 1023u) << 20);
    }
    static void unpack_local(uint32_t packed, int& x, int& y, int& z) {
        x = static_cast<int>(packed & 1023u);
        z = static_cast<int>((packed >> 10) & 1023u);
        y = static_cast<int>((packed >> 20) & 1023u);
    }
    static void unpack_legacy16(uint16_t packed, int& x, int& y, int& z) {
        if (packed & 0x8000u) {
            x = packed & 15;
            z = (packed >> 4) & 15;
            y = (packed >> 8) & 127;
        } else {
            x = packed & 31;
            z = (packed >> 5) & 31;
            y = (packed >> 10) & 63;
        }
    }
};

} // namespace vox
