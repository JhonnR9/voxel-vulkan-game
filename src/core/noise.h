#pragma once

#include <cmath>
#include <cstdint>
#include <algorithm>

namespace vox {

class FastNoise {
public:
    enum class NoiseType {
        Perlin,
        Simplex
    };

    void set_noise_type(NoiseType type) { type_ = type; }
    void set_seed(int32_t seed) { seed_ = seed; }
    void set_frequency(float freq) { frequency_ = freq; }
    void set_fractal_octaves(int octaves) { octaves_ = std::clamp(octaves, 1, 10); }
    void set_fractal_lacunarity(float lacunarity) { lacunarity_ = std::clamp(lacunarity, 1.5f, 3.0f); }
    void set_fractal_gain(float gain) { gain_ = std::clamp(gain, 0.1f, 0.9f); }

    float get_noise_2d(float x, float y) const {
        float fx = x * frequency_;
        float fy = y * frequency_;
        float sum = 0.0f;
        float amp = 1.0f;
        float max_amp = 0.0f;
        int seed = seed_;

        for (int i = 0; i < octaves_; ++i) {
            float n = (type_ == NoiseType::Perlin)
                          ? perlin_2d(fx, fy, seed++)
                          : simplex_2d(fx, fy, seed++);
            sum += n * amp;
            max_amp += amp;
            fx *= lacunarity_;
            fy *= lacunarity_;
            amp *= gain_;
        }
        return max_amp > 0.0f ? (sum / max_amp) : 0.0f;
    }

    float get_noise_3d(float x, float y, float z) const {
        float fx = x * frequency_;
        float fy = y * frequency_;
        float fz = z * frequency_;
        float sum = 0.0f;
        float amp = 1.0f;
        float max_amp = 0.0f;
        int seed = seed_;

        for (int i = 0; i < octaves_; ++i) {
            float n = simplex_3d(fx, fy, fz, seed++);
            sum += n * amp;
            max_amp += amp;
            fx *= lacunarity_;
            fy *= lacunarity_;
            fz *= lacunarity_;
            amp *= gain_;
        }
        return max_amp > 0.0f ? (sum / max_amp) : 0.0f;
    }

private:
    NoiseType type_ = NoiseType::Simplex;
    int32_t seed_ = 1337;
    float frequency_ = 0.01f;
    int octaves_ = 3;
    float lacunarity_ = 2.0f;
    float gain_ = 0.5f;

    static constexpr int PRIME_X = 501125321;
    static constexpr int PRIME_Y = 1136930381;
    static constexpr int PRIME_Z = 1720413743;

    static int hash_2d(int seed, int x_primed, int y_primed) {
        int hash = seed ^ x_primed ^ y_primed;
        hash *= 0x27d4eb2d;
        return hash;
    }

    static int hash_3d(int seed, int x_primed, int y_primed, int z_primed) {
        int hash = seed ^ x_primed ^ y_primed ^ z_primed;
        hash *= 0x27d4eb2d;
        return hash;
    }

    static float grad_3d(int seed, int x_primed, int y_primed, int z_primed, float xd, float yd, float zd) {
        int hash = hash_3d(seed, x_primed, y_primed, z_primed);
        hash ^= hash >> 15;
        int idx = (hash & 15) * 3;
        static constexpr float GRADIENTS_3D[48] = {
            1, 1, 0,  -1, 1, 0,   1,-1, 0,  -1,-1, 0,
            1, 0, 1,  -1, 0, 1,   1, 0,-1,  -1, 0,-1,
            0, 1, 1,   0,-1, 1,   0, 1,-1,   0,-1,-1,
            1, 1, 0,   0,-1, 1,  -1, 1, 0,   0,-1,-1
        };
        return xd * GRADIENTS_3D[idx] + yd * GRADIENTS_3D[idx + 1] + zd * GRADIENTS_3D[idx + 2];
    }

    static float grad_2d(int seed, int x_primed, int y_primed, float xd, float yd) {
        int hash = hash_2d(seed, x_primed, y_primed);
        hash ^= hash >> 15;
        hash &= 127 << 1;

        static constexpr float GRADIENTS_2D[16] = {
            1, 1, -1, 1, 1, -1, -1, -1,
            1, 0, -1, 0, 0, 1, 0, -1
        };
        int idx = (hash & 14);
        return xd * GRADIENTS_2D[idx] + yd * GRADIENTS_2D[idx + 1];
    }

    static float lerp(float a, float b, float t) { return a + t * (b - a); }
    static float quintic(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }

    static float perlin_2d(float x, float y, int seed) {
        int x0 = static_cast<int>(std::floor(x));
        int y0 = static_cast<int>(std::floor(y));
        float xd0 = x - static_cast<float>(x0);
        float yd0 = y - static_cast<float>(y0);
        float xd1 = xd0 - 1.0f;
        float yd1 = yd0 - 1.0f;

        float xs = quintic(xd0);
        float ys = quintic(yd0);

        int x0p = x0 * PRIME_X;
        int y0p = y0 * PRIME_Y;
        int x1p = x0p + PRIME_X;
        int y1p = y0p + PRIME_Y;

        float xf0 = lerp(grad_2d(seed, x0p, y0p, xd0, yd0), grad_2d(seed, x1p, y0p, xd1, yd0), xs);
        float xf1 = lerp(grad_2d(seed, x0p, y1p, xd0, yd1), grad_2d(seed, x1p, y1p, xd1, yd1), xs);

        return lerp(xf0, xf1, ys) * 1.4247691104677813f;
    }

