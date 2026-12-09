#pragma once

#include "../core/types.h"
#include "block_registry.h"
#include "chunk.h"
#include "culling.h"
#include <array>
#include <memory>
#include <vector>

namespace vox {

struct VoxelVertex {
    Vec3 pos;              // 12 bytes (offset 0)
    int8_t normal[4]{};    // 4 bytes  (offset 12, SNORM)
    uint8_t color[4]{};    // 4 bytes  (offset 16, UNORM: rgb=tint, a=AO)
    uint32_t uv_layer = 0; // 4 bytes  (offset 20: u | (v<<8) | (tex_layer<<16))
};
static_assert(sizeof(VoxelVertex) == 24, "VoxelVertex must be 24 bytes");

struct ChunkNeighbors {
    std::array<std::shared_ptr<const Chunk>, 27> halo{};
    static constexpr int halo_index(int x, int y, int z) {
        return (x + 1) + (y + 1) * 3 + (z + 1) * 9;
    }
    std::shared_ptr<const Chunk> center;
};

struct ChunkMeshData {
    std::vector<VoxelVertex> opaque_vertices;
    std::vector<uint32_t> opaque_indices;
    std::vector<VoxelVertex> water_vertices;
    std::vector<uint32_t> water_indices;
    std::vector<Vec3> light_positions; // local to chunk
    std::array<SectionDrawMeta, SECTIONS_PER_CHUNK> sections{};

    bool empty() const { return opaque_indices.empty() && water_indices.empty(); }
};

class ChunkMeshBuilder {
public:
    explicit ChunkMeshBuilder(std::shared_ptr<const BlockRegistry> registry);
    ChunkMeshData build(const ChunkNeighbors& neighbors);

private:
    struct MeshBuffer {
        std::vector<VoxelVertex> vertices;
        std::vector<uint32_t> indices;

        void clear() {
            vertices.clear();
            indices.clear();
        }

        void add_quad(const Vec3& v0, const Vec3& v1, const Vec3& v2, const Vec3& v3,
                      const Vec3& normal, int tex_layer, const Vec2& tile_scale,
                      bool swap_uvs, const Color& tint, const std::array<float, 4>& ao);
    };

    std::shared_ptr<const BlockRegistry> registry_;
    MeshBuffer opaque_;
    MeshBuffer water_;
    std::vector<uint8_t> mask_;
    std::vector<uint8_t> visited_;
    std::vector<std::array<float, 4>> ao_;
    std::vector<Vec3> light_positions_;

    void add_faces_section(const ChunkNeighbors& neighbors, CubeFace face, int y0, int y1);
    void add_crossed_plant_faces_section(const ChunkNeighbors& neighbors, int y0, int y1);

    static voxel::Block get_block(const ChunkNeighbors& n, int x, int y, int z);
    static bool is_face_visible(const ChunkNeighbors& n, int x, int y, int z, voxel::Block current);
};

} // namespace vox
