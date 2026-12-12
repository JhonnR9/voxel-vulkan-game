#pragma once

#include "chunk.h"
#include <memory>
#include <string>
#include <vector>

namespace vox {

struct BlockRegistry;

enum class BiomeKind { LAND, OCEAN, RIVER, BEACH };
enum class ReliefNoise { MOUNTAIN, PLATEAU, DUNE, TERRAIN };
enum class TransitionCurve : int {
    LINEAR = 0,
    SMOOTHSTEP = 1,
    SMOOTHERSTEP = 2,
    SHARP = 3,
    EASE_IN = 4,
    EASE_OUT = 5,
    STEPPED = 6
};

struct BiomeTransitionRule {
    uint16_t biome_a = 0;
    uint16_t biome_b = 0;
    bool enabled = true;

    // Terrain relief shaping across the border
    float width = 0.08f;                  // Transition corridor width in climate space (0.01..0.35)
    TransitionCurve height_curve = TransitionCurve::SMOOTHERSTEP;
    float curve_sharpness = 1.0f;         // Steepness modifier (0.25..4.0)
    int terrace_steps = 4;                // Steps when height_curve == STEPPED (2..12)
    float elevation_offset = 0.0f;        // Mid-seam ridge (+) or valley (-) in blocks (-24..+24)

    // Border organic noise
    float border_noise_amp = 0.03f;       // Organic border warp in climate space (0.0..0.18)
    float border_patch_scale = 8.0f;      // World-space patch scale in blocks (2.0..32.0)

    // Surface / soil blending
    float material_blend_width = 0.04f;   // Width of surface material interleaving (0.0..0.25)
    bool use_transition_block = false;    // Optional intermediate buffer material along the seam
    uint16_t transition_surface = voxel::block_ids::dirt;
    uint16_t transition_soil = voxel::block_ids::dirt;
    float transition_block_strength = 0.65f; // Dominance of buffer block at seam center (0..1)

    // Flora & tree attenuation at the seam
    float flora_fade = 0.35f;             // 0 = full density up to seam, 1 = clear border corridor
};

struct WeightedPlant {
    uint16_t block = 0;
    int weight = 1;
    int min_height = 1;
    int max_height = 1;
};

struct VegetationProfile {
    int patch_size = 12;
    int patch_chance = 1000, cluster_radius = 0;
    int coverage_min = 0, coverage_max = 0;
    int flowers_min = 0, flowers_max = 0;
    float climate_min = 0.0f, climate_max = 1.0f;
    std::vector<WeightedPlant> plants, flowers;
};

struct TreeProfile {
    enum class Shape { OAK, PALM, PINE };
    Shape shape = Shape::OAK;
    int max_per_chunk = 0, min_height = 5, max_height = 7, crown_radius = 2;
    float climate_min = 0.0f, climate_max = 1.0f;
    uint16_t trunk = voxel::block_ids::oak_log, leaves = voxel::block_ids::oak_leaves;
};

struct SurfaceOverride {
    float climate_min = 0.0f, climate_max = 1.0f;
    uint16_t surface = 0;
    int soil_depth = -1;
};

struct TerrainStratum {
    uint16_t block = 0;
    int min_depth = 1, max_depth = 65535;
    int min_y = WORLD_BEDROCK_Y + 1, max_y = WORLD_MAX_CHUNK_Y * Chunk::SIZE_Y + Chunk::MAX_Y;
};

struct CaveProfile {
    bool enabled = true;
    float density = 1.0f;
    float connectivity = 0.35f;
    float cheese_threshold = 0.54f;
    float spaghetti_threshold = 0.012f;
    float noodle_threshold = 0.0045f;
    float pillar_threshold = 0.45f;
    int32_t min_y = WORLD_BEDROCK_Y + 4;
    int32_t max_y = 255;
    int32_t min_depth = 6;
    float lush_bias = 0.0f;
    float lava_chance = 1.0f;
    int32_t lava_level = WORLD_BEDROCK_Y + 14;
    bool allow_surface_openings = true;
};

struct BiomeDefinition {
    uint16_t id = 0;
    std::string name;
    BiomeKind kind = BiomeKind::LAND;
    float climate_min = 0.0f, climate_max = 1.0f, height_anchor = 0.0f;
    int priority = 0;
    int rarity = 1;
    // Terrain height controls are local to each biome. The world profile only
    // supplies defaults for registries that do not define these values.
    float base_height = 35.0f, terrain_amplitude = 15.0f;
    float height_scale = 2.4f, ridge_amplitude = 19.0f, ridge_power = 2.0f, height_bias = -5.0f;
    float plateau_cap = 1.0f;
    ReliefNoise relief_noise = ReliefNoise::MOUNTAIN;
    bool dry_coast = false, surface_water = true;
    uint16_t surface_fill = voxel::block_ids::water;
    int selection_height_offset = 2;
    float selection_influence = 0.5f;
    uint16_t surface = voxel::block_ids::grass, soil = voxel::block_ids::dirt;
    uint16_t rock = voxel::block_ids::stone, deep_rock = voxel::block_ids::deepslate;
    int soil_depth = 15, deep_rock_below_y = -32;
    std::vector<SurfaceOverride> surface_overrides;
    std::vector<TerrainStratum> strata;
    std::vector<TreeProfile> trees;
    VegetationProfile vegetation;
    CaveProfile caves;
};

struct TerrainNoiseProfile {
    float frequency = 0.01f;
    int octaves = 3;
    float lacunarity = 2.0f;
    float gain = 0.5f;
};

struct TerrainWorldProfile {
    int base_height = 35, sea_level = 20;
    float amplitude = 15.0f;
    float climate_start = -0.90f, climate_span = 2.0f;
    float coast_start = 0.25f, coast_span = 0.80f;
    float dry_coast_start = 0.05f, dry_coast_span = 0.65f;
    float coast_blend_start = 0.34f, coast_blend_end = 0.68f;
    int wet_coast_offset = -8, dry_coast_offset = 1;
    float dry_coast_clamp = 0.85f, river_width = 0.07f;
    int river_bed_offset = -2;
    TerrainNoiseProfile terrain{0.025f, 4}, climate{0.001f, 2}, dune{0.016f, 3};
    TerrainNoiseProfile mountain{0.006f, 3}, ocean{0.0015f, 2}, river{0.008f, 1};
};

class BiomeRegistry {
public:
    int version = 1;
    TerrainWorldProfile world;
    std::vector<BiomeDefinition> biomes;
    std::vector<BiomeTransitionRule> transitions;

