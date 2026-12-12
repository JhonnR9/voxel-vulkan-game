#include "audio.h"
#include <algorithm>
#include <filesystem>
#include <iostream>

namespace vox {
namespace {

std::string path_to_utf8(const std::filesystem::path& path) {
    const std::u8string encoded = path.generic_u8string();
    return std::string(encoded.begin(), encoded.end());
}

std::filesystem::path path_from_utf8(const std::string& value) {
    std::u8string encoded;
    encoded.reserve(value.size());
    for (unsigned char byte : value) encoded.push_back(static_cast<char8_t>(byte));
    return std::filesystem::path(encoded);
}

} // namespace

AudioSystem::~AudioSystem() {
    shutdown();
}

bool AudioSystem::init(const std::string& assets_dir) {
    assets_dir_ = assets_dir;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        std::cerr << "Audio init skipped: " << SDL_GetError() << "\n";
        return false;
    }

    device_ = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, nullptr);
    if (device_ == 0) {
        std::cerr << "No audio playback device: " << SDL_GetError() << "\n";
        return false;
    }

    auto load = [&](SoundEffect sfx, const char* filename) {
        WavData w;
        std::string path = assets_dir + "/audio/" + filename;
        if (SDL_LoadWAV(path.c_str(), &w.spec, &w.buf, &w.len)) {
            clips_[sfx].push_back(w);
        }
    };

    load(SoundEffect::FootstepGrass, "step_grass_1.wav");
    load(SoundEffect::FootstepGrass, "step_grass_2.wav");
    load(SoundEffect::FootstepGrass, "step_grass_3.wav");
    load(SoundEffect::FootstepGrass, "step_grass_4.wav");

    load(SoundEffect::FootstepSand, "step_sand_1.wav");
    load(SoundEffect::FootstepSand, "step_sand_2.wav");
    load(SoundEffect::FootstepSand, "step_sand_3.wav");
    load(SoundEffect::FootstepSand, "step_sand_4.wav");

    load(SoundEffect::FootstepStone, "step_stone_1.wav");
    load(SoundEffect::FootstepStone, "step_stone_2.wav");
    load(SoundEffect::FootstepStone, "step_stone_3.wav");
    load(SoundEffect::FootstepStone, "step_stone_4.wav");

    load(SoundEffect::FootstepWood, "step_wood_1.wav");
    load(SoundEffect::FootstepWood, "step_wood_2.wav");
    load(SoundEffect::FootstepWood, "step_wood_3.wav");
    load(SoundEffect::FootstepWood, "step_wood_4.wav");

    load(SoundEffect::FootstepSnow, "step_snow_1.wav");
    load(SoundEffect::FootstepSnow, "step_snow_2.wav");

    load(SoundEffect::WaterSplash, "water_splash_1.wav");
    load(SoundEffect::WaterSplash, "water_splash_2.wav");

    load(SoundEffect::DigGrass, "dig_grass_1.wav");
    load(SoundEffect::DigGrass, "dig_grass_2.wav");
    load(SoundEffect::DigGrass, "dig_grass_3.wav");

    load(SoundEffect::DigSand, "dig_sand_1.wav");
    load(SoundEffect::DigSand, "dig_sand_2.wav");
    load(SoundEffect::DigSand, "dig_sand_3.wav");

    load(SoundEffect::DigStone, "dig_stone_1.wav");
    load(SoundEffect::DigStone, "dig_stone_2.wav");
    load(SoundEffect::DigStone, "dig_stone_3.wav");

    load(SoundEffect::DigWood, "dig_wood_1.wav");
    load(SoundEffect::DigWood, "dig_wood_2.wav");
    load(SoundEffect::DigWood, "dig_wood_3.wav");

    load(SoundEffect::DigSnow, "dig_snow_1.wav");
    load(SoundEffect::DigSnow, "dig_snow_2.wav");

    load(SoundEffect::PlayerHurt, "hit_1.wav");
    load(SoundEffect::PlayerHurt, "hit_2.wav");
    load(SoundEffect::PlayerHurt, "hit_3.wav");

    load(SoundEffect::FallSmall, "fall_small.wav");
    load(SoundEffect::FallBig, "fall_big.wav");

    load(SoundEffect::MobCow, "mob_cow_1.wav");
    load(SoundEffect::MobCow, "mob_cow_2.wav");
    load(SoundEffect::MobCowHurt, "mob_cow_hurt_1.wav");
    load(SoundEffect::MobCowHurt, "mob_cow_hurt_2.wav");

    load(SoundEffect::MobPig, "mob_pig_1.wav");
    load(SoundEffect::MobPig, "mob_pig_2.wav");
    load(SoundEffect::MobPigDeath, "mob_pig_death.wav");

    load(SoundEffect::MobSheep, "mob_sheep_1.wav");
    load(SoundEffect::MobSheep, "mob_sheep_2.wav");

    load(SoundEffect::MobSkeletonShoot, "mob_skeleton_shoot_1.wav");
    load(SoundEffect::MobSkeletonShoot, "mob_skeleton_shoot_2.wav");
    load(SoundEffect::MobDeath, "mob_death.wav");

    load(SoundEffect::ItemPickup, "pop_1.wav");
    load(SoundEffect::ItemPickup, "pop_2.wav");

    load(SoundEffect::Eat, "eat_1.wav");
    load(SoundEffect::Eat, "eat_2.wav");
    load(SoundEffect::Eat, "eat_3.wav");

    load(SoundEffect::ToolBreak, "tool_break_1.wav");
    load(SoundEffect::ToolBreak, "tool_break_2.wav");

    load(SoundEffect::Craft, "craft_1.wav");
    load(SoundEffect::UiClick, "ui_click.wav");
    load(SoundEffect::LevelUp, "levelup.wav");
    load(SoundEffect::Swing, "swing_1.wav");

    initialized_ = true;
    return true;
}

