// SPDX-License-Identifier: AGPL-3.0-or-later
#include "screen_lab.hpp"

#include "../prx/shot.h"
#include "platform/ps5/system.hpp"

#include <orbis/libkernel.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <vector>

extern "C" int sceVideoOutGetBufferInformation(int handle, int index, void *out, std::uint64_t, std::uint64_t); // what it takes is a guess

namespace ps4
{
namespace
{
constexpr int kWidth = 1920, kHeight = 1080, kPadded = 1088;
constexpr std::size_t kBytes = std::size_t{kWidth} * kPadded * 4;

// The best of five, in ms.
template <class F> double best(const F &work)
{
    double least = 1e9;
    for (int i = 0; i < 5; ++i)
    {
        const std::int64_t from = hui::sys::monotonic_us();
        work();
        least = std::min(least, static_cast<double>(hui::sys::monotonic_us() - from) / 1000.0);
        hui::sys::sleep_us(5000);
    }
    return least;
}
} // namespace

void screen_lab(int handle, std::uint32_t *const pictures[2], const char *log, const char *place, const char *once)
{
    std::FILE *out = std::fopen(log, "w");
    if (out == nullptr)
        return;
    std::setvbuf(out, nullptr, _IONBF, 0); // each line at once: the last one says where it ended
    std::fprintf(out, "pictures at %p and %p\n", static_cast<void *>(pictures[0]), static_cast<void *>(pictures[1]));

    // Where the addresses are kept, in the libraries' own data.
    shot_place found{};
    OrbisKernelModule modules[256];
    std::size_t count = 0;
    const int listed = sceKernelGetModuleList(modules, 256, &count);
    std::fprintf(out, "libraries: 0x%x, %zu\n", static_cast<unsigned>(listed), count);
    for (std::size_t m = 0; listed == 0 && m < std::min<std::size_t>(count, 256); ++m)
    {
        OrbisKernelModuleInfo info{};
        info.size = sizeof info;
        if (sceKernelGetModuleInfo(modules[m], &info) != 0)
            continue;
        for (std::uint32_t s = 0; s < std::min<std::uint32_t>(info.segmentCount, 4); ++s)
        {
            const auto &part = info.segmentInfo[s];
            if ((part.prot & 3) != 3) // data only
                continue;
            const auto *const words = static_cast<const std::uint64_t *>(part.address);
            const std::size_t n = part.size / 8;
            for (std::size_t i = 0; i < n; ++i)
            {
                if (words[i] != reinterpret_cast<std::uint64_t>(pictures[0]))
                    continue;
                std::uint32_t step = 0; // to the second picture's
                for (std::size_t k = 1; k < 512 && i + k < n && step == 0; ++k)
                    if (words[i + k] == reinterpret_cast<std::uint64_t>(pictures[1]))
                        step = static_cast<std::uint32_t>(k * 8);
                std::fprintf(out, "the first one's address is in %s, part %u at 0x%zx; the second one's %u bytes on\n", info.name, s, i * 8, step);
                if (std::strcmp(info.name, "libSceVideoOut.sprx") == 0 && step != 0 && found.magic == 0)
                    found = {SHOT_PLACE_MAGIC, s, static_cast<std::uint32_t>(i * 8), step};
            }
        }
    }
    std::fprintf(out, "for the plugin: %s\n", found.magic != 0 ? "a place in libSceVideoOut" : "nothing, it reads the game's commands");
    if (const int fd = open(place, O_WRONLY | O_CREAT | O_TRUNC, 0644); fd >= 0)
    {
        if (found.magic != 0)
            (void)!write(fd, &found, sizeof found);
        close(fd);
    }

    // What it costs. The picture is not in pieces here, but the memory is a game's and is read in the same order.
    const auto *const picture = reinterpret_cast<const std::uint8_t *>(pictures[0]);
    auto *const copy = static_cast<std::uint8_t *>(aligned_alloc(4096, kBytes));
    std::vector<std::uint8_t> half(std::size_t{kWidth} / 2 * kHeight / 2 * 3 / 2);
    if (copy != nullptr)
    {
        const auto shrink = [&](const std::uint8_t *from)
        { shot_half(from, kWidth, kWidth, kHeight, 0, half.data(), half.data() + std::size_t{kWidth} / 2 * kHeight / 2, kWidth / 2); };
        std::fprintf(out, "a picture of 1920 x 1080, ms: copied with memcpy %.1f", best([&] { std::memcpy(copy, picture, kBytes); }));
        std::fprintf(out, ", a line at a time %.1f", best([&]
                                            {
                                                for (std::size_t i = 0; i < kBytes; i += 16)
                                                    _mm_store_si128(reinterpret_cast<__m128i *>(copy + i), _mm_stream_load_si128(reinterpret_cast<__m128i *>(const_cast<std::uint8_t *>(picture + i))));
                                            }));
        std::fprintf(out, "; made half as large for the encoder %.1f", best([&] { shrink(picture); }));
        std::fprintf(out, ", of it the arithmetic %.1f\n", best([&] { shrink(copy); }));
        if (const int fd = open(once, O_RDWR | O_CREAT, 0644); fd >= 0) // the way to the background program
        {
            std::fprintf(out, "that written to a file and read back, ms: %.2f\n", best([&]
                                                                          { (void)!pwrite(fd, half.data(), half.size(), 4096), (void)!pread(fd, half.data(), half.size(), 4096); }));
            // Last, and only the first time ever: nobody has written down what it takes, so it may end the app.
            char tried = 0;
            if (pread(fd, &tried, 1, 0) != 1 || tried != 'y')
            {
                (void)!pwrite(fd, "y", 1, 0), fsync(fd);
                std::fprintf(out, "sceVideoOutGetBufferInformation:");
                alignas(16) std::uint64_t told[64] = {};
                const int rc = sceVideoOutGetBufferInformation(handle, 0, told, sizeof told, 0);
                std::fprintf(out, " 0x%x", static_cast<unsigned>(rc));
                for (int i = 0; i < 16; ++i)
                    std::fprintf(out, " %llx", static_cast<unsigned long long>(told[i]));
                std::fprintf(out, "\n");
            }
            close(fd);
        }
        std::free(copy);
    }
    std::fprintf(out, "END\n");
    std::fclose(out);
}
} // namespace ps4
