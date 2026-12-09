#include "world_gen.h"
#include "biome_rarity.h"
#include "cave_tunnels.h"
#include "surface_vegetation.h"
#include "terrain_transition.h"
#include "underground_deposits.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace vox {
namespace {

float smooth01(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float lerpf(float a, float b, float t) {
    return a + (b - a) * t;
}

bool matches_range(float t, float lo, float hi) {
    return t >= lo && (t < hi || (hi == 1.0f && t == 1.0f));
}

inline uint64_t next_rand(uint64_t& state) {
    state += 0x9E3779B97F4A7C15ULL;
    uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

inline uint64_t mix_bits(uint64_t value) {
    value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ULL;
    value = (value ^ (value >> 27)) * 0x94D049BB133111EBULL;
    return value ^ (value >> 31);
}

inline uint64_t leaf_hash(uint64_t seed, int32_t x, int32_t y, int32_t z) {
    uint64_t value = seed;
    value ^= static_cast<uint64_t>(static_cast<int64_t>(x)) * 0x9E3779B97F4A7C15ULL;
    value ^= static_cast<uint64_t>(static_cast<int64_t>(y)) * 0xC2B2AE3D27D4EB4FULL;
    value ^= static_cast<uint64_t>(static_cast<int64_t>(z)) * 0x165667B19E3779F9ULL;
    return mix_bits(value);
}

} // namespace

void TerrainSettings::configure(int32_t seed, const std::shared_ptr<const BiomeRegistry>& reg) {
    world_seed = seed;
    biome_registry = reg ? reg : BiomeRegistry::defaults();
    const auto& w = biome_registry->world;
    terrain_base_height = w.base_height;
    terrain_amplitude = w.amplitude;
    water_level = w.sea_level;

    if (!column_cache) column_cache = std::make_shared<TerrainColumnCache>();
    else column_cache->clear();

    auto setup = [seed](FastNoise& n, const TerrainNoiseProfile& p, FastNoise::NoiseType type, int seed_off) {
        n.set_noise_type(type);
        n.set_seed(seed + seed_off);
        n.set_frequency(p.frequency);
        n.set_fractal_octaves(p.octaves);
        n.set_fractal_lacunarity(p.lacunarity);
        n.set_fractal_gain(p.gain);
    };

    setup(terrain_noise, w.terrain, FastNoise::NoiseType::Perlin, 0);
    setup(biome_noise, w.climate, FastNoise::NoiseType::Simplex, 101);
    setup(dune_noise, w.dune, FastNoise::NoiseType::Simplex, 202);
    setup(mountain_noise, w.mountain, FastNoise::NoiseType::Simplex, 303);
    setup(ocean_noise, w.ocean, FastNoise::NoiseType::Simplex, 404);
    setup(river_noise, w.river, FastNoise::NoiseType::Simplex, 505);
    cave_gen.configure(seed);
}

void TerrainColumnCache::clear() {
    for (auto& shard : shards_) {
        std::lock_guard lock(shard.mutex);
        shard.entries.clear();
        shard.order.clear();
    }
}

std::shared_ptr<const std::vector<ColumnGenerationData>> TerrainColumnCache::get(
    const IVec3& pos, const TerrainSettings& settings) {
    const uint64_t key = (uint64_t(uint32_t(pos.x)) << 32) | uint32_t(pos.z);
    const size_t si = (size_t(pos.x * 73856093) ^ size_t(pos.z * 19349663)) & (NUM_SHARDS - 1);
    auto& shard = shards_[si];
    {
        std::lock_guard lock(shard.mutex);
        auto found = shard.entries.find(key);
        if (found != shard.entries.end()) return found->second;
    }

    auto sampled = std::make_shared<std::vector<ColumnGenerationData>>(Chunk::SIZE_X * Chunk::SIZE_Z);
    for (int z = 0; z < Chunk::SIZE_Z; ++z) {
        for (int x = 0; x < Chunk::SIZE_X; ++x) {
            (*sampled)[z * Chunk::SIZE_X + x] = TerrainSampler::sample(
                settings, pos.x * Chunk::SIZE_X + x, pos.z * Chunk::SIZE_Z + z);
        }
    }

    std::lock_guard lock(shard.mutex);
    auto found = shard.entries.find(key);
    if (found != shard.entries.end()) return found->second;
    while (shard.entries.size() >= MAX_PER_SHARD) {
        shard.entries.erase(shard.order.front());
        shard.order.pop_front();
    }
    shard.order.push_back(key);
    shard.entries.emplace(key, sampled);
    return sampled;
}

ColumnGenerationData TerrainSampler::sample(const TerrainSettings& s, int32_t x, int32_t z) {
    const BiomeRegistry& registry = s.biome_registry ? *s.biome_registry : *BiomeRegistry::defaults();
    const auto& w = registry.world;
    ColumnGenerationData c;

    const float fx = static_cast<float>(x);
    const float fz = static_cast<float>(z);
    const float terrain = s.terrain_noise.get_noise_2d(fx, fz);
    const float mountain = s.mountain_noise.get_noise_2d(fx, fz);
    const float dune = s.dune_noise.get_noise_2d(fx, fz);

    c.climate_weight = std::clamp((s.biome_noise.get_noise_2d(fx, fz) - w.climate_start) / w.climate_span, 0.0f, 1.0f);
    c.ocean_weight = s.ocean_noise.get_noise_2d(fx, fz) + terrain * 0.08f;
    c.river_weight = s.river_noise.get_noise_2d(fx, fz);

    const float material_climate = std::clamp(
        c.climate_weight + (voxel::transition_patch(s.world_seed, x, z) - 0.5f) * 0.03f, 0.0f, 1.0f);
    const auto& land = registry.land_at(material_climate, s.world_seed, x, z);

    const BiomeDefinition* a = nullptr;
    const BiomeDefinition* b = nullptr;
    float blend = 0.0f;
    registry.relief_pair(c.climate_weight, a, b, blend);

    auto relief = [&](const BiomeDefinition& p) {
        const float v = p.relief_noise == ReliefNoise::DUNE ? dune
                      : p.relief_noise == ReliefNoise::TERRAIN ? terrain
                                                             : mountain;
        const float ridge = std::clamp(1.0f - std::abs(v), 0.0f, 1.0f);
        float shaped = std::pow(ridge, p.ridge_power);
        if (p.relief_noise == ReliefNoise::PLATEAU || p.plateau_cap < 1.0f) {
            // Cap the upper part of a broad massif so the summit becomes a
            // walkable, relatively flat area instead of a field of sharp peaks.
            shaped = std::min(shaped, p.plateau_cap);
        }
        return shaped * p.ridge_amplitude + p.height_bias;
    };

    const auto& fallback = registry.fallback_land(c.climate_weight);

    auto availability = [&](const BiomeDefinition& p) {
        if (p.rarity <= 1) return voxel::biome_presence(p.rarity, s.world_seed, p.id, x, z);
        constexpr int r1 = 4, r2 = 8;
        const IVec2 offsets[] = {
            {0, 0}, {r1, 0}, {-r1, 0}, {0, r1}, {0, -r1},
            {r1, r1}, {-r1, r1}, {r1, -r1}, {-r1, -r1},
            {r2, 0}, {-r2, 0}, {0, r2}, {0, -r2}
        };
        float sum = 0.0f;
        for (const auto& off : offsets) {
            sum += voxel::biome_presence(p.rarity, s.world_seed, p.id, x + off.x, z + off.y);
        }
        return smooth01(sum / 13.0f);
    };

    const float pa = availability(*a), pb = availability(*b);
    const float ra = pa == 1.0f ? relief(*a) : lerpf(relief(fallback), relief(*a), pa);
    const float rb = pb == 1.0f ? relief(*b) : lerpf(relief(fallback), relief(*b), pb);
    const float sa = pa == 1.0f ? a->height_scale : lerpf(fallback.height_scale, a->height_scale, pa);
    const float sb = pb == 1.0f ? b->height_scale : lerpf(fallback.height_scale, b->height_scale, pb);
    const float ba = pa == 1.0f ? a->base_height : lerpf(fallback.base_height, a->base_height, pa);
    const float bb = pb == 1.0f ? b->base_height : lerpf(fallback.base_height, b->base_height, pb);
    const float aa = pa == 1.0f ? a->terrain_amplitude : lerpf(fallback.terrain_amplitude, a->terrain_amplitude, pa);
    const float ab = pb == 1.0f ? b->terrain_amplitude : lerpf(fallback.terrain_amplitude, b->terrain_amplitude, pb);

    c.height_offset = static_cast<int32_t>(std::round(lerpf(ra, rb, blend)));
    c.height_scale = lerpf(sa, sb, blend);
    c.water_level = s.water_level;
    const float biome_base_height = lerpf(ba, bb, blend);
    const float biome_amplitude = lerpf(aa, ab, blend);
    const float ca = pa == 1.0f ? a->plateau_cap : lerpf(fallback.plateau_cap, a->plateau_cap, pa);
    const float cb = pb == 1.0f ? b->plateau_cap : lerpf(fallback.plateau_cap, b->plateau_cap, pb);
    const float cap = lerpf(ca, cb, blend);
    const float ridge_amp = lerpf(a->ridge_amplitude, b->ridge_amplitude, blend);
    // Keep transitional terrain from turning a lowland into a narrow trench
    // when the neighboring mountain/plateau relief contributes a larger
    // amplitude. The unclamped noise is still used for biome-independent
    // shaping; only its final height contribution is bounded.
    constexpr float terrain_height_clamp = 0.72f;
    const float bounded_terrain = std::clamp(terrain, -terrain_height_clamp, terrain_height_clamp);
    float raw_height = biome_base_height + float(c.height_offset) +
                       bounded_terrain * biome_amplitude * c.height_scale;
    if (cap < 0.999f) {
        const float summit_limit = biome_base_height + ridge_amp * cap;
        if (raw_height > summit_limit) {
            // Smooth C1 knee so the mountain summit flattens gradually without a sharp crease.
            constexpr float soft_span = 10.0f;
            const float excess = raw_height - summit_limit;
            raw_height = summit_limit + soft_span * (excess / (soft_span + excess));
        }
    }
    c.surface_height = static_cast<int32_t>(std::round(raw_height));

    const auto& coast_a = registry.land_at(std::clamp(c.climate_weight - 0.10f, 0.0f, 1.0f), s.world_seed, x, z);
    const auto& coast_b = registry.land_at(std::clamp(c.climate_weight + 0.10f, 0.0f, 1.0f), s.world_seed, x, z);
    const float coast_mix = smooth01((c.climate_weight - coast_b.climate_min + 0.10f) / 0.20f);
    const float dry = lerpf(float(coast_a.dry_coast), float(coast_b.dry_coast), coast_mix);
    const float ocean = smooth01((lerpf(w.coast_start, w.dry_coast_start, dry) - c.ocean_weight) /
                                 lerpf(w.coast_span, w.dry_coast_span, dry));
    const float coast = voxel::coast_height(float(c.water_level + w.wet_coast_offset),
                                            float(c.water_level + w.dry_coast_offset), dry, ocean);
    c.surface_height = static_cast<int32_t>(std::round(lerpf(float(c.surface_height), coast, ocean)));

    const BiomeDefinition* chosen = &land;
    {
        const auto* o = registry.overlay_at(BiomeKind::OCEAN, material_climate, s.world_seed, x, z);
        const auto* beach = registry.overlay_at(BiomeKind::BEACH, material_climate, s.world_seed, x, z);
        if (o && c.surface_height <= c.water_level + o->selection_height_offset && ocean >= o->selection_influence) {
            chosen = o;
        }
        if (chosen == &land && !land.dry_coast && beach && ocean > beach->selection_influence) {
            const float patch = voxel::transition_patch(s.world_seed ^ 0x4245, x, z);
            const int beach_max_y = c.water_level + beach->selection_height_offset +
                                    (patch > 0.62f ? 1 : (patch < 0.28f ? -1 : 0));
            if (c.surface_height <= beach_max_y) {
                chosen = beach;
            }
        }
    }

    c.surface_height = std::clamp(c.surface_height, WORLD_BEDROCK_Y + 1, WORLD_MAX_CHUNK_Y * Chunk::SIZE_Y + Chunk::MAX_Y);
    c.definition = chosen;
    c.biome_id = chosen->id;
    c.surface_block = voxel::make_block(chosen->surface);
    c.subsurface_block = voxel::make_block(chosen->soil);
    c.stone_block = voxel::make_block(chosen->rock);
    c.deep_stone_block = voxel::make_block(chosen->deep_rock);
    c.subsurface_depth = chosen->soil_depth;
    c.deep_rock_below_y = chosen->deep_rock_below_y;
    c.surface_water = chosen->surface_water;
    c.surface_fill = chosen->surface_fill;
    c.solid_fill_height = c.surface_fill == voxel::block_ids::water ? c.surface_height : c.water_level - 1;

    constexpr float freezing_band = 0.08f;
    auto fill_profile = [&](float climate) -> const BiomeDefinition* {
        climate = std::clamp(climate, 0.0f, 1.0f);
        return chosen->kind == BiomeKind::LAND ? &registry.land_at(climate, s.world_seed, x, z)
                                               : registry.overlay_at(chosen->kind, climate, s.world_seed, x, z);
    };
    const auto* cold = fill_profile(c.climate_weight - freezing_band);
    const auto* warm = fill_profile(c.climate_weight + freezing_band);
    if (c.surface_water && cold && warm && cold->surface_fill == voxel::block_ids::ice &&
        warm->surface_fill == voxel::block_ids::water) {
        const float freeze = voxel::freezing_weight(c.climate_weight, cold->climate_max, freezing_band);
        const float patch = voxel::transition_patch(s.world_seed ^ 0x1CE, x, z);
        c.solid_fill_height = voxel::freezing_height(freeze, patch, c.surface_height, c.water_level);
        c.surface_fill = c.solid_fill_height > c.surface_height ? voxel::block_ids::ice : voxel::block_ids::water;
    }

    for (const auto& o : chosen->surface_overrides) {
        if (matches_range(material_climate, o.climate_min, o.climate_max)) {
            c.surface_block = voxel::make_block(o.surface);
            if (o.soil_depth >= 0) c.subsurface_depth = o.soil_depth;
            break;
        }
    }

    if (chosen == &land) {
        auto soil_depth = [&](const BiomeDefinition& p) {
            for (const auto& o : p.surface_overrides) {
                if (matches_range(material_climate, o.climate_min, o.climate_max))
                    return o.soil_depth >= 0 ? o.soil_depth : p.soil_depth;
            }
            return p.soil_depth;
        };
        c.subsurface_depth = static_cast<int>(std::round(lerpf(float(soil_depth(coast_a)), float(soil_depth(coast_b)), coast_mix)));
        if (chosen->soil == voxel::block_ids::sand && chosen->rock == voxel::block_ids::sandstone && c.subsurface_depth > 0) {
            c.subsurface_depth = std::max(1, c.subsurface_depth + int(std::round(dune * 2.0f)));
        }
    }

    const int height_above_sea = std::max(0, c.surface_height - c.water_level);
    if (height_above_sea > 14 && c.subsurface_depth > 3) {
        const float drop = smooth01(float(height_above_sea - 14) / 24.0f);
        c.subsurface_depth = std::max(3, int(std::round(float(c.subsurface_depth) * (1.0f - drop * 0.55f))));
    }

    c.trees_allowed = chosen->trees.max_per_chunk > 0 && matches_range(c.climate_weight, chosen->trees.climate_min, chosen->trees.climate_max);
    return c;
}

voxel::Block TerrainSampler::block_at(const ColumnGenerationData& c, int32_t y) {
    if (y == WORLD_BEDROCK_Y) return voxel::make_block(voxel::block_ids::bedrock);
    if (y > c.surface_height) return 0;
    const int depth = c.surface_height - y;
    if (depth == 0) return c.surface_block;
    if (depth <= c.subsurface_depth) return c.subsurface_block;
    if (c.definition) {
        for (const auto& layer : c.definition->strata) {
            if (depth >= layer.min_depth && depth <= layer.max_depth && y >= layer.min_y && y <= layer.max_y)
                return voxel::make_block(layer.block);
        }
    }
    return y < c.deep_rock_below_y ? c.deep_stone_block : c.stone_block;
}

void WorldGenerator::configure(int32_t seed, const std::shared_ptr<const BiomeRegistry>& reg) {
    settings_.configure(seed, reg);
    for (auto& shard : tree_shards_) {
        std::lock_guard lock(shard.mutex);
        shard.cache.clear();
        shard.order.clear();
    }
}

ColumnGenerationData WorldGenerator::sample_column(int32_t wx, int32_t wz) const {
    return TerrainSampler::sample(settings_, wx, wz);
}

WorldGenerator::CandidateList WorldGenerator::calc_tree_candidates(int32_t cx, int32_t cz) const {
    CandidateList candidates;
    const auto registry = settings_.biome_registry ? settings_.biome_registry : BiomeRegistry::defaults();
    const int max_candidates = registry->max_tree_candidates();
    if (max_candidates <= 0) return candidates;

    uint64_t rng = static_cast<uint64_t>(settings_.world_seed) ^
                   (static_cast<uint64_t>(static_cast<int64_t>(cx)) * 0x9E3779B97F4A7C15ULL) ^
                   (static_cast<uint64_t>(static_cast<int64_t>(cz)) * 0xC2B2AE3D27D4EB4FULL);
    next_rand(rng);
    const int tree_count = static_cast<int>(next_rand(rng) % (max_candidates + 1));

    for (int i = 0; i < tree_count; ++i) {
        const int lx = static_cast<int>(next_rand(rng) % Chunk::SIZE_X);
        const int lz = static_cast<int>(next_rand(rng) % Chunk::SIZE_Z);
        const uint64_t height_roll = next_rand(rng);
        const int32_t wx = cx * Chunk::SIZE_X + lx;
        const int32_t wz = cz * Chunk::SIZE_Z + lz;
        const auto column = TerrainSampler::sample(settings_, wx, wz);
        if (!column.trees_allowed || !column.definition) continue;
        const auto& profile = column.definition->trees;
        if (i >= profile.max_per_chunk) continue;
        const int32_t base_y = column.surface_height + 1;
        if (base_y <= column.water_level) continue;
        const int trunk_h = profile.min_height + int(height_roll % (profile.max_height - profile.min_height + 1));
        candidates.push_back({wx, wz, base_y, trunk_h, next_rand(rng), profile});
    }
    return candidates;
}

WorldGenerator::CandidateListPtr WorldGenerator::get_tree_candidates(int32_t cx, int32_t cz) const {
    const ChunkKey key{cx, cz};
    const size_t si = (size_t(cx * 73856093) ^ size_t(cz * 19349663)) & (TREE_SHARDS - 1);
    auto& shard = tree_shards_[si];
    {
        std::lock_guard lock(shard.mutex);
        auto found = shard.cache.find(key);
        if (found != shard.cache.end()) return found->second;
    }

    auto calculated = std::make_shared<CandidateList>(calc_tree_candidates(cx, cz));

    std::lock_guard lock(shard.mutex);
    auto raced = shard.cache.find(key);
    if (raced != shard.cache.end()) return raced->second;
    while (shard.cache.size() >= MAX_TREE_PER_SHARD) {
        shard.cache.erase(shard.order.front());
        shard.order.pop_front();
    }
    shard.order.push_back(key);
    shard.cache.emplace(key, calculated);
    return calculated;
}

WorldGenerator::RiverPath WorldGenerator::calc_river_path(int32_t rx, int32_t rz) const {
    constexpr int REGION = 512;
    constexpr int SEARCH_STEP = 96;
    constexpr int MAX_LENGTH = 1600;
    const int32_t origin_x = rx * REGION;
    const int32_t origin_z = rz * REGION;

    // Choose one high, deterministic source per macro-region. The small
    // search grid avoids placing every source on the exact region center.
    int32_t source_x = origin_x + REGION / 2;
    int32_t source_z = origin_z + REGION / 2;
    int32_t source_y = WORLD_BEDROCK_Y;
    for (int gz = 64; gz < REGION - 32; gz += SEARCH_STEP) {
        for (int gx = 64; gx < REGION - 32; gx += SEARCH_STEP) {
            const uint64_t h = leaf_hash(static_cast<uint64_t>(settings_.world_seed) ^ 0x524956455253ULL,
                                          rx * 31 + gx, 0, rz * 37 + gz);
            const int32_t x = origin_x + gx + int32_t(h % 33) - 16;
            const int32_t z = origin_z + gz + int32_t((h >> 8) % 33) - 16;
            const auto sample = TerrainSampler::sample(settings_, x, z);
            if (sample.surface_height > source_y) {
                source_x = x;
                source_z = z;
                source_y = sample.surface_height;
            }
        }
    }
    if (source_y < settings_.water_level + 14) return std::make_shared<const std::vector<RiverPoint>>();

    auto path = std::make_shared<std::vector<RiverPoint>>();
    path->reserve(MAX_LENGTH);
    int32_t x = source_x, z = source_z;
    int32_t previous_x = x, previous_z = z;
    int32_t river_water_y = source_y - 1;
    float dir_x = 0.0f, dir_z = 0.0f;
    constexpr int dirs[8][2] = {{1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}};

    for (int step = 0; step < MAX_LENGTH; ++step) {
        const auto current = TerrainSampler::sample(settings_, x, z);
        const int32_t terrain_y = current.surface_height;
        if (step > 120 && terrain_y <= settings_.water_level + 1) break;

        const float progress = std::clamp(float(step) / 1050.0f, 0.0f, 1.0f);
        const float flow = std::pow(progress, 0.58f);
        path->push_back({x, z, terrain_y, river_water_y, 1.8f + 7.0f * flow, 1.0f + 4.0f * flow});

        int best = -1;
        float best_score = std::numeric_limits<float>::max();
        for (int i = 0; i < 8; ++i) {
            const int32_t nx = x + dirs[i][0];
            const int32_t nz = z + dirs[i][1];
            if (nx == previous_x && nz == previous_z) continue;
            const auto next = TerrainSampler::sample(settings_, nx, nz);
            const float forward = float(dirs[i][0]) * dir_x + float(dirs[i][1]) * dir_z;
            const uint64_t nh = leaf_hash(static_cast<uint64_t>(settings_.world_seed) ^ 0x52495645524EULL,
                                           nx, 0, nz);
            const float lateral = float(nh & 0xffffu) / 65535.0f;
            const float uphill = std::max(0.0f, float(next.surface_height - terrain_y));
            const float cliff_drop = std::max(0.0f, float(terrain_y - next.surface_height - 2));
            // Downhill dominates, while heading inertia and a tiny lateral
            // perturbation create long, curved channels instead of zigzags.
            const float score = float(next.surface_height) + uphill * 7.0f + cliff_drop * 9.0f - forward * 2.0f + lateral * 0.35f;
            if (score < best_score) {
                best_score = score;
                best = i;
            }
        }
        if (best < 0) break;
        const int32_t nx = x + dirs[best][0];
        const int32_t nz = z + dirs[best][1];
        const auto next = TerrainSampler::sample(settings_, nx, nz);
        if (step > 120 && next.surface_height > terrain_y + 2) break;
        previous_x = x;
        previous_z = z;
        x = nx;
        z = nz;
        // Follow the terrain profile, but limit vertical change to avoid
        // turning a steep terrain step into a many-block vertical water wall.
        const int32_t target_water_y = next.surface_height - 1;
        const int32_t max_rise = river_water_y + 1;
        const int32_t max_drop = river_water_y - 2;
        river_water_y = std::max(settings_.water_level,
                                 std::clamp(target_water_y, max_drop, max_rise));
        const float len = std::sqrt(float(dirs[best][0] * dirs[best][0] + dirs[best][1] * dirs[best][1]));
        dir_x = (dir_x * 0.78f) + (float(dirs[best][0]) / len) * 0.22f;
        dir_z = (dir_z * 0.78f) + (float(dirs[best][1]) / len) * 0.22f;
    }

    if (path->size() < 120) path->clear();
    return path;
}

WorldGenerator::RiverPath WorldGenerator::get_river_path(int32_t rx, int32_t rz) const {
    const ChunkKey key{rx, rz};
    const size_t si = (size_t(rx * 73856093) ^ size_t(rz * 19349663)) & (RIVER_SHARDS - 1);
    auto& shard = river_shards_[si];
    {
        std::lock_guard lock(shard.mutex);
        auto found = shard.cache.find(key);
        if (found != shard.cache.end()) return found->second;
    }
    auto calculated = calc_river_path(rx, rz);
    std::lock_guard lock(shard.mutex);
    auto raced = shard.cache.find(key);
    if (raced != shard.cache.end()) return raced->second;
    while (shard.cache.size() >= MAX_RIVER_PER_SHARD) {
        shard.cache.erase(shard.order.front());
        shard.order.pop_front();
    }
    shard.order.push_back(key);
    shard.cache.emplace(key, calculated);
    return calculated;
}

void WorldGenerator::gather_river_stamps(
    int32_t ox, int32_t oz,
    std::array<RiverStamp, Chunk::SIZE_X * Chunk::SIZE_Z>& out) const {
    constexpr int REGION = 512;
    auto floor_region = [](int32_t v) {
        int32_t q = v / REGION;
        if (v < 0 && v % REGION != 0) --q;
        return q;
    };
    const int32_t center_rx = floor_region(ox + Chunk::SIZE_X / 2);
    const int32_t center_rz = floor_region(oz + Chunk::SIZE_Z / 2);
    for (int drx = -1; drx <= 1; ++drx) {
        for (int drz = -1; drz <= 1; ++drz) {
            const auto path = get_river_path(center_rx + drx, center_rz + drz);
            for (const auto& point : *path) {
                if (point.x < ox - 10 || point.x >= ox + Chunk::SIZE_X + 10 ||
                    point.z < oz - 10 || point.z >= oz + Chunk::SIZE_Z + 10) continue;
                const int min_x = std::max(0, int(std::floor(float(point.x - point.width) - ox)));
                const int max_x = std::min(Chunk::MAX_X, int(std::ceil(float(point.x + point.width) - ox)));
                const int min_z = std::max(0, int(std::floor(float(point.z - point.width) - oz)));
                const int max_z = std::min(Chunk::MAX_Z, int(std::ceil(float(point.z + point.width) - oz)));
                for (int lz = min_z; lz <= max_z; ++lz) {
                    for (int lx = min_x; lx <= max_x; ++lx) {
                        const float dx = float(ox + lx - point.x);
                        const float dz = float(oz + lz - point.z);
                        if (dx * dx + dz * dz > point.width * point.width) continue;
                        auto& stamp = out[lz * Chunk::SIZE_X + lx];
                        if (!stamp.active || point.width > stamp.width) {
                            stamp.active = true;
                            stamp.width = point.width;
                            stamp.water_y = std::max(settings_.water_level, point.water_y);
                            stamp.bed_y = stamp.water_y - int32_t(std::round(point.depth));
                        }
                    }
                }
            }
        }
    }
}

std::shared_ptr<Chunk> WorldGenerator::generate_chunk(const IVec3& chunk_pos) const {
    auto chunk = std::make_shared<Chunk>();
    const int32_t ox = chunk_pos.x * Chunk::SIZE_X;
    const int32_t oy = chunk_pos.y * Chunk::SIZE_Y;
    const int32_t oz = chunk_pos.z * Chunk::SIZE_Z;

    // 1. Biome / Column sampling
    auto columns = settings_.column_cache->get(chunk_pos, settings_);
    auto col = [&](int x, int z) -> const ColumnGenerationData& {
        return (*columns)[z * Chunk::SIZE_X + x];
    };
    std::array<RiverStamp, Chunk::SIZE_X * Chunk::SIZE_Z> river_stamps{};
    gather_river_stamps(ox, oz, river_stamps);

    // 2. Early-out for pure-air sky chunks well above terrain & tree canopies
    int32_t max_surface_y = WORLD_BEDROCK_Y;
    int32_t max_water_y = settings_.water_level;
    for (int i = 0; i < Chunk::SIZE_X * Chunk::SIZE_Z; ++i) {
        max_surface_y = std::max(max_surface_y, (*columns)[i].surface_height);
        max_water_y = std::max(max_water_y, (*columns)[i].water_level);
    }
    if (oy > std::max(max_surface_y + 24, max_water_y + 2)) {
        chunk->stage = ChunkStage::LOADED;
        return chunk;
    }

    // Terrain surface + jagged bedrock + organic stone/deepslate transition
    for (int z = 0; z < Chunk::SIZE_Z; ++z) {
        for (int x = 0; x < Chunk::SIZE_X; ++x) {
            const auto& c = col(x, z);
            const int deep_jitter = int(std::round((voxel::transition_patch(settings_.world_seed ^ 0xDEE9, ox + x, oz + z) - 0.5f) * 14.0f));
            const int32_t deep_y = c.deep_rock_below_y + deep_jitter;
            for (int y = 0; y < Chunk::SIZE_Y; ++y) {
                const int32_t wy = oy + y;
                voxel::Block b = TerrainSampler::block_at(c, wy);
                if (!voxel::is_air(b)) {
                    const uint16_t bt = voxel::type(b);
                    if ((bt == voxel::block_ids::stone || bt == voxel::block_ids::deepslate) &&
                        c.surface_height - wy > c.subsurface_depth) {
                        b = (wy < deep_y) ? c.deep_stone_block : c.stone_block;
                    }
                    if (wy > WORLD_BEDROCK_Y && wy <= WORLD_BEDROCK_Y + 4) {
                        const uint64_t h = leaf_hash(static_cast<uint64_t>(settings_.world_seed) ^ 0xBED80C4ULL, ox + x, wy, oz + z) % 100;
                        const int offset = wy - WORLD_BEDROCK_Y; // 1..4
                        const uint64_t chance = (offset == 1) ? 80 : (offset == 2) ? 55 : (offset == 3) ? 30 : 12;
                        if (h < chance) b = voxel::make_block(voxel::block_ids::bedrock);
                    }
                    chunk->set_block(x, y, z, b);
                }
            }
        }
    }

    // 3. 3D Noise Cave carving & underground beautification
    if (oy <= max_surface_y) {
        std::array<CaveSample, CaveNoiseGenerator::NX * CaveNoiseGenerator::NY * CaveNoiseGenerator::NZ> grid{};
        const int max_cy = std::min(CaveNoiseGenerator::NY - 1,
                                    std::max(0, (max_surface_y - oy + CaveNoiseGenerator::STEP - 1) / CaveNoiseGenerator::STEP + 1));

        for (int gy = 0; gy <= max_cy; ++gy) {
            const float wy = float(oy + gy * CaveNoiseGenerator::STEP);
            for (int gz = 0; gz < CaveNoiseGenerator::NZ; ++gz) {
                const float wz = float(oz + gz * CaveNoiseGenerator::STEP);
                for (int gx = 0; gx < CaveNoiseGenerator::NX; ++gx) {
                    const float wx = float(ox + gx * CaveNoiseGenerator::STEP);
                    grid[CaveNoiseGenerator::grid_index(gx, gy, gz)] = settings_.cave_gen.sample_point(wx, wy, wz);
                }
            }
        }

        std::vector<uint8_t> carved(Chunk::VOLUME, 0);
        std::vector<float> lush_field(Chunk::VOLUME, 0.0f);

        for (int cz = 0; cz < Chunk::SIZE_Z / CaveNoiseGenerator::STEP; ++cz) {
            for (int cx = 0; cx < Chunk::SIZE_X / CaveNoiseGenerator::STEP; ++cx) {
                for (int cy = 0; cy < max_cy; ++cy) {
                    for (int lz = 0; lz < CaveNoiseGenerator::STEP; ++lz) {
                        const int z = cz * CaveNoiseGenerator::STEP + lz;
                        const float tz = float(lz) / float(CaveNoiseGenerator::STEP);
                        for (int lx = 0; lx < CaveNoiseGenerator::STEP; ++lx) {
                            const int x = cx * CaveNoiseGenerator::STEP + lx;
                            const float tx = float(lx) / float(CaveNoiseGenerator::STEP);
                            const auto& c = col(x, z);
                            for (int ly = 0; ly < CaveNoiseGenerator::STEP; ++ly) {
                                const int y = cy * CaveNoiseGenerator::STEP + ly;
                                if (y >= Chunk::SIZE_Y) continue;
                                const int32_t wy = oy + y;
                                if (wy > c.surface_height || wy <= WORLD_BEDROCK_Y) continue;
                                const voxel::Block block = chunk->get_block(x, y, z);
                                if (!voxel::is_collidable(block) || voxel::type(block) == voxel::block_ids::bedrock) continue;

                                const float ty = float(ly) / float(CaveNoiseGenerator::STEP);
                                const CaveSample s = CaveNoiseGenerator::trilinear(grid, cx, cy, cz, tx, ty, tz);
                                const int idx = x + Chunk::SIZE_X * (y + Chunk::SIZE_Y * z);
                                const CaveProfile& profile = c.definition ? c.definition->caves : CaveProfile{};
                                lush_field[idx] = s.lush + profile.lush_bias;

                                if (CaveNoiseGenerator::should_carve(s, wy, c.surface_height, c.water_level, profile)) {
                                    // Deep lava aquifers in caverns below the biome's lava level, or occasional water pools
                                    const float lava_thresh = 0.14f - 0.14f * std::clamp(profile.lava_chance, 0.0f, 2.0f);
                                    if (profile.lava_chance > 0.0f && wy > WORLD_BEDROCK_Y + 4 && wy <= profile.lava_level &&
                                        s.aquifer > lava_thresh) {
                                        chunk->set_block(x, y, z, voxel::make_block(voxel::block_ids::lava));
                                    } else if (wy <= WORLD_BEDROCK_Y + 14 && wy > WORLD_BEDROCK_Y + 4 && s.cheese > 0.42f) {
                                        chunk->set_block(x, y, z, voxel::make_block(voxel::block_ids::water, voxel::BLOCK_FLAG_TRANSPARENT));
                                    } else {
                                        chunk->set_block(x, y, z, 0);
                                        carved[idx] = 1;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // Cave floor/ceiling decoration: lush moss, mushrooms, ferns, and stalactites/stalagmites
        for (int z = 0; z < Chunk::SIZE_Z; ++z) {
            for (int x = 0; x < Chunk::SIZE_X; ++x) {
                const auto& c = col(x, z);
                for (int y = 1; y < Chunk::SIZE_Y - 1; ++y) {
                    const int idx = x + Chunk::SIZE_X * (y + Chunk::SIZE_Y * z);
                    if (!carved[idx]) continue;
                    const int32_t wy = oy + y;
                    if (wy > c.surface_height - 3) continue;

                    const float lush = lush_field[idx];
                    const bool is_lush = (lush > 0.22f && wy >= -64 && wy <= 28);

                    const voxel::Block below = chunk->get_block(x, y - 1, z);
                    const voxel::Block above = chunk->get_block(x, y + 1, z);
                    const uint16_t below_id = voxel::type(below);
                    const uint16_t above_id = voxel::type(above);

                    const bool solid_below = voxel::is_collidable(below) && below_id != voxel::block_ids::bedrock;
                    const bool solid_above = voxel::is_collidable(above) && above_id != voxel::block_ids::bedrock;

                    // Cave floor
                    if (solid_below) {
                        const uint64_t h = leaf_hash(static_cast<uint64_t>(settings_.world_seed) ^ 0xCA7E01ULL, ox + x, wy, oz + z);
                        if (is_lush) {
                            chunk->set_block(x, y - 1, z, voxel::make_block(
                                (wy <= WORLD_BEDROCK_Y + 18 && (h % 5 == 0)) ? voxel::block_ids::mud : voxel::block_ids::moss_block));
                            const uint64_t veg_roll = (h >> 8) % 100;
                            if (veg_roll < 6) {
                                chunk->set_block(x, y, z, voxel::make_block(voxel::block_ids::fern));
                            } else if (veg_roll < 14) {
                                chunk->set_block(x, y, z, voxel::make_block(voxel::block_ids::short_grass));
                            } else if (veg_roll < 17) {
                                chunk->set_block(x, y, z, voxel::make_block((h & 1) ? voxel::block_ids::mushroom_red : voxel::block_ids::mushroom_brown));
                            }
                        } else if (wy < 18 && (h % 100) < 2) {
                            chunk->set_block(x, y, z, voxel::make_block((h & 1) ? voxel::block_ids::mushroom_red : voxel::block_ids::mushroom_brown));
                        } else if ((h % 100) < 3 && y + 6 < Chunk::SIZE_Y) {
                            // Occasional stalagmite in tall caverns
                            int air_gap = 0;
                            for (int dy = 0; dy < 7 && y + dy < Chunk::SIZE_Y; ++dy) {
                                if (voxel::is_air(chunk->get_block(x, y + dy, z))) ++air_gap;
                                else break;
                            }
                            if (air_gap >= 6) {
                                const int height = 1 + int((h >> 16) % 2);
                                const voxel::Block rock = (wy < c.deep_rock_below_y) ? c.deep_stone_block : c.stone_block;
                                for (int dy = 0; dy < height; ++dy) chunk->set_block(x, y + dy, z, rock);
                            }
                        }
                    }

                    // Cave ceiling
                    if (solid_above) {
                        const uint64_t h = leaf_hash(static_cast<uint64_t>(settings_.world_seed) ^ 0xCA7E02ULL, ox + x, wy, oz + z);
                        if (is_lush && lush > 0.34f) {
                            chunk->set_block(x, y + 1, z, voxel::make_block(voxel::block_ids::moss_block));
                        } else if ((h % 100) < 3 && y >= 6) {
                            // Occasional stalactite in tall caverns
                            int air_gap = 0;
                            for (int dy = 0; dy < 7 && y - dy >= 0; ++dy) {
                                if (voxel::is_air(chunk->get_block(x, y - dy, z))) ++air_gap;
                                else break;
                            }
                            if (air_gap >= 6) {
                                const int height = 1 + int((h >> 16) % 3);
                                const voxel::Block rock = (wy < c.deep_rock_below_y) ? c.deep_stone_block : c.stone_block;
                                for (int dy = 0; dy < height; ++dy) chunk->set_block(x, y - dy, z, rock);
                            }
                        }
                    }
                }
            }
        }
    }

    // 4. Ore generation
    {
        auto is_air_exposed = [&](int lx, int ly, int lz) {
            const int dirs[6][3] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
            for (const auto& d : dirs) {
                const int nx = lx + d[0], ny = ly + d[1], nz = lz + d[2];
                if (nx < 0 || nx >= Chunk::SIZE_X || ny < 0 || ny >= Chunk::SIZE_Y || nz < 0 || nz >= Chunk::SIZE_Z) continue;
                const uint16_t nb = voxel::type(chunk->get_block(nx, ny, nz));
                if (nb == voxel::block_ids::air || nb == voxel::block_ids::water || nb == voxel::block_ids::lava) return true;
            }
            return false;
        };

        const auto deposits = voxel::underground_deposits(
            settings_.world_seed, ox, oy, oz, ox + Chunk::SIZE_X, oy + Chunk::SIZE_Y, oz + Chunk::SIZE_Z);
        for (const auto& deposit : deposits) {
            const uint16_t type = deposit.kind == voxel::DepositKind::IRON    ? voxel::block_ids::iron_ore
                                : deposit.kind == voxel::DepositKind::COAL    ? voxel::block_ids::coal_ore
                                : deposit.kind == voxel::DepositKind::DIAMOND ? voxel::block_ids::diamond_ore
                                : deposit.kind == voxel::DepositKind::GOLD    ? voxel::block_ids::gold_ore
                                : deposit.kind == voxel::DepositKind::COPPER  ? voxel::block_ids::copper_ore
                                                                              : voxel::block_ids::dirt;
            const int min_x = std::max(0, int(std::floor(deposit.x - deposit.rx - ox)));
            const int max_x = std::min(Chunk::MAX_X, int(std::ceil(deposit.x + deposit.rx - ox)));
            const int min_y = std::max(0, int(std::floor(deposit.y - deposit.ry - oy)));
            const int max_y = std::min(Chunk::MAX_Y, int(std::ceil(deposit.y + deposit.ry - oy)));
            const int min_z = std::max(0, int(std::floor(deposit.z - deposit.rz - oz)));
            const int max_z = std::min(Chunk::MAX_Z, int(std::ceil(deposit.z + deposit.rz - oz)));
            for (int z = min_z; z <= max_z; ++z) {
                for (int x = min_x; x <= max_x; ++x) {
                    const auto& c = col(x, z);
                    if (deposit.badlands_only && (!c.definition || c.definition->name != "badlands")) continue;
                    const int min_depth = (deposit.kind == voxel::DepositKind::COAL || deposit.kind == voxel::DepositKind::COPPER) ? 4 : 10;
                    for (int y = min_y; y <= max_y; ++y) {
                        const int wy = oy + y;
                        if (wy <= WORLD_BEDROCK_Y || c.surface_height - wy < min_depth) continue;
                        const uint16_t host = voxel::type(chunk->get_block(x, y, z));
                        if (host != voxel::block_ids::stone && host != voxel::block_ids::deepslate) continue;
                        if (deposit.contains(ox + x + 0.5, wy + 0.5, oz + z + 0.5)) {
                            // Minecraft-style reduced air exposure for diamonds
                            if (deposit.kind == voxel::DepositKind::DIAMOND && is_air_exposed(x, y, z)) {
                                if ((leaf_hash(static_cast<uint64_t>(settings_.world_seed) ^ 0xD1A30DULL, ox + x, wy, oz + z) % 100) < 65) {
                                    continue;
                                }
                            }
                            chunk->set_block(x, y, z, voxel::make_block(type));
                        }
                    }
                }
            }
        }
    }

    // 5. Water / Ice fill
    for (int z = 0; z < Chunk::SIZE_Z; ++z) {
        for (int x = 0; x < Chunk::SIZE_X; ++x) {
            const auto& c = col(x, z);
            if (!c.surface_water || c.surface_height >= c.water_level - 1) continue;
            for (int y = 0; y < Chunk::SIZE_Y; ++y) {
                const int32_t wy = oy + y;
                if (wy > c.surface_height && wy < c.water_level && voxel::is_air(chunk->get_block(x, y, z))) {
                    const voxel::Block water_flags = voxel::BLOCK_FLAG_TRANSPARENT |
                        (c.definition && c.definition->kind == BiomeKind::OCEAN ? voxel::BLOCK_FLAG_OCEAN : 0);
                    const bool is_water = c.surface_fill == voxel::block_ids::water || wy > c.solid_fill_height;
                    const voxel::Block fill = is_water
                                                  ? voxel::make_block(voxel::block_ids::water, water_flags)
                                                  : voxel::make_block(c.surface_fill);
                    chunk->set_block(x, y, z, fill);
                }
            }
        }
    }

    // 6. Trees
    if (!settings_.biome_registry || settings_.biome_registry->max_tree_candidates() > 0) {
        auto put = [&](int32_t wx, int32_t wy, int32_t wz, voxel::Block block, bool replace_leaves, bool replace_ground = false) {
            const int32_t lx = wx - ox, ly = wy - oy, lz = wz - oz;
            if (lx < 0 || lx >= Chunk::SIZE_X || ly < 0 || ly >= Chunk::SIZE_Y || lz < 0 || lz >= Chunk::SIZE_Z) return;
            const voxel::Block existing = chunk->get_block(lx, ly, lz);
            if (voxel::is_air(existing) ||
                (replace_leaves && voxel::is_cutout(existing)) ||
                (replace_leaves && voxel::is_crossed(existing)) ||
                (replace_ground && voxel::is_collidable(existing))) {
                chunk->set_block(lx, ly, lz, block);
            }
        };

        for (int dcx = -1; dcx <= 1; ++dcx) {
            for (int dcz = -1; dcz <= 1; ++dcz) {
                const auto cands = get_tree_candidates(chunk_pos.x + dcx, chunk_pos.z + dcz);
                for (const auto& cand : *cands) {
                    const int32_t wx = cand.x, wz = cand.z, base_y = cand.base_y;
                    const int trunk_h = cand.trunk_height, crown = cand.profile.crown_radius;
                    const uint64_t shape_seed = cand.shape_seed;
                    const auto log_block = voxel::make_block(cand.profile.trunk);
                    const auto leaves_block = voxel::make_block(cand.profile.leaves);

                    if (base_y + trunk_h + 2 < oy || base_y - 1 > oy + Chunk::MAX_Y) continue;
                    if (wx + crown < ox || wx - crown >= ox + Chunk::SIZE_X ||
                        wz + crown < oz || wz - crown >= oz + Chunk::SIZE_Z) continue;

                    if (cand.profile.shape == TreeProfile::Shape::PINE) {
                        const int first = std::max(2, trunk_h / 3);
                        const int layers = trunk_h - first + 2;
                        for (int layer = 0; layer < layers; ++layer) {
                            const int dy = first + layer;
                            int radius = (crown * (layers - 1 - layer) + layers - 2) / (layers - 1);
                            if (layer % 3 == 2 && radius > 1) --radius;
                            for (int dx = -radius; dx <= radius; ++dx) {
                                for (int dz = -radius; dz <= radius; ++dz) {
                                    if (radius > 0 && std::abs(dx) + std::abs(dz) > radius + radius / 2) continue;
                                    put(wx + dx, base_y + dy, wz + dz, leaves_block, false);
                                }
                            }
                        }
                        for (int dy = -1; dy < trunk_h; ++dy) put(wx, base_y + dy, wz, log_block, true, dy == -1);
                        continue;
                    }

                    if (cand.profile.shape == TreeProfile::Shape::PALM) {
                        const int top = base_y + trunk_h - 1;
                        put(wx, top + 1, wz, leaves_block, false);
                        for (int dx = -1; dx <= 1; ++dx) {
                            for (int dz = -1; dz <= 1; ++dz) {
                                if (dx == 0 && dz == 0) continue;
                                const int reach = std::max(2, crown - int(leaf_hash(shape_seed, dx, 0, dz) % 2));
                                for (int step = 1; step <= reach; ++step) {
                                    const int y = top + (step <= 2 ? 1 : 0) - (step == reach ? 1 : 0);
                                    const int px = wx + dx * step, pz = wz + dz * step;
                                    put(px, y, pz, leaves_block, false);
                                    if (step == reach) put(px, y + 1, pz, leaves_block, false);
                                    if (dx && dz) put(px - dx, y, pz, leaves_block, false);
                                    if (step > 1 && step < reach) {
                                        put(px + dz, y, pz - dx, leaves_block, false);
                                        put(px - dz, y, pz + dx, leaves_block, false);
                                    }
                                }
                            }
                        }
                        for (int dy = -1; dy < trunk_h; ++dy) put(wx, base_y + dy, wz, log_block, true, dy == -1);
                        continue;
                    }

                    // OAK
                    for (int layer = 0; layer < 5; ++layer) {
                        const int dy = trunk_h - 2 + layer;
                        const int radius = (layer == 1 || layer == 2) ? crown : (layer == 4 ? 0 : std::max(1, crown - 1));
                        for (int dx = -radius; dx <= radius; ++dx) {
                            for (int dz = -radius; dz <= radius; ++dz) {
                                const int ax = std::abs(dx), az = std::abs(dz);
                                if (radius == crown && ax == crown && az == crown) continue;
                                const bool outer_edge = radius == crown && (ax == crown || az == crown);
                                if (outer_edge && (leaf_hash(shape_seed, wx + dx, base_y + dy, wz + dz) % 7 == 0)) continue;
                                put(wx + dx, base_y + dy, wz + dz, leaves_block, false);
                            }
                        }
                        if (layer == 3) {
                            put(wx - crown, base_y + dy, wz, leaves_block, false);
                            put(wx + crown, base_y + dy, wz, leaves_block, false);
                            put(wx, base_y + dy, wz - crown, leaves_block, false);
                            put(wx, base_y + dy, wz + crown, leaves_block, false);
                        }
                    }
                    for (int dy = -1; dy < trunk_h + 2; ++dy) put(wx, base_y + dy, wz, log_block, true, dy == -1);
                }
            }
        }
    }

    // 7. Surface vegetation
    for (int z = 0; z < Chunk::SIZE_Z; ++z) {
        for (int x = 0; x < Chunk::SIZE_X; ++x) {
            const auto& c = col(x, z);
            if (!c.definition || c.surface_height + 1 <= c.water_level) continue;
            const auto& p = c.definition->vegetation;
            if (p.coverage_max == 0 || c.climate_weight < p.climate_min ||
                (c.climate_weight >= p.climate_max && p.climate_max < 1.0f)) continue;
            const auto plant = voxel::sample_surface_plant(p, settings_.world_seed, ox + x, oz + z);
            if (plant.block == voxel::block_ids::air) continue;
            const int ground = c.surface_height - oy;
            if (ground >= 0 && ground < Chunk::SIZE_Y && chunk->get_block(x, ground, z) != c.surface_block) continue;
            for (int dy = 1; dy <= plant.height; ++dy) {
                const int y = ground + dy;
                if (y >= 0 && y < Chunk::SIZE_Y && voxel::is_air(chunk->get_block(x, y, z))) {
                    chunk->set_block(x, y, z, voxel::make_block(plant.block));
                }
            }
        }
    }

    // 8. Hydrology layer. Rivers are applied after terrain, caves, ores and
    // vegetation so the channel remains continuous and cannot be reopened by
    // a later surface pass.
    for (int z = 0; z < Chunk::SIZE_Z; ++z) {
        for (int x = 0; x < Chunk::SIZE_X; ++x) {
            const auto& river = river_stamps[z * Chunk::SIZE_X + x];
            if (!river.active) continue;
            const int bed_y = river.bed_y;
            const int water_y = std::max(river.water_y, bed_y + 1);
            for (int y = 0; y < Chunk::SIZE_Y; ++y) {
                const int wy = oy + y;
                if (wy <= bed_y || wy <= WORLD_BEDROCK_Y) continue;
                if (wy <= water_y) {
                    chunk->set_block(x, y, z, voxel::make_block(
                        voxel::block_ids::water, voxel::BLOCK_FLAG_TRANSPARENT));
                } else {
                    chunk->set_block(x, y, z, 0);
                }
            }
            const int bed_local = bed_y - oy;
            if (bed_local >= 0 && bed_local < Chunk::SIZE_Y) {
                chunk->set_block(x, bed_local, z, voxel::make_block(voxel::block_ids::sand));
            }
        }
    }

    chunk->compact();
    chunk->stage = ChunkStage::LOADED;
    return chunk;
}

} // namespace vox
