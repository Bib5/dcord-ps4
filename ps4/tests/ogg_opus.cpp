// SPDX-License-Identifier: GPL-3.0-or-later
// A voice message written and read back: the same length, the same sound; broken data without a crash.
// With an argument it leaves the file there, so another program (ffprobe) can check it.
#include "../ui/ogg_opus.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>

int main(int argc, char **argv)
{
    constexpr std::size_t kSamples = 48000 * 5 / 2 + 777; // 2,516 s
    std::vector<std::int16_t> tone(kSamples);
    for (std::size_t i = 0; i < kSamples; ++i) // one second of tone, half a second of silence, the rest tone
        tone[i] = i / 24000 == 2 ? 0 : static_cast<std::int16_t>(9000.0 * std::sin(static_cast<double>(i) * 2.0 * M_PI * 440.0 / 48000.0));
    ps4::OggOpusWriter writer;
    assert(writer.ok());
    for (std::size_t i = 0; i < kSamples; i += 256) // as they come from the microphone
        writer.add(tone.data() + i, std::min<std::size_t>(256, kSamples - i));
    const std::string file = writer.finish();
    assert(std::fabs(writer.seconds() - kSamples / 48000.0) < 1e-9);
    const std::vector<std::uint8_t> wave = writer.waveform();
    assert(wave.size() == 26 && wave[3] > 250 && wave[12] == 0 && wave[20] > 250);
    if (argc > 1)
        if (std::FILE *f = std::fopen(argv[1], "wb"))
            std::fwrite(file.data(), 1, file.size(), f), std::fclose(f);

    ps4::OggOpusReader reader;
    assert(reader.open(file) && reader.total() == kSamples);
    std::vector<float> all, part;
    while (reader.read(part))
        all.insert(all.end(), part.begin(), part.end());
    assert(all.size() == kSamples * 2);
    // The tone's frequency and strength, measured in the middle of the first second.
    int crossings = 0;
    float peak = 0;
    for (std::size_t i = 12000; i < 36000; ++i)
        crossings += all[i * 2] < 0 && all[i * 2 + 2] >= 0, peak = std::max(peak, std::fabs(all[i * 2]));
    std::printf("     %zu bytes, %.0f kbps, %d Hz, peak %.2f\n", file.size(), static_cast<double>(file.size()) * 8 / writer.seconds() / 1000, crossings * 2, static_cast<double>(peak));
    assert(crossings >= 218 && crossings <= 222 && peak > 0.2f && peak < 0.35f);

    std::srand(1);
    for (int i = 0; i < 4000; ++i) // changed bytes and truncated files
    {
        std::string bad = file.substr(0, static_cast<std::size_t>(std::rand()) % file.size());
        for (int k = 0; k < 4 && !bad.empty(); ++k)
            bad[static_cast<std::size_t>(std::rand()) % std::min<std::size_t>(bad.size(), i % 2 ? 400 : bad.size())] = static_cast<char>(std::rand());
        ps4::OggOpusReader r;
        if (r.open(bad))
            for (int k = 0; k < 20 && r.read(part); ++k)
            {
            }
    }
    std::puts("ogg_opus_test: ok");
    return 0;
}
