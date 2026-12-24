// SPDX-License-Identifier: GPL-3.0-or-later
// The mixer works in blocks: a clip played at another speed has to come out as the plain formula says, and a ring
// that goes round its end has to give back what was put in.
#include "audio/mixer.hpp"
#include "audio/stream_ring.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace hui::audio;

int main()
{
    StreamRing ring(1u << 8);
    std::vector<float> in(2 * 100), out(2 * 100);
    float next = 0.0f, expected = 0.0f;
    for (int round = 0; round < 1000; ++round)
    {
        const std::size_t n = 1 + static_cast<std::size_t>(std::rand()) % 100;
        for (std::size_t i = 0; i < 2 * n; ++i)
            in[i] = next + static_cast<float>(i);
        next += static_cast<float>(2 * ring.write(in.data(), n));
        const std::size_t got = ring.read(out.data(), 1 + static_cast<std::size_t>(std::rand()) % 100);
        for (std::size_t i = 0; i < 2 * got; ++i, expected += 1.0f)
            if (out[i] != expected)
                return std::printf("mixer_test: the ring gave %.0f in place of %.0f\n", out[i], expected), 1;
    }

    int worst = 0;
    for (const int channels : {1, 2})
        for (const float pitch : {1.0f, 0.97f, 1.0312f, 2.0f})
        {
            constexpr std::size_t kFrames = 5000;
            std::vector<std::int16_t> samples(kFrames * static_cast<std::size_t>(channels));
            for (std::int16_t &s : samples)
                s = static_cast<std::int16_t>(std::rand() % 16000 - 8000);
            const Clip clip{samples.data(), kFrames, channels};
            Mixer mixer;
            PlayParams how;
            how.pitch = pitch, how.gain = 0.7f;
            mixer.play_clip(&clip, how);
            double at = 0.0;
            bool played = true;
            for (int block = 0; played; ++block)
            {
                std::int16_t got[2 * 256];
                played = mixer.render(got, 256);
                for (int i = 0; i < 256; ++i, at += pitch)
                    for (int side = 0; side < 2; ++side)
                    {
                        const auto index = static_cast<std::size_t>(at);
                        double want = 0.0;
                        if (index + 1 < kFrames)
                        {
                            const std::size_t k = index * static_cast<std::size_t>(channels) + (channels == 2 ? static_cast<std::size_t>(side) : 0);
                            want = (samples[k] + (samples[k + static_cast<std::size_t>(channels)] - samples[k]) * (at - static_cast<double>(index))) * 0.7 / 32768.0 * 32767.0;
                        }
                        const int off = std::abs(static_cast<int>(std::lrint(want)) - got[2 * i + side]);
                        if (index + 2 < kFrames || index >= kFrames) // but for the clip's very last one
                            worst = std::max(worst, off);
                    }
            }
        }
    std::printf("mixer_test: at most %d of 32767 from the plain formula\n", worst);
    return worst <= 2 ? 0 : 1;
}
