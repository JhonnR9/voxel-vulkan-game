#pragma once

#include "../core/types.h"
#include "chunk.h"
#include "voxel.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vox {

// 16x16x16 render section constants (subdividing each 16x128x16 Chunk vertically)
constexpr int SUBCHUNK_SIZE = 16;
constexpr int SECTIONS_PER_CHUNK = Chunk::SIZE_Y / SUBCHUNK_SIZE;
static_assert(Chunk::SIZE_X == SUBCHUNK_SIZE && Chunk::SIZE_Z == SUBCHUNK_SIZE &&
              Chunk::SIZE_Y % SUBCHUNK_SIZE == 0,
              "Chunk dimensions must be multiples of SUBCHUNK_SIZE (16)");

// 6-direction helpers matching CubeFace:
// 0=F(+Z), 1=B(-Z), 2=L(-X), 3=R(+X), 4=U(+Y), 5=D(-Y)
inline constexpr uint8_t opposite_face(uint8_t face) {
    return face ^ 1u;
}

inline constexpr IVec3 face_offset(uint8_t face) {
    switch (face) {
        case 0: return {0, 0, 1};   // F (+Z)
        case 1: return {0, 0, -1};  // B (-Z)
        case 2: return {-1, 0, 0};  // L (-X)
        case 3: return {1, 0, 0};   // R (+X)
        case 4: return {0, 1, 0};   // U (+Y)
        default: return {0, -1, 0}; // D (-Y)
    }
}

// 36-bit symmetric 6x6 face-to-face visibility matrix for a 16x16x16 section.
// Bit (from * 6 + to) is 1 iff a path of non-opaque blocks connects face `from` to face `to`.
struct SectionVisibility {
    static constexpr uint64_t ALL_OPEN    = (1ULL << 36) - 1ULL;
    static constexpr uint64_t ALL_BLOCKED = 0ULL;

    uint64_t bits = ALL_OPEN;

    constexpr bool can_see(uint8_t from_face, uint8_t to_face) const {
        return ((bits >> (from_face * 6u + to_face)) & 1ULL) != 0;
    }

    // Returns 6-bit mask of all exit faces reachable from `from_face`
    constexpr uint8_t reachable_from(uint8_t from_face) const {
        return static_cast<uint8_t>((bits >> (from_face * 6u)) & 0x3FULL);
    }

    constexpr void set_connected(uint8_t a, uint8_t b) {
        bits |= (1ULL << (a * 6u + b)) | (1ULL << (b * 6u + a));
    }

    constexpr bool is_all_blocked() const { return bits == ALL_BLOCKED; }
    constexpr bool is_all_open() const { return bits == ALL_OPEN; }
};

inline constexpr bool is_opaque_occluder(voxel::Block b) {
    return voxel::is_collidable(b) && !voxel::is_cutout(b) && !voxel::is_crossed(b);
}

