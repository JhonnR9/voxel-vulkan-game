#include "world_gen.h"
#include "biome_locator.h"
#include "biome_rarity.h"
#include "cave_tunnels.h"
#include "surface_vegetation.h"
#include "terrain_transition.h"
#include "underground_deposits.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>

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

    if (registry.preview_linear_climate) {
        const float wave = s.biome_noise.get_noise_2d(fx * 2.4f, fz * 2.4f) * 0.07f;
        c.climate_weight = std::clamp(0.5f + fx / std::max(16.0f, registry.preview_linear_span) + wave, 0.0f, 1.0f);
    } else {
        c.climate_weight = std::clamp((s.biome_noise.get_noise_2d(fx, fz) - w.climate_start) / std::max(0.001f, w.climate_span), 0.0f, 1.0f);
    }
    c.ocean_weight = s.ocean_noise.get_noise_2d(fx, fz) + terrain * 0.08f;
    c.river_weight = s.river_noise.get_noise_2d(fx, fz);

    // Detect pairwise climate border & matching transition rule before choosing surface biome
    const float probe_half = std::clamp(registry.max_transition_width * 0.65f, 0.05f, 0.24f);
    const float probe_lo = std::clamp(c.climate_weight - probe_half, 0.0f, 1.0f);
    const float probe_hi = std::clamp(c.climate_weight + probe_half, 0.0f, 1.0f);
    const auto& border_left = registry.land_at(probe_lo, s.world_seed, x, z);
    const auto& border_right = registry.land_at(probe_hi, s.world_seed, x, z);

    const BiomeTransitionRule* active_mat_rule = nullptr;
    const BiomeDefinition* border_a = nullptr;
    const BiomeDefinition* border_b = nullptr;
    float border_seam_c = c.climate_weight;
    bool has_climate_border = false;

    if (border_left.id != border_right.id) {
        has_climate_border = true;
        border_a = &border_left;
        border_b = &border_right;
        float lo = probe_lo;
        float hi = probe_hi;
        for (int it = 0; it < 7; ++it) {
            const float mid = 0.5f * (lo + hi);
            const auto& mid_land = registry.land_at(mid, s.world_seed, x, z);
            if (mid_land.id == border_left.id) lo = mid;
            else hi = mid;
        }
        border_seam_c = 0.5f * (lo + hi);
        const auto* cand_rule = registry.find_transition(border_left.id, border_right.id);
        if (cand_rule && cand_rule->enabled) {
            active_mat_rule = cand_rule;
        }
    }

    float material_climate = 0.0f;
    if (active_mat_rule) {
        const float patch_border = voxel::transition_patch_scaled(
            s.world_seed ^ 0x5452414ELL, x, z, active_mat_rule->border_patch_scale);
        material_climate = std::clamp(
            c.climate_weight + (patch_border - 0.5f) * active_mat_rule->border_noise_amp, 0.0f, 1.0f);
    } else {
        material_climate = std::clamp(
            c.climate_weight + (voxel::transition_patch(s.world_seed, x, z) - 0.5f) * 0.03f, 0.0f, 1.0f);
    }
    const auto& land = registry.land_at(material_climate, s.world_seed, x, z);

    const BiomeDefinition* a = nullptr;
    const BiomeDefinition* b = nullptr;
    float raw_t = 0.0f, pair_span = 0.0f, blend = 0.0f;
    registry.relief_pair_info(c.climate_weight, a, b, raw_t, pair_span, blend);

    const BiomeTransitionRule* relief_rule = (a && b && a != b) ? registry.find_transition(a->id, b->id) : nullptr;
    if (relief_rule && !relief_rule->enabled) relief_rule = nullptr;

    float transition_elev_delta = 0.0f;
    if (relief_rule && pair_span > 1e-4f) {
        const float seam_c = std::clamp(0.5f * (a->climate_max + b->climate_min), a->height_anchor, b->height_anchor);
        const float seam_t = std::clamp((seam_c - a->height_anchor) / pair_span, 0.15f, 0.85f);
        const float max_half = std::min(seam_t, 1.0f - seam_t);
        const float half_w = std::clamp(relief_rule->width / pair_span, 0.04f, std::max(0.05f, max_half));
        const float t_local = std::clamp((raw_t - (seam_t - half_w)) / std::max(1e-4f, 2.0f * half_w), 0.0f, 1.0f);
        int curve_id = int(relief_rule->height_curve);
        if (relief_rule->biome_a == b->id && relief_rule->biome_b == a->id) {
            if (curve_id == int(TransitionCurve::EASE_IN)) curve_id = int(TransitionCurve::EASE_OUT);
            else if (curve_id == int(TransitionCurve::EASE_OUT)) curve_id = int(TransitionCurve::EASE_IN);
        }
        blend = voxel::eval_transition_curve(t_local, curve_id, relief_rule->curve_sharpness, relief_rule->terrace_steps);
        transition_elev_delta = relief_rule->elevation_offset * voxel::transition_bump(blend);
    }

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
                       bounded_terrain * biome_amplitude * c.height_scale +
                       transition_elev_delta;
    if (cap < 0.999f) {
        const float summit_limit = biome_base_height + ridge_amp * cap;
        if (raw_height > summit_limit) {
            // Smooth C1 knee so the mountain summit flattens gradually without a sharp crease.
            constexpr float soft_span = 10.0f;
            const float excess = raw_height - summit_limit;
            raw_height = summit_limit + soft_span * (excess / (soft_span + excess));
        }
    }

    // Rare biome pairwise transition support (blends relief & elevation when a rare LAND biome has an active rule)
    const BiomeDefinition* rare_biome = nullptr;
    const BiomeTransitionRule* rare_rule = nullptr;
    float rare_t_mat = 0.0f;
    if (!registry.transitions.empty()) {
        for (const auto& rb_cand : registry.biomes) {
            if (rb_cand.kind != BiomeKind::LAND || rb_cand.rarity <= 1) continue;
            if (!matches_range(c.climate_weight, rb_cand.climate_min, rb_cand.climate_max)) continue;
            const auto* rrule = registry.find_transition(fallback.id, rb_cand.id);
            if (!rrule || !rrule->enabled) continue;
            const float p_rare = availability(rb_cand);
            if (p_rare <= 0.001f) continue;
            if (!rare_biome || rb_cand.priority > rare_biome->priority) {
                rare_biome = &rb_cand;
                rare_rule = rrule;
                rare_t_mat = p_rare;
            }
        }
        if (rare_biome && rare_rule) {
            int curve_id = int(rare_rule->height_curve);
            if (rare_rule->biome_a == rare_biome->id && rare_rule->biome_b == fallback.id) {
                if (curve_id == int(TransitionCurve::EASE_IN)) curve_id = int(TransitionCurve::EASE_OUT);
                else if (curve_id == int(TransitionCurve::EASE_OUT)) curve_id = int(TransitionCurve::EASE_IN);
            }
            const float p_shaped = voxel::eval_transition_curve(
                rare_t_mat, curve_id, rare_rule->curve_sharpness, rare_rule->terrace_steps);
            const float rare_h = rare_biome->base_height + relief(*rare_biome) +
                                 bounded_terrain * rare_biome->terrain_amplitude * rare_biome->height_scale;
            raw_height = lerpf(raw_height, rare_h, p_shaped) +
                         rare_rule->elevation_offset * voxel::transition_bump(p_shaped);
        }
    }

    c.surface_height = static_cast<int32_t>(std::round(raw_height));

    const auto& coast_a = registry.land_at(std::clamp(c.climate_weight - 0.10f, 0.0f, 1.0f), s.world_seed, x, z);
    const auto& coast_b = registry.land_at(std::clamp(c.climate_weight + 0.10f, 0.0f, 1.0f), s.world_seed, x, z);
    const float coast_mix = smooth01((c.climate_weight - coast_b.climate_min + 0.10f) / 0.20f);
    const float dry = lerpf(float(coast_a.dry_coast), float(coast_b.dry_coast), coast_mix);
    const float ocean = smooth01((lerpf(w.coast_start, w.dry_coast_start, dry) - c.ocean_weight) /
                                 std::max(0.001f, lerpf(w.coast_span, w.dry_coast_span, dry)));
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

        // Apply pairwise surface material dithering, optional buffer block, and flora attenuation
        auto apply_surface_transition = [&](const BiomeDefinition& ba, const BiomeDefinition& bb,
                                            float t_mat, const BiomeTransitionRule& rule) {
            const float edge_prox = std::clamp(1.0f - std::abs(t_mat - 0.5f) * 2.0f, 0.0f, 1.0f);
            c.transition_other_biome_id = (chosen->id == ba.id) ? bb.id : ba.id;
            c.transition_blend = t_mat;
            c.transition_edge_prox = edge_prox;
            c.transition_rule_active = true;
            c.transition_flora_scale = std::clamp(1.0f - edge_prox * rule.flora_fade, 0.0f, 1.0f);

            if (edge_prox > 0.0f) {
                if (rule.material_blend_width > 0.001f) {
                    const float mix_patch = voxel::transition_patch_scaled(
                        s.world_seed ^ 0x4D495831LL, x, z, std::max(2.0, double(rule.border_patch_scale) * 0.55));
                    const BiomeDefinition& mat_pick = (t_mat < mix_patch) ? ba : bb;
                    c.surface_block = voxel::make_block(mat_pick.surface);
                    c.subsurface_block = voxel::make_block(mat_pick.soil);
                    c.subsurface_depth = static_cast<int>(std::round(
                        lerpf(float(soil_depth(ba)), float(soil_depth(bb)), smooth01(t_mat))));
                }
                if (rule.use_transition_block && rule.transition_block_strength > 0.001f) {
                    const float buf_patch = voxel::transition_patch_scaled(
                        s.world_seed ^ 0x42554632LL, x, z, std::max(2.0, double(rule.border_patch_scale) * 0.65));
                    const float buf_prob = voxel::transition_smooth(edge_prox) * rule.transition_block_strength;
                    if (buf_patch < buf_prob) {
                        c.surface_block = voxel::make_block(rule.transition_surface);
                        c.subsurface_block = voxel::make_block(rule.transition_soil);
                    }
                }
            }
        };

        if (rare_biome && rare_rule && rare_t_mat > 0.01f && rare_t_mat < 0.99f) {
            const float patch_b = voxel::transition_patch_scaled(
                s.world_seed ^ 0x5452414ELL, x, z, rare_rule->border_patch_scale);
            const float warped = std::clamp(rare_t_mat + (patch_b - 0.5f) * rare_rule->border_noise_amp * 2.5f, 0.0f, 1.0f);
            apply_surface_transition(fallback, *rare_biome, warped, *rare_rule);
        } else if (has_climate_border && border_a && border_b) {
            if (active_mat_rule) {
                const float half_mat = std::max(0.005f, active_mat_rule->material_blend_width * 0.5f);
                const float t_mat = std::clamp(0.5f + (material_climate - border_seam_c) / (2.0f * half_mat), 0.0f, 1.0f);
                apply_surface_transition(*border_a, *border_b, t_mat, *active_mat_rule);
            } else {
                const float dist = std::abs(c.climate_weight - border_seam_c);
                if (dist <= 0.04f) {
                    c.transition_other_biome_id = (chosen->id == border_a->id) ? border_b->id : border_a->id;
                    c.transition_blend = std::clamp(0.5f + (c.climate_weight - border_seam_c) / 0.08f, 0.0f, 1.0f);
                    c.transition_edge_prox = std::clamp(1.0f - dist / 0.04f, 0.0f, 1.0f);
                }
            }
        }

        if (chosen->soil == voxel::block_ids::sand && chosen->rock == voxel::block_ids::sandstone && c.subsurface_depth > 0) {
            c.subsurface_depth = std::max(1, c.subsurface_depth + int(std::round(dune * 2.0f)));
        }
    }

    const int height_above_sea = std::max(0, c.surface_height - c.water_level);
    if (height_above_sea > 14 && c.subsurface_depth > 3) {
        const float drop = smooth01(float(height_above_sea - 14) / 24.0f);
        c.subsurface_depth = std::max(3, int(std::round(float(c.subsurface_depth) * (1.0f - drop * 0.55f))));
    }

    c.trees_allowed = false;
    for (const auto& tp : chosen->trees) {
        if (tp.max_per_chunk > 0 && matches_range(c.climate_weight, tp.climate_min, tp.climate_max)) {
            c.trees_allowed = true;
            break;
        }
    }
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
    for (auto& shard : river_shards_) {
        std::lock_guard lock(shard.mutex);
        shard.cache.clear();
        shard.order.clear();
    }
}

