// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    size_t held, most; // bytes from the system, now and at most
    unsigned refused;  // how many times it gave nothing
} heap_state;

void *heap_malloc(size_t n);
void *heap_calloc(size_t n, size_t m);
void *heap_realloc(void *p, size_t n);
void heap_free(void *p);
heap_state heap_look(void);
void heap_give_back(void); // all of it: nothing that came from here may be used after
#ifdef __cplusplus
}
#endif
