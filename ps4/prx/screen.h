// SPDX-License-Identifier: AGPL-3.0-or-later
// What a game puts on the screen, as the plugin sees it from outside: the buffers the game hands to
// libSceVideoOut, the attribute it asks for, and the flips. Sharing the screen to Discord starts
// with knowing what a game actually gives us, so this only counts and remembers numbers; nothing
// here reads a picture, calls the console or waits.
//
// The numbers come from two places. A hook on the game's own thread tells us the port, the buffer of
// one flip and the buffers a game registers while the plugin is loaded; the console's own flip
// counter, read once a second by the plugin's thread, tells us how many flips there really were,
// the game's own path to the screen included. The line for the log is built here so that it can be
// tried on the Mac, and written by the plugin's thread, which is the only one that writes.
#pragma once
#include <stdint.h>
#include <string.h>

enum {
    SCREEN_BUFFERS = 8,      // a game shows two or three of them; the addresses past these are not kept
    SCREEN_REPORT = 512,     // long enough for the complete line, whatever the numbers are
    SCREEN_SECOND_MS = 1000, // the plugin's thread looks at the port and writes a short line this often
    SCREEN_FULL_MS = 30000,  // and the complete line this often
};

typedef struct {
    // What sceVideoOutSetBufferAttribute was asked for, the last time the game asked.
    uint32_t attributes, format, tiling, aspect, width, height, pitch;
    // The buffers of the last sceVideoOutRegisterBuffers, and whether a later call moved them.
    uint32_t registers, moved;
    int32_t registered_on, first, count, registered_rc;
    uint64_t at[SCREEN_BUFFERS];
    // The flips the hooks caught: the port, the buffer of the last one, and the refusals.
    uint32_t caught, refused;
    int32_t handle, buffer;
    // What the console says about that port: its count of every flip and the buffer on the screen.
    uint64_t flips;
    uint32_t looks, shown[SCREEN_BUFFERS], shown_apart;
    int32_t current, status;
    // What the lines have said so far.
    uint64_t said;
    uint32_t said_caught, full_at;
    int32_t news, started;
} screen_probe;

// The probe before anything has been seen: a port or a buffer that is not known yet is -1.
static inline void screen_begin(screen_probe *p)
{
    memset(p, 0, sizeof *p);
    p->handle = p->registered_on = p->buffer = p->current = -1;
}

// One flip the hook caught. This runs on the game's own thread, so it counts and nothing else.
static inline void screen_flipped(screen_probe *p, int32_t handle, int32_t index, int32_t rc)
{
    p->caught++;
    p->handle = handle;
    p->buffer = index;
    if (rc < 0) p->refused++;
}

// What the game asked sceVideoOutSetBufferAttribute for. Also on the game's thread.
static inline void screen_attribute(screen_probe *p, uint32_t format, uint32_t tiling, uint32_t aspect, uint32_t width, uint32_t height, uint32_t pitch)
{
    p->attributes++, p->news = 1;
    p->format = format, p->tiling = tiling, p->aspect = aspect;
    p->width = width, p->height = height, p->pitch = pitch;
}

// The buffers the game gave the console. Only the addresses are kept, never anything they point to:
// copying pixels is a later step, and a probe must not risk a game.
static inline void screen_registered(screen_probe *p, int32_t handle, int32_t first, void *const *at, int32_t count, int32_t rc)
{
    int32_t same = p->registers != 0 && count == p->count && first == p->first;
    for (int32_t i = 0; i < count && i < SCREEN_BUFFERS; i++) {
        const uint64_t where = at != NULL ? (uint64_t)(uintptr_t)at[i] : 0;
        same = same && p->at[i] == where;
        p->at[i] = where;
    }
    if (p->registers && !same) p->moved++;
    p->registers++, p->news = 1;
    p->registered_on = handle, p->first = first, p->count = count, p->registered_rc = rc;
}

// The console's answer about the port, read by the plugin's thread once a second.
static inline void screen_looked(screen_probe *p, uint64_t flips, int32_t current, int32_t rc)
{
    p->status = rc;
    if (rc < 0) return;
    p->looks++, p->flips = flips, p->current = current;
    if (current >= 0 && current < SCREEN_BUFFERS) p->shown[current]++;
    else if (current >= 0) p->shown_apart++;
}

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

