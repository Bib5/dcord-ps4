// SPDX-License-Identifier: GPL-3.0-or-later
// Voice messages: one thread listens to the microphone and encodes on the spot, another downloads and plays.
#pragma once

#include "audio/stream_ring.hpp"
#include "discord/voice_notes.hpp"
#include "ogg_opus.hpp"

#include <pthread.h>

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

namespace ps4
{

class VoiceNote final : public discord::VoiceNotes
{
  public:
    using Fetch = std::function<std::string(const std::string &url)>;
    // folder: where the recordings stay until they are sent (read and deleted by the background program).
    VoiceNote(Fetch fetch, std::string folder, int user);
    ~VoiceNote() override;
    hui::audio::StreamRing &playback() { return ring_; }
    void set_gain(float gain) { gain_ = gain; } // Microphone volume from Settings

    void record() override;
    void stop() override;
    void discard() override;
    void sent() override;
    Take take() const override;
    void play(const std::string &url) override;
    void silence() override;
    bool playing(std::string &url, float &at) const override;

  private:
    void listen(); // the microphone's thread, as long as a recording lasts
    void playback_run();
    void join();

    const Fetch fetch_;
    const std::string folder_;
    const int user_;
    hui::audio::StreamRing ring_{1u << 14};

    mutable std::mutex lock_;
    Take take_;
    std::string file_; // the recording, to listen to before sending
    std::atomic<bool> recording_{false};
    std::atomic<float> gain_{1.0f};
    pthread_t recorder_{};
    bool recorder_started_ = false;

    std::condition_variable wake_;
    std::string wanted_; // the requested address; "take" for the recording
    bool want_ = false, closing_ = false;
    unsigned request_ = 0;
    float at_ = 0.0f;
    pthread_t player_{};
    bool player_started_ = false;
};

} // namespace ps4
