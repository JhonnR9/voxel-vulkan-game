#ifndef CAVE_TUNNELS_H
#define CAVE_TUNNELS_H

#include "../core/noise.h"
#include "biome_registry.h"
#include "chunk.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace vox {

struct CaveSample {
    float cheese = 0.0f;
    float spaghetti_a = 0.0f;
    float spaghetti_b = 0.0f;
    float noodle_a = 0.0f;
    float noodle_b = 0.0f;
    float pillar = 0.0f;
    float lush = 0.0f;
    float aquifer = 0.0f;
    float region = 0.0f;
};

class CaveNoiseGenerator {
public:
    void configure(int32_t seed) {
        auto setup = [seed](FastNoise& n, int off, float freq, int octaves, float gain) {
            n.set_noise_type(FastNoise::NoiseType::Simplex);
            n.set_seed(seed + off);
            n.set_frequency(freq);
            n.set_fractal_octaves(octaves);
            n.set_fractal_lacunarity(2.0f);
            n.set_fractal_gain(gain);
        };

        setup(cheese_,      701, 0.015f, 3, 0.45f);
        setup(spaghetti_a_, 702, 0.023f, 2, 0.45f);
        setup(spaghetti_b_, 703, 0.023f, 2, 0.45f);
        setup(noodle_a_,    704, 0.042f, 2, 0.45f);
        setup(noodle_b_,    705, 0.042f, 2, 0.45f);
        setup(pillar_,      706, 0.048f, 2, 0.40f);
        setup(lush_,        707, 0.018f, 2, 0.45f);
        setup(aquifer_,     708, 0.011f, 2, 0.45f);
        setup(region_,      709, 0.008f, 1, 0.50f);
    }

    CaveSample sample_point(float wx, float wy, float wz) const {
        CaveSample s;
        s.cheese      = cheese_.get_noise_3d(wx, wy * 1.35f, wz);
        s.spaghetti_a = spaghetti_a_.get_noise_3d(wx, wy * 1.15f, wz);
        s.spaghetti_b = spaghetti_b_.get_noise_3d(wx, wy * 1.15f, wz);
        s.noodle_a    = noodle_a_.get_noise_3d(wx, wy * 1.10f, wz);
        s.noodle_b    = noodle_b_.get_noise_3d(wx, wy * 1.10f, wz);
        s.pillar      = pillar_.get_noise_3d(wx, wy * 0.45f, wz);
        s.lush        = lush_.get_noise_3d(wx, wy * 0.85f, wz);
        s.aquifer     = aquifer_.get_noise_3d(wx, wy * 0.35f, wz);
        s.region      = region_.get_noise_3d(wx, wy * 0.55f, wz);
        return s;
    }

    // Coarse 4x4x4 grid over a 16x128x16 chunk: (5 x 33 x 5) = 825 points max.
    static constexpr int STEP = 4;
    static constexpr int NX = Chunk::SIZE_X / STEP + 1; // 5
    static constexpr int NY = Chunk::SIZE_Y / STEP + 1; // 33
    static constexpr int NZ = Chunk::SIZE_Z / STEP + 1; // 5

    static int grid_index(int gx, int gy, int gz) {
        return gx + NX * (gz + NZ * gy);
    }

    static CaveSample trilinear(const std::array<CaveSample, NX * NY * NZ>& grid,
                                int cx, int cy, int cz, float tx, float ty, float tz) {
        const CaveSample& c000 = grid[grid_index(cx,     cy,     cz    )];
        const CaveSample& c100 = grid[grid_index(cx + 1, cy,     cz    )];
        const CaveSample& c010 = grid[grid_index(cx,     cy + 1, cz    )];
        const CaveSample& c110 = grid[grid_index(cx + 1, cy + 1, cz    )];
        const CaveSample& c001 = grid[grid_index(cx,     cy,     cz + 1)];
        const CaveSample& c101 = grid[grid_index(cx + 1, cy,     cz + 1)];
        const CaveSample& c011 = grid[grid_index(cx,     cy + 1, cz + 1)];
        const CaveSample& c111 = grid[grid_index(cx + 1, cy + 1, cz + 1)];

        auto interp = [&](auto member) -> float {
            const float x00 = c000.*member + (c100.*member - c000.*member) * tx;
            const float x10 = c010.*member + (c110.*member - c010.*member) * tx;
            const float x01 = c001.*member + (c101.*member - c001.*member) * tx;
            const float x11 = c011.*member + (c111.*member - c011.*member) * tx;
            const float y0 = x00 + (x10 - x00) * ty;
            const float y1 = x01 + (x11 - x01) * ty;
            return y0 + (y1 - y0) * tz;
        };

        CaveSample out;
        out.cheese      = interp(&CaveSample::cheese);
        out.spaghetti_a = interp(&CaveSample::spaghetti_a);
        out.spaghetti_b = interp(&CaveSample::spaghetti_b);
        out.noodle_a    = interp(&CaveSample::noodle_a);
        out.noodle_b    = interp(&CaveSample::noodle_b);
        out.pillar      = interp(&CaveSample::pillar);
        out.lush        = interp(&CaveSample::lush);
        out.aquifer     = interp(&CaveSample::aquifer);
        out.region      = interp(&CaveSample::region);
        return out;
    }

