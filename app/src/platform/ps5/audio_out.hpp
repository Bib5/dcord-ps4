// ps5-homebrew-ui - Audio output thread through sceAudioOut.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "audio/mixer.hpp"
#include "core/signal.hpp"

#include <atomic>
#include <cstdint>
#include <pthread.h>

namespace hui::ps5
{

// Opens the main 48 kHz stereo port (ProsperoLight's parameters: system
// user, 256-frame grains) and feeds it from the mixer on its own thread.
// sceAudioOutOutput blocks for each grain, which paces the thread.
class AudioOut
{
  public:
    static constexpr int kGrainFrames = 256; // most of them: a call is played in larger pieces
    static constexpr int kCallFrames = 512;

    AudioOut() = default;
    AudioOut(const AudioOut &) = delete;
    AudioOut &operator=(const AudioOut &) = delete;
    ~AudioOut();

    // user 0: the main port, shared by the whole title. Otherwise the voice-chat port of that
    // user, which the PS4 sends to their headset whatever "Output to Headphones" says.
    bool start(audio::Mixer &mixer, int voice_user = 0);
    // The loudest sample played since the last call.
    int take_peak()
    {
        return peak_.exchange(0, std::memory_order_relaxed);
    }
    int handle() const
    {
        return handle_;
    }
    void stop();
    // With nothing to play it sleeps, and looks by itself this often; wake() when there is something.
    void set_look(unsigned ms)
    {
        if (look_ms_.exchange(ms, std::memory_order_relaxed) > ms)
            wake();
    }
    void wake()
    {
        wake_.set();
    }

    std::uint64_t grains() const
    {
        return grains_.load(std::memory_order_relaxed);
    }
    std::uint64_t errors() const
    {
        return errors_.load(std::memory_order_relaxed);
    }

  private:
    static void *thread_main(void *self);
    void run();

    audio::Mixer *mixer_ = nullptr;
    bool open();
    std::atomic<int> handle_{-1};
    int frames_ = kGrainFrames, voice_user_ = 0;
    pthread_t thread_{};
    bool running_ = false;
    std::atomic<bool> stop_{false};
    std::atomic<std::uint64_t> grains_{0};
    std::atomic<std::uint64_t> errors_{0};
    std::atomic<unsigned> look_ms_{1000};
    Signal wake_;
    std::atomic<int> peak_{0};
};

} // namespace hui::ps5
