// SPDX-License-Identifier: GPL-3.0-or-later
// ps4/ui/video_dec.cpp with a simulated libSceVideodec2: checks the sizes of the structures, the memory
// it gets and the order of the calls, and returns ffmpeg's pictures the way the console does: coded in
// blocks of 16, with longer rows, one late above 720p, never writing over the one just given.
#include "video_probe.hpp"
#include "orbis/libkernel.h"

#include <unistd.h>

#undef NDEBUG
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <iterator>
#include <map>
#include <set>

namespace hui::sys
{
std::int64_t monotonic_us()
{
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<std::int64_t>(t.tv_sec) * 1000000 + t.tv_nsec / 1000;
}
void log(const char *f, ...)
{
    va_list a;
    va_start(a, f);
    if (std::getenv("V") != nullptr)
        std::vprintf(f, a), std::puts("");
    va_end(a);
}
} // namespace hui::sys

namespace
{
std::map<void *, std::size_t> mapped;
int allocations, releases, refuse_after = 1 << 30;
std::vector<std::uint8_t> pictures;
int visible_w, visible_h, next, queues, decoders, resets, submits, fail_at = -1;
std::uint32_t depth, coded_w, coded_h;
std::deque<void *> working; // received, not yet given back
template <typename T>
T field(const void *s, std::size_t at)
{
    T v;
    std::memcpy(&v, static_cast<const char *>(s) + at, sizeof v);
    return v;
}
template <typename T>
void put(void *s, std::size_t at, T v) { std::memcpy(static_cast<char *>(s) + at, &v, sizeof v); }
bool room(void *at, std::uint64_t size) { return mapped.count(at) != 0 && mapped[at] >= size; }

int compute_memory(void *m) { return assert(field<std::uint64_t>(m, 0) == 0x18), put<std::uint64_t>(m, 8, 70000), 0; }
int open_queue(const void *c, const void *m, void **q)
{
    assert(field<std::uint64_t>(c, 0) == 0x10 && field<std::uint64_t>(m, 0) == 0x18 && room(field<void *>(m, 16), 70000));
    if (field<std::uint16_t>(c, 8) < 2) // the first two are busy
        return static_cast<int>(0x80c10005u);
    return *q = &queues, ++queues, 0;
}
int close_queue(void *q) { return assert(q == &queues && decoders == 0), --queues, 0; }
int decoder_memory(const void *c, void *m)
{
    assert(field<std::uint64_t>(c, 0) == 0x48 && field<std::uint64_t>(m, 0) == 0x48 && field<void *>(c, 0x28) == &queues);
    assert(field<std::uint32_t>(c, 12) == 1 && field<std::uint32_t>(c, 16) == 100 && field<std::int32_t>(c, 0x20) >= 2);
    const int w = field<std::int32_t>(c, 24), h = field<std::int32_t>(c, 28);
    if (w > 1920 || h > 1088)
        return static_cast<int>(0x80c10008u);
    put<std::uint64_t>(m, 8, 1000000), put<std::uint64_t>(m, 24, 3000000), put<std::uint64_t>(m, 40, 0);
    put<std::uint64_t>(m, 56, static_cast<std::uint64_t>(w + 64) * static_cast<std::uint64_t>(h) * 3 / 2), put<std::uint32_t>(m, 64, 0x100);
    return 0;
}
int create(const void *c, const void *m, void **d)
{
    assert(room(field<void *>(m, 16), 1000000) && room(field<void *>(m, 32), 3000000));
    depth = field<std::uint32_t>(c, 0x24);
    return *d = &decoders, ++decoders, 0;
}
int destroy(void *d) { return assert(d == &decoders), --decoders, working.clear(), 0; }
int reset(void *) { return ++resets, working.clear(), 0; }
int decode(void *d, const void *in, void *target, void *out)
{
    assert(d == &decoders && field<std::uint64_t>(in, 0) == 0x30 && field<std::uint64_t>(target, 0) == 0x20 && field<std::uint64_t>(out, 0) == 0x38);
    const auto *au = static_cast<const std::uint8_t *>(field<void *>(in, 8));
    assert(room(field<void *>(in, 8), field<std::uint64_t>(in, 16)) && au[0] == 0 && au[2] == 0 && au[3] == 1);
    if (next == fail_at)
        return ++next, put<bool>(out, 9, true), 0;
    auto *at = static_cast<std::uint8_t *>(field<void *>(target, 8));
    const std::uint32_t pitch = coded_w + 64;
    assert(room(at, field<std::uint64_t>(target, 16)) && field<std::uint64_t>(target, 16) >= pitch * coded_h * 3 / 2);
    for (void *w : working)
        assert(w != at); // a picture not given back is not overwritten
    const std::uint8_t *from = pictures.data() + static_cast<std::size_t>(next++) * static_cast<std::size_t>(visible_w * visible_h * 3 / 2);
    std::memset(at, 0xee, pitch * coded_h * 3 / 2); // what is not visible: garbage
    for (int y = 0; y < visible_h; ++y)
        std::memcpy(at + static_cast<std::size_t>(y) * pitch, from + y * visible_w, static_cast<std::size_t>(visible_w));
    for (int y = 0; y < visible_h / 2; ++y)
        std::memcpy(at + (coded_h + static_cast<std::size_t>(y)) * pitch, from + (visible_h + y) * visible_w, static_cast<std::size_t>(visible_w));
    working.push_back(at);
    put<bool>(target, 24, true);
    if (working.size() < depth)
        return 0;
    put<bool>(out, 8, true), put<std::uint8_t>(out, 10, 1);
    put<std::uint32_t>(out, 16, coded_w), put<std::uint32_t>(out, 20, pitch), put<std::uint32_t>(out, 24, coded_h), put<std::uint32_t>(out, 52, pitch);
    put<void *>(out, 32, working.front());
    return working.pop_front(), 0;
}
int submit() { return ++submits, 0; }
int internal(unsigned id) { return assert(id == 0x80000015u), 0; }
} // namespace

