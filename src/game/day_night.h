#pragma once

#include "../core/types.h"

namespace vox {

struct LightingState {
    float daylight = 1.0f;
    float twilight = 0.0f;
    Vec3 sun_dir{0.0f, 1.0f, 0.0f};
    Vec3 moon_dir{0.0f, -1.0f, 0.0f};
    Vec3 sun_color{1.0f, 0.96f, 0.88f};
    float sun_energy = 1.0f;
    Vec3 moon_color{0.48f, 0.62f, 1.0f};
    float moon_energy = 0.0f;
    Vec3 ambient_color{0.78f, 0.84f, 0.94f};
    float ambient_energy = 0.45f;
    Vec3 fog_color{0.57f, 0.68f, 0.81f};
};

class DayNightCycle {
public:
    float duration_sec = 600.0f; // 10 minutes full cycle (or 1200s = 20m)
    float day_ratio = 0.65f;
    float hour = 8.0f;
    float time_scale = 1.0f;
    float night_ambient = 0.24f;
    float moon_light = 0.32f;

    void set_hour(float h);
    void update(float dt);
    LightingState state() const;

private:
    float tempo_ = 0.0f;
    static float smoothstep(float edge0, float edge1, float x);
};

} // namespace vox
