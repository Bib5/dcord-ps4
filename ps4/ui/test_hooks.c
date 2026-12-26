// SPDX-License-Identifier: AGPL-3.0-or-later
// Weak symbols from src/, filled only in dcord's tests. Here they have the normal version: on the Mac
// the linker wants them, and on the PS4 a missing symbol would stop the app at the first call.
#include <pthread.h>
#include <stdint.h>
#include <time.h>

void prefs_test_save_hook(void);
void prefs_test_save_hook(void) {}

int64_t voice_mute_test_now(void);
int64_t voice_mute_test_now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

int voice_test_thread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg);
int voice_test_thread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg)
{
    return pthread_create(t, a, fn, arg);
}

// Go Live's (ps4/prx/share.c); without it nobody asks what the call plays.
__attribute__((weak)) void bc_call_audio(const int16_t *stereo, int frames);
void bc_call_audio(const int16_t *stereo, int frames) { (void)stereo, (void)frames; }
__attribute__((weak)) void bc_call_moved(void);
void bc_call_moved(void) {}