void AudioSystem::shutdown() {
    for (auto* st : streams_) {
        if (st) SDL_DestroyAudioStream(st);
    }
    streams_.clear();
    for (auto& [k, vec] : clips_) {
        for (auto& w : vec) {
            if (w.buf) SDL_free(w.buf);
        }
    }
    clips_.clear();
    for (auto& [path, wav] : asset_clips_) {
        if (wav.buf) SDL_free(wav.buf);
    }
    asset_clips_.clear();
    failed_asset_clips_.clear();
    if (device_ != 0) {
        SDL_CloseAudioDevice(device_);
        device_ = 0;
    }
    initialized_ = false;
}

void AudioSystem::play(SoundEffect sfx, float gain) {
    if (!initialized_ || device_ == 0) return;
    auto it = clips_.find(sfx);
    if (it == clips_.end() || it->second.empty()) return;

    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    const auto& vec = it->second;
    play_wave(vec[rng_ % vec.size()], gain);
}

bool AudioSystem::play_asset_file(const std::string& relative_path, float gain) {
    namespace fs = std::filesystem;
    if (!initialized_ || device_ == 0 || relative_path.empty()) return false;

    const fs::path relative = path_from_utf8(relative_path);
    if (relative.is_absolute() || relative.has_root_name() || relative.extension() != ".wav") return false;
    for (const auto& component : relative) {
        if (component == "..") return false;
    }

    std::error_code ec;
    const fs::path root = fs::weakly_canonical(path_from_utf8(assets_dir_), ec);
    if (ec) return false;
    const fs::path file = fs::weakly_canonical(root / relative, ec);
    if (ec) return false;
    const fs::path within_root = fs::relative(file, root, ec);
    if (ec || within_root.empty() || *within_root.begin() == "..") return false;

    const std::string key = path_to_utf8(file);
    auto it = asset_clips_.find(key);
    if (it == asset_clips_.end()) {
        if (failed_asset_clips_.contains(key)) return false;
        WavData wav;
        if (!SDL_LoadWAV(key.c_str(), &wav.spec, &wav.buf, &wav.len)) {
            if (failed_asset_clips_.insert(key).second) {
                std::cerr << "Could not load mob sound '" << relative_path << "': " << SDL_GetError() << "\n";
            }
            return false;
        }
        it = asset_clips_.emplace(key, wav).first;
    }

    return play_wave(it->second, gain);
}

bool AudioSystem::play_wave(const WavData& wav, float gain) {
    if (!wav.buf) return false;
    for (auto sit = streams_.begin(); sit != streams_.end();) {
        if (SDL_GetAudioStreamQueued(*sit) == 0) {
            SDL_DestroyAudioStream(*sit);
            sit = streams_.erase(sit);
        } else {
            ++sit;
        }
    }

    SDL_AudioStream* stream = SDL_CreateAudioStream(&wav.spec, nullptr);
    if (!stream) return false;
    SDL_SetAudioStreamGain(stream, std::clamp(master_vol_ * sfx_vol_ * gain, 0.0f, 1.0f));
    SDL_BindAudioStream(device_, stream);
    SDL_PutAudioStreamData(stream, wav.buf, static_cast<int>(wav.len));
    SDL_FlushAudioStream(stream);
    streams_.push_back(stream);
    return true;
}

} // namespace vox