ColumnGenerationData WorldGenerator::sample_column(int32_t wx, int32_t wz) const {
    return TerrainSampler::sample(settings_, wx, wz);
}

BiomeAtPoint WorldGenerator::query_biome(int32_t wx, int32_t wz) const {
    return BiomeLocator::query_biome(settings_, wx, wz);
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

        int weight_sum = 0;
        for (const auto& tp : column.definition->trees) {
            if (tp.max_per_chunk > 0 && matches_range(column.climate_weight, tp.climate_min, tp.climate_max)) {
                weight_sum += tp.max_per_chunk;
            }
        }
        const int max_for_column = std::min(weight_sum, 64);
        if (max_for_column <= 0 || i >= max_for_column) continue;

        int32_t base_y = column.surface_height + 1;
        if (base_y <= column.water_level) continue;

        // Check hydrology (rivers & fitted banks) BEFORE finalizing the tree candidate
        // so that EVERY chunk (including all 8 neighbors receiving canopy leaves) agrees
        // on whether the tree exists and what its exact ground Y is.
        if (!registry->preview_linear_climate) {
            const RiverStamp rs = evaluate_river_at(wx, wz, column.surface_height);
            if (rs.in_channel || (rs.has_bank && rs.bank_t < 0.35f)) continue;
            if (rs.has_bank) {
                base_y = rs.fitted_surface_y + 1;
                if (base_y <= rs.water_y + 1) continue;
            }
        }

        const uint64_t shape_seed = next_rand(rng);
        if (column.transition_flora_scale < 0.999f) {
            const uint64_t keep_roll = leaf_hash(shape_seed ^ 0xF108A1ULL, wx, 0, wz) % 1000ULL;
            if (keep_roll >= static_cast<uint64_t>(std::clamp(column.transition_flora_scale, 0.0f, 1.0f) * 1000.0f)) {
                continue;
            }
        }
        const TreeProfile* picked = nullptr;
        int roll = int(mix_bits(shape_seed ^ 0x54524545ULL) % uint64_t(weight_sum));
        for (const auto& tp : column.definition->trees) {
            if (tp.max_per_chunk > 0 && matches_range(column.climate_weight, tp.climate_min, tp.climate_max)) {
                if (roll < tp.max_per_chunk) {
                    picked = &tp;
                    break;
                }
                roll -= tp.max_per_chunk;
            }
        }
        if (!picked) continue;

        const int height_span = std::max(1, picked->max_height - picked->min_height + 1);
        const int trunk_h = picked->min_height + int(height_roll % height_span);
        candidates.push_back({wx, wz, base_y, trunk_h, shape_seed, *picked});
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
    constexpr int CELL = 64;
    constexpr int CELLS_PER_REGION = REGION / CELL; // 8
    constexpr int PAD = 6;                          // 384-block upstream/downstream margin
    constexpr int GRID_W = CELLS_PER_REGION + 2 * PAD; // 20
    constexpr int NODE_COUNT = GRID_W * GRID_W;     // 400
    constexpr float FLOW_THRESHOLD = 1.6f;
    constexpr float MOUNTAIN_FLOW_THRESHOLD = 7.5f;

    struct HydroNode {
        int32_t px = 0;
        int32_t pz = 0;
        int32_t center_h = 0;
        float macro_h = 0.0f;
        float resolved_h = 0.0f;
        uint32_t tie = 0;
        bool is_ocean = false;
        bool is_mountain = false;
        float base_runoff = 1.0f;
        int32_t downstream = -1;
        int32_t flood_parent = -1;
        float flow = 0.0f;
        float water_y = 0.0f;
    };

    std::vector<HydroNode> nodes(NODE_COUNT);
    auto node_idx = [&](int lx, int lz) { return lz * GRID_W + lx; };

    // 1. Build 2D jittered hydrographic node grid and sample macro terrain elevation.
    for (int lz = 0; lz < GRID_W; ++lz) {
        const int32_t gz = rz * CELLS_PER_REGION + (lz - PAD);
        for (int lx = 0; lx < GRID_W; ++lx) {
            const int32_t gx = rx * CELLS_PER_REGION + (lx - PAD);
            const uint64_t h = leaf_hash(static_cast<uint64_t>(settings_.world_seed) ^ 0x485944524FULL,
                                         gx, 0, gz);
            const int32_t px = gx * CELL + 12 + int32_t(h % (CELL - 24));
            const int32_t pz = gz * CELL + 12 + int32_t((h >> 16) % (CELL - 24));

            const auto center = TerrainSampler::sample(settings_, px, pz);
            const auto s_e = TerrainSampler::sample(settings_, px + 18, pz);
            const auto s_w = TerrainSampler::sample(settings_, px - 18, pz);
            const auto s_n = TerrainSampler::sample(settings_, px, pz + 18);
            const auto s_s = TerrainSampler::sample(settings_, px, pz - 18);

            HydroNode& n = nodes[node_idx(lx, lz)];
            n.px = px;
            n.pz = pz;
            n.center_h = center.surface_height;
            n.macro_h = 0.40f * float(center.surface_height) +
                        0.15f * float(s_e.surface_height + s_w.surface_height +
                                      s_n.surface_height + s_s.surface_height);
            n.tie = static_cast<uint32_t>(h >> 32);
            n.is_ocean = (center.surface_height <= settings_.water_level);
            n.is_mountain = (center.definition &&
                             (center.definition->name == "mountains" ||
                              center.definition->name == "highland_plateaus"));
            n.base_runoff = n.is_mountain
                          ? 0.01f
                          : (center.climate_weight > 0.78f ? 0.45f
                             : (center.climate_weight < 0.35f ? 0.90f : 1.15f));
            n.flow = n.is_ocean ? 0.0f : n.base_runoff;
        }
    }

    // 2. Condition terrain with Priority-Flood from oceans and grid borders so
    // local depressions never trap rivers into isolated dead-end sinks.
    {
        struct FloodEntry {
            float h;
            uint32_t tie;
            int idx;
            bool operator>(const FloodEntry& o) const {
                if (h != o.h) return h > o.h;
                return tie > o.tie;
            }
        };
        std::priority_queue<FloodEntry, std::vector<FloodEntry>, std::greater<FloodEntry>> pq;
        std::vector<uint8_t> visited(NODE_COUNT, 0);

        for (int lz = 0; lz < GRID_W; ++lz) {
            for (int lx = 0; lx < GRID_W; ++lx) {
                const int idx = node_idx(lx, lz);
                nodes[idx].resolved_h = nodes[idx].macro_h;
                const bool is_border = (lx == 0 || lx == GRID_W - 1 || lz == 0 || lz == GRID_W - 1);
                if (nodes[idx].is_ocean || is_border) {
                    visited[idx] = 1;
                    pq.push({nodes[idx].resolved_h, nodes[idx].tie, idx});
                }
            }
        }

        while (!pq.empty()) {
            const auto cur = pq.top();
            pq.pop();
            const int vx = cur.idx % GRID_W;
            const int vz = cur.idx / GRID_W;
            for (int dz = -1; dz <= 1; ++dz) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dz == 0) continue;
                    const int nx = vx + dx;
                    const int nz = vz + dz;
                    if (nx < 0 || nx >= GRID_W || nz < 0 || nz >= GRID_W) continue;
                    const int u = node_idx(nx, nz);
                    if (visited[u]) continue;
                    visited[u] = 1;
                    nodes[u].flood_parent = cur.idx;
                    nodes[u].resolved_h = std::max(nodes[u].macro_h, cur.h + 1e-3f);
                    pq.push({nodes[u].resolved_h, nodes[u].tie, u});
                }
            }
        }
    }

    auto is_strictly_lower = [&](int a, int b) {
        if (nodes[a].resolved_h != nodes[b].resolved_h) return nodes[a].resolved_h < nodes[b].resolved_h;
        return nodes[a].tie < nodes[b].tie;
    };

    // 3. Connect each 2D node to its steepest-descent downstream neighbor (strictly acyclic),
    // falling back to the Priority-Flood spill parent so every river connects to another river or the ocean.
    for (int lz = 1; lz < GRID_W - 1; ++lz) {
        for (int lx = 1; lx < GRID_W - 1; ++lx) {
            const int u = node_idx(lx, lz);
            if (nodes[u].is_ocean) continue;

            int best = -1;
            float best_score = std::numeric_limits<float>::max();

            auto consider_ring = [&](int radius) {
                for (int dz = -radius; dz <= radius; ++dz) {
                    for (int dx = -radius; dx <= radius; ++dx) {
                        if (dx == 0 && dz == 0) continue;
                        if (radius > 1 && std::abs(dx) < radius && std::abs(dz) < radius) continue;
                        const int nx = lx + dx;
                        const int nz = lz + dz;
                        if (nx < 0 || nx >= GRID_W || nz < 0 || nz >= GRID_W) continue;
                        const int v = node_idx(nx, nz);
                        if (!is_strictly_lower(v, u)) continue;

                        const float ddx = float(nodes[v].px - nodes[u].px);
                        const float ddz = float(nodes[v].pz - nodes[u].pz);
                        const float dist = std::max(1.0f, std::sqrt(ddx * ddx + ddz * ddz));
                        const float slope = (nodes[v].resolved_h - nodes[u].resolved_h) / dist;
                        const float meander_bias = 0.025f * settings_.river_noise.get_noise_2d(
                            float(nodes[v].px), float(nodes[v].pz));
                        const float mountain_penalty = (!nodes[u].is_mountain && nodes[v].is_mountain)
                            ? 0.45f : 0.0f;
                        const float score = slope + meander_bias + mountain_penalty;
                        if (score < best_score) {
                            best_score = score;
                            best = v;
                        }
                    }
                }
            };

            consider_ring(1);
            if (best < 0) consider_ring(2);
            if (best < 0 && nodes[u].flood_parent >= 0 && is_strictly_lower(nodes[u].flood_parent, u)) {
                best = nodes[u].flood_parent;
            }
            nodes[u].downstream = best;
        }
    }

    // 4. Topological sort (highest -> lowest) to accumulate 2D drainage flow.
    std::vector<int> order(NODE_COUNT);
    for (int i = 0; i < NODE_COUNT; ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        if (nodes[a].resolved_h != nodes[b].resolved_h) return nodes[a].resolved_h > nodes[b].resolved_h;
        return nodes[a].tie > nodes[b].tie;
    });

    for (int u : order) {
        const int v = nodes[u].downstream;
        if (v >= 0) nodes[v].flow += nodes[u].flow;
    }

    auto flow_threshold = [&](int idx) {
        return nodes[idx].is_mountain ? MOUNTAIN_FLOW_THRESHOLD : FLOW_THRESHOLD;
    };

    std::vector<uint8_t> has_active_upstream(NODE_COUNT, 0);
    for (int u = 0; u < NODE_COUNT; ++u) {
        const int v = nodes[u].downstream;
        if (v >= 0 && !nodes[u].is_ocean && nodes[u].flow >= flow_threshold(u)) {
            has_active_upstream[v] = 1;
        }
    }

    // 5. Reverse topological pass (lowest -> highest) for monotonic water elevation,
    // always kept strictly below the local terrain surface.
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        const int u = *it;
        const int v = nodes[u].downstream;
        if (nodes[u].is_ocean || v < 0) {
            nodes[u].water_y = std::min(float(nodes[u].center_h), float(settings_.water_level));
        } else {
            const float local_cap = std::max(float(settings_.water_level), float(nodes[u].center_h) - 2.0f);
            const float local_target = std::min(float(nodes[u].center_h), nodes[u].macro_h) - 2.5f;
            const float desired = std::max(nodes[v].water_y,
                                           std::max(float(settings_.water_level), local_target));
            nodes[u].water_y = std::min(desired, local_cap);
        }
    }

    // 6. Emit organic meandering 2D river curves with tapered headwaters and wide cross-river width variation.
    auto path = std::make_shared<std::vector<RiverPoint>>();
    for (int lz = PAD; lz < PAD + CELLS_PER_REGION; ++lz) {
        for (int lx = PAD; lx < PAD + CELLS_PER_REGION; ++lx) {
            const int u = node_idx(lx, lz);
            const int v = nodes[u].downstream;
            const float thresh_u = flow_threshold(u);
            if (v < 0 || nodes[u].is_ocean || nodes[u].flow < thresh_u) continue;

            const auto& nu = nodes[u];
            const auto& nv = nodes[v];
            const bool is_headwater = (has_active_upstream[u] == 0);

            auto node_width_scale = [&](const HydroNode& n) {
                const float c_noise = settings_.river_noise.get_noise_2d(
                    float(n.px) * 0.25f + 500.0f, float(n.pz) * 0.25f - 500.0f);
                return std::clamp(1.05f + c_noise * 0.45f, 0.60f, 1.55f);
            };
            auto flow_width = [&](float f, const HydroNode& n) {
                const float excess = std::max(0.0f, f - FLOW_THRESHOLD);
                const float base_w = 1.8f + 2.85f * std::pow(excess, 0.62f);
                return std::clamp(base_w * node_width_scale(n), 1.3f, 24.0f);
            };
            auto flow_depth = [&](float f) {
                const float excess = std::max(0.0f, f - FLOW_THRESHOLD);
                return std::clamp(1.2f + 0.58f * std::pow(excess, 0.50f), 1.2f, 4.8f);
            };

            const float w_u = is_headwater ? 1.15f : flow_width(nu.flow, nu);
            const float w_v = flow_width(nv.flow, nv);
            const float d_u = is_headwater ? 1.0f : flow_depth(nu.flow);
            const float d_v = flow_depth(nv.flow);

            const float dx = float(nv.px - nu.px);
            const float dz = float(nv.pz - nu.pz);
            const float seg_len = std::max(1.0f, std::sqrt(dx * dx + dz * dz));
            const float nx = -dz / seg_len;
            const float nz = dx / seg_len;

            const uint64_t eh = leaf_hash(static_cast<uint64_t>(settings_.world_seed) ^ 0x4D45414E44ULL,
                                          nu.px ^ nv.px, 0, nu.pz ^ nv.pz);
            const float amp1 = (float(eh & 0xffffu) / 65535.0f - 0.5f) * 0.42f * seg_len;
            const float amp2 = (float((eh >> 16) & 0xffffu) / 65535.0f - 0.5f) * 0.28f * seg_len;

            const int steps = std::max(10, int(std::ceil(seg_len / 2.5f)));
            constexpr float PI = 3.14159265358979323846f;
            for (int s = 0; s <= steps; ++s) {
                const float t = float(s) / float(steps);
                const float base_x = lerpf(float(nu.px), float(nv.px), t);
                const float base_z = lerpf(float(nu.pz), float(nv.pz), t);

                // Smooth S-bend + bow + continuous noise lateral displacement that vanishes at endpoints
                const float env = std::sin(PI * t);
                const float n_lat = settings_.river_noise.get_noise_2d(base_x * 1.4f, base_z * 1.4f);
                const float lat = env * (amp1 + amp2 * std::cos(PI * t) + n_lat * 14.0f);

                const float px_f = base_x + nx * lat;
                const float pz_f = base_z + nz * lat;

                // Organic width variation along the channel (pools and narrows),
                // with a gentle taper at headwater tips
                const float w_noise = settings_.river_noise.get_noise_2d(px_f * 1.9f + 137.0f, pz_f * 1.9f - 91.0f);
                const float w_mod = std::clamp(1.0f + w_noise * 0.42f, 0.58f, 1.48f);
                const float w_blend = is_headwater ? smooth01(t) : t;
                const float w_t = std::max(1.0f, lerpf(w_u, w_v, w_blend) * lerpf(is_headwater ? 0.85f : w_mod, w_mod, w_blend));
                const float d_t = lerpf(d_u, d_v, w_blend) * std::clamp(1.0f + w_noise * 0.18f, 0.80f, 1.25f);
                const float b_t = w_t + 6.5f + w_t * 0.80f;

                path->push_back({
                    static_cast<int32_t>(std::round(px_f)),
                    static_cast<int32_t>(std::round(pz_f)),
                    lerpf(nu.water_y, nv.water_y, t),
                    w_t,
                    d_t,
                    b_t
                });
            }
        }
    }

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