    static float simplex_2d(float x, float y, int seed) {
        static constexpr float SQRT3 = 1.73205080756887729352f;
        static constexpr float G2 = (3.0f - SQRT3) / 6.0f;
        static constexpr float F2 = 0.5f * (SQRT3 - 1.0f);

        float s = (x + y) * F2;
        int i = static_cast<int>(std::floor(x + s));
        int j = static_cast<int>(std::floor(y + s));
        float t = static_cast<float>(i + j) * G2;

        float x0 = x - (static_cast<float>(i) - t);
        float y0 = y - (static_cast<float>(j) - t);

        int i1 = (x0 > y0) ? 1 : 0;
        int j1 = 1 - i1;

        float x1 = x0 - static_cast<float>(i1) + G2;
        float y1 = y0 - static_cast<float>(j1) + G2;
        float x2 = x0 - 1.0f + 2.0f * G2;
        float y2 = y0 - 1.0f + 2.0f * G2;

        int ip = i * PRIME_X;
        int jp = j * PRIME_Y;

        float n0 = 0.0f, n1 = 0.0f, n2 = 0.0f;

        float t0 = 0.5f - x0 * x0 - y0 * y0;
        if (t0 > 0.0f) {
            t0 *= t0;
            n0 = t0 * t0 * grad_2d(seed, ip, jp, x0, y0);
        }

        float t1 = 0.5f - x1 * x1 - y1 * y1;
        if (t1 > 0.0f) {
            t1 *= t1;
            n1 = t1 * t1 * grad_2d(seed, ip + i1 * PRIME_X, jp + j1 * PRIME_Y, x1, y1);
        }

        float t2 = 0.5f - x2 * x2 - y2 * y2;
        if (t2 > 0.0f) {
            t2 *= t2;
            n2 = t2 * t2 * grad_2d(seed, ip + PRIME_X, jp + PRIME_Y, x2, y2);
        }

        return 38.283687591552734375f * (n0 + n1 + n2);
    }

    static float simplex_3d(float x, float y, float z, int seed) {
        static constexpr float F3 = 1.0f / 3.0f;
        static constexpr float G3 = 1.0f / 6.0f;

        float s = (x + y + z) * F3;
        int i = static_cast<int>(std::floor(x + s));
        int j = static_cast<int>(std::floor(y + s));
        int k = static_cast<int>(std::floor(z + s));
        float t = static_cast<float>(i + j + k) * G3;

        float x0 = x - (static_cast<float>(i) - t);
        float y0 = y - (static_cast<float>(j) - t);
        float z0 = z - (static_cast<float>(k) - t);

        int i1, j1, k1, i2, j2, k2;
        if (x0 >= y0) {
            if (y0 >= z0) { i1 = 1; j1 = 0; k1 = 0; i2 = 1; j2 = 1; k2 = 0; }
            else if (x0 >= z0) { i1 = 1; j1 = 0; k1 = 0; i2 = 1; j2 = 0; k2 = 1; }
            else { i1 = 0; j1 = 0; k1 = 1; i2 = 1; j2 = 0; k2 = 1; }
        } else {
            if (y0 < z0) { i1 = 0; j1 = 0; k1 = 1; i2 = 0; j2 = 1; k2 = 1; }
            else if (x0 < z0) { i1 = 0; j1 = 1; k1 = 0; i2 = 0; j2 = 1; k2 = 1; }
            else { i1 = 0; j1 = 1; k1 = 0; i2 = 1; j2 = 1; k2 = 0; }
        }

        float x1 = x0 - static_cast<float>(i1) + G3;
        float y1 = y0 - static_cast<float>(j1) + G3;
        float z1 = z0 - static_cast<float>(k1) + G3;
        float x2 = x0 - static_cast<float>(i2) + 2.0f * G3;
        float y2 = y0 - static_cast<float>(j2) + 2.0f * G3;
        float z2 = z0 - static_cast<float>(k2) + 2.0f * G3;
        float x3 = x0 - 1.0f + 3.0f * G3;
        float y3 = y0 - 1.0f + 3.0f * G3;
        float z3 = z0 - 1.0f + 3.0f * G3;

        int ip = i * PRIME_X;
        int jp = j * PRIME_Y;
        int kp = k * PRIME_Z;

        auto corner = [&](float dx, float dy, float dz, int xp, int yp, int zp) -> float {
            float c = 0.6f - dx * dx - dy * dy - dz * dz;
            if (c <= 0.0f) return 0.0f;
            c *= c;
            return c * c * grad_3d(seed, xp, yp, zp, dx, dy, dz);
        };

        float n0 = corner(x0, y0, z0, ip, jp, kp);
        float n1 = corner(x1, y1, z1, ip + i1 * PRIME_X, jp + j1 * PRIME_Y, kp + k1 * PRIME_Z);
        float n2 = corner(x2, y2, z2, ip + i2 * PRIME_X, jp + j2 * PRIME_Y, kp + k2 * PRIME_Z);
        float n3 = corner(x3, y3, z3, ip + PRIME_X, jp + PRIME_Y, kp + PRIME_Z);

        return 32.0f * (n0 + n1 + n2 + n3);
    }
};

} // namespace vox
