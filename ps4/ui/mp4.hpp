// SPDX-License-Identifier: GPL-3.0-or-later
// What is in an MP4 or MOV file (ISO 14496-12 and -14): where each picture and each piece of sound
// lies and when it is shown. The file is someone else's: every length in it is checked.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ps4
{

struct Mp4
{
    struct Sample
    {
        std::uint64_t at = 0;
        std::int64_t time = 0; // us, when it is shown
        std::uint32_t size = 0;
        bool key = true;
    };
    struct Track
    {
        std::string codec;                // "avc1", "mp4a", ... as in the file; empty: no such track
        std::vector<std::uint8_t> config; // H.264: the headers, Annex B; AAC: AudioSpecificConfig
        int prefix = 4;                   // H.264: how many bytes say a piece's length
        int turn = 0;                     // degrees clockwise to turn the picture by
        std::vector<Sample> samples;      // in the order of decoding
    };
    Track video, sound;
    std::int64_t length = 0; // us

    enum class Result
    {
        ready,
        more, // of the file is needed
        bad,
    };
    // read: size bytes of the file from at, false if they are not here. have: how much of the file is here;
    // whole: that is all of it.
    using Read = std::function<bool(std::uint64_t at, void *to, std::size_t size)>;
    Result open(const Read &read, std::uint64_t have, bool whole);
};

} // namespace ps4
