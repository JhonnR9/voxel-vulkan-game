#include "chunk_mesher.h"
#include <algorithm>
#include <cmath>

namespace vox {

void ChunkMeshBuilder::MeshBuffer::add_quad(
    const Vec3& v0, const Vec3& v1, const Vec3& v2, const Vec3& v3,
    const Vec3& normal, int tex_layer, const Vec2& tile_scale,
    bool swap_uvs, const Color& tint, const std::array<float, 4>& ao) {

    const uint32_t start = static_cast<uint32_t>(vertices.size());

    Vec2 uvs[4];
    if (swap_uvs) {
        uvs[0] = {0.0f, tile_scale.x};
        uvs[1] = {0.0f, 0.0f};
        uvs[2] = {tile_scale.y, 0.0f};
        uvs[3] = {tile_scale.y, tile_scale.x};
    } else {
        uvs[0] = {0.0f, tile_scale.y};
        uvs[1] = {tile_scale.x, tile_scale.y};
        uvs[2] = {tile_scale.x, 0.0f};
        uvs[3] = {0.0f, 0.0f};
    }

    auto pack_snorm = [](float v) -> int8_t {
        return static_cast<int8_t>(std::clamp(static_cast<int>(std::lround(v * 127.0f)), -127, 127));
    };
    auto pack_unorm = [](float v) -> uint8_t {
        return static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(v * 255.0f)), 0, 255));
    };
    const int8_t nx = pack_snorm(normal.x);
    const int8_t ny = pack_snorm(normal.y);
    const int8_t nz = pack_snorm(normal.z);
    const uint8_t cr = pack_unorm(tint.r);
    const uint8_t cg = pack_unorm(tint.g);
    const uint8_t cb = pack_unorm(tint.b);
    const uint32_t layer_bits = static_cast<uint32_t>(static_cast<uint16_t>(tex_layer)) << 16u;

    const Vec3 pos[4] = {v0, v1, v2, v3};
    for (int i = 0; i < 4; ++i) {
        const uint32_t ux = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(uvs[i].x)), 0, 255));
        const uint32_t uy = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(uvs[i].y)), 0, 255));
        VoxelVertex v{};
        v.pos = pos[i];
        v.normal[0] = nx; v.normal[1] = ny; v.normal[2] = nz; v.normal[3] = 0;
        v.color[0] = cr;  v.color[1] = cg;  v.color[2] = cb;  v.color[3] = pack_unorm(ao[i]);
        v.uv_layer = ux | (uy << 8u) | layer_bits;
        vertices.push_back(v);
    }

    if (ao[0] + ao[2] > ao[1] + ao[3]) {
        indices.push_back(start);
        indices.push_back(start + 3);
        indices.push_back(start + 1);
        indices.push_back(start + 1);
        indices.push_back(start + 3);
        indices.push_back(start + 2);
    } else {
        indices.push_back(start);
        indices.push_back(start + 2);
        indices.push_back(start + 1);
        indices.push_back(start);
        indices.push_back(start + 3);
        indices.push_back(start + 2);
    }
}

ChunkMeshBuilder::ChunkMeshBuilder(std::shared_ptr<const BlockRegistry> registry)
    : registry_(std::move(registry)) {}

voxel::Block ChunkMeshBuilder::get_block(const ChunkNeighbors& n, int x, int y, int z) {
    if (x >= 0 && x <= Chunk::MAX_X && y >= 0 && y <= Chunk::MAX_Y && z >= 0 && z <= Chunk::MAX_Z) {
        return n.center->get_block(x, y, z);
    }
    const int dx = x < 0 ? -1 : (x >= Chunk::SIZE_X ? 1 : 0);
    const int dy = y < 0 ? -1 : (y >= Chunk::SIZE_Y ? 1 : 0);
    const int dz = z < 0 ? -1 : (z >= Chunk::SIZE_Z ? 1 : 0);
    const auto& chunk = n.halo[ChunkNeighbors::halo_index(dx, dy, dz)];
    return chunk ? chunk->get_block(x - dx * Chunk::SIZE_X, y - dy * Chunk::SIZE_Y, z - dz * Chunk::SIZE_Z)
                 : voxel::Block{0};
}

