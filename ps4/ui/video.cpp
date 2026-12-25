// SPDX-License-Identifier: GPL-3.0-or-later
#include "video.hpp"

#include "platform/ps5/system.hpp"

#include <orbis/VideoOut.h>
#include <orbis/libkernel.h>

#include <cstring>

namespace ps4
{

bool Video::open()
{
    using hui::sys::log;
    handle_ = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN, ORBIS_VIDEO_OUT_BUS_MAIN, 0, nullptr);
    if (handle_ < 0)
        return log("video: open 0x%08x", static_cast<unsigned>(handle_)), false;
    if (!add(large_, kWidth, kHeight, 0))
        return false;
    sceVideoOutSetFlipRate(handle_, ORBIS_VIDEO_OUT_FLIP_60HZ);
    return true;
}

bool Video::borrow(int handle, int first)
{
    handle_ = handle, numbers_ = first;
    flips_ = 1ll << 40; // the other one waits for its own pictures by their number
    return add(large_, kWidth, kHeight, first);
}

bool Video::add(Pair &pair, int width, int height, int first, const Pair *share)
{
    constexpr std::size_t kAlign = 2u << 20;
    const std::size_t each = (static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4 + kAlign - 1) / kAlign * kAlign;
    off_t physical = 0;
    void *memory = nullptr;
    int rc = 0;
    if (share == nullptr)
    {
        // 3 = WC_GARLIC, 0x33 = reading and writing for the processor and the graphics card (as in OpenOrbis).
        rc = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), 2 * each, kAlign, 3, &physical);
        if (rc == 0)
            rc = sceKernelMapDirectMemory(&memory, 2 * each, 0x33, 0, physical, kAlign);
        if (rc != 0)
            return hui::sys::log("video: memory 0x%08x", static_cast<unsigned>(rc)), false;
        std::memset(memory, 0, 2 * each);
    }
    auto *const own = static_cast<std::uint32_t *>(memory);
    void *images[2] = {share != nullptr ? share->at[0] : own, share != nullptr ? share->at[1] : own + each / 4};
    OrbisVideoOutBufferAttribute attribute = {};
    sceVideoOutSetBufferAttribute(&attribute, ORBIS_VIDEO_OUT_PIXEL_FORMAT_A8B8G8R8_SRGB, ORBIS_VIDEO_OUT_TILING_MODE_LINEAR, ORBIS_VIDEO_OUT_ASPECT_RATIO_16_9,
                                  static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), static_cast<std::uint32_t>(width));
    rc = sceVideoOutRegisterBuffers(handle_, first, images, 2, &attribute);
    hui::sys::log("video: pictures of %d x %d%s: 0x%x", width, height, share != nullptr ? ", in the memory of the others" : "", static_cast<unsigned>(rc));
    if (rc >= 0)
        return pair = {{static_cast<std::uint32_t *>(images[0]), static_cast<std::uint32_t *>(images[1])}, width, height, first}, true;
    if (memory != nullptr)
        sceKernelMunmap(memory, 2 * each), sceKernelReleaseDirectMemory(physical, 2 * each);
    return false;
}

bool Video::small()
{
    // In the memory of the large ones: a picture is drawn only while the other one is on the screen, whatever
    // their sizes. If the console does not want that, in memory of their own.
    if (small_.at[0] == nullptr && !refused_)
        refused_ = !add(small_, kSmallWidth, kSmallHeight, numbers_ + 2, &large_) && !add(small_, kSmallWidth, kSmallHeight, numbers_ + 2);
    return !refused_;
}

bool Video::busy() const { return sceVideoOutIsFlipPending(handle_) > 0; }

std::int64_t Video::moved() const
{
    OrbisVideoOutFlipStatus last = {};
    return sceVideoOutGetFlipStatus(handle_, &last) == 0 ? static_cast<std::int64_t>(last.ptime) : 0; // sceKernelGetProcessTime
}

bool Video::show(hui::gfx::Renderer &renderer, bool &shown, bool as_small)
{
    const std::uint64_t picture = renderer.picture();
    shown = picture != front_ || as_small != small_front_;
    if (!shown)
        return true;
    // The picture behind is free only after the screen has moved to the other one.
    const std::int64_t from = hui::sys::monotonic_us();
    for (int i = 0; sceVideoOutIsFlipPending(handle_) > 0 && i < 1000; ++i)
        sceKernelUsleep(200);
    waited_ = hui::sys::monotonic_us() - from;
    const Pair &to = as_small ? small_ : large_;
    renderer.present({to.at[back_], to.width, to.height, to.width, true}, true);
    const int rc = sceVideoOutSubmitFlip(handle_, to.first + back_, ORBIS_VIDEO_OUT_FLIP_VSYNC, ++flips_);
    if (rc != 0)
        return hui::sys::log("video: flip 0x%08x", static_cast<unsigned>(rc)), false;
    front_ = picture;
    small_front_ = as_small;
    back_ ^= 1;
    return true;
}

} // namespace ps4