extern "C"
{
std::size_t sceKernelGetDirectMemorySize(void) { return 1u << 30; }
int sceKernelAllocateDirectMemory(off_t, off_t, std::size_t size, std::size_t align, int, off_t *out)
{
    assert(size % align == 0 && align >= 0x4000);
    return allocations >= refuse_after ? -1 : (*out = ++allocations, 0);
}
int sceKernelMapDirectMemory(void **at, std::size_t size, int, int, off_t, std::size_t align)
{
    assert(posix_memalign(at, align, size) == 0);
    return mapped[*at] = size, 0;
}
int sceKernelMunmap(void *at, std::size_t size) { return assert(mapped[at] == size), mapped.erase(at), free(at), 0; }
int sceKernelReleaseDirectMemory(off_t, std::size_t) { return ++releases, 0; }
int sceKernelLoadStartModule(const char *path, std::size_t, const void *, std::uint32_t, void *, int *)
{
    // Only the sandbox folder works here.
    const std::string p = path;
    return p == "/word/common/lib/libSceVideodec2.sprx" ? 7 : p == "/word/common/lib/libSceSysmodule.sprx" ? 8 : p == "/word/common/lib/libSceGnmDriver.sprx" ? 9 : -2;
}
const char *sceKernelGetFsSandboxRandomWord() { return "word"; }
int sceKernelDlsym(int module, const char *name, void **at)
{
    static const std::map<std::string, void *> all = {
        {"7sceVideodec2QueryComputeMemoryInfo", reinterpret_cast<void *>(compute_memory)}, {"7sceVideodec2AllocateComputeQueue", reinterpret_cast<void *>(open_queue)},
        {"7sceVideodec2ReleaseComputeQueue", reinterpret_cast<void *>(close_queue)}, {"7sceVideodec2QueryDecoderMemoryInfo", reinterpret_cast<void *>(decoder_memory)},
        {"7sceVideodec2CreateDecoder", reinterpret_cast<void *>(create)}, {"7sceVideodec2DeleteDecoder", reinterpret_cast<void *>(destroy)},
        {"7sceVideodec2Decode", reinterpret_cast<void *>(decode)}, {"7sceVideodec2Reset", reinterpret_cast<void *>(reset)},
        {"8sceSysmoduleLoadModuleInternal", reinterpret_cast<void *>(internal)}, {"9sceGnmSubmitDone", reinterpret_cast<void *>(submit)}};
    const auto found = all.find(std::to_string(module) + name);
    return found == all.end() ? -1 : (*at = found->second, 0);
}
}

int main()
{
    const struct
    {
        const char *name;
        int w, h, late;
    } films[] = {{"720", 1280, 720, 0}, {"1080", 1920, 1080, 1}, {"window", 1082, 676, 0}};
    for (const auto &film : films)
    {
        const std::string path = std::string("build/ui-mac/probe/") + film.name;
        std::ifstream in(path + ".nv12", std::ios::binary);
        pictures.assign(std::istreambuf_iterator<char>(in), {});
        visible_w = film.w, visible_h = film.h, next = 0;
        coded_w = static_cast<std::uint32_t>((film.w + 15) / 16 * 16), coded_h = static_cast<std::uint32_t>((film.h + 15) / 16 * 16);
        const std::string said = ps4::probe_video(path);
        std::printf("     %s\n", said.c_str());
        char want[80];
        std::snprintf(want, sizeof want, "%d pictures of 45, %d identical to ffmpeg, 0 failed", 45 - film.late, 45 - film.late);
        assert(said.find(want) != std::string::npos && mapped.empty() && releases == allocations && queues == 0 && decoders == 0);
    }
    assert(submits > 100);
    // A broken picture: the decoder resets and then goes on.
    fail_at = 3, next = 0;
    const std::string said = ps4::probe_video("build/ui-mac/probe/window");
    assert(resets == 1 && said.find("44 pictures of 45") != std::string::npos && said.find("1 failed") != std::string::npos);
    // Too large, or no memory: it says no and leaves nothing behind.
    ps4::VideoDecoder d;
    ps4::Sps big;
    big.coded_width = big.width = 2560, big.coded_height = big.height = 1440;
    assert(!d.open(big) && mapped.empty() && queues == 0);
    ps4::Sps fine;
    fine.coded_width = fine.width = 1280, fine.coded_height = fine.height = 720;
    for (int i = 0; i < 8; ++i)
    {
        refuse_after = allocations + i;
        assert(!d.open(fine) && mapped.empty() && queues == 0 && decoders == 0);
    }
    refuse_after = 1 << 30;
    assert(d.open(fine));
    d.close();
    assert(mapped.empty() && releases == allocations);
    std::puts("video_dec_test: ok");
}