bool ChunkMeshBuilder::is_face_visible(const ChunkNeighbors& n, int x, int y, int z, voxel::Block current) {
    const voxel::Block neighbor = get_block(n, x, y, z);
    if (voxel::is_air(neighbor)) return true;
    const uint16_t cur_id = voxel::type(current);
    const uint16_t nb_id = voxel::type(neighbor);
    if (cur_id == voxel::block_ids::water) {
        return nb_id != voxel::block_ids::water &&
               (voxel::is_transparent(neighbor) || voxel::is_cutout(neighbor));
    }
    if (cur_id == voxel::block_ids::lava) {
        return nb_id != voxel::block_ids::lava &&
               (voxel::is_transparent(neighbor) || voxel::is_cutout(neighbor));
    }
    return voxel::is_collidable(current) &&
           (voxel::is_transparent(neighbor) || voxel::is_cutout(neighbor) || nb_id == voxel::block_ids::lava);
}

void ChunkMeshBuilder::add_faces_section(const ChunkNeighbors& neighbors, CubeFace face, int y0, int y1) {
    const Chunk* center = neighbors.center.get();
    const bool x_face = face == CubeFace::R || face == CubeFace::L;
    const bool y_face = face == CubeFace::U || face == CubeFace::D;
    const int depth_begin = y_face ? y0 : 0;
    const int depth_end = x_face ? Chunk::SIZE_X : (y_face ? y1 : Chunk::SIZE_Z);
    const int width = y_face ? Chunk::SIZE_Z : (x_face ? Chunk::SIZE_Z : Chunk::SIZE_X);
    const int height = y_face ? Chunk::SIZE_X : (y1 - y0);

    mask_.resize(static_cast<size_t>(width * height));
    ao_.resize(static_cast<size_t>(width * height));
    visited_.resize(static_cast<size_t>(width * height));

    auto idx = [width](int u, int v) { return static_cast<size_t>(v * width + u); };
    auto block_at = [center, face, y0](int depth, int u, int v) {
        if (face == CubeFace::R || face == CubeFace::L) return center->get_block(depth, y0 + v, u);
        if (face == CubeFace::U || face == CubeFace::D) return center->get_block(v, depth, u);
        return center->get_block(u, y0 + v, depth);
    };
    auto neighbor_visible = [&](int depth, int u, int v, voxel::Block block) {
        if (face == CubeFace::R) return is_face_visible(neighbors, depth + 1, y0 + v, u, block);
        if (face == CubeFace::L) return is_face_visible(neighbors, depth - 1, y0 + v, u, block);
        if (face == CubeFace::U) return is_face_visible(neighbors, v, depth + 1, u, block);
        if (face == CubeFace::D) return is_face_visible(neighbors, v, depth - 1, u, block);
        if (face == CubeFace::F) return is_face_visible(neighbors, u, y0 + v, depth + 1, block);
        return is_face_visible(neighbors, u, y0 + v, depth - 1, block);
    };

    const int outward = (face == CubeFace::R || face == CubeFace::U || face == CubeFace::F) ? 1 : -1;
    auto occludes = [&](int depth, int u, int v) {
        const auto block = x_face ? get_block(neighbors, depth, y0 + v, u)
                                  : (y_face ? get_block(neighbors, v, depth, u)
                                            : get_block(neighbors, u, y0 + v, depth));
        return voxel::is_collidable(block) && !voxel::is_cutout(block);
    };
    auto face_ao = [&](int depth, int u, int v) {
        const int d = depth + outward;
        const bool m_u = occludes(d, u - 1, v);
        const bool p_u = occludes(d, u + 1, v);
        const bool m_v = occludes(d, u, v - 1);
        const bool p_v = occludes(d, u, v + 1);
        const bool mm  = occludes(d, u - 1, v - 1);
        const bool pm  = occludes(d, u + 1, v - 1);
        const bool pp  = occludes(d, u + 1, v + 1);
        const bool mp  = occludes(d, u - 1, v + 1);

        auto corner = [](bool su, bool sv, bool diag) -> float {
            return (su && sv) ? 0.0f : 1.0f - float(su + sv + diag) / 3.0f;
        };
        return std::array<float, 4>{
            corner(m_u, m_v, mm),
            corner(p_u, m_v, pm),
            corner(p_u, p_v, pp),
            corner(m_u, p_v, mp)
        };
    };
    auto uniform_ao = [](const std::array<float, 4>& v) {
        return v[0] == v[1] && v[0] == v[2] && v[0] == v[3];
    };
    auto fluid_corner_h = [&](int vx, int y, int vz, uint16_t fluid_id) -> float {
        const float step = (fluid_id == voxel::block_ids::water) ? 0.11f : 0.22f;
        float sum = 0.0f;
        int count = 0;
        for (int dz = -1; dz <= 0; ++dz) {
            for (int dx = -1; dx <= 0; ++dx) {
                const int bx = vx + dx;
                const int bz = vz + dz;
                const voxel::Block b = get_block(neighbors, bx, y, bz);
                if (voxel::type(b) == fluid_id) {
                    const voxel::Block above = get_block(neighbors, bx, y + 1, bz);
                    if (voxel::type(above) == fluid_id || voxel::fluid_level(b) == 0) {
                        return 1.0f;
                    }
                    sum += std::max(0.12f, 1.0f - float(voxel::fluid_level(b)) * step);
                    ++count;
                }
            }
        }
        return count > 0 ? (sum / float(count)) : 1.0f;
    };

    for (int depth = depth_begin; depth < depth_end; ++depth) {
        std::fill(mask_.begin(), mask_.end(), 0);
        std::fill(visited_.begin(), visited_.end(), 0);
        for (int v = 0; v < height; ++v) {
            for (int u = 0; u < width; ++u) {
                const voxel::Block block = block_at(depth, u, v);
                if (voxel::is_air(block) || voxel::is_crossed(block)) {
                    continue;
                }
                const size_t cell = idx(u, v);
                mask_[cell] = neighbor_visible(depth, u, v, block) ? 1 : 0;
                if (mask_[cell]) ao_[cell] = face_ao(depth, u, v);
            }
        }

        for (int v = 0; v < height; ++v) {
            for (int u = 0; u < width; ++u) {
                const size_t cell = idx(u, v);
                if (!mask_[cell] || visited_[cell]) continue;
                const voxel::Block block = block_at(depth, u, v);
                const uint16_t type = voxel::type(block);
                const uint8_t flvl = voxel::is_fluid(block) ? voxel::fluid_level(block) : 0;
                int quad_w = 1, quad_h = 1;

                if (flvl == 0) {
                    while (uniform_ao(ao_[cell]) && u + quad_w < width) {
                        const size_t next = idx(u + quad_w, v);
                        const voxel::Block nb = block_at(depth, u + quad_w, v);
                        const uint8_t nflvl = voxel::is_fluid(nb) ? voxel::fluid_level(nb) : 0;
                        if (!mask_[next] || visited_[next] || voxel::type(nb) != type || nflvl != flvl ||
                            ao_[next] != ao_[cell]) {
                            break;
                        }
                        ++quad_w;
                    }

                    bool can_expand = uniform_ao(ao_[cell]);
                    while (v + quad_h < height && can_expand) {
                        for (int k = 0; k < quad_w; ++k) {
                            const size_t next = idx(u + k, v + quad_h);
                            const voxel::Block nb = block_at(depth, u + k, v + quad_h);
                            const uint8_t nflvl = voxel::is_fluid(nb) ? voxel::fluid_level(nb) : 0;
                            if (!mask_[next] || visited_[next] || voxel::type(nb) != type || nflvl != flvl ||
                                ao_[next] != ao_[cell]) {
                                can_expand = false;
                                break;
                            }
                        }
                        if (can_expand) ++quad_h;
                    }
                }

                for (int dv = 0; dv < quad_h; ++dv)
                    for (int du = 0; du < quad_w; ++du)
                        visited_[idx(u + du, v + dv)] = 1;

                Vec3 v0, v1, v2, v3, normal;
                Vec2 uv_scale;
                bool swap_uvs = false;
                if (face == CubeFace::R) {
                    const float h0 = (flvl > 0) ? fluid_corner_h(depth + 1, y0 + v, u, type) : float(quad_h);
                    const float h1 = (flvl > 0) ? fluid_corner_h(depth + 1, y0 + v, u + 1, type) : float(quad_h);
                    v0 = {depth + 1, y0 + v, u};
                    v1 = {depth + 1, y0 + v + h0, u};
                    v2 = {depth + 1, y0 + v + h1, u + quad_w};
                    v3 = {depth + 1, y0 + v, u + quad_w};
                    normal = {1, 0, 0};
                    uv_scale = {quad_h, quad_w};
                    swap_uvs = true;
                } else if (face == CubeFace::L) {
                    const float h0 = (flvl > 0) ? fluid_corner_h(depth, y0 + v, u, type) : float(quad_h);
                    const float h1 = (flvl > 0) ? fluid_corner_h(depth, y0 + v, u + 1, type) : float(quad_h);
                    v0 = {depth, y0 + v, u};
                    v1 = {depth, y0 + v, u + quad_w};
                    v2 = {depth, y0 + v + h1, u + quad_w};
                    v3 = {depth, y0 + v + h0, u};
                    normal = {-1, 0, 0};
                    uv_scale = {quad_w, quad_h};
                } else if (face == CubeFace::U) {
                    if (flvl > 0) {
                        const float h0 = fluid_corner_h(v,     depth, u + 1, type);
                        const float h1 = fluid_corner_h(v + 1, depth, u + 1, type);
                        const float h2 = fluid_corner_h(v + 1, depth, u,     type);
                        const float h3 = fluid_corner_h(v,     depth, u,     type);
                        v0 = {v,     depth + h0, u + 1};
                        v1 = {v + 1, depth + h1, u + 1};
                        v2 = {v + 1, depth + h2, u    };
                        v3 = {v,     depth + h3, u    };
                        Vec3 n = glm::cross(v2 - v0, v1 - v0);
                        if (n.y < 0.0f) n = -n;
                        const float nlen = glm::length(n);
                        normal = nlen > 1e-4f ? (n / nlen) : Vec3(0, 1, 0);
                    } else {
                        v0 = {v, depth + 1, u + quad_w};
                        v1 = {v + quad_h, depth + 1, u + quad_w};
                        v2 = {v + quad_h, depth + 1, u};
                        v3 = {v, depth + 1, u};
                        normal = {0, 1, 0};
                    }
                    uv_scale = {quad_h, quad_w};
                } else if (face == CubeFace::D) {
                    v0 = {v, depth, u};
                    v1 = {v + quad_h, depth, u};
                    v2 = {v + quad_h, depth, u + quad_w};
                    v3 = {v, depth, u + quad_w};
                    normal = {0, -1, 0};
                    uv_scale = {quad_h, quad_w};
                    swap_uvs = true;
                } else if (face == CubeFace::F) {
                    const float h0 = (flvl > 0) ? fluid_corner_h(u,     y0 + v, depth + 1, type) : float(quad_h);
                    const float h1 = (flvl > 0) ? fluid_corner_h(u + 1, y0 + v, depth + 1, type) : float(quad_h);
                    v0 = {u, y0 + v, depth + 1};
                    v1 = {u + quad_w, y0 + v, depth + 1};
                    v2 = {u + quad_w, y0 + v + h1, depth + 1};
                    v3 = {u, y0 + v + h0, depth + 1};
                    normal = {0, 0, 1};
                    uv_scale = {quad_w, quad_h};
                } else {
                    const float h0 = (flvl > 0) ? fluid_corner_h(u + 1, y0 + v, depth, type) : float(quad_h);
                    const float h1 = (flvl > 0) ? fluid_corner_h(u,     y0 + v, depth, type) : float(quad_h);
                    v0 = {u + quad_w, y0 + v, depth};
                    v1 = {u, y0 + v, depth};
                    v2 = {u, y0 + v + h1, depth};
                    v3 = {u + quad_w, y0 + v + h0, depth};
                    normal = {0, 0, -1};
                    uv_scale = {quad_w, quad_h};
                }

                const auto& corners = ao_[cell];
                std::array<float, 4> vertex_ao = corners;
                if (face == CubeFace::R || face == CubeFace::D)
                    vertex_ao = {corners[0], corners[3], corners[2], corners[1]};
                else if (face == CubeFace::U)
                    vertex_ao = {corners[1], corners[2], corners[3], corners[0]};
                else if (face == CubeFace::B)
                    vertex_ao = {corners[1], corners[0], corners[3], corners[2]};

                MeshBuffer& target = voxel::is_transparent(block) ? water_ : opaque_;
                target.add_quad(v0, v1, v2, v3, normal,
                                registry_->tex_layer(face, type), uv_scale, swap_uvs,
                                registry_->tint(type), vertex_ao);
                if (face == CubeFace::U && type == voxel::block_ids::lava) {
                    const Vec3 lp = (v0 + v2) * 0.5f + Vec3(0.0f, 0.7f, 0.0f);
                    bool nearby = false;
                    for (const auto& existing : light_positions_) {
                        const Vec3 d = existing - lp;
                        if (glm::dot(d, d) < 12.25f) {
                            nearby = true;
                            break;
                        }
                    }
                    if (!nearby) {
                        light_positions_.push_back(lp);
                    }
                }
            }
        }
    }
}

