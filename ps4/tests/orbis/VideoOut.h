// SPDX-License-Identifier: AGPL-3.0-or-later
// For the tests on the Mac: only what ps4/ui/video.cpp uses of the OpenOrbis header.
#pragma once
#include <stdint.h>
typedef struct { int unused; } OrbisVideoOutBufferAttribute;
enum { ORBIS_VIDEO_USER_MAIN = 0xff, ORBIS_VIDEO_OUT_BUS_MAIN = 0, ORBIS_VIDEO_OUT_TILING_MODE_LINEAR = 1, ORBIS_VIDEO_OUT_ASPECT_RATIO_16_9 = 0,
       ORBIS_VIDEO_OUT_FLIP_60HZ = 0, ORBIS_VIDEO_OUT_FLIP_VSYNC = 1 };
#define ORBIS_VIDEO_OUT_PIXEL_FORMAT_A8B8G8R8_SRGB 0x80002200u
extern "C" {
int sceVideoOutOpen(int user, int bus, int index, const void *param);
void sceVideoOutSetBufferAttribute(OrbisVideoOutBufferAttribute *a, uint32_t format, uint32_t tiling, uint32_t aspect, uint32_t w, uint32_t h, uint32_t pitch);
int sceVideoOutRegisterBuffers(int handle, int first, void *const *buffers, int count, const OrbisVideoOutBufferAttribute *a);
int sceVideoOutSetFlipRate(int handle, int rate);
struct OrbisVideoOutFlipStatus
{
    std::uint64_t num, ptime, stime;
    std::int64_t flipArg;
    std::uint64_t reserved[2];
    std::int32_t numGpuFlipPending, numFlipPending, currentBuffer;
    std::uint32_t reserved1;
};
int sceVideoOutGetFlipStatus(int handle, OrbisVideoOutFlipStatus *status);
int sceVideoOutIsFlipPending(int handle);
int sceVideoOutSubmitFlip(int handle, int index, unsigned mode, int64_t arg);
}
