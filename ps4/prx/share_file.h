// SPDX-License-Identifier: AGPL-3.0-or-later
// Pictures from the game to the background program (ps4/prx/share.c), through a file: the plugin lives in the
// game's sandbox, where memory cannot be shared and sockets freeze the console. The file stays in the console's
// cache: 0.6 ms to write and read back a picture (measured on the console, 25.12.2026).
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "../ui/dcord_test.h"
#define SHARE_FILE "ps4-discord" DCORD_SPACE "-share.bin"
enum { SHARE_WIDTH = 960, SHARE_HEIGHT = 540, SHARE_BYTES = SHARE_WIDTH * SHARE_HEIGHT * 3 / 2, SHARE_SLOTS = 3, SHARE_HEAD = 4096 };
enum share_state { SHARE_NOTHING, SHARE_SENDING, SHARE_NO_PORT, SHARE_NO_PICTURE, SHARE_NO_GRAPHICS, SHARE_NO_MEMORY, SHARE_NO_COPY, SHARE_ODD };

typedef struct {
    // The background program writes these. rate: pictures a second, 0 for none; beat changes while it is alive.
    uint32_t rate, beat;
    // The plugin writes the rest. Picture number seq (from 1) is in slot seq % SHARE_SLOTS, NV12, width x height.
    uint32_t seq, state, width, height;
    uint32_t copy_us, half_us, write_us; // the last picture: the graphics chip's copy, the halving, the file
} share_head;
static inline long share_slot(uint32_t seq) { return SHARE_HEAD + (long)(seq % SHARE_SLOTS) * SHARE_BYTES; }
