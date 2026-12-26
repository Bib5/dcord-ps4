// SPDX-License-Identifier: AGPL-3.0-or-later
// The console's own video encoder (libSceVencCore), taking the picture straight from what goes to the television.
// A system library with no public description: what is here was read from its code and tried on a Mac, with the
// console's own library and encoder process running against simulated system calls. The chip itself was not there.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { VENC_MOST = 1 << 20 }; // of one picture, in bytes

static inline int venc_width(int lines) { return lines * 16 / 9; }
// lines: 720, 540 or 360 (Sony's own service leaves 1080 to the PS4 Pro). fps: 60 or 30.
int venc_open(int lines, int fps, int kbps, char *why, size_t cap); // 0, or -1 with a sentence for the user
// Waits for the next picture (H.264 with start codes) and copies it to out[VENC_MOST]. Returns its size, 0 if there
// was none this time, -1 when the encoder is done for.
int venc_next(uint8_t *out);
void venc_key(void); // the next one can be shown without the ones before
void venc_close(void);

// What it needs of the console; ps4/tests/venc.c has others.
void *venc_symbol(const char *name); // NULL when the library has no such function, or cannot be loaded
void *venc_memory(size_t size, uint64_t *physical); // for the processor and the chip; NULL when there is none
void venc_give_back(void *p, size_t size, uint64_t physical);
// The console draws the screen once more, for the encoder, in the size and at the rate asked for; lines 0: no more.
// On before venc_open and off after venc_close, as Sony does it. Without it the encoder waits 100 ms for a picture and
// gives up. Returns the console's answer, below 0 for no.
int venc_screen(int lines, int fps);