// Compute the 6x6 face-to-face visibility graph for a 16x16x16 section of `chunk`
// starting at local Y = section_idx * SUBCHUNK_SIZE.
// Uses Tomcc / Sodium 3D flood-fill on boundary cells with fast-paths for solid/open sections.
inline SectionVisibility compute_section_visibility(const Chunk& chunk, int section_idx) {
    // O(1) fast path for uniform sections (all air or all identical solid blocks)
    voxel::Block uniform_b = 0;
    if (chunk.is_section_uniform(section_idx, uniform_b)) {
        return is_opaque_occluder(uniform_b)
            ? SectionVisibility{SectionVisibility::ALL_BLOCKED}
            : SectionVisibility{SectionVisibility::ALL_OPEN};
    }

    constexpr int S = SUBCHUNK_SIZE;
    constexpr int VOL = S * S * S; // 4096
    const int y0 = section_idx * S;

    uint8_t visited[VOL];
    int opaque_count = 0;

    for (int z = 0; z < S; ++z) {
        const int z_off = z * S * S;
        for (int y = 0; y < S; ++y) {
            const int yz_off = z_off + y * S;
            const int cy = y0 + y;
            for (int x = 0; x < S; ++x) {
                const bool opaque = is_opaque_occluder(chunk.get_block(x, cy, z));
                visited[yz_off + x] = opaque ? 1 : 0;
                opaque_count += opaque ? 1 : 0;
            }
        }
    }

    // Fast path 1: completely solid section blocks all visibility
    if (opaque_count == VOL) {
        return {SectionVisibility::ALL_BLOCKED};
    }
    // Fast path 2: fewer than 256 opaque blocks cannot separate any two faces of a 16^3 cube
    if (opaque_count < S * S) {
        return {SectionVisibility::ALL_OPEN};
    }

    SectionVisibility vis{SectionVisibility::ALL_BLOCKED};
    uint16_t queue[VOL];

    auto flood_from = [&](int sx, int sy, int sz) {
        const int start_idx = sx + sy * S + sz * S * S;
        if (visited[start_idx]) return;

        visited[start_idx] = 1;
        int head = 0, tail = 0;
        queue[tail++] = static_cast<uint16_t>(start_idx);
        uint8_t touched = 0;

        while (head < tail) {
            const int idx = queue[head++];
            const int x = idx & 15;
            const int y = (idx >> 4) & 15;
            const int z = idx >> 8;

            if (z == 15) touched |= (1u << 0); // F (+Z)
            if (z == 0)  touched |= (1u << 1); // B (-Z)
            if (x == 0)  touched |= (1u << 2); // L (-X)
            if (x == 15) touched |= (1u << 3); // R (+X)
            if (y == 15) touched |= (1u << 4); // U (+Y)
            if (y == 0)  touched |= (1u << 5); // D (-Y)

            if (x > 0 && !visited[idx - 1]) {
                visited[idx - 1] = 1;
                queue[tail++] = static_cast<uint16_t>(idx - 1);
            }
            if (x < 15 && !visited[idx + 1]) {
                visited[idx + 1] = 1;
                queue[tail++] = static_cast<uint16_t>(idx + 1);
            }
            if (y > 0 && !visited[idx - 16]) {
                visited[idx - 16] = 1;
                queue[tail++] = static_cast<uint16_t>(idx - 16);
            }
            if (y < 15 && !visited[idx + 16]) {
                visited[idx + 16] = 1;
                queue[tail++] = static_cast<uint16_t>(idx + 16);
            }
            if (z > 0 && !visited[idx - 256]) {
                visited[idx - 256] = 1;
                queue[tail++] = static_cast<uint16_t>(idx - 256);
            }
            if (z < 15 && !visited[idx + 256]) {
                visited[idx + 256] = 1;
                queue[tail++] = static_cast<uint16_t>(idx + 256);
            }
        }

        if (touched == 0x3Fu) {
            vis.bits = SectionVisibility::ALL_OPEN;
            return;
        }
        // Connect every pair of faces touched by this connected air component
        for (uint8_t a = 0; a < 6; ++a) {
            if (!(touched & (1u << a))) continue;
            for (uint8_t b = a; b < 6; ++b) {
                if (touched & (1u << b)) {
                    vis.set_connected(a, b);
                }
            }
        }
    };

    // Seed flood-fill only from the 6 outer faces of the 16x16x16 section
    for (int a = 0; a < S && !vis.is_all_open(); ++a) {
        for (int b = 0; b < S && !vis.is_all_open(); ++b) {
            flood_from(a, b, 0);
            flood_from(a, b, 15);
            flood_from(0, a, b);
            flood_from(15, a, b);
            flood_from(a, 0, b);
            flood_from(a, 15, b);
        }
    }

    return vis;
}

// Index range inside a chunk's shared opaque index buffer for a single CubeFace bucket
// (0..5 = F, B, L, R, U, D; 6 = crossed plants)
struct FaceBucket {
    uint32_t first_index = 0;
    uint32_t index_count = 0;
};

struct SectionDrawMeta {
    std::array<FaceBucket, 7> opaque_buckets{};
    uint32_t opaque_first_index = 0;
    uint32_t opaque_index_count = 0;
    uint32_t water_first_index = 0;
    uint32_t water_index_count = 0;

    // Tight AABB in chunk-local coordinates (for frustum, Hi-Z, and directional face culling)
    Vec3 min_local{0.0f};
    Vec3 max_local{0.0f};
    SectionVisibility visibility{};

