// SPDX-License-Identifier: AGPL-3.0-or-later
// ps4/prx/hook.h on real x86 code: four threads call the function while it is hooked and restored.
#include "../prx/hook.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>

typedef int (*function)(int, const void *);
static function real; // returns a + 7
static hook h;
static int turn, starts, arrivals;
static volatile int stop;

static int on_call(int a, const void *b)
{
    int nobody = 0;
    __atomic_add_fetch(&arrivals, 1, __ATOMIC_SEQ_CST);
    if (__atomic_compare_exchange_n(&turn, &nobody, 1, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        hook_drop(&h);
        starts++;
        __atomic_store_n(&turn, 2, __ATOMIC_SEQ_CST);
    }
    while (__atomic_load_n(&turn, __ATOMIC_SEQ_CST) != 2) usleep(20);
    return real(a, b);
}
static void *caller(void *arg)
{
    long n = 0;
    for (; !stop; n++) assert(real((int)n, arg) == (int)n + 7);
    return (void *)n;
}
int main(void)
{
    // push rbp; mov rbp,rsp; lea eax,[rdi+7]; pop rbp; ret, close to our code
    static const unsigned char code[] = {0x55, 0x48, 0x89, 0xe5, 0x8d, 0x47, 0x07, 0x5d, 0xc3};
    unsigned char *page = mmap((char *)((uintptr_t)main & ~0xfffful) + (64 << 20), 0x4000, PROT_READ | PROT_WRITE | PROT_EXEC,
                               MAP_PRIVATE | MAP_ANON, -1, 0);
    assert(page != MAP_FAILED);
    memcpy(page + 0x100, code, sizeof code);
    real = (function)(void *)(page + 0x100);
    assert(real(1, 0) == 8);
    assert(hook_prepare(&h, page + 0x101, (void *)on_call) == -1);            // not aligned
    assert(hook_prepare(&h, page + 0x100, (char *)page + (3ll << 30)) == -1); // too far
    assert(hook_prepare(&h, page + 0x100, (void *)on_call) == 0);
    pthread_t t[4];
    for (int i = 0; i < 4; i++) pthread_create(&t[i], NULL, caller, NULL);
    for (int round = 0; round < 200; round++) {
        __atomic_store_n(&turn, 0, __ATOMIC_SEQ_CST);
        hook_put(&h);
        while (__atomic_load_n(&turn, __ATOMIC_SEQ_CST) != 2) usleep(10);
        assert(starts == round + 1 && *h.at == h.original);
        usleep(500);
    }
    stop = 1;
    long calls = 0;
    for (int i = 0; i < 4; i++) {
        void *n;
        pthread_join(t[i], &n);
        calls += (long)n;
    }
    assert(memcmp(page + 0x100, code, sizeof code) == 0);
    printf("hook_test: ok, %ld calls, %d reached the hook\n", calls, arrivals);
    return 0;
}
