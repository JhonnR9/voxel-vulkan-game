#pragma once

#include "../core/types.h"
#include <cstdint>
#include <string>
#include <vector>

namespace vox {

enum class EntityModelType : uint8_t {
    STEVE = 0,
    PIG = 1,
    COW = 2,
    SHEEP = 3,
    SPIDER = 4,
    SKELETON = 5,
    COUNT = 6
};

struct EntityVertex {
    Vec3 pos;
    Vec3 normal;
    Vec2 uv;
};

struct ModelPartDef {
    std::string name;
    int parent = -1;
    Vec3 pivot{0.0f};      // in meters relative to parent pivot
    Vec3 base_rot{0.0f};   // static rest rotation (radians)
    uint32_t first_index = 0;
    uint32_t index_count = 0;
};

struct EntityModelMesh {
    EntityModelType type = EntityModelType::STEVE;
    std::vector<EntityVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<ModelPartDef> parts;

    // Computes world-space (or entity-local) transform for each part given local pose rotations.
    void compute_part_matrices(const Mat4& entity_world,
                               const std::vector<Vec3>& part_rotations,
                               std::vector<Mat4>& out_matrices) const;
};

EntityModelMesh build_entity_model(EntityModelType type);

} // namespace vox
