// SPDX-License-Identifier: GPL-3.0-or-later
// The microphone with a simulated console: refuses 48 kHz like the PS4, gives a 1 kHz tone at 16 kHz.
#include "../ui/mic.hpp"

#include <cassert>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <vector>

static long at;
static double pitch = 1000;
static bool only_128;
static int closed;
extern "C"
{
int sceAudioInOpen(int, int, int, unsigned grain, unsigned frequency, unsigned format)
{
    if (frequency != 16000)
        return static_cast<int>(0x80260103);
    if (format > 1 || grain != (only_128 ? 128u : 256u))
        return static_cast<int>(0x80260102);
    return 7;
}
int sceAudioInInput(int handle, void *out)
{
    assert(handle == 7);
    for (int i = 0; i < (only_128 ? 128 : 256); ++i)
        static_cast<std::int16_t *>(out)[i] = static_cast<std::int16_t>(std::lrint(10000 * std::sin(2 * M_PI * pitch * at++ / 16000.0)));
    return 0;
}
int sceAudioInClose(int) { return ++closed, 0; }
int sceAudioInGetSilentState(int) { return 0; }
}
namespace hui::sys
{
void log(const char *, ...) {}
} // namespace hui::sys

// How much of the signal is at frequency f (amplitude).
static double tone(const std::vector<std::int16_t> &s, double f)
{
    double a = 0, b = 0;
    for (std::size_t i = 0; i < s.size(); ++i)
        a += s[i] * std::cos(2 * M_PI * f * i / 48000), b += s[i] * std::sin(2 * M_PI * f * i / 48000);
    return 2 * std::sqrt(a * a + b * b) / static_cast<double>(s.size());
}

int main()
{
    for (const bool small : {false, true})
    {
        only_128 = small;
        at = 0;
        const int handle = ps4::mic_open(1, 0, 0, 256, 48000, 1); // as voice_audio.cpp asks
        assert(handle == 7);
        std::vector<std::int16_t> all;
        for (int i = 0; i < 200; ++i)
        {
            std::int16_t grain[256];
            assert(ps4::mic_input(handle, grain) == 0);
            if (i >= 8) // without the filter's start; 192 * 256 = a whole number of periods
                all.insert(all.end(), grain, grain + 256);
        }
        assert(at * 3 >= 200 * 256 && at * 3 < 200 * 256 + 3 * 256 + 256); // loses no time and invents none
        const double voice = tone(all, 1000), image = std::fmax(tone(all, 15000), tone(all, 17000));
        std::printf("1 kHz: %.0f of 10000; images at 15 and 17 kHz: %.1f\n", voice, image);
        assert(voice > 9900 && voice < 10100 && image < 100); // sub -40 dB
        assert(ps4::mic_close(handle) == 0);
    }
    assert(closed == 2);
    // Under the voice: hum goes, the lowest voice stays.
    only_128 = false;
    const auto heard = [](double f)
    {
        pitch = f, at = 0;
        const int handle = ps4::mic_open(1, 0, 0, 256, 48000, 1);
        std::vector<std::int16_t> all;
        for (int i = 0; i < 188 * 3; ++i)
        {
            std::int16_t grain[256];
            assert(ps4::mic_input(handle, grain) == 0);
            if (i >= 188)
                all.insert(all.end(), grain, grain + 256);
        }
        ps4::mic_close(handle);
        return tone(all, f) / 10000;
    };
    const double bump = heard(15), voice = heard(120);
    std::printf("of 15 Hz %.0f%% is left, of 120 Hz %.0f%%\n", 100 * bump, 100 * voice);
    assert(bump < 0.10 && voice > 0.95);
    std::puts("OK   mic_test");
    return 0;
}
