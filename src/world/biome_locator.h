#pragma once

#include "../core/types.h"
#include "biome_registry.h"
#include "world_gen.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace vox {

struct BiomeAtPoint {
    uint16_t biome_id = 0;
    const BiomeDefinition* definition = nullptr;
    uint16_t land_biome_id = 0;
    float climate = 0.5f;
    float material_climate = 0.5f;
    float ocean_weight = 0.0f;
    int32_t surface_height = 0;
    bool is_underwater = false;
    bool in_transition = false;
    uint16_t transition_other_biome_id = 0xffff;
};

struct BiomeTransitionSpot {
    bool found = false;
    uint16_t biome_a_id = 0;
    uint16_t biome_b_id = 0;
    int32_t x = 0;
    int32_t z = 0;
    int32_t surface_y = 35;
    float dir_a_to_b_x = 1.0f;
    float dir_a_to_b_z = 0.0f;
    float coverage_a = 0.0f;
    float coverage_b = 0.0f;
    float dry_ratio = 1.0f;
    float quality_score = 0.0f;
    int32_t samples_checked = 0;
};

struct BiomeSpot {
    bool found = false;
    uint16_t biome_id = 0;
    int32_t x = 0;
    int32_t z = 0;
    int32_t surface_y = 35;
    float coverage = 0.0f;
    int32_t samples_checked = 0;
};

struct BiomeSearchOptions {
    int32_t origin_x = 0;
    int32_t origin_z = 0;
    int32_t max_radius = 6400;
    int32_t fine_step = 24;
    int32_t coarse_step = 48;
    int32_t eval_radius = 40;
    int32_t min_avoid_distance = 128;
    int32_t max_full_samples = 30000;
    std::vector<IVec2> avoid_points;
};

// Fast, exact coordinate biome resolver and world transition/biome search engine.
// Answers which biome exists at any (x, z) coordinate identically to TerrainSampler::sample,
// and uses climate-guided spatial search + binary-search seam refinement to locate real
// transition zones between any two biomes.
class BiomeLocator {
public:
    void configure(int32_t seed, const std::shared_ptr<const BiomeRegistry>& reg);
    void configure_from_settings(const TerrainSettings& settings);

    // Exact biome query at world coordinate (wx, wz)
    static BiomeAtPoint query_biome(const TerrainSettings& settings, int32_t wx, int32_t wz);
    BiomeAtPoint query_biome(int32_t wx, int32_t wz) const;
    uint16_t biome_id_at(int32_t wx, int32_t wz) const;
    const BiomeDefinition* biome_at(int32_t wx, int32_t wz) const;
    std::string biome_name_at(int32_t wx, int32_t wz) const;
    float climate_at(int32_t wx, int32_t wz) const;

    // Quickly checks whether two biomes can naturally share a border in this registry
    bool can_biomes_meet(uint16_t biome_a_id, uint16_t biome_b_id) const;

    // Searches for a high-quality natural transition border between biome_a_id and biome_b_id
    BiomeTransitionSpot find_transition(uint16_t biome_a_id, uint16_t biome_b_id,
                                        const BiomeSearchOptions& options = {}) const;

    // Searches for a well-centered occurrence of a single biome in the world
    BiomeSpot find_biome(uint16_t biome_id, const BiomeSearchOptions& options = {}) const;

private:
    TerrainSettings settings_;

    static uint64_t pack_grid_key(int32_t gx, int32_t gz) {
        return (uint64_t(uint32_t(gx)) << 32) | uint32_t(gz);
    }
};

} // namespace vox
