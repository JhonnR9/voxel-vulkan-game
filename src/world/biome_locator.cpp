#include "biome_locator.h"
#include "biome_rarity.h"
#include "terrain_transition.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

namespace vox {
namespace {

inline float smooth01(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline float lerpf(float a, float b, float t) {
    return a + (b - a) * t;
}

inline bool matches_range(float t, float lo, float hi) {
    return t >= lo && (t < hi || (hi == 1.0f && t == 1.0f));
}

constexpr int CLIMATE_BINS = 256;
constexpr uint16_t INVALID_BIOME_ID = 0xffff;

// Computes which discrete climate bins in [0, 1] can produce `target` in `registry`.
std::array<uint8_t, CLIMATE_BINS> compute_active_climate_bins(
    const BiomeRegistry& registry, const BiomeDefinition& target) {
    std::array<uint8_t, CLIMATE_BINS> bins{};
    if (target.rarity <= 0 || target.kind == BiomeKind::RIVER) {
        return bins;
    }

    for (int i = 0; i < CLIMATE_BINS; ++i) {
        const float c = float(i) / float(CLIMATE_BINS - 1);
        if (target.kind == BiomeKind::LAND) {
            if (target.rarity <= 1) {
                if (registry.fallback_land(c).id == target.id) {
                    bins[i] = 1;
                }
            } else {
                if (matches_range(c, target.climate_min, target.climate_max)) {
                    const auto& fb = registry.fallback_land(c);
                    // Rare biome wins if its priority >= common fallback priority (or higher rarity on equal priority)
                    if (target.priority > fb.priority ||
                        (target.priority == fb.priority && target.rarity > fb.rarity)) {
                        bins[i] = 1;
                    }
                }
            }
        } else {
            // OCEAN or BEACH overlay
            if (matches_range(c, target.climate_min, target.climate_max)) {
                bool blocked_by_common = false;
                for (const auto& other : registry.biomes) {
                    if (other.id == target.id || other.kind != target.kind || other.rarity != 1) continue;
                    if (matches_range(c, other.climate_min, other.climate_max) &&
                        other.priority > target.priority) {
                        blocked_by_common = true;
                        break;
                    }
                }
                if (!blocked_by_common) {
                    bins[i] = 1;
                }
            }
        }
    }
    return bins;
}

std::array<uint8_t, CLIMATE_BINS> dilate_bins(
    const std::array<uint8_t, CLIMATE_BINS>& src, int radius) {
    std::array<uint8_t, CLIMATE_BINS> dst{};
    radius = std::max(0, radius);
    for (int i = 0; i < CLIMATE_BINS; ++i) {
        if (!src[i]) continue;
        const int lo = std::max(0, i - radius);
        const int hi = std::min(CLIMATE_BINS - 1, i + radius);
        for (int j = lo; j <= hi; ++j) {
            dst[j] = 1;
        }
    }
    return dst;
}

bool is_near_avoid_point(int32_t wx, int32_t wz, const std::vector<IVec2>& avoid, int32_t min_dist) {
    if (avoid.empty() || min_dist <= 0) return false;
    const int64_t min_sq = int64_t(min_dist) * int64_t(min_dist);
    for (const auto& p : avoid) {
        const int64_t dx = int64_t(wx) - int64_t(p.x);
        const int64_t dz = int64_t(wz) - int64_t(p.y);
        if (dx * dx + dz * dz < min_sq) return true;
    }
    return false;
}

} // namespace

void BiomeLocator::configure(int32_t seed, const std::shared_ptr<const BiomeRegistry>& reg) {
    settings_.configure(seed, reg);
}

void BiomeLocator::configure_from_settings(const TerrainSettings& settings) {
    settings_ = settings;
}

float BiomeLocator::climate_at(int32_t wx, int32_t wz) const {
    const BiomeRegistry& registry = settings_.biome_registry ? *settings_.biome_registry : *BiomeRegistry::defaults();
    const auto& w = registry.world;
    const float fx = static_cast<float>(wx);
    const float fz = static_cast<float>(wz);
    if (registry.preview_linear_climate) {
        const float wave = settings_.biome_noise.get_noise_2d(fx * 2.4f, fz * 2.4f) * 0.07f;
        return std::clamp(0.5f + fx / std::max(16.0f, registry.preview_linear_span) + wave, 0.0f, 1.0f);
    }
    return std::clamp((settings_.biome_noise.get_noise_2d(fx, fz) - w.climate_start) /
                          std::max(0.001f, w.climate_span),
                      0.0f, 1.0f);
}

BiomeAtPoint BiomeLocator::query_biome(const TerrainSettings& s, int32_t x, int32_t z) {
    const BiomeRegistry& registry = s.biome_registry ? *s.biome_registry : *BiomeRegistry::defaults();
    const auto& w = registry.world;
    BiomeAtPoint out;

    const float fx = static_cast<float>(x);
    const float fz = static_cast<float>(z);
    const float terrain = s.terrain_noise.get_noise_2d(fx, fz);
    const float mountain = s.mountain_noise.get_noise_2d(fx, fz);
    const float dune = s.dune_noise.get_noise_2d(fx, fz);

    if (registry.preview_linear_climate) {
        const float wave = s.biome_noise.get_noise_2d(fx * 2.4f, fz * 2.4f) * 0.07f;
        out.climate = std::clamp(0.5f + fx / std::max(16.0f, registry.preview_linear_span) + wave, 0.0f, 1.0f);
    } else {
        out.climate = std::clamp((s.biome_noise.get_noise_2d(fx, fz) - w.climate_start) /
                                     std::max(0.001f, w.climate_span),
                                 0.0f, 1.0f);
    }
    out.ocean_weight = s.ocean_noise.get_noise_2d(fx, fz) + terrain * 0.08f;

    // Detect pairwise climate border & matching transition rule before choosing surface biome
    const float probe_half = std::clamp(registry.max_transition_width * 0.65f, 0.05f, 0.24f);
    const float probe_lo = std::clamp(out.climate - probe_half, 0.0f, 1.0f);
    const float probe_hi = std::clamp(out.climate + probe_half, 0.0f, 1.0f);
    const auto& border_left = registry.land_at(probe_lo, s.world_seed, x, z);
    const auto& border_right = registry.land_at(probe_hi, s.world_seed, x, z);

    const BiomeTransitionRule* active_mat_rule = nullptr;
    const BiomeDefinition* border_a = nullptr;
    const BiomeDefinition* border_b = nullptr;
    float border_seam_c = out.climate;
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

    if (active_mat_rule) {
        const float patch_border = voxel::transition_patch_scaled(
            s.world_seed ^ 0x5452414ELL, x, z, active_mat_rule->border_patch_scale);
        out.material_climate = std::clamp(
            out.climate + (patch_border - 0.5f) * active_mat_rule->border_noise_amp, 0.0f, 1.0f);
    } else {
        out.material_climate = std::clamp(
            out.climate + (voxel::transition_patch(s.world_seed, x, z) - 0.5f) * 0.03f, 0.0f, 1.0f);
    }
    const auto& land = registry.land_at(out.material_climate, s.world_seed, x, z);
    out.land_biome_id = land.id;

    const BiomeDefinition* a = nullptr;
    const BiomeDefinition* b = nullptr;
    float raw_t = 0.0f, pair_span = 0.0f, blend = 0.0f;
    registry.relief_pair_info(out.climate, a, b, raw_t, pair_span, blend);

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
            shaped = std::min(shaped, p.plateau_cap);
        }
        return shaped * p.ridge_amplitude + p.height_bias;
    };