WorldGenerator::RiverStamp WorldGenerator::evaluate_river_at(int32_t wx, int32_t wz, int32_t orig_y) const {
    constexpr int REGION = 512;
    constexpr int MARGIN = 64;
    auto floor_region = [](int32_t v) {
        int32_t q = v / REGION;
        if (v < 0 && v % REGION != 0) --q;
        return q;
    };
    RiverStamp stamp;
    const int32_t center_rx = floor_region(wx);
    const int32_t center_rz = floor_region(wz);
    const int32_t max_allowed_wy = (orig_y > settings_.water_level)
        ? std::max(settings_.water_level, orig_y - 2)
        : settings_.water_level;

    for (int drx = -1; drx <= 1; ++drx) {
        for (int drz = -1; drz <= 1; ++drz) {
            const auto path = get_river_path(center_rx + drx, center_rz + drz);
            for (const auto& point : *path) {
                if (point.x < wx - MARGIN || point.x > wx + MARGIN ||
                    point.z < wz - MARGIN || point.z > wz + MARGIN) continue;
                const float dx = float(wx - point.x);
                const float dz = float(wz - point.z);
                const float dist_sq = dx * dx + dz * dz;
                if (dist_sq > point.bank_width * point.bank_width) continue;
                const float dist = std::sqrt(dist_sq);
                const int32_t wy_i = std::min(int32_t(std::round(point.water_y)), max_allowed_wy);

                if (dist <= point.width) {
                    const float norm_d = dist / std::max(point.width, 0.5f);
                    const float u_profile = 1.0f - 0.72f * norm_d * norm_d;
                    const int32_t bed_i = wy_i - std::max(1, int32_t(std::round(point.depth * u_profile)));
                    if (!stamp.in_channel || dist < stamp.channel_dist) {
                        stamp.in_channel = true;
                        stamp.channel_dist = dist;
                        stamp.width = point.width;
                        stamp.water_y = wy_i;
                        stamp.bed_y = bed_i;
                    }
                } else if (!stamp.in_channel) {
                    const float span = std::max(1.0f, point.bank_width - point.width);
                    const float bank_t = std::clamp((dist - point.width) / span, 0.0f, 1.0f);
                    if (!stamp.has_bank || bank_t < stamp.bank_t) {
                        stamp.has_bank = true;
                        stamp.bank_t = bank_t;
                        stamp.water_y = wy_i;
                        const float blend = smooth01(bank_t);
                        const float target_y = lerpf(float(wy_i + 1), float(orig_y), blend);
                        stamp.fitted_surface_y = (orig_y > wy_i)
                            ? std::clamp(int32_t(std::round(target_y)), wy_i + 1, orig_y)
                            : orig_y;
                    }
                }
            }
        }
    }
    return stamp;
}

