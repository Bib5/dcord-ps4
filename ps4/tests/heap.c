// SPDX-License-Identifier: AGPL-3.0-or-later
// ps4/prx/heap.c: eight threads take, grow and give back blocks of all sizes, also each other's.
// Every block is filled with its own number, so two that overlap show up.
#include "../prx/heap.h"
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SLOTS 4000
typedef struct {
    unsigned char *p;
    size_t n;
    unsigned char mark;
} block;
static block slots[SLOTS];
static pthread_mutex_t locks[SLOTS];

static size_t some_size(unsigned *seed)
{
    const int kind = rand_r(seed) % 100;
    return kind < 80 ? (size_t)rand_r(seed) % 200 : kind < 98 ? (size_t)rand_r(seed) % 40000 : (size_t)rand_r(seed) % 600000;
}
static void check(const block *b)
{
    for (size_t i = 0; i < b->n; i += b->n > 4096 ? 61 : 1) assert(b->p[i] == b->mark);
    if (b->n) assert(b->p[b->n - 1] == b->mark);
}
static void *work(void *arg)
{
    unsigned seed = (unsigned)(uintptr_t)arg;
    for (int i = 0; i < 150000; i++) {
        const int at = rand_r(&seed) % SLOTS;
        pthread_mutex_lock(&locks[at]);
        block *b = &slots[at];
        const int what = rand_r(&seed) % 3;
        if (b->p) check(b);
        const size_t n = some_size(&seed);
        if (!b->p) {
            b->p = what ? heap_malloc(n) : heap_calloc(n, 1);
            assert(b->p && (uintptr_t)b->p % 16 == 0);
            if (!what)
                for (size_t k = 0; k < n; k++) assert(!b->p[k]);
        } else if (what == 2) {
            b->p = heap_realloc(b->p, n);
            assert(b->p);
            for (size_t k = 0; k < (n < b->n ? n : b->n); k++) assert(b->p[k] == b->mark);
        } else {
            heap_free(b->p);
            b->p = NULL;
        }
        if (b->p) {
            b->n = n, b->mark = (unsigned char)rand_r(&seed);
            memset(b->p, b->mark, n);
        }
        pthread_mutex_unlock(&locks[at]);
    }
    return NULL;
}

int main(void)
{
    for (int i = 0; i < SLOTS; i++) pthread_mutex_init(&locks[i], NULL);
    pthread_t t[8];
    for (uintptr_t i = 0; i < 8; i++) pthread_create(&t[i], NULL, work, (void *)(i + 1));
    for (int i = 0; i < 8; i++) pthread_join(t[i], NULL);
    for (int i = 0; i < SLOTS; i++)
        if (slots[i].p) check(&slots[i]), heap_free(slots[i].p);

    // Blocks from the shared malloc are taken back and grown too; impossible sizes are refused.
    char *foreign = strdup("from strdup");
    foreign = heap_realloc(foreign, 5000);
    assert(strcmp(foreign, "from strdup") == 0);
    heap_free(foreign);
    heap_free(NULL);
    assert(!heap_calloc(SIZE_MAX / 2, 4));

    // A large block goes back to the system at once; small ones are used again.
    const size_t before = heap_look().held;
    void *big = heap_malloc(50 << 20);
    assert(heap_look().held >= before + (50u << 20));
    heap_free(big);
    assert(heap_look().held == before);
    void *small[1000];
    for (int round = 0; round < 50; round++) {
        for (int i = 0; i < 1000; i++) small[i] = heap_malloc(100);
        for (int i = 0; i < 1000; i++) heap_free(small[i]);
    }
    assert(heap_look().held <= before + (1u << 20) && !heap_look().refused);
    printf("heap_test: ok, %.1f MB held after it, %.1f at most\n", (double)heap_look().held / (1 << 20), (double)heap_look().most / (1 << 20));
    return 0;
}
