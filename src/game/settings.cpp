#include "settings.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace vox {

std::string GameSettings::file_path() {
#ifdef _WIN32
    const char* appdata = std::getenv("LOCALAPPDATA");
    if (!appdata) appdata = std::getenv("APPDATA");
    if (!appdata) appdata = std::getenv("USERPROFILE");
    std::string dir = appdata ? std::string(appdata) + "/vulkan-voxel-game" : ".";
#else
    const char* home = std::getenv("HOME");
    std::string dir = home ? std::string(home) + "/.local/share/vulkan-voxel-game" : ".";
#endif
    std::filesystem::create_directories(dir);
    return dir + "/settings.json";
}

bool GameSettings::load() {
    std::ifstream f(file_path());
    if (!f.is_open()) return false;
    nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
    if (!j.is_object()) return false;

    horiz_dist = std::clamp(j.value("horiz_dist", horiz_dist), 4, 30);
    vert_dist = std::clamp(j.value("vert_dist", vert_dist), 2, 6);
    distance_fog_enabled = j.value("distance_fog_enabled", distance_fog_enabled);
    fog_start_ratio = std::clamp(j.value("fog_start_ratio", fog_start_ratio), 0.45f, 0.75f);
    vsync = j.value("vsync", vsync);
    max_fps = std::clamp(j.value("max_fps", max_fps), 0, 240);
    shadows_enabled = j.value("shadows_enabled", shadows_enabled);
    fsr_mode = std::clamp(j.value("fsr_mode", fsr_mode), 0, 6);
    use_fsr4 = j.value("use_fsr4", use_fsr4);
    fsr_level = std::clamp(j.value("fsr_level", fsr_mode == static_cast<int>(FSRMode::DLAA) ? static_cast<int>(FSRMode::NativeAA) : fsr_mode), 1, 5);
    if (j.contains("aa_mode")) {
        aa_mode = std::clamp(j.value("aa_mode", aa_mode), 0, 3);
    } else {
        aa_mode = fsr_mode == static_cast<int>(FSRMode::DLAA) ? static_cast<int>(AAMode::DLSS)
                 : use_fsr4 ? static_cast<int>(AAMode::FSR4)
                 : static_cast<int>(AAMode::FSR3);
    }
    frame_gen = j.value("frame_gen", frame_gen);
    rt_shadows = j.value("rt_shadows", rt_shadows);
    rt_reflections = j.value("rt_reflections", rt_reflections);
    rt_ao = j.value("rt_ao", rt_ao);
    fullscreen = j.value("fullscreen", fullscreen);
    res_index = std::clamp(j.value("res_index", res_index), 0, 2);
    master_volume = std::clamp(j.value("master_volume", master_volume), 0.0f, 1.0f);
    music_volume = std::clamp(j.value("music_volume", music_volume), 0.0f, 1.0f);
    sfx_volume = std::clamp(j.value("sfx_volume", sfx_volume), 0.0f, 1.0f);
    cheats = j.value("cheats", cheats);
    console_opacity = std::clamp(j.value("console_opacity", console_opacity), 0.1f, 1.0f);
    return true;
}

bool GameSettings::save() const {
    nlohmann::json j{
        {"horiz_dist", horiz_dist},
        {"vert_dist", vert_dist},
        {"distance_fog_enabled", distance_fog_enabled},
        {"fog_start_ratio", fog_start_ratio},
        {"vsync", vsync},
        {"max_fps", max_fps},
        {"shadows_enabled", shadows_enabled},
        {"fsr_mode", fsr_mode},
        {"fsr_level", fsr_level},
        {"aa_mode", aa_mode},
        {"use_fsr4", use_fsr4},
        {"frame_gen", frame_gen},
        {"rt_shadows", rt_shadows},
        {"rt_reflections", rt_reflections},
        {"rt_ao", rt_ao},
        {"fullscreen", fullscreen},
        {"res_index", res_index},
        {"master_volume", master_volume},
        {"music_volume", music_volume},
        {"sfx_volume", sfx_volume},
        {"cheats", cheats},
        {"console_opacity", console_opacity}
    };
    std::ofstream f(file_path());
    if (!f.is_open()) return false;
    f << j.dump(2);
    return true;
}

} // namespace vox
