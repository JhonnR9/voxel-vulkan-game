#pragma once

#include "../render/renderer.h"
#include <string>

namespace vox {

struct GameSettings {
    int horiz_dist = 10;
    int vert_dist = 3;
    bool distance_fog_enabled = true;
    float fog_start_ratio = 0.55f;
    bool vsync = true;
    int max_fps = 0; // 0 = Unlimited
    bool shadows_enabled = true;
    int fsr_mode = static_cast<int>(FSRMode::NativeAA);
    int fsr_level = static_cast<int>(FSRMode::NativeAA);
    int aa_mode = static_cast<int>(AAMode::FSR3);
    bool use_fsr4 = true;
    bool frame_gen = false;
    bool rt_shadows = false;
    bool rt_reflections = false;
    bool rt_ao = false;
    bool fullscreen = false;
    int res_index = 0;
    float master_volume = 1.0f;
    float music_volume = 1.0f;
    float sfx_volume = 1.0f;
    bool cheats = false;
    float console_opacity = 0.5f;

    static std::string file_path();
    bool load();
    bool save() const;
};

} // namespace vox