    const auto& fallback = registry.fallback_land(out.climate);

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

    const int32_t height_offset = static_cast<int32_t>(std::round(lerpf(ra, rb, blend)));
    const float height_scale = lerpf(sa, sb, blend);
    const float biome_base_height = lerpf(ba, bb, blend);
    const float biome_amplitude = lerpf(aa, ab, blend);
    const float ca = pa == 1.0f ? a->plateau_cap : lerpf(fallback.plateau_cap, a->plateau_cap, pa);
    const float cb = pb == 1.0f ? b->plateau_cap : lerpf(fallback.plateau_cap, b->plateau_cap, pb);
    const float cap = lerpf(ca, cb, blend);
    const float ridge_amp = lerpf(a->ridge_amplitude, b->ridge_amplitude, blend);

    constexpr float terrain_height_clamp = 0.72f;
    const float bounded_terrain = std::clamp(terrain, -terrain_height_clamp, terrain_height_clamp);
    float raw_height = biome_base_height + float(height_offset) +
                       bounded_terrain * biome_amplitude * height_scale +
                       transition_elev_delta;
    if (cap < 0.999f) {
        const float summit_limit = biome_base_height + ridge_amp * cap;
        if (raw_height > summit_limit) {
            constexpr float soft_span = 10.0f;
            const float excess = raw_height - summit_limit;
            raw_height = summit_limit + soft_span * (excess / (soft_span + excess));
        }
    }

