// SPDX-License-Identifier: AGPL-3.0-or-later
// The combinations in the game, shared by the plugin and the background program through a file:
// the plugin writes the last field, the program the rest.
#pragma once
#include <stdint.h>

#include "../ui/dcord_test.h"
#define KEYS_FILE "ps4-discord" DCORD_SPACE "-keys.bin"

typedef struct {
    uint32_t combo[2]; // the buttons held together: 0 mute, 1 deafen; 0 = off
    uint32_t hold_ms;
    uint32_t presses[2]; // goes up by one for each combination held long enough
} keys_shared;

typedef struct {
    int held_ms[2];
} keys_state;

// One read of the controller, step_ms after the previous one. Returns the bit of the combination
// that was just completed (1 mute, 2 deafen): once per press, however long it is held.
static inline unsigned keys_step(keys_state *s, const keys_shared *k, uint32_t buttons, int step_ms)
{
    unsigned done = 0;
    for (int i = 0; i < 2; i++) {
        const int want = k->hold_ms ? (int)k->hold_ms : 1, before = s->held_ms[i];
        const int down = k->combo[i] && (buttons & k->combo[i]) == k->combo[i];
        s->held_ms[i] = !down ? 0 : before >= want ? before : before + step_ms;
        if (before < want && s->held_ms[i] >= want) done |= 1u << i;
    }
    return done;
}
