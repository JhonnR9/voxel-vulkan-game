#ifndef UNDERGROUND_DEPOSITS_H
#define UNDERGROUND_DEPOSITS_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace voxel {

enum class DepositKind { IRON, COAL, DIAMOND, GOLD, COPPER, REDSTONE, DIRT };

struct UndergroundDeposit {
    DepositKind kind;
    double x, y, z, rx, ry, rz;
    bool badlands_only = false;
    bool contains(double px, double py, double pz) const {
        const double dx = (px - x) / rx, dy = (py - y) / ry, dz = (pz - z) / rz;
        return dx * dx + dy * dy + dz * dz <= 1.0;
    }
};

// Triangular weight in [0, 1] peaking at `peak` within [min_y, max_y]
inline double triangular_ore_weight(double y, double min_y, double peak, double max_y) {
    if (y < min_y || y > max_y) return 0.0;
    if (y <= peak) {
        return (peak > min_y) ? (y - min_y) / (peak - min_y) : 1.0;
    }
    return (max_y > peak) ? (max_y - y) / (max_y - peak) : 1.0;
}

// Finite seeded deposits form compact veins and earthy pockets with Minecraft-like
// Y-level distributions. A bounded neighbour halo makes each voxel independent of
// chunk generation order.
inline std::vector<UndergroundDeposit> underground_deposits(int64_t seed,
        double min_x, double min_y, double min_z, double max_x, double max_y, double max_z) {
    constexpr double halo = 7.0;
    auto region = [](double p) { return static_cast<int>(std::floor(p / 16.0)); };
    std::vector<UndergroundDeposit> result;

    for (int cz = region(min_z - halo); cz <= region(max_z + halo); ++cz) {
        for (int cy = region(min_y - halo); cy <= region(max_y + halo); ++cy) {
            for (int cx = region(min_x - halo); cx <= region(max_x + halo); ++cx) {
                uint64_t state = static_cast<uint64_t>(seed) ^ UINT64_C(0xD18A4B65F0C23791) ^
                        (static_cast<uint64_t>(cx) * UINT64_C(0x632BE59BD9B4E019)) ^
                        (static_cast<uint64_t>(cy) * UINT64_C(0x9E3779B185EBCA87)) ^
                        (static_cast<uint64_t>(cz) * UINT64_C(0xC2B2AE3D27D4EB4F));
                auto random = [&]() {
                    state += UINT64_C(0x9E3779B97F4A7C15);
                    uint64_t v = state;
                    v = (v ^ (v >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
                    v = (v ^ (v >> 27)) * UINT64_C(0x94D049BB133111EB);
                    v ^= v >> 31;
                    return (v >> 11) * (1.0 / 9007199254740992.0);
                };

                auto try_emit = [&](DepositKind kind, double base_r, double var_r,
                                    double chance, bool badlands_only = false) {
                    if (random() >= chance) return;
                    const double x = cx * 16.0 + 2.0 + random() * 12.0;
                    const double y = cy * 16.0 + 2.0 + random() * 12.0;
                    const double z = cz * 16.0 + 2.0 + random() * 12.0;
                    const double rx = base_r + random() * var_r;
                    const double ry = (base_r + random() * var_r) * 0.72;
                    const double rz = base_r + random() * var_r;
                    if (x + rx < min_x || x - rx > max_x ||
                        y + ry < min_y || y - ry > max_y ||
                        z + rz < min_z || z - rz > max_z) return;
                    result.push_back(UndergroundDeposit{kind, x, y, z, rx, ry, rz, badlands_only});
                };

                const double mid_y = cy * 16.0 + 8.0;

                // 1. Coal: upper/mid rock and mountains (Y: -10 .. 180, peaks at Y: 56)
                {
                    const double w = triangular_ore_weight(mid_y, -10.0, 56.0, 180.0);
                    if (w > 0.0) try_emit(DepositKind::COAL, 2.5, 1.5, 0.42 * w + 0.10 * (mid_y > 30.0 ? 1.0 : 0.0));
                }

                // 2. Copper: mid/shallow rock (Y: -32 .. 96, peaks at Y: 36)
                {
                    const double w = triangular_ore_weight(mid_y, -32.0, 36.0, 96.0);
                    if (w > 0.0) try_emit(DepositKind::COPPER, 2.3, 1.4, 0.34 * w);
                }

                // 3. Iron: dual peak (underground Y: -100..44 peaking at 0, + high mountains Y: 36..180)
                {
                    const double w_low = triangular_ore_weight(mid_y, -100.0, 0.0, 44.0);
                    const double w_high = triangular_ore_weight(mid_y, 36.0, 96.0, 180.0);
                    const double w = std::max(w_low, w_high * 0.90);
                    if (w > 0.0) try_emit(DepositKind::IRON, 2.0, 1.2, 0.38 * w);
                }

                // 4. Gold: deep underground (Y: -124 .. 16, peaks at -48) + Badlands shallow/high (Y: 16 .. 128)
                {
                    const double w_deep = triangular_ore_weight(mid_y, -124.0, -48.0, 16.0);
                    if (w_deep > 0.0) try_emit(DepositKind::GOLD, 1.8, 1.0, 0.22 * w_deep);
                    if (mid_y >= 16.0 && mid_y <= 128.0) {
                        try_emit(DepositKind::GOLD, 2.0, 1.1, 0.26, true);
                    }
                }

                // 5. Redstone: deep underground (Y: -125 .. -28, denser near bedrock)
                if (mid_y >= -125.0 && mid_y <= -28.0) {
                    const double depth_t = std::clamp((-28.0 - mid_y) / 97.0, 0.0, 1.0);
                    try_emit(DepositKind::REDSTONE, 1.8, 1.0, 0.12 + 0.22 * depth_t);
                }

                // 6. Diamond: deep deepslate (Y: -125 .. -36, strongly peaking near bedrock)
                if (mid_y >= -125.0 && mid_y <= -36.0) {
                    const double depth_t = std::clamp((-36.0 - mid_y) / 89.0, 0.0, 1.0);
                    try_emit(DepositKind::DIAMOND, 1.45, 0.85, 0.03 + 0.22 * (depth_t * depth_t));
                }

                // 7. Earthy dirt pockets in upper/mid stone
                if (mid_y >= -48.0 && mid_y <= 52.0) {
                    try_emit(DepositKind::DIRT, 3.8, 2.0, 0.14);
                }
            }
        }
    }
    return result;
}

} // namespace voxel
#endif