    const BiomeDefinition* rare_biome = nullptr;
    const BiomeTransitionRule* rare_rule = nullptr;
    float rare_t_mat = 0.0f;
    if (!registry.transitions.empty()) {
        for (const auto& rb_cand : registry.biomes) {
            if (rb_cand.kind != BiomeKind::LAND || rb_cand.rarity <= 1) continue;
            if (!matches_range(out.climate, rb_cand.climate_min, rb_cand.climate_max)) continue;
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

    int32_t surface_height = static_cast<int32_t>(std::round(raw_height));

    const auto& coast_a = registry.land_at(std::clamp(out.climate - 0.10f, 0.0f, 1.0f), s.world_seed, x, z);
    const auto& coast_b = registry.land_at(std::clamp(out.climate + 0.10f, 0.0f, 1.0f), s.world_seed, x, z);
    const float coast_mix = smooth01((out.climate - coast_b.climate_min + 0.10f) / 0.20f);
    const float dry = lerpf(float(coast_a.dry_coast), float(coast_b.dry_coast), coast_mix);
    const float ocean = smooth01((lerpf(w.coast_start, w.dry_coast_start, dry) - out.ocean_weight) /
                                 std::max(0.001f, lerpf(w.coast_span, w.dry_coast_span, dry)));
    const float coast = voxel::coast_height(float(s.water_level + w.wet_coast_offset),
                                            float(s.water_level + w.dry_coast_offset), dry, ocean);
    surface_height = static_cast<int32_t>(std::round(lerpf(float(surface_height), coast, ocean)));

    const BiomeDefinition* chosen = &land;
    {
        const auto* o = registry.overlay_at(BiomeKind::OCEAN, out.material_climate, s.world_seed, x, z);
        const auto* beach = registry.overlay_at(BiomeKind::BEACH, out.material_climate, s.world_seed, x, z);
        if (o && surface_height <= s.water_level + o->selection_height_offset && ocean >= o->selection_influence) {
            chosen = o;
        }
        if (chosen == &land && !land.dry_coast && beach && ocean > beach->selection_influence) {
            const float patch = voxel::transition_patch(s.world_seed ^ 0x4245, x, z);
            const int beach_max_y = s.water_level + beach->selection_height_offset +
                                    (patch > 0.62f ? 1 : (patch < 0.28f ? -1 : 0));
            if (surface_height <= beach_max_y) {
                chosen = beach;
            }
        }
    }

    surface_height = std::clamp(surface_height, WORLD_BEDROCK_Y + 1,
                                WORLD_MAX_CHUNK_Y * Chunk::SIZE_Y + Chunk::MAX_Y);
    out.surface_height = surface_height;
    out.definition = chosen;
    out.biome_id = chosen->id;
    out.is_underwater = (surface_height <= s.water_level);

    if (chosen == &land) {
        if (rare_biome && rare_rule && rare_t_mat > 0.01f && rare_t_mat < 0.99f) {
            out.in_transition = true;
            out.transition_other_biome_id = (chosen->id == fallback.id) ? rare_biome->id : fallback.id;
        } else if (has_climate_border && border_a && border_b) {
            if (active_mat_rule) {
                out.in_transition = true;
                out.transition_other_biome_id = (chosen->id == border_a->id) ? border_b->id : border_a->id;
            } else if (std::abs(out.climate - border_seam_c) <= 0.04f) {
                out.in_transition = true;
                out.transition_other_biome_id = (chosen->id == border_a->id) ? border_b->id : border_a->id;
            }
        }
    }

    return out;
}

BiomeAtPoint BiomeLocator::query_biome(int32_t wx, int32_t wz) const {
    return query_biome(settings_, wx, wz);
}

uint16_t BiomeLocator::biome_id_at(int32_t wx, int32_t wz) const {
    return query_biome(settings_, wx, wz).biome_id;
}

const BiomeDefinition* BiomeLocator::biome_at(int32_t wx, int32_t wz) const {
    return query_biome(settings_, wx, wz).definition;
}

std::string BiomeLocator::biome_name_at(int32_t wx, int32_t wz) const {
    const auto* def = biome_at(wx, wz);
    return def ? def->name : "unknown";
}

bool BiomeLocator::can_biomes_meet(uint16_t biome_a_id, uint16_t biome_b_id) const {
    if (biome_a_id == biome_b_id) return false;
    const BiomeRegistry& reg = settings_.biome_registry ? *settings_.biome_registry : *BiomeRegistry::defaults();
    const auto* def_a = reg.find_biome_by_id(biome_a_id);
    const auto* def_b = reg.find_biome_by_id(biome_b_id);
    if (!def_a || !def_b) return false;
    if (def_a->rarity <= 0 || def_b->rarity <= 0) return false;
    if (def_a->kind == BiomeKind::RIVER || def_b->kind == BiomeKind::RIVER) return false;

    const auto bins_a = compute_active_climate_bins(reg, *def_a);
    const auto bins_b = compute_active_climate_bins(reg, *def_b);

    // Allow climate border adjacency plus organic border warp margin
    const float max_warp = std::max(0.035f, reg.max_transition_width * 0.65f);
    const int sep_bins = std::max(3, int(std::ceil(max_warp * float(CLIMATE_BINS - 1))));
    const auto near_a = dilate_bins(bins_a, sep_bins);

    for (int i = 0; i < CLIMATE_BINS; ++i) {
        if (near_a[i] && bins_b[i]) return true;
    }
    return false;
}

BiomeTransitionSpot BiomeLocator::find_transition(uint16_t biome_a_id, uint16_t biome_b_id,
                                                  const BiomeSearchOptions& options) const {
    BiomeTransitionSpot best;
    best.biome_a_id = biome_a_id;
    best.biome_b_id = biome_b_id;

    if (!can_biomes_meet(biome_a_id, biome_b_id)) {
        return best;
    }

    const BiomeRegistry& reg = settings_.biome_registry ? *settings_.biome_registry : *BiomeRegistry::defaults();
    const auto* def_a = reg.find_biome_by_id(biome_a_id);
    const auto* def_b = reg.find_biome_by_id(biome_b_id);
    if (!def_a || !def_b) return best;

    const bool both_land = (def_a->kind == BiomeKind::LAND && def_b->kind == BiomeKind::LAND);
    const auto bins_a = compute_active_climate_bins(reg, *def_a);
    const auto bins_b = compute_active_climate_bins(reg, *def_b);

    int32_t full_samples = 0;

    // Evaluates a crossing between a point in biome_a and a point in biome_b:
    // 1. Binary-searches along the segment to pinpoint the exact transition seam (1-block precision).
    // 2. Scores a 5x5 local patch around the seam for balance, dry land, and orientation normal.
    auto evaluate_crossing = [&](int32_t ax, int32_t az, int32_t bx, int32_t bz) {
        // Binary search to locate exact seam center
        for (int it = 0; it < 6; ++it) {
            const int32_t mx = ax + (bx - ax) / 2;
            const int32_t mz = az + (bz - az) / 2;
            if ((mx == ax && mz == az) || (mx == bx && mz == bz)) break;
            const auto mid = query_biome(settings_, mx, mz);
            ++full_samples;
            if (mid.biome_id == biome_a_id) {
                ax = mx;
                az = mz;
            } else if (mid.biome_id == biome_b_id) {
                bx = mx;
                bz = mz;
            } else {
                break;
            }
        }

        const int32_t seam_x = ax + (bx - ax) / 2;
        const int32_t seam_z = az + (bz - az) / 2;
        if (is_near_avoid_point(seam_x, seam_z, options.avoid_points, options.min_avoid_distance)) {
            return;
        }

        const int32_t eval_r = std::max(16, options.eval_radius);
        const int32_t eval_step = std::max(8, eval_r / 2);
        int cnt_a = 0, cnt_b = 0, cnt_dry = 0;
        double sum_ax = 0.0, sum_az = 0.0;
        double sum_bx = 0.0, sum_bz = 0.0;
        int32_t center_y = settings_.terrain_base_height;

        for (int dz = -2; dz <= 2; ++dz) {
            for (int dx = -2; dx <= 2; ++dx) {
                const int32_t px = seam_x + dx * eval_step;
                const int32_t pz = seam_z + dz * eval_step;
                const auto sample = query_biome(settings_, px, pz);
                ++full_samples;
                if (dx == 0 && dz == 0) center_y = sample.surface_height;
                if (!sample.is_underwater) ++cnt_dry;
                if (sample.biome_id == biome_a_id) {
                    ++cnt_a;
                    sum_ax += double(px);
                    sum_az += double(pz);
                } else if (sample.biome_id == biome_b_id) {
                    ++cnt_b;
                    sum_bx += double(px);
                    sum_bz += double(pz);
                }
            }
        }

        // Require meaningful presence of both biomes in the preview slice
        if (cnt_a < 2 || cnt_b < 2) return;

        const float cov_a = float(cnt_a) / 25.0f;
        const float cov_b = float(cnt_b) / 25.0f;
        const float dry_r = float(cnt_dry) / 25.0f;
        const float min_cov = std::min(cov_a, cov_b);
        const float pair_cov = cov_a + cov_b;

        float score = min_cov * 2.4f + pair_cov * 0.70f;
        if (both_land) {
            score += dry_r * 0.55f;
            if (dry_r < 0.40f) score *= 0.45f;
        }
        const float dist = std::hypot(float(seam_x - options.origin_x), float(seam_z - options.origin_z));
        score -= std::min(0.22f, dist / 24000.0f);

        if (!best.found || score > best.quality_score) {
            double vx = (sum_bx / double(cnt_b)) - (sum_ax / double(cnt_a));
            double vz = (sum_bz / double(cnt_b)) - (sum_az / double(cnt_a));
            double vlen = std::hypot(vx, vz);
            if (vlen < 1e-3) {
                vx = double(bx - ax);
                vz = double(bz - az);
                vlen = std::hypot(vx, vz);
            }
            if (vlen < 1e-3) {
                vx = 1.0;
                vz = 0.0;
                vlen = 1.0;
            }

            best.found = true;
            best.x = seam_x;
            best.z = seam_z;
            best.surface_y = center_y;
            best.dir_a_to_b_x = float(vx / vlen);
            best.dir_a_to_b_z = float(vz / vlen);
            best.coverage_a = cov_a;
            best.coverage_b = cov_b;
            best.dry_ratio = dry_r;
            best.quality_score = score;
        }
    };

    auto is_high_quality = [&](const BiomeTransitionSpot& s) {
        if (!s.found) return false;
        const float min_cov = std::min(s.coverage_a, s.coverage_b);
        if (min_cov < 0.24f || (s.coverage_a + s.coverage_b) < 0.68f) return false;
        if (both_land && s.dry_ratio < 0.70f) return false;
        return true;
    };

    auto run_grid_pass = [&](int32_t step, int32_t start_ring, int32_t end_ring) {
        if (step <= 0 || end_ring < start_ring) return;

        // Build climate pre-filter mask for this grid spacing so distant climates are skipped in 1 noise call
        const float step_clim_span = std::clamp(reg.world.climate.frequency * float(step) * 4.5f, 0.08f, 0.35f) + 0.06f;
        const int dilate_r = int(std::ceil(step_clim_span * float(CLIMATE_BINS - 1)));
        const auto near_a = dilate_bins(bins_a, dilate_r);
        const auto near_b = dilate_bins(bins_b, dilate_r);

        std::array<uint8_t, CLIMATE_BINS> cand_mask{};
        for (int i = 0; i < CLIMATE_BINS; ++i) {
            cand_mask[i] = (near_a[i] && near_b[i]) ? 1 : 0;
        }

        std::unordered_map<uint64_t, uint16_t> grid_cache;
        grid_cache.reserve(size_t(std::min<int64_t>(16384, int64_t(end_ring + 1) * int64_t(end_ring + 1) * 4)));

        int rings_after_good = -1;

        auto visit_cell = [&](int32_t gx, int32_t gz) {
            if (full_samples >= options.max_full_samples) return;
            const uint64_t key = pack_grid_key(gx, gz);
            if (grid_cache.find(key) != grid_cache.end()) return;

            const int32_t wx = options.origin_x + gx * step;
            const int32_t wz = options.origin_z + gz * step;

            // Fast 1-noise-call climate pre-filter
            const float c = climate_at(wx, wz);
            const int bin = std::clamp(int(c * float(CLIMATE_BINS - 1)), 0, CLIMATE_BINS - 1);
            if (!cand_mask[bin]) {
                grid_cache.emplace(key, INVALID_BIOME_ID);
                return;
            }

            const auto sample = query_biome(settings_, wx, wz);
            ++full_samples;
            const uint16_t bid = sample.biome_id;
            grid_cache.emplace(key, bid);

            if (bid != biome_a_id && bid != biome_b_id) return;
            const uint16_t other = (bid == biome_a_id) ? biome_b_id : biome_a_id;

            bool crossed = false;
            for (int dz = -1; dz <= 1; ++dz) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dz == 0) continue;
                    auto it = grid_cache.find(pack_grid_key(gx + dx, gz + dz));
                    if (it == grid_cache.end() || it->second != other) continue;
                    const int32_t nwx = options.origin_x + (gx + dx) * step;
                    const int32_t nwz = options.origin_z + (gz + dz) * step;
                    if (bid == biome_a_id) {
                        evaluate_crossing(wx, wz, nwx, nwz);
                    } else {
                        evaluate_crossing(nwx, nwz, wx, wz);
                    }
                    crossed = true;
                }
            }

            // Catch thin biome bands where this point already sits on the transition seam
            if (!crossed && sample.in_transition && sample.transition_other_biome_id == other) {
                const int32_t probe_d = std::max(8, step / 2);
                const int32_t dirs[4][2] = {{probe_d, 0}, {-probe_d, 0}, {0, probe_d}, {0, -probe_d}};
                for (const auto& d : dirs) {
                    const auto nb = query_biome(settings_, wx + d[0], wz + d[1]);
                    ++full_samples;
                    if (nb.biome_id == other) {
                        if (bid == biome_a_id) {
                            evaluate_crossing(wx, wz, wx + d[0], wz + d[1]);
                        } else {
                            evaluate_crossing(wx + d[0], wz + d[1], wx, wz);
                        }
                        break;
                    }
                }
            }
        };

