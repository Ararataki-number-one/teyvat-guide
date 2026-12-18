#pragma once
#include "sound.hpp"
#include <windows.h>
#include <mmsystem.h>

namespace tg {
class SoundPlayer {
    bool ready_{},played_{};
public:
    // Interactive startup only. Batch/status and ROI-only modes need no clips.
    void start() noexcept {
        try {(void)sound::wave(sound::Cue::mark);ready_=true;} catch(...) {}
    }
    void play(bool enabled,sound::Cue c) noexcept {
        if(!enabled || !ready_) return;
        // The immutable static bank outlives every pending async playback.
        // No game-window handle, input, disk paths, or default system sound.
        if(PlaySoundW(reinterpret_cast<LPCWSTR>(sound::wave(c).data()),nullptr,
                      SND_ASYNC|SND_MEMORY|SND_NODEFAULT)) played_=true;
    }
    ~SoundPlayer() {if(played_) PlaySoundW(nullptr,nullptr,0);}
};
}
