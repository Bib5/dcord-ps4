// SPDX-License-Identifier: AGPL-3.0-or-later
// The background program's own memory. It runs inside a system process (ScePartyDaemon) and shares
// that one's malloc: a big account used it up, and what the console runs there would go down with it.
// Small blocks come from regions of 1 MB, one size per 64 KB page; the large ones straight from the
// system, and they go back at once. When the system gives nothing, the shared malloc is still there.
// shortcut: a page keeps its size for good; give empty pages back if the peak ever matters more.
#include "heap.h"

#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>

#define REGION (1u << 20)
#define PAGE (1u << 16)
#define REGIONS 512
#define LARGE 256        // large blocks at once
#define FROM_SYSTEM 0x4000u // the console's page

#ifdef __ORBIS__ // the linker's --wrap: every malloc in this program comes here
void *__real_malloc(size_t n);
void *__real_calloc(size_t n, size_t m);
void *__real_realloc(void *p, size_t n);
void __real_free(void *p);
#define shared_malloc __real_malloc
#define shared_calloc __real_calloc
#define shared_realloc __real_realloc
#define shared_free __real_free
#else
#include <stdlib.h>
#define shared_malloc malloc
#define shared_calloc calloc
#define shared_realloc realloc
#define shared_free free
#endif

static const uint16_t sizes[] = {16, 32, 48, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 448, 512, 640, 768, 1024, 1280, 1536,
                                 2048, 2560, 3072, 4096, 5120, 6544, 8192, 10912, 13104, 16384, 21840, 32768};
enum { SIZES = sizeof sizes / sizeof *sizes };
static struct {
    void *free;       // given back, each pointing to the next
    char *next, *end; // the rest of its newest page
} pools[SIZES];
static struct {
    char *base;
    unsigned char size[REGION / PAGE];
} regions[REGIONS]; // by address
static struct {
    char *base;
    size_t size;
} large[LARGE];
static int region_count, large_count;
static char *spare, *spare_end; // pages of the newest region that have no size yet
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static heap_state state;

static char *from_system(size_t n)
{
    void *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (p == MAP_FAILED) {
        state.refused++;
        return NULL;
    }
    state.held += n;
    if (state.held > state.most) state.most = state.held;
    return p;
}

// Below: the lock is held.

static int region_of(const char *p) // -1: not ours
{
    int lo = 0, hi = region_count;
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        if (p < regions[mid].base) hi = mid;
        else if (p >= regions[mid].base + REGION) lo = mid + 1;
        else return mid;
    }
    return -1;
}
static int large_of(const char *p)
{
    if ((uintptr_t)p % FROM_SYSTEM) return -1;
    for (int i = large_count - 1; i >= 0; i--)
        if (large[i].base == p) return i;
    return -1;
}

static int new_page(int pool)
{
    if (spare == spare_end) {
        char *base = region_count < REGIONS ? from_system(REGION) : NULL;
        if (!base) return -1;
        int at = region_count++;
        for (; at > 0 && regions[at - 1].base > base; at--) regions[at] = regions[at - 1];
        regions[at].base = base;
        spare = base, spare_end = base + REGION;
    }
    const int r = region_of(spare);
    regions[r].size[(spare - regions[r].base) / PAGE] = (unsigned char)pool;
    pools[pool].next = spare;
    pools[pool].end = spare + PAGE / sizes[pool] * sizes[pool];
    spare += PAGE;
    return 0;
}

static void *take(size_t n)
{
    if (n > sizes[SIZES - 1]) {
        if (n > SIZE_MAX - FROM_SYSTEM || large_count == LARGE) return NULL;
        n = (n + FROM_SYSTEM - 1) / FROM_SYSTEM * FROM_SYSTEM;
        char *p = from_system(n);
        if (p) large[large_count].base = p, large[large_count++].size = n;
        return p;
    }
    int pool = 0;
    while (sizes[pool] < n) pool++;
    void *p = pools[pool].free;
    if (p) {
        memcpy(&pools[pool].free, p, sizeof(void *));
        return p;
    }
    if (pools[pool].next == pools[pool].end && new_page(pool) != 0) return NULL;
    p = pools[pool].next;
    pools[pool].next += sizes[pool];
    return p;
}

static size_t room(const char *p) // 0: not ours
{
    const int r = region_of(p);
    if (r >= 0) return sizes[regions[r].size[(p - regions[r].base) / PAGE]];
    const int l = large_of(p);
    return l >= 0 ? large[l].size : 0;
}

static int give(char *p) // 0: not ours
{
    const int r = region_of(p);
    if (r >= 0) {
        const int pool = regions[r].size[(p - regions[r].base) / PAGE];
        memcpy(p, &pools[pool].free, sizeof(void *));
        pools[pool].free = p;
        return 1;
    }
    const int l = large_of(p);
    if (l < 0) return 0;
    munmap(p, large[l].size);
    state.held -= large[l].size;
    large[l] = large[--large_count];
    return 1;
}

// ---- outside

void *heap_malloc(size_t n)
{
    pthread_mutex_lock(&lock);
    void *p = take(n);
    pthread_mutex_unlock(&lock);
    return p ? p : shared_malloc(n);
}

void *heap_calloc(size_t n, size_t m)
{
    if (m && n > SIZE_MAX / m) return NULL;
    pthread_mutex_lock(&lock);
    void *p = take(n * m);
    pthread_mutex_unlock(&lock);
    if (!p) return shared_calloc(n, m);
    return n * m > sizes[SIZES - 1] ? p : memset(p, 0, n * m); // the system's are zero already
}

void heap_free(void *p)
{
    if (!p) return;
    pthread_mutex_lock(&lock);
    const int ours = give(p);
    pthread_mutex_unlock(&lock);
    if (!ours) shared_free(p); // strdup's and the like, or from when the system gave nothing
}

void *heap_realloc(void *p, size_t n)
{
    if (!p) return heap_malloc(n);
    pthread_mutex_lock(&lock);
    const size_t had = room(p);
    pthread_mutex_unlock(&lock);
    if (!had) return shared_realloc(p, n);
    if (n <= had && (had <= 256 || n > had / 2)) return p;
    void *q = heap_malloc(n);
    if (!q) return NULL;
    memcpy(q, p, n < had ? n : had);
    heap_free(p);
    return q;
}

heap_state heap_look(void)
{
    pthread_mutex_lock(&lock);
    const heap_state now = state;
    pthread_mutex_unlock(&lock);
    return now;
}

void heap_give_back(void)
{
    pthread_mutex_lock(&lock);
    while (region_count) munmap(regions[--region_count].base, REGION);
    while (large_count) large_count--, munmap(large[large_count].base, large[large_count].size);
    memset(pools, 0, sizeof pools);
    spare = spare_end = NULL;
    state.held = 0;
    pthread_mutex_unlock(&lock);
}

#if defined __ORBIS__ || defined GUEST_TEST
void *__wrap_malloc(size_t n) { return heap_malloc(n); }
void *__wrap_calloc(size_t n, size_t m) { return heap_calloc(n, m); }
void *__wrap_realloc(void *p, size_t n) { return heap_realloc(p, n); }
void __wrap_free(void *p) { heap_free(p); }
char *__wrap_strdup(const char *s) // the system's would stay there after we leave
{
    const size_t n = strlen(s) + 1;
    char *p = heap_malloc(n);
    return p ? memcpy(p, s, n) : NULL;
}
#endif