        for (int32_t ring = start_ring; ring <= end_ring; ++ring) {
            if (full_samples >= options.max_full_samples) break;
            if (ring == 0) {
                visit_cell(0, 0);
            } else {
                for (int32_t i = -ring; i <= ring; ++i) {
                    visit_cell(i, -ring);
                    visit_cell(i, ring);
                }
                for (int32_t i = -ring + 1; i <= ring - 1; ++i) {
                    visit_cell(-ring, i);
                    visit_cell(ring, i);
                }
            }

            if (is_high_quality(best)) {
                if (rings_after_good < 0) rings_after_good = 0;
                else ++rings_after_good;
                // Check 2 more rings to pick the cleanest spot nearby, then stop early
                if (rings_after_good >= 2) break;
            }
        }
    };

    const int32_t fine_step = std::max(8, options.fine_step);
    const int32_t coarse_step = std::max(fine_step, options.coarse_step);
    const int32_t fine_max_dist = std::min(options.max_radius, 1800);
    const int32_t fine_rings = fine_max_dist / fine_step;

    // Pass 1: Fine local-to-medium search
    run_grid_pass(fine_step, 0, fine_rings);

    // Pass 2: Wider coarse search if no high-quality transition was found yet
    if (!is_high_quality(best) && options.max_radius > fine_max_dist &&
        full_samples < options.max_full_samples) {
        const int32_t coarse_start = std::max(1, (fine_max_dist / coarse_step) - 1);
        const int32_t coarse_end = options.max_radius / coarse_step;
        run_grid_pass(coarse_step, coarse_start, coarse_end);
    }

    best.samples_checked = full_samples;
    return best;
}