// The line for the log, when one is due. The plugin's thread calls this about once a second: a short
// line says what that second brought, and every thirty seconds, or as soon as the game registers
// buffers or asks for an attribute, the whole of what the probe knows goes out instead. Returns the
// length of the line, or 0 when there is nothing to say.
static inline int32_t screen_report(screen_probe *p, char *out, int32_t max, uint32_t now)
{
    if (max < 1) return 0;
    out[0] = 0;
    if (!p->started) p->started = 1, p->full_at = now;
    const int32_t complete = now - p->full_at >= SCREEN_FULL_MS || p->news;
    const uint64_t flips = p->flips - p->said;
    const uint32_t caught = p->caught - p->said_caught;
    if (!complete && !flips && !caught) return 0; // the game put nothing new on the screen
    screen_text t = {out, 0, max};
    screen_text_add(&t, "screen: ");

    // How many flips, and which buffer is on the screen. The console's count is the true one; before
    // it has answered, the only flips we know of are the ones a hook caught. The first line of all
    // gives the whole count, which for the console's is every flip since the game started.
    const int32_t told = p->looks != 0;
    const int32_t total = complete || (told ? p->said == 0 : p->said_caught == 0);
    if (!told && !p->caught)
        screen_text_add(&t, "nothing seen, no port yet");
    else {
        const uint64_t many = total ? (told ? p->flips : p->caught) : (told ? flips : caught);
        screen_text_num(&t, many);
        screen_text_add(&t, many == 1 ? " flip" : " flips");
        if (!told) screen_text_add(&t, " caught");
        if (total) screen_text_add(&t, " in all");
        screen_text_add(&t, ", buffer ");
        screen_text_signed(&t, told ? p->current : p->buffer);
    }
    if (!complete) {
        p->said = p->flips, p->said_caught = p->caught;
        return out[t.n] = 0, t.n;
    }

    if (p->handle >= 0) {
        screen_text_add(&t, ", handle ");
        screen_text_signed(&t, p->handle);
    }
    if (told && p->caught) {
        screen_text_add(&t, ", ");
        screen_text_num(&t, p->caught);
        screen_text_add(&t, " caught");
    }
    if (p->refused) {
        screen_text_add(&t, ", ");
        screen_text_num(&t, p->refused);
        screen_text_add(&t, " refused");
    }
    if (p->status < 0) {
        screen_text_add(&t, ", the port says ");
        screen_text_hex(&t, (uint32_t)p->status);
    }
    // Which buffer was on the screen, as it was each time the plugin's thread looked: not every flip
    // is seen that way, but over thirty looks it tells whether the game turns its buffers at all.
    if (p->looks) {
        screen_text_add(&t, ", shown in ");
        screen_text_num(&t, p->looks);
        screen_text_add(&t, p->looks == 1 ? " look" : " looks");
    }
    for (int32_t i = 0; i < SCREEN_BUFFERS; i++)
        if (p->shown[i]) {
            screen_text_add(&t, " ");
            screen_text_signed(&t, i);
            screen_text_add(&t, ":");
            screen_text_num(&t, p->shown[i]);
        }
    if (p->shown_apart) {
        screen_text_add(&t, ", ");
        screen_text_num(&t, p->shown_apart);
        screen_text_add(&t, " of another buffer");
    }

    screen_text_add(&t, "; ");
    if (!p->registers)
        screen_text_add(&t, "no buffers registered while the plugin watched");
    else {
        screen_text_signed(&t, p->count);
        screen_text_add(&t, " buffers from ");
        screen_text_signed(&t, p->first);
        screen_text_add(&t, " on handle ");
        screen_text_signed(&t, p->registered_on);
        screen_text_add(&t, " at ");
        for (int32_t i = 0; i < p->count && i < SCREEN_BUFFERS; i++) {
            if (i) screen_text_add(&t, ", ");
            screen_text_hex(&t, p->at[i]);
        }
        if (p->count > SCREEN_BUFFERS) screen_text_add(&t, " and more");
        if (p->registered_rc) {
            screen_text_add(&t, ", refused ");
            screen_text_hex(&t, (uint32_t)p->registered_rc);
        }
        if (p->moved) {
            screen_text_add(&t, ", the addresses changed ");
            screen_text_num(&t, p->moved);
            screen_text_add(&t, p->moved == 1 ? " time" : " times");
        } else if (p->registers > 1)
            screen_text_add(&t, ", the addresses stayed the same");
    }

    screen_text_add(&t, "; ");
    if (!p->attributes)
        screen_text_add(&t, "no attribute asked for");
    else {
        screen_text_num(&t, p->width);
        screen_text_add(&t, " x ");
        screen_text_num(&t, p->height);
        screen_text_add(&t, ", pitch ");
        screen_text_num(&t, p->pitch);
        screen_text_add(&t, ", format ");
        screen_text_hex(&t, p->format);
        screen_text_add(&t, ", tiling ");
        screen_text_num(&t, p->tiling);
        screen_text_add(&t, ", aspect ");
        screen_text_num(&t, p->aspect);
    }

    p->said = p->flips, p->said_caught = p->caught, p->full_at = now, p->news = 0;
    return out[t.n] = 0, t.n;
}
