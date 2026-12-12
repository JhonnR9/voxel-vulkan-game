#include "entity_model.h"
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>

namespace vox {
namespace {

constexpr float PX = 1.0f / 16.0f;

struct BoxSpec {
    Vec3 origin;
    Vec3 size;
    float u;
    float v;
    float inflate = 0.0f;
    std::array<EntityFaceUV, 6> faces{};
};

void append_box(std::vector<EntityVertex>& verts,
                std::vector<uint32_t>& indices,
                const BoxSpec& b,
                float tex_w,
                float tex_h,
                float scale) {
    const float s = PX * scale;
    const float inf = b.inflate * s;
    const float x0 = b.origin.x * s - inf;
    const float y0 = b.origin.y * s - inf;
    const float z0 = b.origin.z * s - inf;
    const float x1 = (b.origin.x + b.size.x) * s + inf;
    const float y1 = (b.origin.y + b.size.y) * s + inf;
    const float z1 = (b.origin.z + b.size.z) * s + inf;
    const float w = b.size.x;
    const float h = b.size.y;
    const float d = b.size.z;

    auto default_uv = [&](float px, float py) { return Vec2(px / tex_w, py / tex_h); };
    auto add_quad = [&](size_t face, const Vec3& tl, const Vec3& bl, const Vec3& br, const Vec3& tr,
                        const Vec3& normal, float u0, float v0, float u1, float v1) {
        const auto& override = b.faces[face];
        const float region_u = override.enabled ? override.uv_px.x : u0;
        const float region_v = override.enabled ? override.uv_px.y : v0;
        const float region_w = override.enabled ? override.size_px.x : u1 - u0;
        const float region_h = override.enabled ? override.size_px.y : v1 - v0;
        const Vec2 corners[4] = {{0, 0}, {0, 1}, {1, 1}, {1, 0}};
        Vec2 mapped[4];
        for (size_t corner = 0; corner < 4; ++corner) {
            float cx = corners[corner].x;
            float cy = corners[corner].y;
            if (override.enabled) {
                if (override.mirror_x) cx = 1.0f - cx;
                if (override.mirror_y) cy = 1.0f - cy;
                switch (override.rotation_quarters % 4) {
                    case 1: { const float old_x = cx; cx = 1.0f - cy; cy = old_x; break; }
                    case 2: cx = 1.0f - cx; cy = 1.0f - cy; break;
                    case 3: { const float old_x = cx; cx = cy; cy = 1.0f - old_x; break; }
                    default: break;
                }
            }
            mapped[corner] = default_uv(region_u + cx * region_w, region_v + cy * region_h);
        }
        const uint32_t base = static_cast<uint32_t>(verts.size());
        verts.push_back({tl, normal, mapped[0]});
        verts.push_back({bl, normal, mapped[1]});
        verts.push_back({br, normal, mapped[2]});
        verts.push_back({tr, normal, mapped[3]});
        indices.insert(indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    };

    add_quad(0, {x1, y1, z0}, {x1, y0, z0}, {x0, y0, z0}, {x0, y1, z0},
             {0, 0, -1}, b.u + d, b.v + d, b.u + d + w, b.v + d + h);
    add_quad(1, {x0, y1, z1}, {x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1},
             {0, 0, 1}, b.u + 2 * d + w, b.v + d, b.u + 2 * d + 2 * w, b.v + d + h);
    add_quad(2, {x1, y1, z1}, {x1, y0, z1}, {x1, y0, z0}, {x1, y1, z0},
             {1, 0, 0}, b.u, b.v + d, b.u + d, b.v + d + h);
    add_quad(3, {x0, y1, z0}, {x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1},
             {-1, 0, 0}, b.u + d + w, b.v + d, b.u + 2 * d + w, b.v + d + h);
    add_quad(4, {x1, y1, z1}, {x1, y1, z0}, {x0, y1, z0}, {x0, y1, z1},
             {0, 1, 0}, b.u + d, b.v, b.u + d + w, b.v + d);
    add_quad(5, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}, {x0, y0, z0},
             {0, -1, 0}, b.u + d + w, b.v, b.u + d + 2 * w, b.v + d);
}

int add_part(EntityModelMesh& m,
             const std::string& name,
             int parent,
             const Vec3& pivot_px,
             const Vec3& base_rot,
             const std::vector<BoxSpec>& boxes,
             float tex_w,
             float tex_h,
             float scale) {
    ModelPartDef p;
    p.name = name;
    p.parent = parent;
    p.pivot = pivot_px * (PX * scale);
    p.base_rot = base_rot;
    p.first_index = uint32_t(m.indices.size());
    for (const auto& b : boxes) {
        append_box(m.vertices, m.indices, b, tex_w, tex_h, scale);
    }
    p.index_count = uint32_t(m.indices.size()) - p.first_index;
    m.parts.push_back(std::move(p));
    return int(m.parts.size()) - 1;
}

} // namespace

void EntityModelMesh::compute_part_matrices(const Mat4& entity_world,
                                            const std::vector<Vec3>& part_rotations,
                                            std::vector<Mat4>& out_matrices) const {
    out_matrices.resize(parts.size());
    for (size_t i = 0; i < parts.size(); ++i) {
        const auto& p = parts[i];
        Vec3 rot = p.base_rot + (i < part_rotations.size() ? part_rotations[i] : Vec3(0.0f));
        Mat4 local = glm::translate(Mat4(1.0f), p.pivot);
        if (rot.z != 0.0f) local = glm::rotate(local, rot.z, Vec3(0.0f, 0.0f, 1.0f));
        if (rot.y != 0.0f) local = glm::rotate(local, rot.y, Vec3(0.0f, 1.0f, 0.0f));
        if (rot.x != 0.0f) local = glm::rotate(local, rot.x, Vec3(1.0f, 0.0f, 0.0f));
        if (p.parent >= 0 && size_t(p.parent) < i) {
            out_matrices[i] = out_matrices[p.parent] * local;
        } else {
            out_matrices[i] = entity_world * local;
        }
    }
}

EntityModelMesh build_entity_model(EntityModelType type) {
    EntityModelMesh m;
    m.type = type;

    switch (type) {
        case EntityModelType::STEVE: {
            const float tw = 64.0f, th = 64.0f, sc = 0.9375f;
            // 0: Body (root pivot at waist/hips y=12px or chest y=24px)
            int body = add_part(m, "body", -1, {0, 24, 0}, {0, 0, 0}, {
                {{-4, -12, -2}, {8, 12, 4}, 16, 16, 0.0f},
                {{-4, -12, -2}, {8, 12, 4}, 16, 32, 0.25f}, // jacket
            }, tw, th, sc);
            // 1: Head (child of body at neck 0,0,0)
            add_part(m, "head", body, {0, 0, 0}, {0, 0, 0}, {
                {{-4, 0, -4}, {8, 8, 8}, 0, 0, 0.0f},
                {{-4, 0, -4}, {8, 8, 8}, 32, 0, 0.5f}, // hat
            }, tw, th, sc);
            // 2: RightArm (+X)
            add_part(m, "right_arm", body, {5, -2, 0}, {0, 0, 0}, {
                {{-1, -10, -2}, {4, 12, 4}, 40, 16, 0.0f},
                {{-1, -10, -2}, {4, 12, 4}, 40, 32, 0.25f},
            }, tw, th, sc);
            // 3: LeftArm (-X)
            add_part(m, "left_arm", body, {-5, -2, 0}, {0, 0, 0}, {
                {{-3, -10, -2}, {4, 12, 4}, 32, 48, 0.0f},
                {{-3, -10, -2}, {4, 12, 4}, 48, 48, 0.25f},
            }, tw, th, sc);
            // 4: RightLeg (+X)
            add_part(m, "right_leg", -1, {1.9f, 12, 0}, {0, 0, 0}, {
                {{-2, -12, -2}, {4, 12, 4}, 0, 16, 0.0f},
                {{-2, -12, -2}, {4, 12, 4}, 0, 32, 0.25f},
            }, tw, th, sc);
            // 5: LeftLeg (-X)
            add_part(m, "left_leg", -1, {-1.9f, 12, 0}, {0, 0, 0}, {
                {{-2, -12, -2}, {4, 12, 4}, 16, 48, 0.0f},
                {{-2, -12, -2}, {4, 12, 4}, 0, 48, 0.25f},
            }, tw, th, sc);
            break;
        }

        case EntityModelType::PIG: {
            const float tw = 64.0f, th = 32.0f, sc = 1.0f;
            const float half_pi = 1.5707963f;
            // 0: Body (-PI/2 puts +Z back UV on top +Y, -Z belly UV on bottom -Y)
            add_part(m, "body", -1, {0, 10, 0}, {-half_pi, 0, 0}, {
                {{-5, -8, -4}, {10, 16, 8}, 28, 8, 0.0f},
            }, tw, th, sc);
            // 1: Head
            add_part(m, "head", -1, {0, 12, -6}, {0, 0, 0}, {
                {{-4, -4, -8}, {8, 8, 8}, 0, 0, 0.0f},
                {{-2, -3, -9}, {4, 3, 1}, 16, 16, 0.0f}, // snout
            }, tw, th, sc);
            // 2..5: Legs
            add_part(m, "leg_rf", -1, {3, 6, -5}, {0, 0, 0}, {{{-2, -6, -2}, {4, 6, 4}, 0, 16}}, tw, th, sc);
            add_part(m, "leg_lf", -1, {-3, 6, -5}, {0, 0, 0}, {{{-2, -6, -2}, {4, 6, 4}, 0, 16}}, tw, th, sc);
            add_part(m, "leg_rb", -1, {3, 6, 7}, {0, 0, 0}, {{{-2, -6, -2}, {4, 6, 4}, 0, 16}}, tw, th, sc);
            add_part(m, "leg_lb", -1, {-3, 6, 7}, {0, 0, 0}, {{{-2, -6, -2}, {4, 6, 4}, 0, 16}}, tw, th, sc);
            break;
        }

        case EntityModelType::COW: {
            const float tw = 64.0f, th = 32.0f, sc = 1.0f;
            const float half_pi = 1.5707963f;
            // 0: Body (-PI/2 puts back UV on +Y, belly & udder on -Y)
            add_part(m, "body", -1, {0, 17, 2}, {-half_pi, 0, 0}, {
                {{-6, -10, -5}, {12, 18, 10}, 18, 4, 0.0f},
                {{-2, -8, -6}, {4, 6, 1}, 52, 0, 0.0f}, // udder
            }, tw, th, sc);
            // 1: Head
            add_part(m, "head", -1, {0, 20, -8}, {0, 0, 0}, {
                {{-4, -4, -6}, {8, 8, 6}, 0, 0, 0.0f},
                {{4, 2, -4}, {1, 3, 1}, 22, 0, 0.0f},  // right horn
                {{-5, 2, -4}, {1, 3, 1}, 22, 0, 0.0f}, // left horn
            }, tw, th, sc);
            // 2..5: Legs
            add_part(m, "leg_rf", -1, {4, 12, -6}, {0, 0, 0}, {{{-2, -12, -2}, {4, 12, 4}, 0, 16}}, tw, th, sc);
            add_part(m, "leg_lf", -1, {-4, 12, -6}, {0, 0, 0}, {{{-2, -12, -2}, {4, 12, 4}, 0, 16}}, tw, th, sc);
            add_part(m, "leg_rb", -1, {4, 12, 7}, {0, 0, 0}, {{{-2, -12, -2}, {4, 12, 4}, 0, 16}}, tw, th, sc);
            add_part(m, "leg_lb", -1, {-4, 12, 7}, {0, 0, 0}, {{{-2, -12, -2}, {4, 12, 4}, 0, 16}}, tw, th, sc);
            break;
        }

        case EntityModelType::SHEEP: {
            const float tw = 64.0f, th = 64.0f, sc = 1.0f;
            const float half_pi = 1.5707963f;
            // 0: Body (skin + wool overlay, -PI/2 puts back on +Y and belly on -Y)
            add_part(m, "body", -1, {0, 17, 2}, {-half_pi, 0, 0}, {
                {{-4, -8, -3}, {8, 16, 6}, 28, 8, 0.0f},
                {{-4, -8, -3}, {8, 16, 6}, 28, 40, 1.75f}, // wool
            }, tw, th, sc);
            // 1: Head (skin + wool crown)
            add_part(m, "head", -1, {0, 18, -8}, {0, 0, 0}, {
                {{-3, -3, -6}, {6, 6, 8}, 0, 0, 0.0f},
                {{-3, -3, -4}, {6, 6, 6}, 0, 32, 0.6f}, // wool head
            }, tw, th, sc);
            // 2..5: Legs (skin + wool cuffs)
            add_part(m, "leg_rf", -1, {3, 12, -5}, {0, 0, 0}, {
                {{-2, -12, -2}, {4, 12, 4}, 0, 16, 0.0f},
                {{-2, -6, -2}, {4, 6, 4}, 0, 48, 0.5f},
            }, tw, th, sc);
            add_part(m, "leg_lf", -1, {-3, 12, -5}, {0, 0, 0}, {
                {{-2, -12, -2}, {4, 12, 4}, 0, 16, 0.0f},
                {{-2, -6, -2}, {4, 6, 4}, 0, 48, 0.5f},
            }, tw, th, sc);
            add_part(m, "leg_rb", -1, {3, 12, 7}, {0, 0, 0}, {
                {{-2, -12, -2}, {4, 12, 4}, 0, 16, 0.0f},
                {{-2, -6, -2}, {4, 6, 4}, 0, 48, 0.5f},
            }, tw, th, sc);
            add_part(m, "leg_lb", -1, {-3, 12, 7}, {0, 0, 0}, {
                {{-2, -12, -2}, {4, 12, 4}, 0, 16, 0.0f},
                {{-2, -6, -2}, {4, 6, 4}, 0, 48, 0.5f},
            }, tw, th, sc);
            break;
        }

        case EntityModelType::SPIDER: {
            const float tw = 64.0f, th = 32.0f, sc = 1.0f;
            // 0: Thorax (body)
            add_part(m, "body", -1, {0, 9, 0}, {0, 0, 0}, {
                {{-3, -3, -3}, {6, 6, 6}, 0, 0, 0.0f},
            }, tw, th, sc);
            // 1: Head
            add_part(m, "head", -1, {0, 9, -3}, {0, 0, 0}, {
                {{-4, -4, -8}, {8, 8, 8}, 32, 4, 0.0f},
            }, tw, th, sc);
            // 2: Abdomen
            add_part(m, "abdomen", -1, {0, 9, 9}, {0, 0, 0}, {
                {{-5, -4, -6}, {10, 8, 12}, 0, 12, 0.0f},
            }, tw, th, sc);
            // 3..6: Right legs (+X), 7..10: Left legs (-X)
            const float y_angles[4] = {-0.785f, -0.393f, 0.393f, 0.785f};
            const float z_offsets[4] = {-2.0f, -0.5f, 1.0f, 2.5f};
            for (int i = 0; i < 4; ++i) {
                add_part(m, "leg_r" + std::to_string(i), -1, {4, 9, z_offsets[i]}, {0, -y_angles[i], -0.785f}, {
                    {{-1, -1, -1}, {16, 2, 2}, 18, 0, 0.0f},
                }, tw, th, sc);
            }
            for (int i = 0; i < 4; ++i) {
                add_part(m, "leg_l" + std::to_string(i), -1, {-4, 9, z_offsets[i]}, {0, y_angles[i], 0.785f}, {
                    {{-15, -1, -1}, {16, 2, 2}, 18, 0, 0.0f},
                }, tw, th, sc);
            }
            break;
        }

        case EntityModelType::SKELETON: {
            const float tw = 64.0f, th = 32.0f, sc = 0.9375f;
            int body = add_part(m, "body", -1, {0, 24, 0}, {0, 0, 0}, {
                {{-4, -12, -2}, {8, 12, 4}, 16, 16, 0.0f},
            }, tw, th, sc);
            add_part(m, "head", body, {0, 0, 0}, {0, 0, 0}, {
                {{-4, 0, -4}, {8, 8, 8}, 0, 0, 0.0f},
            }, tw, th, sc);
            // Skeleton holds arms forward (-Z) like Minecraft
            add_part(m, "right_arm", body, {5, -2, 0}, {1.3f, 0, 0}, {
                {{-1, -10, -1}, {2, 12, 2}, 40, 16, 0.0f},
            }, tw, th, sc);
            add_part(m, "left_arm", body, {-5, -2, 0}, {1.3f, 0, 0}, {
                {{-1, -10, -1}, {2, 12, 2}, 40, 16, 0.0f},
            }, tw, th, sc);
            add_part(m, "right_leg", -1, {2, 12, 0}, {0, 0, 0}, {
                {{-1, -12, -1}, {2, 12, 2}, 0, 16, 0.0f},
            }, tw, th, sc);
            add_part(m, "left_leg", -1, {-2, 12, 0}, {0, 0, 0}, {
                {{-1, -12, -1}, {2, 12, 2}, 0, 16, 0.0f},
            }, tw, th, sc);
            break;
        }

        default:
            break;
    }
    return m;
}

bool build_cuboid_entity_model(EntityModelType type, uint32_t texture_width, uint32_t texture_height,
                               const std::vector<EntityModelPartInput>& inputs, EntityModelMesh& out_mesh,
                               std::string& out_error, bool build_geometry) {
    if (texture_width == 0 || texture_height == 0 || texture_width > 4096 || texture_height > 4096 ||
        inputs.empty() || inputs.size() > 128) {
        out_error = "Cube model texture dimensions or part count are invalid";
        return false;
    }

    const uint32_t expected_width = 64;
    const uint32_t expected_height = type == EntityModelType::STEVE || type == EntityModelType::SHEEP ? 64u : 32u;
    if (texture_width != expected_width || texture_height != expected_height) {
        out_error = "Cube model texture_size must match the selected built-in texture";
        return false;
    }

    EntityModelMesh mesh;
    mesh.type = type;
    size_t total_cubes = 0;
    for (size_t part_index = 0; part_index < inputs.size(); ++part_index) {
        const auto& input = inputs[part_index];
        if (input.name.empty() || input.name.size() > 64 || input.parent < -1 ||
            input.parent >= static_cast<int>(part_index) || input.cubes.size() > 128 ||
            total_cubes + input.cubes.size() > 512) {
            out_error = "Cube model part name, hierarchy or total cube count is invalid";
            return false;
        }
        total_cubes += input.cubes.size();
        const auto finite_vec3 = [](const Vec3& value) {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        };
        if (!finite_vec3(input.pivot_px) || !finite_vec3(input.base_rot) ||
            std::abs(input.pivot_px.x) > 256.0f || std::abs(input.pivot_px.y) > 256.0f || std::abs(input.pivot_px.z) > 256.0f ||
            std::abs(input.base_rot.x) > 6.28319f || std::abs(input.base_rot.y) > 6.28319f || std::abs(input.base_rot.z) > 6.28319f) {
            out_error = "Cube model pivot or rotation is outside the supported range";
            return false;
        }
        std::vector<BoxSpec> boxes;
        boxes.reserve(input.cubes.size());
        for (const auto& cube : input.cubes) {
            if (!finite_vec3(cube.origin_px) || !finite_vec3(cube.size_px) ||
                !std::isfinite(cube.uv_px.x) || !std::isfinite(cube.uv_px.y) ||
                cube.origin_px.x < -256.0f || cube.origin_px.x > 256.0f ||
                cube.origin_px.y < -256.0f || cube.origin_px.y > 256.0f ||
                cube.origin_px.z < -256.0f || cube.origin_px.z > 256.0f ||
                cube.size_px.x <= 0.0f || cube.size_px.x > 256.0f ||
                cube.size_px.y <= 0.0f || cube.size_px.y > 256.0f ||
                cube.size_px.z <= 0.0f || cube.size_px.z > 256.0f ||
                cube.uv_px.x < 0.0f || cube.uv_px.y < 0.0f) {
                out_error = "Cube geometry or UV origin is outside the supported range";
                return false;
            }
            const float uv_right = cube.uv_px.x + 2.0f * cube.size_px.z + 2.0f * cube.size_px.x;
            const float uv_bottom = cube.uv_px.y + cube.size_px.z + cube.size_px.y;
            if (uv_right > static_cast<float>(texture_width) || uv_bottom > static_cast<float>(texture_height)) {
                out_error = "Cube's unfolded atlas UV region exceeds the configured texture dimensions";
                return false;
            }
            BoxSpec box{cube.origin_px, cube.size_px, cube.uv_px.x, cube.uv_px.y, 0.0f};
            for (const auto& face : cube.faces) {
                if (!face.enabled) continue;
                if (!std::isfinite(face.uv_px.x) || !std::isfinite(face.uv_px.y) ||
                    !std::isfinite(face.size_px.x) || !std::isfinite(face.size_px.y) ||
                    face.uv_px.x < 0.0f || face.uv_px.y < 0.0f ||
                    face.size_px.x <= 0.0f || face.size_px.y <= 0.0f || face.rotation_quarters > 3 ||
                    face.uv_px.x + face.size_px.x > static_cast<float>(texture_width) ||
                    face.uv_px.y + face.size_px.y > static_cast<float>(texture_height)) {
                    out_error = "Cube face UV region, dimensions or rotation are invalid";
                    return false;
                }
            }
            box.faces = cube.faces;
            boxes.push_back(std::move(box));
        }
        if (build_geometry) {
            add_part(mesh, input.name, input.parent, input.pivot_px, input.base_rot, boxes,
                     static_cast<float>(texture_width), static_cast<float>(texture_height), 1.0f);
        }
    }
    if (total_cubes == 0) {
        out_error = "Cube model has no renderable geometry";
        return false;
    }
    out_mesh = std::move(mesh);
    out_error.clear();
    return true;
}

bool build_cuboid_entity_model_from_json(EntityModelType type, const nlohmann::json& model,
                                         EntityModelMesh& out_mesh, std::string& out_error, bool build_geometry) {
    try {
        if (!model.is_object() || model.value("format", std::string{}) != "cubes_v1" ||
            !model.contains("texture_size") || !model["texture_size"].is_array() || model["texture_size"].size() != 2 ||
            !model["texture_size"][0].is_number_integer() || !model["texture_size"][1].is_number_integer() ||
            !model.contains("parts") || !model["parts"].is_array() || model["parts"].size() > 128) {
            out_error = "Cube model requires format=cubes_v1, texture_size [width,height], and at most 128 parts";
            return false;
        }
        const int64_t texture_width = model["texture_size"][0].get<int64_t>();
        const int64_t texture_height = model["texture_size"][1].get<int64_t>();
        if (texture_width <= 0 || texture_height <= 0 || texture_width > 4096 || texture_height > 4096) {
            out_error = "Cube model texture dimensions must be between 1 and 4096";
            return false;
        }
        const auto read_vector = [](const nlohmann::json& value, size_t count, std::vector<float>& out) {
            if (!value.is_array() || value.size() != count) return false;
            out.clear();
            out.reserve(count);
            for (const auto& component : value) {
                if (!component.is_number()) return false;
                out.push_back(component.get<float>());
            }
            return true;
        };
        std::vector<EntityModelPartInput> parts;
        parts.reserve(model["parts"].size());
        for (const auto& part_json : model["parts"]) {
            if (!part_json.is_object() || !part_json.contains("name") || !part_json["name"].is_string() ||
                !part_json.contains("parent") || !part_json["parent"].is_number_integer() ||
                !part_json.contains("pivot") || !part_json.contains("rotation") ||
                !part_json.contains("cubes") || !part_json["cubes"].is_array() || part_json["cubes"].size() > 128) {
                out_error = "Cube model part is missing name, parent, pivot, rotation, or cubes";
                return false;
            }
            EntityModelPartInput part;
            part.name = part_json["name"].get<std::string>();
            part.parent = part_json["parent"].get<int>();
            std::vector<float> components;
            if (!read_vector(part_json["pivot"], 3, components)) {
                out_error = "Cube model part pivot must be a numeric 3-vector";
                return false;
            }
            part.pivot_px = {components[0], components[1], components[2]};
            if (!read_vector(part_json["rotation"], 3, components)) {
                out_error = "Cube model part rotation must be a numeric 3-vector";
                return false;
            }
            part.base_rot = {components[0], components[1], components[2]};
            for (const auto& cube_json : part_json["cubes"]) {
                if (!cube_json.is_object() || !cube_json.contains("origin") || !cube_json.contains("size") || !cube_json.contains("uv")) {
                    out_error = "Cube model cube is missing origin, size, or uv";
                    return false;
                }
                EntityCubeDef cube;
                if (!read_vector(cube_json["origin"], 3, components)) {
                    out_error = "Cube origin must be a numeric 3-vector";
                    return false;
                }
                cube.origin_px = {components[0], components[1], components[2]};
                if (!read_vector(cube_json["size"], 3, components)) {
                    out_error = "Cube size must be a numeric 3-vector";
                    return false;
                }
                cube.size_px = {components[0], components[1], components[2]};
                if (!read_vector(cube_json["uv"], 2, components)) {
                    out_error = "Cube UV origin must be a numeric 2-vector";
                    return false;
                }
                cube.uv_px = {components[0], components[1]};
                if (cube_json.contains("faces")) {
                    const auto& faces_json = cube_json["faces"];
                    if (!faces_json.is_object()) {
                        out_error = "Cube faces must be an object with named face UV overrides";
                        return false;
                    }
                    const char* face_names[] = {"front", "back", "right", "left", "top", "bottom"};
                    for (size_t face_index = 0; face_index < cube.faces.size(); ++face_index) {
                        if (!faces_json.contains(face_names[face_index])) continue;
                        const auto& face_json = faces_json[face_names[face_index]];
                        if (!face_json.is_object() || !face_json.contains("uv") || !face_json.contains("size")) {
                            out_error = std::string("Cube face UV requires uv and size: ") + face_names[face_index];
                            return false;
                        }
                        std::vector<float> face_components;
                        if (!read_vector(face_json["uv"], 2, face_components)) {
                            out_error = std::string("Cube face UV origin must be a numeric 2-vector: ") + face_names[face_index];
                            return false;
                        }
                        EntityFaceUV& face = cube.faces[face_index];
                        face.enabled = true;
                        face.uv_px = {face_components[0], face_components[1]};
                        if (!read_vector(face_json["size"], 2, face_components)) {
                            out_error = std::string("Cube face UV size must be a numeric 2-vector: ") + face_names[face_index];
                            return false;
                        }
                        face.size_px = {face_components[0], face_components[1]};
                        if (face_json.contains("rotation")) {
                            if (!face_json["rotation"].is_number_integer() || face_json["rotation"] < 0 || face_json["rotation"] > 3) {
                                out_error = std::string("Cube face rotation must be a quarter turn: ") + face_names[face_index];
                                return false;
                            }
                            face.rotation_quarters = face_json["rotation"].get<uint8_t>();
                        }
                        if (face_json.contains("mirror_x")) {
                            if (!face_json["mirror_x"].is_boolean()) {
                                out_error = std::string("Cube face mirror_x must be boolean: ") + face_names[face_index];
                                return false;
                            }
                            face.mirror_x = face_json["mirror_x"].get<bool>();
                        }
                        if (face_json.contains("mirror_y")) {
                            if (!face_json["mirror_y"].is_boolean()) {
                                out_error = std::string("Cube face mirror_y must be boolean: ") + face_names[face_index];
                                return false;
                            }
                            face.mirror_y = face_json["mirror_y"].get<bool>();
                        }
                    }
                }
                part.cubes.push_back(cube);
            }
            parts.push_back(std::move(part));
        }
        return build_cuboid_entity_model(type, static_cast<uint32_t>(texture_width), static_cast<uint32_t>(texture_height),
                                         parts, out_mesh, out_error, build_geometry);
    } catch (const std::exception& exception) {
        out_error = std::string("Cube model JSON value is out of range: ") + exception.what();
        return false;
    }
}

} // namespace vox
