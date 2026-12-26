// SPDX-License-Identifier: AGPL-3.0-or-later
// What the compiler calls around a static inside a function ("static T x = …"), instead of OpenOrbis' libc++.
// That one asks for the thread's number with syscall(), which OpenOrbis leaves empty: every thread is -1. When two
// threads met at the same static, it took the second for the first and ended the program ("__cxa_guard_acquire
// detected recursive initialization", signal 6). Here the second one waits, as the language says.
// check_libs.py refuses a program that still has the other.
#include <pthread.h>
#include <stdint.h>

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;

// The first byte says "ready" and is all the compiler looks at; the second, ours, that a thread is at it.
static void done(uint8_t *guard, uint8_t ready) {
    pthread_mutex_lock(&lock);
    guard[1] = 0;
    __atomic_store_n(guard, ready, __ATOMIC_RELEASE);
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
}
extern "C" int __cxa_guard_acquire(uint8_t *guard) {
    if (__atomic_load_n(guard, __ATOMIC_ACQUIRE)) return 0;
    pthread_mutex_lock(&lock);
    while (guard[1]) pthread_cond_wait(&changed, &lock);
    const int mine = !guard[0];
    if (mine) guard[1] = 1;
    pthread_mutex_unlock(&lock);
    return mine;
}
extern "C" void __cxa_guard_release(uint8_t *guard) { done(guard, 1); }
extern "C" void __cxa_guard_abort(uint8_t *guard) { done(guard, 0); } // its constructor threw: the next one tries again
