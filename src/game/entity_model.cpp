#include "entity_model.h"
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>

namespace vox {
namespace {

constexpr float PX = 1.0f / 16.0f;

struct BoxSpec {
    Vec3 origin;   // in pixels relative to part pivot
    Vec3 size;     // w, h, d in pixels
    float u;
    float v;
    float inflate = 0.0f;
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
    const float u = b.u;
    const float v = b.v;

    auto uv = [&](float px, float py) -> Vec2 {
        return Vec2(px / tex_w, py / tex_h);
    };

    auto add_quad = [&](const Vec3& tl, const Vec3& bl, const Vec3& br, const Vec3& tr,
                        const Vec3& n,
                        float u0, float v0, float u1, float v1) {
        uint32_t base = uint32_t(verts.size());
        verts.push_back({tl, n, uv(u0, v0)});
        verts.push_back({bl, n, uv(u0, v1)});
        verts.push_back({br, n, uv(u1, v1)});
        verts.push_back({tr, n, uv(u1, v0)});
        indices.push_back(base + 0);
        indices.push_back(base + 1);
        indices.push_back(base + 2);
        indices.push_back(base + 0);
        indices.push_back(base + 2);
        indices.push_back(base + 3);
    };

    // Front (-Z)
    add_quad({x1, y1, z0}, {x1, y0, z0}, {x0, y0, z0}, {x0, y1, z0},
             {0, 0, -1}, u + d, v + d, u + d + w, v + d + h);
    // Back (+Z)
    add_quad({x0, y1, z1}, {x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1},
             {0, 0, 1}, u + 2 * d + w, v + d, u + 2 * d + 2 * w, v + d + h);
    // Right (+X)
    add_quad({x1, y1, z1}, {x1, y0, z1}, {x1, y0, z0}, {x1, y1, z0},
             {1, 0, 0}, u, v + d, u + d, v + d + h);
    // Left (-X)
    add_quad({x0, y1, z0}, {x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1},
             {-1, 0, 0}, u + d + w, v + d, u + 2 * d + w, v + d + h);
    // Top (+Y)
    add_quad({x1, y1, z1}, {x1, y1, z0}, {x0, y1, z0}, {x0, y1, z1},
             {0, 1, 0}, u + d, v, u + d + w, v + d);
    // Bottom (-Y)
    add_quad({x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}, {x0, y0, z0},
             {0, -1, 0}, u + d + w, v, u + d + 2 * w, v + d);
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

} // namespace vox