void ChunkMeshBuilder::add_crossed_plant_faces_section(const ChunkNeighbors& neighbors, int y0, int y1) {
    const Chunk* center = neighbors.center.get();
    for (int z = 0; z < Chunk::SIZE_Z; ++z) {
        for (int y = y0; y < y1; ++y) {
            for (int x = 0; x < Chunk::SIZE_X; ++x) {
                const voxel::Block block = center->get_block(x, y, z);
                if (!voxel::is_crossed(block)) continue;
                if (voxel::is_emissive(block)) {
                    light_positions_.push_back(Vec3(x + 0.5f, y + 0.8f, z + 0.5f));
                }
                const int layer = registry_->tex_layer(CubeFace::F, voxel::type(block));
                const Vec3 a(x + 0.12f, y, z + 0.12f);
                const Vec3 b(x + 0.88f, y, z + 0.88f);
                const Vec3 c(x + 0.88f, y + 1.0f, z + 0.88f);
                const Vec3 d(x + 0.12f, y + 1.0f, z + 0.12f);
                const Vec3 e(x + 0.12f, y, z + 0.88f);
                const Vec3 f(x + 0.88f, y, z + 0.12f);
                const Vec3 g(x + 0.88f, y + 1.0f, z + 0.12f);
                const Vec3 h(x + 0.12f, y + 1.0f, z + 0.88f);
                const Vec2 uv_scale(1.0f, 1.0f);
                const Vec3 normal_a(0.707f, 0.0f, -0.707f);
                const Vec3 normal_b(-0.707f, 0.0f, -0.707f);
                const Color tint = registry_->tint(voxel::type(block));
                const std::array<float, 4> full_ao{1.0f, 1.0f, 1.0f, 1.0f};
                opaque_.add_quad(a, b, c, d, normal_a, layer, uv_scale, false, tint, full_ao);
                opaque_.add_quad(a, d, c, b, -normal_a, layer, uv_scale, true, tint, full_ao);
                opaque_.add_quad(e, f, g, h, normal_b, layer, uv_scale, false, tint, full_ao);
                opaque_.add_quad(e, h, g, f, -normal_b, layer, uv_scale, true, tint, full_ao);
            }
        }
    }
}

