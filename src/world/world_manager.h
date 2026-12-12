#pragma once

#include "../core/thread_pool.h"
#include "../core/types.h"
#include "biome_locator.h"
#include "block_registry.h"
#include "chunk.h"
#include "chunk_mesher.h"
#include "world_gen.h"
#include "world_save.h"
#include <atomic>
#include <chrono>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace vox {

struct RaycastHit {
    bool hit = false;
    IVec3 block_pos{0};
    IVec3 normal{0};
    voxel::Block block = 0;
    float distance = 0.0f;
};

struct ReadyChunkMesh {
    IVec3 chunk_pos{0};
    uint64_t revision = 0;
    ChunkMeshData mesh;
};

class WorldManager {
public:
    WorldManager(std::shared_ptr<const BlockRegistry> block_reg,
                 std::shared_ptr<const BiomeRegistry> biome_reg);
    ~WorldManager();

    void set_biome_registry(std::shared_ptr<const BiomeRegistry> biome_reg);
    void start_world(int32_t seed, std::shared_ptr<WorldSaveService> save_service = nullptr);
    void stop_world();

    void set_render_distance(int horizontal, int vertical);
    int horizontal_range() const { return horiz_range_; }
    int vertical_range() const { return vert_range_; }

    // Call once per frame on main thread; invokes on_mesh_ready / on_chunk_unloaded
    void update(const Vec3& focus_pos,
                const std::function<void(const IVec3&, const ChunkMeshData&)>& on_mesh_ready,
                const std::function<void(const IVec3&)>& on_chunk_unloaded);

    bool is_initial_loading() const;
    float initial_loading_progress() const;

    voxel::Block get_block(int32_t wx, int32_t wy, int32_t wz) const;
    bool collides_aabb(int32_t min_x, int32_t max_x,
                       int32_t min_y, int32_t max_y,
                       int32_t min_z, int32_t max_z) const;
    bool set_block(int32_t wx, int32_t wy, int32_t wz, voxel::Block block);
    void apply_remote_block(int32_t wx, int32_t wy, int32_t wz, voxel::Block block);
    void set_block_change_callback(std::function<void(int32_t, int32_t, int32_t, voxel::Block)> cb);
    void set_fluid_simulation_enabled(bool enabled) { fluid_sim_enabled_ = enabled; }
    std::vector<BlockEditEntry> export_all_edits() const;

    bool is_water_at(const Vec3& pos) const;
    bool is_ocean_at(const Vec3& pos) const;
    int32_t find_spawn_y(int32_t wx, int32_t wz) const;
    std::string biome_name_at(int32_t wx, int32_t wz) const;
    BiomeAtPoint biome_at(int32_t wx, int32_t wz) const { return generator_.query_biome(wx, wz); }
    ColumnGenerationData sample_column(int32_t wx, int32_t wz) const { return generator_.sample_column(wx, wz); }

    RaycastHit raycast(const Vec3& origin, const Vec3& dir, float max_dist = 8.0f) const;

    std::vector<Vec3> gather_nearby_torches(const Vec3& center, float max_dist = 48.0f) const;

    static IVec3 world_to_chunk(int32_t wx, int32_t wy, int32_t wz);
    static int floor_div(int32_t a, int32_t b);

private:
    struct ChunkSlot {
        std::shared_ptr<Chunk> chunk;
        uint64_t revision = 1;
        bool gen_in_flight = false;
        bool mesh_in_flight = false;
        bool mesh_dirty = false;
        bool rendered = false;
        std::vector<Vec3> local_torches;
    };

    std::shared_ptr<const BlockRegistry> block_reg_;
    std::shared_ptr<const BiomeRegistry> biome_reg_;
    WorldGenerator generator_;
    std::shared_ptr<WorldSaveService> save_service_;
    std::unique_ptr<ThreadPool> pool_;

    int horiz_range_ = 10;
    int vert_range_ = 3;
    std::atomic<uint64_t> world_epoch_{1};

    mutable std::mutex map_mutex_;
    std::unordered_map<IVec3, ChunkSlot, IVec3Hash> chunks_;

    struct GenResult {
        IVec3 pos;
        uint64_t epoch;
        std::shared_ptr<Chunk> chunk;
    };
    std::mutex gen_done_mutex_;
    std::vector<GenResult> gen_done_;

    struct MeshResult {
        IVec3 pos;
        uint64_t epoch;
        uint64_t revision;
        ChunkMeshData mesh;
    };
    std::mutex mesh_done_mutex_;
    std::vector<MeshResult> mesh_done_;

    IVec3 last_focus_chunk_{999999, 999999, 999999};
    size_t initial_target_count_ = 0;
    size_t initial_rendered_count_ = 0;
    bool initial_loading_ = true;
    bool gen_scan_needed_ = true;
    bool mesh_scan_needed_ = true;

    std::deque<IVec3> water_queue_;
    std::deque<IVec3> lava_queue_;
    std::unordered_set<IVec3, IVec3Hash> water_queued_;
    std::unordered_set<IVec3, IVec3Hash> lava_queued_;
    std::chrono::steady_clock::time_point last_water_tick_{};
    std::chrono::steady_clock::time_point last_lava_tick_{};
    bool fluid_sim_enabled_ = true;

    std::function<void(int32_t, int32_t, int32_t, voxel::Block)> on_block_changed_;
    std::vector<BlockEditEntry> pending_fluid_notifs_;

    mutable std::mutex remote_edits_mutex_;
    std::unordered_map<IVec3, std::unordered_map<uint32_t, voxel::Block>, IVec3Hash> remote_edits_;
    static uint32_t pack_remote_local(int x, int y, int z) {
        return (static_cast<uint32_t>(x) & 1023u) |
               ((static_cast<uint32_t>(z) & 1023u) << 10) |
               ((static_cast<uint32_t>(y) & 1023u) << 20);
    }
    static void unpack_remote_local(uint32_t packed, int& x, int& y, int& z) {
        x = static_cast<int>(packed & 1023u);
        z = static_cast<int>((packed >> 10) & 1023u);
        y = static_cast<int>((packed >> 20) & 1023u);
    }

    void enqueue_generation(const IVec3& cpos, uint64_t epoch);
    void enqueue_meshing(const IVec3& cpos, uint64_t epoch, uint64_t rev, const ChunkNeighbors& neighbors);
    bool build_neighbors_locked(const IVec3& cpos, ChunkNeighbors& out) const;
    void mark_neighbors_dirty_locked(const IVec3& cpos, int lx, int ly, int lz);

    voxel::Block get_block_locked(int32_t wx, int32_t wy, int32_t wz) const;
    bool set_block_locked(int32_t wx, int32_t wy, int32_t wz, voxel::Block block);
    void schedule_fluid_locked(int32_t wx, int32_t wy, int32_t wz);
    void schedule_fluid_neighbors_locked(int32_t wx, int32_t wy, int32_t wz);
    void tick_fluids_locked();
    void schedule_chunk_fluids_locked(const IVec3& chunk_pos, const Chunk& chunk);
    void step_fluid_locked(const IVec3& pos, uint16_t fluid_id);
};

} // namespace vox
