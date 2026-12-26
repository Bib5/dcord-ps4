// SPDX-License-Identifier: AGPL-3.0-or-later
// A line for the plugin's log, without printf: the plugin asks for nothing of the game's library of C.
#pragma once
#include <stdint.h>

enum { SCREEN_LINE = 2048 };
// The line is put together a piece at a time and stops at the end of the room it was given.
typedef struct {
    char *at;
    int32_t n, max;
} screen_text;

static inline void screen_text_add(screen_text *t, const char *s)
{
    while (*s && t->n + 1 < t->max) t->at[t->n++] = *s++;
}
static inline void screen_text_num(screen_text *t, uint64_t v)
{
    char digits[20];
    int32_t n = 0;
    do digits[n++] = (char)('0' + v % 10);
    while (v /= 10);
    while (n > 0 && t->n + 1 < t->max) t->at[t->n++] = digits[--n];
}
static inline void screen_text_signed(screen_text *t, int32_t v)
{
    if (v < 0) screen_text_add(t, "-");
    screen_text_num(t, v < 0 ? (uint64_t)-(int64_t)v : (uint64_t)v);
}
static inline void screen_text_hex(screen_text *t, uint64_t v)
{
    screen_text_add(t, "0x");
    int32_t top = 60;
    while (top > 0 && ((v >> top) & 0xf) == 0) top -= 4;
    for (; top >= 0 && t->n + 1 < t->max; top -= 4) t->at[t->n++] = "0123456789abcdef"[(v >> top) & 0xf];
}