BiomeSpot BiomeLocator::find_biome(uint16_t biome_id, const BiomeSearchOptions& options) const {
    BiomeSpot best;
    best.biome_id = biome_id;

    const BiomeRegistry& reg = settings_.biome_registry ? *settings_.biome_registry : *BiomeRegistry::defaults();
    const auto* def = reg.find_biome_by_id(biome_id);
    if (!def || def->rarity <= 0 || def->kind == BiomeKind::RIVER) {
        return best;
    }

    const auto bins = compute_active_climate_bins(reg, *def);
    const auto cand_mask = dilate_bins(bins, 6);
    int32_t full_samples = 0;

    auto evaluate_spot = [&](int32_t wx, int32_t wz, int32_t center_y) {
        if (is_near_avoid_point(wx, wz, options.avoid_points, options.min_avoid_distance)) {
            return;
        }
        int matches = 0;
        const int32_t patch_step = std::max(12, options.eval_radius / 2);
        for (int dz = -1; dz <= 1; ++dz) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (dx == 0 && dz == 0) {
                    ++matches;
                    continue;
                }
                if (query_biome(settings_, wx + dx * patch_step, wz + dz * patch_step).biome_id == biome_id) {
                    ++matches;
                }
                ++full_samples;
            }
        }
        const float cov = float(matches) / 9.0f;
        if (!best.found || cov > best.coverage) {
            best.found = true;
            best.x = wx;
            best.z = wz;
            best.surface_y = center_y;
            best.coverage = cov;
        }
    };

    const int32_t step = std::max(16, options.fine_step);
    const int32_t max_rings = std::max(1, options.max_radius / step);

    auto probe_cell = [&](int32_t gx, int32_t gz) {
        if (full_samples >= options.max_full_samples) return;
        const int32_t wx = options.origin_x + gx * step;
        const int32_t wz = options.origin_z + gz * step;
        const float c = climate_at(wx, wz);
        const int bin = std::clamp(int(c * float(CLIMATE_BINS - 1)), 0, CLIMATE_BINS - 1);
        if (!cand_mask[bin]) return;

        const auto sample = query_biome(settings_, wx, wz);
        ++full_samples;
        if (sample.biome_id == biome_id) {
            evaluate_spot(wx, wz, sample.surface_height);
        }
    };

    for (int32_t ring = 0; ring <= max_rings; ++ring) {
        if (full_samples >= options.max_full_samples) break;
        if (ring == 0) {
            probe_cell(0, 0);
        } else {
            for (int32_t i = -ring; i <= ring; ++i) {
                probe_cell(i, -ring);
                probe_cell(i, ring);
            }
            for (int32_t i = -ring + 1; i <= ring - 1; ++i) {
                probe_cell(-ring, i);
                probe_cell(ring, i);
            }
        }
        if (best.found && best.coverage >= 0.77f) break;
    }

    best.samples_checked = full_samples;
    return best;
}

} // namespace vox
