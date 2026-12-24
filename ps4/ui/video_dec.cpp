// SPDX-License-Identifier: GPL-3.0-or-later
// The structures and the order of the calls: shadPS4 (src/core/libraries/videodec/videodec2.h), checked
// on consoles in Play_4_Now (J04N-57) and PSBox (RafaelNGP). The library is loaded when needed: the
// console does not give it to a game by itself, and linked directly it would stop the app's start.
#include "video_dec.hpp"

#include "platform/ps5/system.hpp"

#include <orbis/libkernel.h>

#include <algorithm>
#include <cstring>
#include <iterator>

namespace ps4
{

namespace
{

using hui::sys::log;

// Each structure starts with its size; the library refuses it if that does not match.
struct ComputeMemory
{
    std::uint64_t self = sizeof(ComputeMemory), size = 0;
    void *at = nullptr;
};
struct ComputeConfig
{
    std::uint64_t self = sizeof(ComputeConfig);
    std::uint16_t pipe = 0, queue = 0;
    bool check_memory = false;
    std::uint8_t reserved[3] = {};
};
struct DecoderConfig
{
    std::uint64_t self = sizeof(DecoderConfig);
    std::uint32_t resource = 1, codec = 1 /* H.264 */, profile = 100, level = 42;
    std::int32_t width = 0, height = 0, references = 4;
    std::uint32_t depth = 1; // pictures in progress at once
    void *queue = nullptr;
    std::uint64_t cores = 0x3f;
    std::int32_t priority = 700;
    bool progressive = true, check_memory = false;
    std::uint8_t reserved[2] = {};
    void *extra = nullptr;
};
struct DecoderMemory
{
    std::uint64_t self = sizeof(DecoderMemory), cpu_size = 0;
    void *cpu = nullptr;
    std::uint64_t gpu_size = 0;
    void *gpu = nullptr;
    std::uint64_t shared_size = 0;
    void *shared = nullptr;
    std::uint64_t picture_size = 0;
    std::uint32_t picture_align = 0, reserved = 0;
};
struct Input
{
    std::uint64_t self = sizeof(Input);
    void *data = nullptr;
    std::uint64_t size = 0, shown_at = 0, decoded_at = 0, attached = 0;
};
struct Target
{
    std::uint64_t self = sizeof(Target);
    void *at = nullptr;
    std::uint64_t size = 0;
    bool accepted = false;
};
struct Output
{
    std::uint64_t self = sizeof(Output);
    bool valid = false, broken = false;
    std::uint8_t pictures = 0;
    std::uint32_t codec = 0, width = 0, pitch = 0, height = 0;
    void *at = nullptr;
    std::uint64_t size = 0;
    std::uint32_t format = 0, pitch_bytes = 0;
};
struct About // what the library knows about a picture; only the start interests us
{
    std::uint64_t self = 0x78;
    bool valid = false;
    std::uint64_t shown_at = 0, decoded_at = 0, attached = 0;
    std::uint8_t rest[0x78 - 40] = {};
};
static_assert(sizeof(About) == 0x78);
static_assert(sizeof(ComputeMemory) == 0x18 && sizeof(ComputeConfig) == 0x10 && sizeof(DecoderConfig) == 0x48 &&
              sizeof(DecoderMemory) == 0x48 && sizeof(Input) == 0x30 && sizeof(Target) == 0x20 && sizeof(Output) == 0x38);

struct Api
{
    int (*compute_memory)(ComputeMemory *);
    int (*open_queue)(const ComputeConfig *, const ComputeMemory *, void **);
    int (*close_queue)(void *);
    int (*decoder_memory)(const DecoderConfig *, DecoderMemory *);
    int (*open)(const DecoderConfig *, const DecoderMemory *, void **);
    int (*close)(void *);
    int (*decode)(void *, const Input *, Target *, Output *);
    int (*reset)(void *);
    int (*flush)(void *, Target *, Output *);              // these two are for clips; without them they play too
    int (*about)(const Output *, void *first, void *second);
} api;
int (*submit_done)();

int load(const char *name)
{
    char path[160];
    int handle = -1;
    const char *const word = sceKernelGetFsSandboxRandomWord();
    for (int i = 0; i < 3 && handle < 0; ++i)
    {
        if (i == 0)
            std::snprintf(path, sizeof path, "/system/common/lib/%s", name);
        else if (i == 1)
            std::snprintf(path, sizeof path, "/%s/common/lib/%s", word != nullptr ? word : "system", name);
        else
            std::snprintf(path, sizeof path, "%s", name);
        handle = static_cast<int>(sceKernelLoadStartModule(path, 0, nullptr, 0, nullptr, nullptr));
    }
    log("video: %s -> 0x%x", handle >= 0 ? path : name, static_cast<unsigned>(handle));
    return handle;
}

template <typename Function>
bool find(int module, const char *name, Function *&out)
{
    void *at = nullptr;
    if (module >= 0 && sceKernelDlsym(module, name, &at) == 0 && at != nullptr)
        return out = reinterpret_cast<Function *>(at), true;
    return log("video: %s is missing", name), false;
}

bool ready()
{
    static const bool loaded = []
    {
        int (*load_internal)(unsigned) = nullptr;
        if (find(load("libSceSysmodule.sprx"), "sceSysmoduleLoadModuleInternal", load_internal))
            log("video: VDECCORE 0x%x", static_cast<unsigned>(load_internal(0x80000015u)));
        const int m = load("libSceVideodec2.sprx");
        const bool all = find(m, "sceVideodec2QueryComputeMemoryInfo", api.compute_memory) && find(m, "sceVideodec2AllocateComputeQueue", api.open_queue) &&
                         find(m, "sceVideodec2ReleaseComputeQueue", api.close_queue) && find(m, "sceVideodec2QueryDecoderMemoryInfo", api.decoder_memory) &&
                         find(m, "sceVideodec2CreateDecoder", api.open) && find(m, "sceVideodec2DeleteDecoder", api.close) &&
                         find(m, "sceVideodec2Decode", api.decode) && find(m, "sceVideodec2Reset", api.reset);
        if (all)
        {
            find(m, "sceVideodec2Flush", api.flush), find(m, "sceVideodec2GetPictureInfo", api.about);
            find(load("libSceGnmDriver.sprx"), "sceGnmSubmitDone", submit_done);
        }
        return all;
    }();
    return loaded;
}

} // namespace

void VideoDecoder::frame_done()
{
    if (submit_done != nullptr)
        submit_done();
}

// kind: 0 = WB_ONION (the processor reads it fast), 3 = WC_GARLIC (the video card's).
bool VideoDecoder::allocate(Block &block, std::size_t size, std::size_t align, int kind, const char *what)
{
    if (size == 0)
        return true;
    align = std::max<std::size_t>(align, 0x4000);
    size = (size + align - 1) / align * align;
    off_t physical = 0;
    int rc = sceKernelAllocateDirectMemory(0, static_cast<off_t>(sceKernelGetDirectMemorySize()), size, align, kind, &physical);
    if (rc == 0)
    {
        void *at = nullptr;
        rc = sceKernelMapDirectMemory(&at, size, 0x33, 0, physical, align);
        if (rc == 0 && at != nullptr)
        {
            std::memset(at, 0, size);
            block = {at, physical, size};
            return true;
        }
        sceKernelReleaseDirectMemory(physical, size);
    }
    log("video: %zu bytes for %s: 0x%x", size, what, static_cast<unsigned>(rc));
    return false;
}

bool VideoDecoder::open(const Sps &sps, std::size_t largest)
{
    sps_ = sps, largest_ = largest;
    return start(false) || start(true);
}

// With the memory that the header asks for; roomy: with some to spare, if the library wants more.
bool VideoDecoder::start(bool roomy)
{
    const Sps sps = sps_;
    close();
    roomy_ = roomy, worked_ = false;
    if (!ready())
        return false;
    ComputeMemory compute;
    int rc = api.compute_memory(&compute);
    if (rc != 0 || !allocate(compute_, compute.size, 0, 0, "queue"))
        return log("video: queue 0x%x", static_cast<unsigned>(rc)), close(), false;
    compute.at = compute_.at;
    compute.size = compute_.size;
    for (std::uint16_t pipe = 0; pipe < 5 && queue_ == nullptr; ++pipe)
    {
        ComputeConfig config;
        config.pipe = pipe;
        rc = api.open_queue(&config, &compute, &queue_);
        if (rc != 0)
            queue_ = nullptr;
    }
    if (queue_ == nullptr)
        return log("video: no free queue 0x%x", static_cast<unsigned>(rc)), close(), false;

    DecoderConfig config;
    DecoderMemory memory;
    config.queue = queue_;
    config.width = std::max(sps.coded_width, 1280);
    config.references = roomy ? std::clamp(sps.references + 1, 4, 16) : std::clamp(sps.references + 1, 2, 16);
    // Above 720p, a single picture in progress does not hold 60 a second (measured in PSBox: 17-31 ms).
    config.depth = sps.coded_width > 1280 || sps.coded_height > 720 ? 2 : 1;
    const std::int32_t height = std::max(sps.coded_height, 720);
    rc = -1;
    for (const std::int32_t h : {height, height == 1088 ? 1080 : height})
        for (const std::uint32_t level : {roomy ? 42u : std::clamp(static_cast<std::uint32_t>(sps.level), 31u, 51u), 51u})
            if (rc != 0)
            {
                config.height = h, config.level = level;
                memory = {};
                rc = api.decoder_memory(&config, &memory);
            }
    if (rc != 0)
        return log("video: %dx%d refused 0x%x", sps.coded_width, sps.coded_height, static_cast<unsigned>(rc)), close(), false;
    bool room = allocate(cpu_, memory.cpu_size, 0, 0, "processor") && allocate(gpu_, memory.gpu_size, 0, 3, "video card") &&
                allocate(shared_, memory.shared_size, 0, 0, "both");
    in_use_ = static_cast<int>(config.depth);
    const std::size_t input = largest_ != 0 ? std::min<std::size_t>(largest_ + 4096, 8u << 20) : sps.coded_width > 1280 || sps.coded_height > 720 ? 2u << 20 : 1u << 20;
    for (int i = 0; i <= in_use_; ++i)
        room = room && allocate(inputs_[i], input, 0, 0, "input");
    const std::size_t least = static_cast<std::size_t>(config.width) * static_cast<std::size_t>(height) * 3 / 2;
    for (int i = 0; i < in_use_ + 2; ++i)
        room = room && allocate(outputs_[i], std::max<std::size_t>(memory.picture_size, least), memory.picture_align, 0, "pictures");
    log("video: memory: processor %llu KB, card %llu KB, both %llu KB, %d x %llu KB of data, %d x %llu KB of pictures", static_cast<unsigned long long>(memory.cpu_size / 1024),
        static_cast<unsigned long long>(memory.gpu_size / 1024), static_cast<unsigned long long>(memory.shared_size / 1024), in_use_ + 1,
        static_cast<unsigned long long>(input / 1024), in_use_ + 2, static_cast<unsigned long long>(std::max<std::size_t>(memory.picture_size, least) / 1024));
    if (!room)
        return close(), false;
    memory.cpu = cpu_.at, memory.gpu = gpu_.at, memory.shared = shared_.at;
    rc = api.open(&config, &memory, &decoder_);
    if (rc != 0)
        decoder_ = nullptr;
    log("video: decoder %dx%d (visible %dx%d), level %u, %d references, %u in progress: 0x%x", config.width, config.height, sps.width, sps.height,
        config.level, config.references, config.depth, static_cast<unsigned>(rc));
    if (decoder_ == nullptr)
        return close(), false;
    input_ = output_ = logged_ = 0;
    return true;
}

void VideoDecoder::close()
{
    if (decoder_ != nullptr)
        api.close(decoder_);
    if (queue_ != nullptr)
        api.close_queue(queue_);
    decoder_ = queue_ = nullptr;
    const auto release = [](Block &b)
    {
        if (b.at != nullptr)
        {
            sceKernelMunmap(b.at, b.size);
            sceKernelReleaseDirectMemory(b.physical, b.size);
        }
        b = {};
    };
    for (Block *b : {&compute_, &cpu_, &gpu_, &shared_})
        release(*b);
    for (Block &b : inputs_)
        release(b);
    for (Block &b : outputs_)
        release(b);
}

void VideoDecoder::restart()
{
    if (decoder_ != nullptr)
        api.reset(decoder_);
}

VideoDecoder::Result VideoDecoder::flush(Picture &out)
{
    if (decoder_ == nullptr || api.flush == nullptr)
        return Result::later;
    Target target;
    target.at = outputs_[output_].at;
    target.size = outputs_[output_].size;
    Output got;
    if (const int rc = api.flush(decoder_, &target, &got); rc != 0)
        return log("video: flush 0x%x", static_cast<unsigned>(rc)), Result::later;
    return take(&got, &target, out);
}

VideoDecoder::Result VideoDecoder::decode(const std::uint8_t *au, std::size_t size, Picture &out, std::int64_t time)
{
    if (decoder_ == nullptr || size == 0 || size > inputs_[input_].size)
        return Result::failed;
    Input in;
    in.data = inputs_[input_].at;
    in.size = size;
    in.shown_at = in.decoded_at = in.attached = static_cast<std::uint64_t>(time);
    input_ = (input_ + 1) % (in_use_ + 1);
    std::memcpy(in.data, au, size);
    Target target;
    target.at = outputs_[output_].at;
    target.size = outputs_[output_].size;
    Output got;
    const int rc = api.decode(decoder_, &in, &target, &got);
    if (logged_ < 3 || rc != 0 || got.broken)
        if (logged_++ < 40)
            log("video: decoded 0x%x, accepted %d, ready %d, broken %d, %u pictures, %ux%u, pitch %u, format %u", static_cast<unsigned>(rc),
                target.accepted, got.valid, got.broken, got.pictures, got.width, got.height, got.pitch_bytes, got.format);
    if (rc != 0 || got.broken)
    {
        if (!worked_ && !roomy_) // not one picture yet: it needs more than the header says
            return log("video: once more, with more memory"), start(true), Result::failed;
        return api.reset(decoder_), Result::failed;
    }
    return take(&got, &target, out);
}

VideoDecoder::Result VideoDecoder::take(const void *output, const void *to, Picture &out)
{
    const Output &got = *static_cast<const Output *>(output);
    const Target &target = *static_cast<const Target *>(to);
    const auto *base = static_cast<const std::uint8_t *>(got.at != nullptr ? got.at : target.at);
    if (target.accepted)
        output_ = (output_ + 1) % (in_use_ + 2);
    if (!got.valid || got.pictures == 0)
        return Result::later;
    const std::size_t pitch = got.pitch_bytes != 0 ? got.pitch_bytes : got.pitch, rows = got.height;
    if (pitch < static_cast<std::size_t>(sps_.left + sps_.width) || rows < static_cast<std::size_t>(sps_.top + sps_.height) ||
        pitch * rows * 3 / 2 > outputs_[0].size)
        return Result::failed;
    out.pitch = static_cast<int>(pitch);
    out.y = base + static_cast<std::size_t>(sps_.top) * pitch + static_cast<std::size_t>(sps_.left);
    out.uv = base + (rows + static_cast<std::size_t>(sps_.top / 2)) * pitch + static_cast<std::size_t>(sps_.left);
    out.width = sps_.width;
    out.height = sps_.height;
    worked_ = true;
    out.time = -1;
    if (About about, second; largest_ != 0 && api.about != nullptr && api.about(&got, &about, got.pictures > 1 ? &second : nullptr) == 0 && about.valid)
        out.time = static_cast<std::int64_t>(about.attached);
    return Result::picture;
}

} // namespace ps4
