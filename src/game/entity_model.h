#pragma once

#include "../core/types.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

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

struct EntityFaceUV {
    bool enabled = false;
    Vec2 uv_px{0.0f};
    Vec2 size_px{1.0f};
    uint8_t rotation_quarters = 0;
    bool mirror_x = false;
    bool mirror_y = false;
};

struct EntityCubeDef {
    Vec3 origin_px{0.0f};
    Vec3 size_px{1.0f};
    Vec2 uv_px{0.0f};
    std::array<EntityFaceUV, 6> faces{};
};

struct EntityModelPartInput {
    std::string name;
    int parent = -1;
    Vec3 pivot_px{0.0f};
    Vec3 base_rot{0.0f};
    std::vector<EntityCubeDef> cubes;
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
bool build_cuboid_entity_model(EntityModelType type, uint32_t texture_width, uint32_t texture_height,
                               const std::vector<EntityModelPartInput>& parts, EntityModelMesh& out_mesh,
                               std::string& out_error, bool build_geometry = true);
bool build_cuboid_entity_model_from_json(EntityModelType type, const nlohmann::json& model,
                                         EntityModelMesh& out_mesh, std::string& out_error, bool build_geometry = true);

} // namespace vox
