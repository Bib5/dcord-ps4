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

extern "C" const char *sceKernelGetFsSandboxRandomWord(); // as in video_dec.cpp

namespace ps4
{
namespace
{
constexpr int kWidth = 1920, kHeight = 1080, kPadded = 1088;
constexpr std::size_t kBytes = std::size_t{kWidth} * kPadded * 4;

// The best of five, in ms. What it wrote has really been written: the compiler may not put it off.
template <class F> double best(const F &work)
{
    double least = 1e9;
    for (int i = 0; i < 5; ++i)
    {
        const std::int64_t from = hui::sys::monotonic_us();
        work();
        asm volatile("" : : : "memory");
        least = std::min(least, static_cast<double>(hui::sys::monotonic_us() - from) / 1000.0);
        hui::sys::sleep_us(5000);
    }
    return least;
}
void seen(void *memory) { asm volatile("" : : "r"(memory) : "memory"); } // someone else may read it from here on

using Submit = int (*)(std::uint32_t, void **, std::uint32_t *, void **, std::uint32_t *);
constexpr std::size_t kWork = 0x4000, kShared = (kWork + kBytes + 0xffff) / 0x10000 * 0x10000;

// Memory for the graphics chip and the processor (shot.h); nullptr if the console has none of that kind.
std::uint8_t *shared(int kind, int &rc)
{
    void *p = nullptr;
    off_t at = 0;
    if (kind == SHOT_FLEXIBLE)
        rc = sceKernelMapFlexibleMemory(&p, kShared, 0x33, 0);
    else
    {
        rc = kind == SHOT_DIRECT ? sceKernelAllocateDirectMemory(0, static_cast<off_t>(sceKernelGetDirectMemorySize()), kShared, 0x10000, 0, &at)
                                 : reinterpret_cast<int (*)(std::size_t, std::size_t, int, off_t *)>(sceKernelAllocateMainDirectMemory)(kShared, 0x10000, 0, &at);
        if (rc == 0)
            rc = sceKernelMapDirectMemory(&p, kShared, 0x33, 0, at, 0x10000);
    }
    return rc == 0 ? static_cast<std::uint8_t *>(p) : nullptr;
}
// One copy, in us; negative if the graphics chip did not answer within half a second.
std::int64_t copied(Submit submit, const void *picture, std::uint8_t *memory, std::uint32_t turn, int &rc)
{
    auto *const answer = reinterpret_cast<volatile std::uint32_t *>(memory + kWork - 64);
    void *commands = memory;
    std::uint32_t bytes = 4 * shot_copy(reinterpret_cast<std::uint32_t *>(memory), reinterpret_cast<std::uint64_t>(picture), reinterpret_cast<std::uint64_t>(memory) + kWork, kBytes,
                                        reinterpret_cast<std::uint64_t>(answer), turn);
    const std::int64_t from = hui::sys::monotonic_us();
    rc = submit(1, &commands, &bytes, nullptr, nullptr);
    while (rc == 0 && *answer != turn && hui::sys::monotonic_us() - from < 500000)
        hui::sys::sleep_us(50);
    return *answer == turn ? hui::sys::monotonic_us() - from : -1;
}
} // namespace

void screen_lab(int handle, std::uint32_t *const pictures[2], const char *log, const char *place)
{
    std::FILE *out = std::fopen(log, "w");
    if (out == nullptr)
        return;
    std::setvbuf(out, nullptr, _IONBF, 0); // each line at once: the last one says where it ended
    std::fprintf(out, "handle 0x%x, pictures at %p and %p\n", static_cast<unsigned>(handle), static_cast<void *>(pictures[0]), static_cast<void *>(pictures[1]));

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
                {
                    found = {SHOT_PLACE_MAGIC, s, static_cast<std::uint32_t>(i * 8), step, 0};
                    for (std::size_t k = 0; k < std::min<std::size_t>(n, 128); ++k) // what is around it: the format, the handle
                        std::fprintf(out, "%s%016llx", k % 8 == 0 ? k == 0 ? "" : "\n" : " ", static_cast<unsigned long long>(words[k]));
                    std::fprintf(out, "\n");
                }
            }
        }
    }
    const auto tell = [&]
    {
        const int fd = open(place, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0 && found.magic != 0)
            (void)!write(fd, &found, sizeof found);
        if (fd >= 0)
            close(fd);
    };
    tell(); // already: what comes may end the app
    std::fprintf(out, "for the plugin: %s\n", found.magic != 0 ? "a place in libSceVideoOut" : "nothing");

    // What it costs. The picture is not in pieces here, but the memory is a game's and is read in the same order.
    const auto *const picture = reinterpret_cast<const std::uint8_t *>(pictures[0]);
    std::vector<std::uint8_t> half(std::size_t{kWidth} / 2 * kHeight / 2 * 3 / 2);
    seen(half.data());
    const auto shrink = [&](const std::uint8_t *from)
    { shot_half(from, kWidth, kWidth, kHeight, 0, half.data(), half.data() + std::size_t{kWidth} / 2 * kHeight / 2, kWidth / 2); };
    std::fprintf(out, "read by the processor and made half as large: %.1f ms\n", best([&] { shrink(picture); }));

    // The graphics chip copies it, into each kind of memory. The library is the one that every game has.
    Submit submit = nullptr;
    int (*done)() = nullptr;
    char path[96];
    const char *const word = sceKernelGetFsSandboxRandomWord();
    std::snprintf(path, sizeof path, "/%s/common/lib/libSceGnmDriver.sprx", word != nullptr ? word : "system");
    const int driver = static_cast<int>(sceKernelLoadStartModule(path, 0, nullptr, 0, nullptr, nullptr));
    if (driver >= 0)
        sceKernelDlsym(driver, "sceGnmSubmitCommandBuffers", reinterpret_cast<void **>(&submit)), sceKernelDlsym(driver, "sceGnmSubmitDone", reinterpret_cast<void **>(&done));
    std::fprintf(out, "graphics library 0x%x, submit %s\n", static_cast<unsigned>(driver), submit != nullptr ? "there" : "missing");
    for (int kind = 1; kind <= SHOT_KINDS && submit != nullptr; ++kind)
    {
        int rc = 0;
        std::uint8_t *const memory = shared(kind, rc);
        std::fprintf(out, "memory of kind %d: 0x%x", kind, static_cast<unsigned>(rc));
        if (memory == nullptr)
        {
            std::fprintf(out, "\n");
            continue;
        }
        std::int64_t us[8] = {};
        for (std::uint32_t i = 0; i < 8 && us[i == 0 ? 0 : i - 1] >= 0; ++i)
        {
            us[i] = copied(submit, picture, memory, i + 1, rc);
            if (done != nullptr)
                done(); // the console wants to hear that a frame is over
            hui::sys::sleep_us(20000);
        }
        std::fprintf(out, ", submitted 0x%x, copied in us:", static_cast<unsigned>(rc));
        for (const std::int64_t t : us)
            std::fprintf(out, " %lld", static_cast<long long>(t));
        if (us[7] < 0 || us[0] < 0)
        {
            std::fprintf(out, "\n");
            break; // the graphics chip does not answer: no more of this
        }
        int same = 0;
        for (std::size_t i = 0; i < 1000; ++i)
            same += std::memcmp(picture + i * 8352, memory + kWork + i * 8352, 4) == 0;
        std::fprintf(out, "; %d of 1000 pixels the same; made half as large %.1f ms\n", same, best([&] { shrink(memory + kWork); }));
        if (same > 900 && found.copy == 0) // the app may have drawn in between
            found.copy = static_cast<std::uint32_t>(kind);
        sceKernelMunmap(memory, kShared);
    }
    tell();
    std::fprintf(out, "END\n");
    std::fclose(out);
}
} // namespace ps4
