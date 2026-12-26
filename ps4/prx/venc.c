// SPDX-License-Identifier: AGPL-3.0-or-later
#include "venc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "log.h"

// What the functions take, as far as we use it. The library checks its arguments and says which line of its source
// was not pleased; 0 is success, anything else 0x80bf00xx.
enum { FROM_SCREEN = 0, PROFILE = 0, MODE = 0, NEXT_IS_KEY = 2, GONE = (int)0x80bf0011, NOT_YET = (int)0x80bf0010 };
typedef struct { uint64_t own_size; void *own; uint64_t chip_size; void *chip; uint64_t physical; uint32_t kind, unused[9]; } memory;
typedef struct { const uint32_t *channel; const void *paste, *privacy; } options; // channel: its number and 0; none means 0, whole
typedef struct { uint64_t size; void *data; uint32_t rest[14]; } unit; // size: of the space going in, of the picture coming out

static struct {
    int (*preset)(int, int, int, int, void *, void *, void *), (*sizes)(const void *, uint64_t *, uint64_t *);
    int (*create)(const void *, const options *, memory *, const uint32_t *, void **), (*start)(void *, const void *), (*stop)(void *), (*destroy)(void *);
    int (*sync)(void *, uint32_t *), (*get)(void *, unit *), (*bitrate)(void *, const uint32_t *), (*type)(void *, const int32_t *);
} call;
static const struct { const char *name; void *to; } kCalls[] = {
    {"sceVencCoreQueryPreset", &call.preset},   {"sceVencCoreQueryMemorySize", &call.sizes}, {"sceVencCoreCreateEncoder", &call.create},
    {"sceVencCoreStartSequence", &call.start},  {"sceVencCoreStopSequence", &call.stop},     {"sceVencCoreDeleteEncoder", &call.destroy},
    {"sceVencCoreSyncEncode", &call.sync},      {"sceVencCoreGetAuData", &call.get},         {"sceVencCoreSetBitRate", &call.bitrate},
    {"sceVencCoreSetPictureType", &call.type},
};
static void *encoder;
static memory room;
static uint32_t waiting; // pictures that are ready and not taken yet
static volatile int want_key;

static int fail(char *why, size_t cap, const char *step, int rc)
{
    LOG("encoder: %s: 0x%x", step, (unsigned)rc);
    snprintf(why, cap, "The PS4's encoder refused (%s, 0x%x). Try the other method in Settings.", step, (unsigned)rc);
    venc_close();
    return -1;
}

int venc_open(int lines, int fps, int kbps, char *why, size_t cap)
{
    for (size_t i = 0; i < sizeof kCalls / sizeof *kCalls; i++) {
        void *const at = venc_symbol(kCalls[i].name);
        if (!at) {
            LOG("encoder: no %s", kCalls[i].name);
            snprintf(why, cap, "The PS4's encoder cannot be loaded. Try the other method in Settings.");
            return -1;
        }
        memcpy(kCalls[i].to, &at, sizeof at);
    }
    uint32_t config[64] = {0}, rate[32] = {0}, control[32] = {0}; // 19, 7 and 14 are used
    // The ones Sony's own service picks for these sizes; the smaller two say no rate of their own at 60.
    const int preset = lines >= 720 ? (fps > 30 ? 0x101 : 0x100) : lines >= 540 ? (fps > 30 ? 0x311 : 0x300) : fps > 30 ? 0x611 : 0x600;
    int rc = call.preset(FROM_SCREEN, PROFILE, preset, MODE, config, rate, control);
    if (rc) return fail(why, cap, "preset", rc);
    rate[6] = (uint32_t)fps;
    memset(&room, 0, sizeof room);
    if ((rc = call.sizes(config, &room.own_size, &room.chip_size))) return fail(why, cap, "sizes", rc);
    LOG("encoder: %u x %u, it wants %llu KB of ours and %llu KB for the chip", config[7], config[9], (unsigned long long)room.own_size >> 10, (unsigned long long)room.chip_size >> 10);
    room.chip_size = (room.chip_size + 0xffff) & ~0xffffull;
    room.own = calloc(1, room.own_size);
    room.chip = venc_memory(room.chip_size, &room.physical);
    if (!room.own || !room.chip) return fail(why, cap, "memory", -1);
    // At 60 the encoder has the one channel there is; at 30 there are two, and the first is the console's own recording.
    const uint32_t size[2] = {(uint32_t)venc_width(lines), (uint32_t)lines}, second[2] = {1, 0};
    const options half = {second, NULL, NULL};
    if ((rc = call.create(config, fps > 30 ? NULL : &half, &room, size, &encoder))) return fail(why, cap, "create", rc);
    const uint32_t bits[2] = {(uint32_t)kbps * 1000, (uint32_t)kbps * 2000};
    if ((rc = call.bitrate(encoder, bits))) return fail(why, cap, "bit rate", rc);
    if ((rc = call.start(encoder, rate))) return fail(why, cap, "start", rc);
    LOG("encoder: started, %d lines at %d, %d kbit/s", lines, fps, kbps);
    waiting = 0, want_key = 0;
    return 0;
}

int venc_next(uint8_t *out)
{
    if (!waiting) {
        if (want_key) {
            const int32_t type = NEXT_IS_KEY;
            want_key = 0;
            const int rc = call.type(encoder, &type);
            if (rc) LOG("encoder: no key picture: 0x%x", (unsigned)rc);
        }
        const int rc = call.sync(encoder, &waiting);
        if (rc == NOT_YET) return waiting = 0;
        if (rc) {
            LOG("encoder: 0x%x%s", (unsigned)rc, rc == GONE ? ", it was reset" : "");
            return -1;
        }
        if (!waiting) return 0;
    }
    waiting--;
    unit got = {.size = VENC_MOST, .data = out};
    const int rc = call.get(encoder, &got);
    if (rc || got.size > VENC_MOST) {
        LOG("encoder: the picture did not come: 0x%x, %llu bytes", (unsigned)rc, (unsigned long long)got.size);
        return -1;
    }
    return (int)got.size;
}

void venc_key(void) { want_key = 1; }

void venc_close(void)
{
    if (encoder) {
        const int stopped = call.stop(encoder), gone = call.destroy(encoder);
        LOG("encoder: closed: 0x%x, 0x%x", (unsigned)stopped, (unsigned)gone);
    }
    encoder = NULL;
    if (room.chip) venc_give_back(room.chip, room.chip_size, room.physical);
    free(room.own);
    memset(&room, 0, sizeof room);
}
