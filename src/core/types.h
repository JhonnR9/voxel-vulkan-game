#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <cstdint>
#include <functional>

namespace vox {

using Vec2 = glm::vec2;
using Vec3 = glm::vec3;
using Vec4 = glm::vec4;
using IVec2 = glm::ivec2;
using IVec3 = glm::ivec3;
using Mat4 = glm::mat4;

struct Color {
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    float a = 1.0f;

    Color() = default;
    Color(float r, float g, float b, float a = 1.0f) : r(r), g(g), b(b), a(a) {}
};

enum class CubeFace : uint8_t {
    F = 0, // +Z
    B = 1, // -Z
    L = 2, // -X
    R = 3, // +X
    U = 4, // +Y
    D = 5  // -Y
};

struct IVec3Hash {
    size_t operator()(const IVec3& v) const noexcept {
        size_t h1 = std::hash<int32_t>{}(v.x);
        size_t h2 = std::hash<int32_t>{}(v.y);
        size_t h3 = std::hash<int32_t>{}(v.z);
        size_t h = h1;
        h ^= h2 + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        h ^= h3 + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        return h;
    }
};

} // namespace vox
