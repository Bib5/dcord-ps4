// SPDX-License-Identifier: GPL-3.0-or-later
// The decoder check: decodes a short film and compares each picture with its signature, made on the
// computer with ffmpeg (ps4/ui/probe.py). H.264 is exact: any different pixel shows.
#pragma once

#include "core/save_file.hpp"
#include "platform/ps5/system.hpp"
#include "film.hpp"
#include "video_dec.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

namespace ps4
{

// FNV-1a over NV12, only what is visible.
inline std::uint64_t signature(const Picture &p)
{
    std::uint64_t h = 1469598103934665603u;
    const auto rows = [&](const std::uint8_t *at, int count)
    {
        for (int y = 0; y < count; ++y, at += p.pitch)
            for (int x = 0; x < p.width; ++x)
                h = (h ^ at[x]) * 1099511628211u;
    };
    rows(p.y, p.height);
    rows(p.uv, p.height / 2);
    return h;
}

// Returns the result on one line. The pictures come in order, possibly one late.
inline std::string probe_video(const std::string &path)
{
    std::string movie, list;
    if (!hui::save::read_file(path + ".h264", &movie) || !hui::save::read_file(path + ".txt", &list))
        return "missing";
    std::vector<std::uint64_t> want;
    std::istringstream lines(list);
    for (std::string line; std::getline(lines, line);)
        want.push_back(std::strtoull(line.c_str(), nullptr, 16));
    const auto *data = reinterpret_cast<const std::uint8_t *>(movie.data());
    std::vector<std::size_t> at; // each picture starts with a delimiter (NAL 9)
    for (std::size_t i = 0; i + 4 < movie.size(); ++i)
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 0 && data[i + 3] == 1 && (data[i + 4] & 31) == 9)
            at.push_back(i);
    at.push_back(movie.size());
    Sps sps;
    VideoDecoder decoder;
    std::int64_t start = hui::sys::monotonic_us();
    if (!read_sps(data, movie.size(), sps) || !decoder.open(sps))
        return "the decoder did not start (see the app's log)";
    const double opened = static_cast<double>(hui::sys::monotonic_us() - start) / 1000.0;
    std::size_t shown = 0, right = 0;
    int failed = 0;
    double total = 0, worst = 0;
    Film film;
    double copied = 0;
    for (std::size_t i = 0; i + 1 < at.size(); ++i)
    {
        Picture p;
        start = hui::sys::monotonic_us();
        const VideoDecoder::Result got = decoder.decode(data + at[i], at[i + 1] - at[i], p);
        const std::int64_t decoded = hui::sys::monotonic_us();
        const double ms = static_cast<double>(decoded - start) / 1000.0;
        total += ms, worst = std::max(worst, ms);
        failed += got == VideoDecoder::Result::failed;
        if (got != VideoDecoder::Result::picture)
            continue;
        film.take(p, sps.bt601, sps.full_range);
        copied += static_cast<double>(hui::sys::monotonic_us() - decoded) / 1000.0;
        right += shown < want.size() && signature(p) == want[shown];
        ++shown;
        VideoDecoder::frame_done();
    }
    char out[240];
    std::snprintf(out, sizeof out, "%dx%d: %zu pictures of %zu, %zu identical to ffmpeg, %d failed; start %.1f ms, decode %.2f ms (max %.1f), copy %.2f ms",
                  sps.width, sps.height, shown, want.size(), right, failed, opened, total / static_cast<double>(std::max<std::size_t>(1, at.size() - 1)), worst,
                  copied / static_cast<double>(std::max<std::size_t>(1, shown)));
    return out;
}

} // namespace ps4
