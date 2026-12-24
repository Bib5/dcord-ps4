// ps5-homebrew-ui - WAV (RIFF PCM) decoding for sound effects.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace hui::audio
{

struct DecodedWav
{
    std::vector<std::int16_t> samples; // interleaved, at 48 kHz
    std::size_t frames = 0;
    int channels = 0; // 1 or 2
    std::string error;
    bool ok() const
    {
        return error.empty();
    }
};

// Accepts 48 kHz PCM, 16- or 24-bit, mono or stereo. Anything else is rejected with an error naming the problem.
DecodedWav decode_wav(std::string_view data);

} // namespace hui::audio
