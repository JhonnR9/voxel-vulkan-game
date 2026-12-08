#include "day_night.h"
#include <algorithm>
#include <cmath>

namespace vox {

float DayNightCycle::smoothstep(float e0, float e1, float x) {
    float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

void DayNightCycle::set_hour(float h) {
    hour = std::fmod(std::fmod(h, 24.0f) + 24.0f, 24.0f);
    float span = std::clamp(day_ratio, 0.1f, 0.9f);
    float offset = std::fmod(std::fmod(hour - 6.0f, 24.0f) + 24.0f, 24.0f);
    float phase = (offset < 12.0f)
                      ? (offset / 12.0f * span)
                      : (span + (offset - 12.0f) / 12.0f * (1.0f - span));
    tempo_ = phase * std::max(duration_sec, 60.0f);
}

void DayNightCycle::update(float dt) {
    float dur = std::max(duration_sec, 60.0f);
    float span = std::clamp(day_ratio, 0.1f, 0.9f);
    tempo_ = std::fmod(tempo_ + dt * time_scale, dur);
    float phase = tempo_ / dur;
    float h = (phase < span)
                  ? (phase / span * 12.0f)
                  : (12.0f + (phase - span) / (1.0f - span) * 12.0f);
    hour = std::fmod(6.0f + h, 24.0f);
}

LightingState DayNightCycle::state() const {
    constexpr float TAU = 6.28318530718f;
    float elevation = std::sin((hour - 6.0f) / 24.0f * TAU);
    float daylight = smoothstep(-0.08f, 0.28f, elevation);
    float twilight = smoothstep(-0.20f, -0.01f, elevation) * (1.0f - smoothstep(0.02f, 0.45f, elevation));

    // Sun direction from pitch & yaw (-25 deg)
    float pitch_rad = -glm::radians((hour - 6.0f) * 15.0f);
    float yaw_rad = glm::radians(-25.0f);
    Mat4 rot = glm::rotate(Mat4(1.0f), yaw_rad, Vec3(0, 1, 0)) *
               glm::rotate(Mat4(1.0f), pitch_rad, Vec3(1, 0, 0));
    Vec3 sun_dir = glm::normalize(Vec3(rot * Vec4(0.0f, 0.0f, 1.0f, 0.0f)));
    Vec3 moon_dir = -sun_dir;

    LightingState s;
    s.daylight = daylight;
    s.twilight = twilight;
    s.sun_dir = sun_dir;
    s.moon_dir = moon_dir;
    s.sun_energy = smoothstep(-0.02f, 0.35f, elevation) * 1.05f;
    s.sun_color = glm::mix(Vec3(1.0f, 0.96f, 0.88f), Vec3(1.0f, 0.57f, 0.30f), twilight * 0.8f);
    s.moon_color = Vec3(0.55f, 0.72f, 1.0f);
    s.moon_energy = smoothstep(0.05f, 0.55f, -elevation) * moon_light;
    s.ambient_color = glm::mix(Vec3(0.42f, 0.58f, 0.92f), Vec3(0.78f, 0.84f, 0.94f), daylight);
    s.ambient_energy = glm::mix(night_ambient, 0.45f, daylight);
    s.fog_color = glm::mix(
        glm::mix(Vec3(0.025f, 0.045f, 0.09f), Vec3(0.57f, 0.68f, 0.81f), daylight),
        Vec3(0.68f, 0.40f, 0.29f), twilight * 0.35f);
    return s;
}

} // namespace vox
