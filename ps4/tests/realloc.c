// SPDX-License-Identifier: AGPL-3.0-or-later
// ps4/ui/realloc.c on top of the PS4 app's own allocator: OpenOrbis' malloc.lo, the very code that goes into the
// package, through Rosetta (the Makefile links it to run at a fixed place). Threads take, grow, shrink and give back
// blocks of every size and look that nobody else wrote in them. LIBRARY=1 uses the library's own realloc: it crashes.
//   realloc_test <malloc.elf>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

enum { PAGE = 16384 }; // the console's
static void *(*ps4_new)(size_t), *(*ps4_zero)(size_t, size_t), *(*ps4_again)(void *, size_t);
static void (*ps4_free)(void *);
static size_t (*ps4_size)(void *);
void *__wrap_realloc(void *p, size_t n);
// what realloc.c calls (-Dmalloc=… in the Makefile)
void *console_malloc(size_t n) { return ps4_new(n); }
void console_free(void *p) { ps4_free(p); }
size_t console_size(void *p) { return ps4_size(p); }

// the system under the allocator: whole pages, at whole addresses, and no mremap
static void *map(void *a, size_t n, int prot, int flags, int fd, off_t o)
{
    (void)a, (void)flags, (void)fd, (void)o;
    n = (n + PAGE - 1) & ~(size_t)(PAGE - 1);
    char *const at = mmap(NULL, n + PAGE, prot, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (at == MAP_FAILED) return at;
    char *const good = (char *)(((uintptr_t)at + PAGE - 1) & ~(uintptr_t)(PAGE - 1));
    if (good != at) munmap(at, (size_t)(good - at));
    munmap(good + n, (size_t)(at + PAGE - good));
    return good;
}
static int unmap(void *a, size_t n) { return munmap(a, (n + PAGE - 1) & ~(size_t)(PAGE - 1)); }
static int advise(void) { return 0; }
static void *no_mremap(void) { return errno = ENOSYS, MAP_FAILED; }

static void *symbol(const unsigned char *b, const char *name)
{
    const uint64_t sections = *(const uint64_t *)(b + 40);
    for (int i = 0; i < *(const uint16_t *)(b + 60); i++) {
        const unsigned char *s = b + sections + 64 * i;
        if (*(const uint32_t *)(s + 4) != 2) continue; // the symbol table
        const unsigned char *text = b + *(const uint64_t *)(b + sections + 64 * *(const uint32_t *)(s + 40) + 24);
        for (uint64_t at = 0; at < *(const uint64_t *)(s + 32); at += 24) {
            const unsigned char *y = b + *(const uint64_t *)(s + 24) + at;
            if (strcmp((const char *)text + *(const uint32_t *)y, name) == 0 && *(const uint64_t *)(y + 8)) return (void *)*(const uint64_t *)(y + 8);
        }
    }
    printf("no %s\n", name), exit(1);
}

static int library;
static _Atomic long done;
static _Atomic int wrong;
static void *work(void *who)
{
    unsigned seed = (unsigned)(uintptr_t)who * 7919;
    struct { unsigned char *p, mark; size_t n; } own[64] = {{0}};
    for (int turn = 0; turn < 300000 && !wrong; turn++, done++) {
        const int k = rand_r(&seed) % 64, kind = rand_r(&seed) % 100;
        const size_t n = 1 + (size_t)rand_r(&seed) % (kind < 70 ? 600 : kind < 95 ? 20000 : 400000);
        unsigned char *p = own[k].p;
        const size_t old = own[k].n;
        if (p && (p[0] != own[k].mark || p[old / 2] != own[k].mark || p[old - 1] != own[k].mark)) wrong++;
        if (p && rand_r(&seed) % 3) {
            ps4_free(p), own[k].p = NULL;
            continue;
        }
        if (p) {
            p = library ? ps4_again(p, n) : __wrap_realloc(p, n);
            if (p[0] != own[k].mark || (n >= old && (p[old - 1] != own[k].mark || p[old / 2] != own[k].mark))) wrong++;
        } else if (rand_r(&seed) % 5 == 0) {
            p = ps4_zero(1, n);
            for (size_t i = 0; i < n; i += 61) wrong += p[i] != 0;
        } else {
            p = ps4_new(n);
        }
        own[k].p = p, own[k].n = n, own[k].mark = (unsigned char)rand_r(&seed);
        p[0] = p[n / 2] = p[n - 1] = own[k].mark;
    }
    return NULL;
}

int main(int argc, char **argv)
{
    static unsigned char b[1 << 20];
    FILE *f = argc > 1 ? fopen(argv[1], "rb") : NULL;
    if (!f || fread(b, 1, sizeof b, f) < 1000) return puts("no allocator"), 1;
    fclose(f);
    enum { ROOM = 0x20000 };
    if (mmap((void *)0x300000000, ROOM, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) == MAP_FAILED) return perror("mmap"), 1;
    const unsigned char *head = b + *(uint64_t *)(b + 32);
    const int parts = *(uint16_t *)(b + 56);
    for (int i = 0; i < parts; i++)
        if (*(uint32_t *)(head + 56 * i) == 1) memcpy((void *)*(uint64_t *)(head + 56 * i + 16), b + *(uint64_t *)(head + 56 * i + 8), *(uint64_t *)(head + 56 * i + 32));
    void **const outside = symbol(b, "outside");
    outside[0] = __error, outside[1] = map, outside[2] = unmap, outside[3] = advise, outside[4] = no_mremap;
    for (int i = 0; i < parts; i++)
        if (*(uint32_t *)(head + 56 * i) == 1 && *(uint32_t *)(head + 56 * i + 4) & 1) {
            const uint64_t at = *(uint64_t *)(head + 56 * i + 16), from = at & ~0xfffull;
            mprotect((void *)from, (at - from + *(uint64_t *)(head + 56 * i + 40) + 0xfff) & ~0xfffull, PROT_READ | PROT_EXEC);
        }
    ps4_new = symbol(b, "malloc"), ps4_zero = symbol(b, "calloc"), ps4_again = symbol(b, "realloc");
    ps4_free = symbol(b, "free"), ps4_size = symbol(b, "malloc_usable_size");
    library = getenv("LIBRARY") != NULL;

    // As cJSON does with a big account's list: written into 512 KB, then cut to its length.
    unsigned char *list = ps4_new(512 << 10), *after[40];
    memset(list, 7, 300 << 10);
    list = library ? ps4_again(list, (300 << 10) + 1) : __wrap_realloc(list, (300 << 10) + 1);
    list = library ? ps4_again(list, 20000) : __wrap_realloc(list, 20000);
    for (int i = 0; i < 40; i++) after[i] = ps4_new(5000), memset(after[i], i, 5000);
    for (int i = 0; i < 20000; i++) wrong += list[i] != 7;
    for (int i = 0; i < 40; i++) wrong += after[i][4999] != i, ps4_free(after[i]);

    pthread_t t[6];
    for (long i = 0; i < 6; i++) pthread_create(&t[i], NULL, work, (void *)(i + 1));
    for (int i = 0; i < 6; i++) pthread_join(t[i], NULL);
    printf("%s the PS4's allocator with our realloc: %ld steps on 6 threads, %d wrong\n", wrong ? "FAIL" : "OK  ", (long)done, (int)wrong);
    return wrong != 0;
}
