#pragma once

#include "../core/noise.h"
#include "../core/types.h"
#include "biome_registry.h"
#include "cave_tunnels.h"
#include "chunk.h"
#include <array>
#include <deque>
#include <list>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace vox {

struct ColumnGenerationData {
    int32_t surface_height = 0;
    int32_t water_level = 20;
    int32_t solid_fill_height = 0;
    int32_t height_offset = 0;
    float height_scale = 1.0f;
    float climate_weight = 0.5f;
    float ocean_weight = 0.0f;
    float river_weight = 1.0f;
    uint16_t biome_id = 0;
    const BiomeDefinition* definition = nullptr;
    voxel::Block surface_block = voxel::make_block(voxel::block_ids::grass);
    voxel::Block subsurface_block = voxel::make_block(voxel::block_ids::dirt);
    voxel::Block stone_block = voxel::make_block(voxel::block_ids::stone);
    voxel::Block deep_stone_block = voxel::make_block(voxel::block_ids::deepslate);
    int subsurface_depth = 6;
    int deep_rock_below_y = -32;
    bool surface_water = true;
    uint16_t surface_fill = voxel::block_ids::water;
    bool trees_allowed = false;
    uint16_t transition_other_biome_id = 0xffff;
    float transition_blend = 0.0f;
    float transition_edge_prox = 0.0f;
    float transition_flora_scale = 1.0f;
    bool transition_rule_active = false;
};

class TerrainColumnCache;
struct BiomeAtPoint;

struct TerrainSettings {
    int32_t world_seed = 1337;
    int32_t terrain_base_height = 35;
    float terrain_amplitude = 15.0f;
    int32_t water_level = 20;

    std::shared_ptr<const BiomeRegistry> biome_registry;
    std::shared_ptr<TerrainColumnCache> column_cache;

    FastNoise terrain_noise;
    FastNoise biome_noise;
    FastNoise dune_noise;
    FastNoise mountain_noise;
    FastNoise ocean_noise;
    FastNoise river_noise;
    CaveNoiseGenerator cave_gen;

    void configure(int32_t seed, const std::shared_ptr<const BiomeRegistry>& reg);
};

class TerrainColumnCache {
public:
    std::shared_ptr<const std::vector<ColumnGenerationData>> get(const IVec3& chunk_pos, const TerrainSettings& settings);
    void clear();

private:
    static constexpr size_t NUM_SHARDS = 16;
    static constexpr size_t MAX_PER_SHARD = 32;
    struct Shard {
        std::mutex mutex;
        std::unordered_map<uint64_t, std::shared_ptr<const std::vector<ColumnGenerationData>>> entries;
        std::deque<uint64_t> order;
    };
    std::array<Shard, NUM_SHARDS> shards_;
};

class TerrainSampler {
public:
    static ColumnGenerationData sample(const TerrainSettings& settings, int32_t x, int32_t z);
    static voxel::Block block_at(const ColumnGenerationData& column, int32_t y);
};

class WorldGenerator {
public:
    void configure(int32_t seed, const std::shared_ptr<const BiomeRegistry>& reg);
    std::shared_ptr<Chunk> generate_chunk(const IVec3& chunk_pos) const;
    ColumnGenerationData sample_column(int32_t wx, int32_t wz) const;
    BiomeAtPoint query_biome(int32_t wx, int32_t wz) const;
    const TerrainSettings& settings() const { return settings_; }
    int32_t sea_level() const { return settings_.water_level; }

private:
    TerrainSettings settings_;

    struct TreeCandidate {
        int32_t x = 0;
        int32_t z = 0;
        int32_t base_y = 0;
        int trunk_height = 5;
        uint64_t shape_seed = 0;
        TreeProfile profile;
    };

    struct ChunkKey {
        int32_t x = 0, z = 0;
        bool operator==(const ChunkKey& o) const { return x == o.x && z == o.z; }
    };
    struct ChunkKeyHash {
        size_t operator()(const ChunkKey& k) const noexcept {
            return (uint64_t(uint32_t(k.x)) << 32) | uint32_t(k.z);
        }
    };
    using CandidateList = std::vector<TreeCandidate>;
    using CandidateListPtr = std::shared_ptr<const CandidateList>;
    static constexpr size_t TREE_SHARDS = 16;
    static constexpr size_t MAX_TREE_PER_SHARD = 32;
    struct TreeShard {
        std::mutex mutex;
        std::unordered_map<ChunkKey, CandidateListPtr, ChunkKeyHash> cache;
        std::deque<ChunkKey> order;
    };

    struct RiverPoint {
        int32_t x = 0, z = 0;
        float water_y = 20.0f;
        float width = 2.0f;
        float depth = 1.5f;
        float bank_width = 10.0f;
    };
    using RiverPath = std::shared_ptr<const std::vector<RiverPoint>>;
    struct RiverShard {
        std::mutex mutex;
        std::unordered_map<ChunkKey, RiverPath, ChunkKeyHash> cache;
        std::deque<ChunkKey> order;
    };

    struct RiverStamp {
        bool in_channel = false;
        bool has_bank = false;
        int32_t bed_y = 0;
        int32_t water_y = 0;
        int32_t fitted_surface_y = 0;
        float width = 0.0f;
        float bank_t = 1.0f;
        float channel_dist = 1e9f;
    };

    mutable std::array<TreeShard, TREE_SHARDS> tree_shards_;
    static constexpr size_t RIVER_SHARDS = 16;
    static constexpr size_t MAX_RIVER_PER_SHARD = 24;
    mutable std::array<RiverShard, RIVER_SHARDS> river_shards_;

    CandidateListPtr get_tree_candidates(int32_t cx, int32_t cz) const;
    CandidateList calc_tree_candidates(int32_t cx, int32_t cz) const;
    RiverPath get_river_path(int32_t rx, int32_t rz) const;
    RiverPath calc_river_path(int32_t rx, int32_t rz) const;
    RiverStamp evaluate_river_at(int32_t wx, int32_t wz, int32_t orig_y) const;
    void gather_river_stamps(int32_t ox, int32_t oz,
                             const std::vector<ColumnGenerationData>& columns,
                             std::array<RiverStamp, Chunk::SIZE_X * Chunk::SIZE_Z>& out) const;
};

} // namespace vox