ChunkMeshData ChunkMeshBuilder::build(const ChunkNeighbors& neighbors) {
    opaque_.clear();
    water_.clear();
    light_positions_.clear();

    ChunkMeshData out;
    for (int s = 0; s < SECTIONS_PER_CHUNK; ++s) {
        const float y0 = float(s * SUBCHUNK_SIZE);
        out.sections[s].min_local = Vec3(0.0f, y0, 0.0f);
        out.sections[s].max_local = Vec3(float(Chunk::SIZE_X), y0 + float(SUBCHUNK_SIZE), float(Chunk::SIZE_Z));
        out.sections[s].visibility = {SectionVisibility::ALL_OPEN};
    }

    if (!neighbors.center || neighbors.center->is_empty()) {
        return out;
    }

    static constexpr CubeFace kFaces[6] = {
        CubeFace::F, CubeFace::B, CubeFace::L, CubeFace::R, CubeFace::U, CubeFace::D
    };

    for (int s = 0; s < SECTIONS_PER_CHUNK; ++s) {
        const int y0 = s * SUBCHUNK_SIZE;
        const int y1 = y0 + SUBCHUNK_SIZE;
        SectionDrawMeta& sec = out.sections[s];

        // 1. Compute 6x6 face-to-face visibility graph for this 16x16x16 section
        sec.visibility = compute_section_visibility(*neighbors.center, s);
        if (neighbors.center->is_section_empty(s)) {
            continue;
        }

        const size_t opaque_v_start = opaque_.vertices.size();
        const size_t water_v_start = water_.vertices.size();
        sec.opaque_first_index = static_cast<uint32_t>(opaque_.indices.size());
        sec.water_first_index = static_cast<uint32_t>(water_.indices.size());

        // 2. Emit faces grouped by CubeFace direction for directional backface bucket culling
        for (int f = 0; f < 6; ++f) {
            const uint32_t bucket_start = static_cast<uint32_t>(opaque_.indices.size());
            add_faces_section(neighbors, kFaces[f], y0, y1);
            sec.opaque_buckets[f].first_index = bucket_start;
            sec.opaque_buckets[f].index_count = static_cast<uint32_t>(opaque_.indices.size()) - bucket_start;
        }

        // 3. Emit crossed plants into bucket 6 (always visible)
        {
            const uint32_t bucket_start = static_cast<uint32_t>(opaque_.indices.size());
            add_crossed_plant_faces_section(neighbors, y0, y1);
            sec.opaque_buckets[6].first_index = bucket_start;
            sec.opaque_buckets[6].index_count = static_cast<uint32_t>(opaque_.indices.size()) - bucket_start;
        }

        sec.opaque_index_count = static_cast<uint32_t>(opaque_.indices.size()) - sec.opaque_first_index;
        sec.water_index_count = static_cast<uint32_t>(water_.indices.size()) - sec.water_first_index;

        // 4. Compute tight local AABB from emitted vertices
        if (sec.has_geometry()) {
            Vec3 bmin(1e9f);
            Vec3 bmax(-1e9f);
            for (size_t i = opaque_v_start; i < opaque_.vertices.size(); ++i) {
                bmin = glm::min(bmin, opaque_.vertices[i].pos);
                bmax = glm::max(bmax, opaque_.vertices[i].pos);
            }
            for (size_t i = water_v_start; i < water_.vertices.size(); ++i) {
                bmin = glm::min(bmin, water_.vertices[i].pos);
                bmax = glm::max(bmax, water_.vertices[i].pos);
            }
            sec.min_local = bmin;
            sec.max_local = bmax;
        }
    }

    out.opaque_vertices = std::move(opaque_.vertices);
    out.opaque_indices = std::move(opaque_.indices);
    out.water_vertices = std::move(water_.vertices);
    out.water_indices = std::move(water_.indices);
    out.light_positions = std::move(light_positions_);
    return out;
}

} // namespace vox
