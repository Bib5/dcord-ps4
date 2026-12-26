// ps5-homebrew-ui - Audio output thread through sceAudioOut.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "platform/ps5/audio_out.hpp"

#include "core/thread_use.hpp"
#include "platform/ps5/system.hpp"

#include <algorithm>
#include <span>

extern "C"
{
    int sceAudioOutInit(void);
    int sceAudioOutOpen(int user, int type, int index, unsigned int grain_frames,
                        unsigned int frequency, unsigned int format);
    int sceAudioOutOutput(int handle, const void *samples);
    int sceAudioOutClose(int handle);
}

namespace hui::ps5
{

namespace
{

constexpr int kAlreadyInitialized = static_cast<int>(0x8026000e);
constexpr int kSystemUser = 0xff;
constexpr int kPortMain = 0;
constexpr int kPortVoice = 2;
constexpr unsigned int kFormatS16Stereo = 1;
#ifdef DCORD_PS4
constexpr unsigned int kRestricted = 0x10000; // the call: not in the console's recordings, nor in our Go Live (ps4/prx/sound.h)
#else
constexpr unsigned int kRestricted = 0;
#endif

} // namespace

AudioOut::~AudioOut()
{
    stop();
}

bool AudioOut::open()
{
    int handle = -1;
    for (const int frames : {voice_user_ != 0 ? kCallFrames : kGrainFrames, kGrainFrames})
    {
        frames_ = frames;
        handle = sceAudioOutOpen(voice_user_ != 0 ? voice_user_ : kSystemUser, voice_user_ != 0 ? kPortVoice : kPortMain, 0, static_cast<unsigned>(frames), audio::kSampleRate,
                                 kFormatS16Stereo | (voice_user_ != 0 ? kRestricted : 0));
        if (handle >= 0)
            break;
    }
    if (handle < 0)
        sys::log("[HUI] audio sceAudioOutOpen=0x%08x", static_cast<unsigned>(handle));
    handle_ = std::max(handle, -1);
    return handle >= 0;
}

bool AudioOut::start(audio::Mixer &mixer, int voice_user)
{
    const int init = sceAudioOutInit();
    if (init != 0 && init != kAlreadyInitialized)
    {
        sys::log("[HUI] audio sceAudioOutInit=0x%08x", static_cast<unsigned>(init));
        return false;
    }
    voice_user_ = voice_user;
    if (!open())
        return false;
    mixer_ = &mixer;
    stop_.store(false);
    // Never name threads: pthread_setname_np hangs on this platform.
    if (pthread_create(&thread_, nullptr, &AudioOut::thread_main, this) != 0)
    {
        sys::log("[HUI] audio thread creation failed");
        sceAudioOutClose(handle_);
        handle_ = -1;
        return false;
    }
    running_ = true;
    sys::log("[HUI] audio open handle=%d grain=%d rate=%d", handle_.load(), frames_,
             audio::kSampleRate);
    return true;
}

void *AudioOut::thread_main(void *self)
{
    static_cast<AudioOut *>(self)->run();
    return nullptr;
}

void AudioOut::run()
{
    alignas(64) std::int16_t whole[std::max(kCallFrames, kGrainFrames) * 2];
    int silent = 0;
    std::int64_t heard = sys::monotonic_us();
    ThreadUse use(voice_user_ != 0 ? "call sound" : "sound");
    while (!stop_.load(std::memory_order_relaxed))
    {
        use.note();
        const std::span<std::int16_t> grain(whole, static_cast<std::size_t>(frames_) * 2);
        // A fifth of a second of nothing: the port has silence of its own, so only look now and
        // then for something to play.
        silent = mixer_->render(grain.data(), frames_) ? 0 : silent + frames_;
        if (silent > audio::kSampleRate / 5)
        {
            // An open port keeps the console's own threads busy, once for each 256 samples (187 times a second),
            // also in silence: after a minute of nothing it is closed, and opened again with the next sound.
            if (handle_ >= 0 && sys::monotonic_us() - heard > 60000000)
            {
                sceAudioOutOutput(handle_, nullptr);
                sceAudioOutClose(handle_);
                handle_ = -1;
            }
            wake_.wait(look_ms_.load(std::memory_order_relaxed));
            continue;
        }
        heard = sys::monotonic_us();
        if (handle_ < 0 && !open())
        {
            errors_.fetch_add(1, std::memory_order_relaxed);
            sys::sleep_us(100000);
            continue;
        }
        int peak = peak_.load(std::memory_order_relaxed);
        for (const std::int16_t sample : grain)
            peak = std::max(peak, std::abs(static_cast<int>(sample)));
        peak_.store(peak, std::memory_order_relaxed);
        if (sceAudioOutOutput(handle_, grain.data()) < 0)
        {
            errors_.fetch_add(1, std::memory_order_relaxed);
            sys::sleep_us(5000);
            continue;
        }
        grains_.fetch_add(1, std::memory_order_relaxed);
    }
    if (handle_ >= 0)
        sceAudioOutOutput(handle_, nullptr); // drain the queued grain
}

void AudioOut::stop()
{
    if (running_)
    {
        stop_.store(true);
        wake();
        pthread_join(thread_, nullptr);
        running_ = false;
    }
    if (handle_ >= 0)
        sceAudioOutClose(handle_);
    handle_ = -1;
}

} // namespace hui::ps5
