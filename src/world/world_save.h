#pragma once

#include "../core/types.h"
#include "chunk.h"
#include <filesystem>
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
    float time_hour = 8.0f;
    bool creative_mode = false;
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
};

struct SavedEntity {
    uint8_t type = 0;
    Vec3 position{0.0f};
    float yaw = 0.0f;
    Vec4 tint{1.0f};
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

    void save_entities(const std::vector<SavedEntity>& entities);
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
