#include "audio.h"
#include <algorithm>
#include <iostream>

namespace vox {

AudioSystem::~AudioSystem() {
    shutdown();
}

bool AudioSystem::init(const std::string& assets_dir) {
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
            clips_[sfx] = w;
        }
    };

    load(SoundEffect::FootstepGrass, "footstep_grass.wav");
    load(SoundEffect::FootstepSand, "footstep_sand.wav");
    load(SoundEffect::FootstepStone, "footstep_stone.wav");
    load(SoundEffect::FootstepWood, "footstep_wood.wav");
    load(SoundEffect::WaterSplash, "water_splash.wav");

    initialized_ = true;
    return true;
}

void AudioSystem::shutdown() {
    for (auto* st : streams_) {
        if (st) SDL_DestroyAudioStream(st);
    }
    streams_.clear();
    for (auto& [k, w] : clips_) {
        if (w.buf) SDL_free(w.buf);
    }
    clips_.clear();
    if (device_ != 0) {
        SDL_CloseAudioDevice(device_);
        device_ = 0;
    }
    initialized_ = false;
}

void AudioSystem::play(SoundEffect sfx) {
    if (!initialized_ || device_ == 0) return;
    auto it = clips_.find(sfx);
    if (it == clips_.end() || !it->second.buf) return;

    // Clean up finished streams
    for (auto sit = streams_.begin(); sit != streams_.end();) {
        if (SDL_GetAudioStreamQueued(*sit) == 0) {
            SDL_DestroyAudioStream(*sit);
            sit = streams_.erase(sit);
        } else {
            ++sit;
        }
    }

    const WavData& w = it->second;
    SDL_AudioStream* stream = SDL_CreateAudioStream(&w.spec, nullptr);
    if (!stream) return;
    SDL_SetAudioStreamGain(stream, std::clamp(master_vol_ * sfx_vol_, 0.0f, 1.0f));
    SDL_BindAudioStream(device_, stream);
    SDL_PutAudioStreamData(stream, w.buf, static_cast<int>(w.len));
    SDL_FlushAudioStream(stream);
    streams_.push_back(stream);
}

} // namespace vox
