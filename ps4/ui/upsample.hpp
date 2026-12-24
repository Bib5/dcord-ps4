// SPDX-License-Identifier: GPL-3.0-or-later
// 16 kHz -> 48 kHz, mono: a low-pass filter (sinc with a Hann window) in three phases. A plain
// interpolation would leave a metallic echo of the voice above 8 kHz. Before it a high-pass at 60 Hz, for the hum
// and the bumps under any voice.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace ps4
{

class Upsample3
{
  public:
    static constexpr int kTaps = 16; // input samples for each output

    Upsample3()
    {
        constexpr double kPi = 3.14159265358979323846;
        for (int phase = 0; phase < 3; ++phase)
        {
            double sum = 0.0, taps[kTaps];
            for (int i = 0; i < kTaps; ++i)
            {
                // The distance, in input samples, between the output and input i.
                const double x = i - (kTaps / 2 - 1) - phase / 3.0;
                const double sinc = std::fabs(x) < 1e-9 ? 1.0 : std::sin(kPi * x) / (kPi * x);
                taps[i] = sinc * (0.5 + 0.5 * std::cos(kPi * x / (kTaps / 2)));
                sum += taps[i];
            }
            for (int i = 0; i < kTaps; ++i)
                table_[phase][i] = static_cast<float>(taps[i] / sum);
        }
    }

    // n inputs give 3 * n outputs. Keeps the history between calls.
    void process(const std::int16_t *in, std::size_t n, std::int16_t *out)
    {
        // Four neighbouring inputs at once: the same sum, but for four outputs.
        using four = float __attribute__((ext_vector_type(4)));
        while (n > 0)
        {
            const std::size_t block = std::min<std::size_t>(n, kBlock);
            for (std::size_t i = 0; i < block; ++i)
                line_[kTaps - 1 + i] = static_cast<float>(without_hum(in[i]));
            std::fill(line_ + kTaps - 1 + block, line_ + kTaps - 1 + block + 3, 0.0f);
            for (std::size_t k = 0; k < block; k += 4)
            {
                std::int32_t made[3][4];
                for (int phase = 0; phase < 3; ++phase)
                {
                    four sum = 0.0f;
                    for (int i = 0; i < kTaps; ++i)
                    {
                        four v;
                        std::memcpy(&v, line_ + k + i, sizeof v);
                        sum += v * table_[phase][i];
                    }
                    sum = __builtin_elementwise_rint(__builtin_elementwise_min(__builtin_elementwise_max(sum, four(-32768.0f)), four(32767.0f)));
                    const auto whole = __builtin_convertvector(sum, std::int32_t __attribute__((ext_vector_type(4))));
                    std::memcpy(made[phase], &whole, sizeof whole);
                }
                for (std::size_t j = 0; j < 4 && k + j < block; ++j)
                    for (int phase = 0; phase < 3; ++phase)
                        *out++ = static_cast<std::int16_t>(made[phase][j]);
            }
            std::memmove(line_, line_ + block, (kTaps - 1) * sizeof *line_);
            in += block, n -= block;
        }
    }

    void reset() { std::fill(line_, line_ + kTaps - 1, 0.0f), hum_[0] = hum_[1] = 0.0; }

  private:
    // Butterworth, second order: 60 Hz of 16,000.
    double without_hum(double x)
    {
        constexpr double kMiddle = 0.9834772033538365, kBack = -1.9666813852634852, kLast = 0.9672274281518606;
        const double y = kMiddle * x + hum_[0];
        hum_[0] = -2.0 * kMiddle * x - kBack * y + hum_[1];
        hum_[1] = kMiddle * x - kLast * y;
        return y;
    }
    double hum_[2] = {};
    float table_[3][kTaps];
    static constexpr std::size_t kBlock = 256;
    float line_[kTaps - 1 + kBlock + 3] = {}; // the history, then the input
};

} // namespace ps4
