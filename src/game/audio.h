#pragma once

#include <SDL3/SDL.h>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace vox {

enum class SoundEffect {
    FootstepGrass,
    FootstepSand,
    FootstepStone,
    FootstepWood,
    FootstepSnow,
    WaterSplash,
    DigGrass,
    DigSand,
    DigStone,
    DigWood,
    DigSnow,
    PlayerHurt,
    FallSmall,
    FallBig,
    MobCow,
    MobCowHurt,
    MobPig,
    MobPigDeath,
    MobSheep,
    MobSkeletonShoot,
    MobDeath,
    ItemPickup,
    Eat,
    ToolBreak,
    Craft,
    UiClick,
    LevelUp,
    Swing
};

class AudioSystem {
public:
    AudioSystem() = default;
    ~AudioSystem();

    bool init(const std::string& assets_dir);
    void shutdown();

    void set_master_volume(float v) { master_vol_ = v; }
    void set_sfx_volume(float v) { sfx_vol_ = v; }
    float master_volume() const { return master_vol_; }
    float sfx_volume() const { return sfx_vol_; }

    void play(SoundEffect sfx, float gain = 1.0f);
    bool play_asset_file(const std::string& relative_path, float gain = 1.0f);

private:
    struct WavData {
        SDL_AudioSpec spec{};
        Uint8* buf = nullptr;
        Uint32 len = 0;
    };

    bool play_wave(const WavData& wav, float gain);

    SDL_AudioDeviceID device_ = 0;
    std::string assets_dir_;
    std::unordered_map<SoundEffect, std::vector<WavData>> clips_;
    std::unordered_map<std::string, WavData> asset_clips_;
    std::unordered_set<std::string> failed_asset_clips_;
    std::vector<SDL_AudioStream*> streams_;
    float master_vol_ = 1.0f;
    float sfx_vol_ = 1.0f;
    uint32_t rng_ = 0x12345678u;
    bool initialized_ = false;
};

} // namespace vox