    bool has_opaque() const { return opaque_index_count > 0; }
    bool has_water() const { return water_index_count > 0; }
    bool has_geometry() const { return opaque_index_count > 0 || water_index_count > 0; }
};

// 6-plane clip-space frustum extracted from a Vulkan view-projection matrix (Z in [0, 1])
struct Frustum {
    Vec4 planes[6]{};

    static Frustum from_view_proj(const Mat4& vp) {
        Frustum f;
        auto row = [&](int r) {
            return Vec4(vp[0][r], vp[1][r], vp[2][r], vp[3][r]);
        };
        const Vec4 r0 = row(0), r1 = row(1), r2 = row(2), r3 = row(3);
        f.planes[0] = r3 + r0; // Left
        f.planes[1] = r3 - r0; // Right
        f.planes[2] = r3 + r1; // Bottom
        f.planes[3] = r3 - r1; // Top
        f.planes[4] = r2;      // Near (Vulkan z >= 0)
        f.planes[5] = r3 - r2; // Far
        return f;
    }

    bool intersects_aabb(const Vec3& bmin, const Vec3& bmax) const {
        for (int p = 0; p < 6; ++p) {
            const Vec4& pl = planes[p];
            const float px = (pl.x >= 0.0f) ? bmax.x : bmin.x;
            const float py = (pl.y >= 0.0f) ? bmax.y : bmin.y;
            const float pz = (pl.z >= 0.0f) ? bmax.z : bmin.z;
            if (pl.x * px + pl.y * py + pl.z * pz + pl.w < 0.0f) {
                return false;
            }
        }
        return true;
    }
};

// CPU Hierarchical Z-Buffer (max-depth pyramid) built from GPU-downsampled 128x64 depth buffer.
// Standard Vulkan depth: 0.0 = near, 1.0 = far. Each mip stores max(2x2) (conservative farthest depth).
class HiZPyramid {
public:
    static constexpr uint32_t BASE_W = 128;
    static constexpr uint32_t BASE_H = 64;
    static constexpr uint32_t MIP_COUNT = 8; // 128x64 down to 1x1

    void build_from_base(const float* base_128x64, const Mat4& vp, const Vec3& cam_pos) {
        vp_ = vp;
        cam_pos_ = cam_pos;
        valid_ = true;

        std::copy(base_128x64, base_128x64 + BASE_W * BASE_H, mips_[0].data());
        uint32_t w = BASE_W;
        uint32_t h = BASE_H;
        for (uint32_t m = 1; m < MIP_COUNT; ++m) {
            const uint32_t nw = std::max(1u, w >> 1);
            const uint32_t nh = std::max(1u, h >> 1);
            const float* src = mips_[m - 1].data();
            float* dst = mips_[m].data();
            for (uint32_t y = 0; y < nh; ++y) {
                const uint32_t sy0 = y * 2;
                const uint32_t sy1 = std::min(sy0 + 1, h - 1);
                for (uint32_t x = 0; x < nw; ++x) {
                    const uint32_t sx0 = x * 2;
                    const uint32_t sx1 = std::min(sx0 + 1, w - 1);
                    float d = src[sy0 * w + sx0];
                    d = std::max(d, src[sy0 * w + sx1]);
                    d = std::max(d, src[sy1 * w + sx0]);
                    d = std::max(d, src[sy1 * w + sx1]);
                    dst[y * nw + x] = d;
                }
            }
            w = nw;
            h = nh;
        }
    }

    void invalidate() { valid_ = false; }
    bool valid() const { return valid_; }

