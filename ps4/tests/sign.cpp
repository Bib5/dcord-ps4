// SPDX-License-Identifier: GPL-3.0-or-later
// The signature of each picture in an NV12 file decoded by ffmpeg: sign <file> <width> <height>
#include "video_probe.hpp"

#include <cstdio>

int main(int argc, char **argv)
{
    std::FILE *f = argc == 4 ? std::fopen(argv[1], "rb") : nullptr;
    if (f == nullptr)
        return 1;
    const int w = std::atoi(argv[2]), h = std::atoi(argv[3]);
    std::vector<std::uint8_t> nv(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 3 / 2);
    while (std::fread(nv.data(), 1, nv.size(), f) == nv.size())
        std::printf("%016llx\n", static_cast<unsigned long long>(ps4::signature({nv.data(), nv.data() + w * h, w, w, h})));
    return std::fclose(f);
}