    // Runtime-only preview & cached fields (not serialized to JSON)
    bool preview_linear_climate = false;
    float preview_linear_span = 110.0f;
    float max_transition_width = 0.08f;
    std::vector<size_t> common_land_anchor_order;
    size_t cached_biome_count = 0;

    const BiomeDefinition& land_at(float climate, int64_t seed, int32_t x, int32_t z) const;
    const BiomeDefinition* overlay_at(BiomeKind kind, float climate, int64_t seed, int32_t x, int32_t z) const;
    void relief_pair(float climate, const BiomeDefinition*& a, const BiomeDefinition*& b, float& blend) const;
    void relief_pair_info(float climate, const BiomeDefinition*& a, const BiomeDefinition*& b,
                          float& raw_t, float& span, float& default_blend) const;
    const BiomeDefinition& fallback_land(float climate) const;
    const BiomeDefinition* find_biome_by_id(uint16_t id) const;
    const BiomeDefinition* find_biome_by_name(const std::string& name) const;
    const BiomeTransitionRule* find_transition(uint16_t id_a, uint16_t id_b) const;
    BiomeTransitionRule* find_transition_mut(uint16_t id_a, uint16_t id_b);
    int max_tree_candidates() const;

    void sanitize();
    uint16_t next_free_id() const;
    std::string to_json_string(const BlockRegistry* block_reg = nullptr) const;
    bool save(const std::string& json_path, const BlockRegistry* block_reg = nullptr) const;
    std::shared_ptr<const BiomeRegistry> make_focused_preview(size_t biome_index) const;
    std::shared_ptr<const BiomeRegistry> make_transition_preview(size_t biome_a_index, size_t biome_b_index) const;

    static BiomeDefinition make_default_biome(uint16_t id, const std::string& name, const TerrainWorldProfile& world);
    static BiomeTransitionRule make_default_transition(uint16_t id_a, uint16_t id_b);
    static std::shared_ptr<const BiomeRegistry> load(const std::string& json_path);
    static std::shared_ptr<const BiomeRegistry> defaults();
};

} // namespace vox
