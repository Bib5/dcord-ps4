// SPDX-License-Identifier: GPL-3.0-or-later
// The PS4's microphone in the form voice_audio.cpp expects: 48 kHz, mono, 256 samples at a time.
// The console gives a PS4 game only 16 kHz (at 48 kHz: 0x80260103, wrong rate).
#include "mic.hpp"

#include "platform/ps5/system.hpp"
#include "upsample.hpp"

#include <atomic>
#include <cstring>

extern "C"
{
int sceAudioInOpen(int user, int type, int index, unsigned grain, unsigned frequency, unsigned format);
int sceAudioInInput(int handle, void *out);
int sceAudioInClose(int handle);
int sceAudioInGetSilentState(int handle);
}

namespace ps4
{

namespace
{

struct Mode
{
    int type; // 0 conversation, 1 general
    unsigned grain, frequency;
};
constexpr Mode kModes[] = {{0, 256, 16000}, {1, 256, 16000}, {0, 128, 16000}, {1, 256, 48000}};
constexpr unsigned kMono16 = 0;
constexpr std::size_t kOut = 256, kMaxGrain = 256;

// One microphone at a time, used only by the thread that opened it (voice_audio.cpp, voice_note.cpp).
Mode mode;
Upsample3 upsample;
std::int16_t ready[3 * kMaxGrain + kOut];
std::size_t count;
bool failure_logged;
unsigned reads;
std::atomic<bool> taken{false};

} // namespace

int mic_open(int user, int, int, unsigned, unsigned, unsigned)
{
    if (taken.exchange(true)) // the call and a voice message do not use it at the same time
        return -1;
    int handle = -1;
    for (const Mode &m : kModes)
    {
        handle = sceAudioInOpen(user, m.type, 0, m.grain, m.frequency, kMono16);
        if (handle >= 0)
        {
            mode = m;
            upsample.reset();
            count = 0;
            reads = 0;
            failure_logged = false;
            hui::sys::log("microphone: type %d, %u Hz, %u samples", m.type, m.frequency, m.grain);
            return handle;
        }
        if (!failure_logged)
            hui::sys::log("microphone: type %d, %u Hz, %u samples: 0x%08x", m.type, m.frequency, m.grain,
                          static_cast<unsigned>(handle));
    }
    failure_logged = true;
    taken = false;
    return handle;
}

int mic_input(int handle, void *out)
{
    while (count < kOut)
    {
        std::int16_t grain[kMaxGrain];
        const int rc = sceAudioInInput(handle, grain);
        if (rc < 0)
            return rc;
        if (reads++ == 60) // after about a second: without a headset the console gives silence, not an error
            hui::sys::log("microphone: state 0x%x (1 = no headset, 2 = busy, 8 = format)",
                          static_cast<unsigned>(sceAudioInGetSilentState(handle)));
        if (mode.frequency == 48000)
        {
            std::memcpy(ready + count, grain, mode.grain * sizeof grain[0]);
            count += mode.grain;
        }
        else
        {
            upsample.process(grain, mode.grain, ready + count);
            count += 3 * mode.grain;
        }
    }
    std::memcpy(out, ready, kOut * sizeof ready[0]);
    count -= kOut;
    std::memmove(ready, ready + kOut, count * sizeof ready[0]);
    return 0;
}

int mic_close(int handle)
{
    const int rc = sceAudioInClose(handle);
    taken = false;
    return rc;
}

} // namespace ps4
