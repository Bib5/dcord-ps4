// ps5-discord - Voice messages: record one, and hear one.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace discord
{

// The screens' handle on the microphone and the speakers. Every call returns at once; the
// work is on the implementation's own threads (PS4: ps4/ui/voice_note.cpp).
class VoiceNotes
{
  public:
    enum class State : std::uint8_t
    {
        idle,
        recording,
        ready,  // path and waveform are there
        failed, // error says why
    };
    struct Take
    {
        State state = State::idle;
        float seconds = 0.0f;
        float level = 0.0f; // the microphone now, 0..1
        std::vector<std::uint8_t> waveform; // what Discord shows: at most 256 points
        std::string path; // the Ogg file, for the core to send
        std::string error;
    };
    virtual ~VoiceNotes() = default;

    virtual void record() = 0;
    virtual void stop() = 0;    // ends the take: recording -> ready
    virtual void discard() = 0; // back to idle; keep: the file is being sent
    virtual void sent() = 0;
    virtual Take take() const = 0;

    // Plays a voice message (its address) or the take (""); a second call for the same one stops.
    virtual void play(const std::string &url) = 0;
    virtual void silence() = 0;
    // What plays: its address, and how far, 0..1 (negative while it loads). False when nothing does.
    virtual bool playing(std::string &url, float &at) const = 0;
};

} // namespace discord