    // Returns true if the world-space AABB [bmin, bmax] is provably occluded behind
    // previously rendered opaque geometry. Conservative: returns false if uncertain.
    bool is_occluded(const Vec3& bmin, const Vec3& bmax, const Vec3& current_cam_pos) const {
        if (!valid_) return false;

        // Conservatively expand AABB by camera movement since the Hi-Z frame + small margin
        // so peeking around mountain corners while sprinting/flying never pops.
        const float cam_move = glm::length(current_cam_pos - cam_pos_);
        const float pad = cam_move + 0.35f;
        const Vec3 emin = bmin - Vec3(pad);
        const Vec3 emax = bmax + Vec3(pad);

        // If either current or Hi-Z camera is inside the expanded AABB, never occlude
        auto inside = [&](const Vec3& p) {
            return p.x >= emin.x && p.x <= emax.x &&
                   p.y >= emin.y && p.y <= emax.y &&
                   p.z >= emin.z && p.z <= emax.z;
        };
        if (inside(current_cam_pos) || inside(cam_pos_)) return false;

        float u_min = 1e9f, u_max = -1e9f;
        float v_min = 1e9f, v_max = -1e9f;
        float z_min = 1e9f;

        for (int i = 0; i < 8; ++i) {
            const Vec4 corner(
                (i & 1) ? emax.x : emin.x,
                (i & 2) ? emax.y : emin.y,
                (i & 4) ? emax.z : emin.z,
                1.0f);
            const Vec4 clip = vp_ * corner;
            if (clip.w <= 0.05f) {
                return false; // Corner behind/near camera plane -> conservatively visible
            }
            const float inv_w = 1.0f / clip.w;
            const float u = clip.x * inv_w * 0.5f + 0.5f;
            const float v = clip.y * inv_w * 0.5f + 0.5f;
            const float z = clip.z * inv_w;

            u_min = std::min(u_min, u);
            u_max = std::max(u_max, u);
            v_min = std::min(v_min, v);
            v_max = std::max(v_max, v);
            z_min = std::min(z_min, z);
        }

        // If AABB touches near plane or extends outside the Hi-Z frame's screen, never occlude
        if (z_min <= 0.0f || u_min < 0.0f || u_max > 1.0f || v_min < 0.0f || v_max > 1.0f) {
            return false;
        }

        int px0 = std::clamp(int(std::floor(u_min * float(BASE_W))), 0, int(BASE_W - 1));
        int px1 = std::clamp(int(std::floor(u_max * float(BASE_W))), 0, int(BASE_W - 1));
        int py0 = std::clamp(int(std::floor(v_min * float(BASE_H))), 0, int(BASE_H - 1));
        int py1 = std::clamp(int(std::floor(v_max * float(BASE_H))), 0, int(BASE_H - 1));

        // Pick coarsest mip where the footprint is <= 2x2 texels
        uint32_t mip = 0;
        while (mip + 1 < MIP_COUNT &&
               (((px1 >> mip) - (px0 >> mip)) > 1 || ((py1 >> mip) - (py0 >> mip)) > 1)) {
            ++mip;
        }

        const uint32_t mw = std::max(1u, BASE_W >> mip);
        const uint32_t mh = std::max(1u, BASE_H >> mip);
        const int mx0 = std::clamp(px0 >> mip, 0, int(mw - 1));
        const int mx1 = std::clamp(px1 >> mip, 0, int(mw - 1));
        const int my0 = std::clamp(py0 >> mip, 0, int(mh - 1));
        const int my1 = std::clamp(py1 >> mip, 0, int(mh - 1));

        const float* buf = mips_[mip].data();
        float z_hiz = 0.0f;
        for (int y = my0; y <= my1; ++y) {
            for (int x = mx0; x <= mx1; ++x) {
                z_hiz = std::max(z_hiz, buf[y * int(mw) + x]);
            }
        }

        // Standard Z (0 = near, 1 = far): occluded iff nearest AABB corner > farthest Hi-Z texel
        return z_min > z_hiz + 0.00025f;
    }

private:
    bool valid_ = false;
    Mat4 vp_{1.0f};
    Vec3 cam_pos_{0.0f};
    std::array<std::array<float, BASE_W * BASE_H>, MIP_COUNT> mips_{};
};

// Runtime culling telemetry exposed to F3 Debug HUD
struct CullingStats {
    uint32_t total_sections_with_geo = 0;
    uint32_t drawn_sections = 0;
    uint32_t culled_cave_graph = 0;
    uint32_t culled_frustum = 0;
    uint32_t culled_hiz = 0;
    uint32_t total_visible_tris = 0;
    uint32_t drawn_tris = 0;
    uint32_t culled_backface_tris = 0;
    uint32_t shadow_sections_drawn = 0;
    uint32_t shadow_sections_total = 0;
};

} // namespace vox