    static bool should_carve(const CaveSample& s, int32_t wy, int32_t surface_height, int32_t water_level,
                             const CaveProfile& profile) {
        if (!profile.enabled || profile.density <= 0.001f) return false;

        const int32_t min_allowed_y = std::max(WORLD_BEDROCK_Y + 4, profile.min_y);
        if (wy <= min_allowed_y || wy > profile.max_y) return false;

        const int32_t depth = surface_height - wy;
        if (depth < 0) return false;

        // Protect oceans, rivers, and wet shorelines from draining into caves.
        const bool near_water = surface_height <= water_level + 2;
        if ((!profile.allow_surface_openings || near_water) && depth < profile.min_depth) return false;
        if (depth < 2) {
            if (near_water || surface_height < water_level + 4) return false;
        }

        const float density = std::clamp(profile.density, 0.0f, 3.0f);
        const float conn = std::clamp(profile.connectivity, 0.0f, 1.0f);

        // When density < 1.0, use a low-frequency 3D region mask so caves become
        // genuinely rare full-size pockets instead of unwalkably thin slivers.
        if (density < 0.999f) {
            const float region_cut = 0.72f - density * 1.72f; // 0.0 -> 0.72, 1.0 -> -1.0
            if (s.region < region_cut) return false;
        }

        // Smooth fade near bedrock (WORLD_BEDROCK_Y + 4 .. +12)
        float bedrock_fade = 1.0f;
        if (wy < WORLD_BEDROCK_Y + 12) {
            bedrock_fade = std::clamp(float(wy - (WORLD_BEDROCK_Y + 4)) / 8.0f, 0.0f, 1.0f);
        }

        // Connectivity scaling (calibrated so connectivity == 0.35 reproduces 1.0x default)
        const float spag_conn = (conn <= 0.35f)
            ? (0.25f + (conn / 0.35f) * 0.75f)
            : (1.0f + ((conn - 0.35f) / 0.65f) * 1.8f);
        const float noodle_conn = (conn <= 0.35f)
            ? (0.15f + (conn / 0.35f) * 0.85f)
            : (1.0f + ((conn - 0.35f) / 0.65f) * 2.2f);
        const float dens_adj = (density > 1.0f) ? (1.0f + (density - 1.0f) * 0.7f) : 1.0f;

        // 1. Cheese caves: spaced-out caverns deeper underground, fading out near surface.
        float cheese_thresh = profile.cheese_threshold;
        if (density > 1.0f) {
            cheese_thresh -= (density - 1.0f) * 0.14f;
        } else if (density < 0.5f) {
            cheese_thresh += (0.5f - density) * 0.25f;
        }
        if (wy < -32) {
            const float deep_t = std::clamp(float(-32 - wy) / 64.0f, 0.0f, 1.0f);
            cheese_thresh -= deep_t * 0.05f;
        }
        if (depth < 16) {
            const float surf_t = std::clamp(float(depth) / 16.0f, 0.0f, 1.0f);
            cheese_thresh += (1.0f - surf_t) * 0.65f;
        }
        cheese_thresh += (1.0f - bedrock_fade) * 0.65f;

        const bool in_cheese = (s.cheese > cheese_thresh) && (s.pillar < profile.pillar_threshold);
        if (in_cheese) return true;

        // 2. Spaghetti caves: winding tunnels controlled by connectivity.
        float spag_thresh = profile.spaghetti_threshold * spag_conn * dens_adj;
        if (depth < 10) {
            const float surf_t = std::clamp(float(depth) / 10.0f, 0.0f, 1.0f);
            spag_thresh *= (0.30f + 0.70f * surf_t);
        }
        spag_thresh *= bedrock_fade;

        const float spag_d2 = s.spaghetti_a * s.spaghetti_a + s.spaghetti_b * s.spaghetti_b;
        if (spag_d2 < spag_thresh) return true;

        // 3. Noodle caves: thin connecting passages in mid/deep underground.
        const int32_t noodle_max_y = (conn > 0.5f) ? 32 : 12;
        if (wy < noodle_max_y && depth >= std::min(8, profile.min_depth)) {
            const float noodle_thresh = profile.noodle_threshold * noodle_conn * dens_adj * bedrock_fade;
            const float noodle_d2 = s.noodle_a * s.noodle_a + s.noodle_b * s.noodle_b;
            if (noodle_d2 < noodle_thresh) return true;
        }

        return false;
    }

private:
    FastNoise cheese_;
    FastNoise spaghetti_a_;
    FastNoise spaghetti_b_;
    FastNoise noodle_a_;
    FastNoise noodle_b_;
    FastNoise pillar_;
    FastNoise lush_;
    FastNoise aquifer_;
    FastNoise region_;
};

} // namespace vox

#endif
