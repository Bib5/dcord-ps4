// SPDX-License-Identifier: AGPL-3.0-or-later
// A one-shot hook on the start of a function in the game: the game's first call reaches us, and
// the function is restored before it goes on. Only 8 bytes, written at once, so a thread that
// calls it at that moment sees either all of the old code or all of the new.
#pragma once
#include <stdint.h>
#include <string.h>

typedef struct {
    uint64_t *at, original, jump;
} hook;

// 0 if the function can be hooked: aligned, and with the target less than 2 GB away.
static inline int hook_prepare(hook *h, void *function, void *target)
{
    const intptr_t from = (intptr_t)function, far = (intptr_t)target - (from + 5);
    if (!from || (from & 7) || far != (int32_t)far) return -1;
    h->at = (uint64_t *)function;
    h->original = h->jump = __atomic_load_n(h->at, __ATOMIC_SEQ_CST);
    const int32_t near = (int32_t)far;
    unsigned char code[5] = {0xe9}; // jmp rel32
    memcpy(code + 1, &near, 4);
    memcpy(&h->jump, code, sizeof code);
    return 0;
}
static inline void hook_put(hook *h) { __atomic_store_n(h->at, h->jump, __ATOMIC_SEQ_CST); }
static inline void hook_drop(hook *h) { __atomic_store_n(h->at, h->original, __ATOMIC_SEQ_CST); }