void WorldGenerator::gather_river_stamps(
    int32_t ox, int32_t oz,
    const std::vector<ColumnGenerationData>& columns,
    std::array<RiverStamp, Chunk::SIZE_X * Chunk::SIZE_Z>& out) const {
    constexpr int REGION = 512;
    constexpr int MARGIN = 64;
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
                if (point.x < ox - MARGIN || point.x >= ox + Chunk::SIZE_X + MARGIN ||
                    point.z < oz - MARGIN || point.z >= oz + Chunk::SIZE_Z + MARGIN) continue;
                const int min_x = std::max(0, int(std::floor(float(point.x) - point.bank_width)) - ox);
                const int max_x = std::min(Chunk::MAX_X, int(std::ceil(float(point.x) + point.bank_width)) - ox);
                const int min_z = std::max(0, int(std::floor(float(point.z) - point.bank_width)) - oz);
                const int max_z = std::min(Chunk::MAX_Z, int(std::ceil(float(point.z) + point.bank_width)) - oz);
                for (int lz = min_z; lz <= max_z; ++lz) {
                    for (int lx = min_x; lx <= max_x; ++lx) {
                        const float dx = float(ox + lx - point.x);
                        const float dz = float(oz + lz - point.z);
                        const float dist_sq = dx * dx + dz * dz;
                        if (dist_sq > point.bank_width * point.bank_width) continue;
                        const float dist = std::sqrt(dist_sq);
                        auto& stamp = out[lz * Chunk::SIZE_X + lx];

                        const int32_t orig_y = columns[lz * Chunk::SIZE_X + lx].surface_height;
                        const int32_t max_allowed_wy = (orig_y > settings_.water_level)
                            ? std::max(settings_.water_level, orig_y - 2)
                            : settings_.water_level;
                        const int32_t wy_i = std::min(int32_t(std::round(point.water_y)), max_allowed_wy);

                        if (dist <= point.width) {
                            const float norm_d = dist / std::max(point.width, 0.5f);
                            const float u_profile = 1.0f - 0.72f * norm_d * norm_d;
                            const int32_t bed_i = wy_i - std::max(1, int32_t(std::round(point.depth * u_profile)));
                            if (!stamp.in_channel || dist < stamp.channel_dist) {
                                stamp.in_channel = true;
                                stamp.channel_dist = dist;
                                stamp.width = point.width;
                                stamp.water_y = wy_i;
                                stamp.bed_y = bed_i;
                            }
                        } else if (!stamp.in_channel) {
                            const float span = std::max(1.0f, point.bank_width - point.width);
                            const float bank_t = std::clamp((dist - point.width) / span, 0.0f, 1.0f);
                            if (!stamp.has_bank || bank_t < stamp.bank_t) {
                                stamp.has_bank = true;
                                stamp.bank_t = bank_t;
                                stamp.water_y = wy_i;
                                const float blend = smooth01(bank_t);
                                const float target_y = lerpf(float(wy_i + 1), float(orig_y), blend);
                                stamp.fitted_surface_y = (orig_y > wy_i)
                                    ? std::clamp(int32_t(std::round(target_y)), wy_i + 1, orig_y)
                                    : orig_y;
                            }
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
    if (!settings_.biome_registry || !settings_.biome_registry->preview_linear_climate) {
        gather_river_stamps(ox, oz, *columns, river_stamps);
    }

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
    bool any_caves_enabled = false;
    for (int i = 0; i < Chunk::SIZE_X * Chunk::SIZE_Z; ++i) {
        const auto& col_i = (*columns)[i];
        const CaveProfile& prof = col_i.definition ? col_i.definition->caves : CaveProfile{};
        if (prof.enabled && prof.density > 0.001f) {
            any_caves_enabled = true;
            break;
        }
    }
    if (oy <= max_surface_y && any_caves_enabled) {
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

    // 6. Hydrology layer. Rivers and their natural valley banks are applied
    // after terrain, caves and ores so channels remain continuous and banks
    // blend smoothly with the surrounding terrain before vegetation and trees.
    for (int z = 0; z < Chunk::SIZE_Z; ++z) {
        for (int x = 0; x < Chunk::SIZE_X; ++x) {
            const auto& river = river_stamps[z * Chunk::SIZE_X + x];
            if (!river.in_channel && !river.has_bank) continue;

            const auto& c = col(x, z);
            const float sand_patch = voxel::transition_patch(settings_.world_seed ^ 0x5A4D, ox + x, oz + z);
            if (river.in_channel) {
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
                    const voxel::Block bed_block = (sand_patch > 0.58f)
                        ? voxel::make_block(voxel::block_ids::sand)
                        : c.subsurface_block;
                    chunk->set_block(x, bed_local, z, bed_block);
                }
            } else {
                const int32_t orig_y = c.surface_height;
                const int32_t fit_y = river.fitted_surface_y;
                const voxel::Block shore_block = (fit_y <= river.water_y + 1 && sand_patch > 0.68f)
                    ? voxel::make_block(voxel::block_ids::sand)
                    : c.surface_block;

                if (fit_y < orig_y) {
                    for (int y = 0; y < Chunk::SIZE_Y; ++y) {
                        const int wy = oy + y;
                        if (wy <= WORLD_BEDROCK_Y) continue;
                        if (wy > fit_y) {
                            chunk->set_block(x, y, z, 0);
                        } else if (wy == fit_y) {
                            chunk->set_block(x, y, z, shore_block);
                        } else if (wy >= fit_y - 3 && voxel::is_air(chunk->get_block(x, y, z))) {
                            chunk->set_block(x, y, z, c.subsurface_block);
                        }
                    }
                } else if (fit_y <= river.water_y + 1 && sand_patch > 0.68f) {
                    const int ly = fit_y - oy;
                    if (ly >= 0 && ly < Chunk::SIZE_Y && !voxel::is_air(chunk->get_block(x, ly, z))) {
                        chunk->set_block(x, ly, z, shore_block);
                    }
                }
            }
        }
    }

    // 7. Surface vegetation
    for (int z = 0; z < Chunk::SIZE_Z; ++z) {
        for (int x = 0; x < Chunk::SIZE_X; ++x) {
            const auto& river = river_stamps[z * Chunk::SIZE_X + x];
            if (river.in_channel) continue;
            const auto& c = col(x, z);
            const int32_t effective_surface = river.has_bank ? river.fitted_surface_y : c.surface_height;
            if (!c.definition || effective_surface + 1 <= c.water_level) continue;
            if (river.has_bank && effective_surface <= river.water_y + 1) continue;
            const auto& p = c.definition->vegetation;
            if (p.coverage_max == 0 || c.climate_weight < p.climate_min ||
                (c.climate_weight >= p.climate_max && p.climate_max < 1.0f)) continue;
            if (c.transition_flora_scale < 0.999f) {
                const uint64_t keep_roll = leaf_hash(static_cast<uint64_t>(settings_.world_seed) ^ 0xF108A2ULL, ox + x, 0, oz + z) % 1000ULL;
                if (keep_roll >= static_cast<uint64_t>(std::clamp(c.transition_flora_scale, 0.0f, 1.0f) * 1000.0f)) {
                    continue;
                }
            }
            const auto plant = voxel::sample_surface_plant(p, settings_.world_seed, ox + x, oz + z);
            if (plant.block == voxel::block_ids::air) continue;
            const int ground = effective_surface - oy;
            if (!river.has_bank && ground >= 0 && ground < Chunk::SIZE_Y && chunk->get_block(x, ground, z) != c.surface_block) continue;
            for (int dy = 1; dy <= plant.height; ++dy) {
                const int y = ground + dy;
                if (y >= 0 && y < Chunk::SIZE_Y && voxel::is_air(chunk->get_block(x, y, z))) {
                    chunk->set_block(x, y, z, voxel::make_block(plant.block));
                }
            }
        }
    }

    // 8. Trees (runs after hydrology so river channels and fitted banks are respected)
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
                    const int32_t wx = cand.x, wz = cand.z;
                    const int32_t base_y = cand.base_y;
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

    chunk->compact();
    chunk->stage = ChunkStage::LOADED;
    return chunk;
}

} // namespace vox
