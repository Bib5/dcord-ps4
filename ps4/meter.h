// SPDX-License-Identifier: AGPL-3.0-or-later
// What our process uses: one log line a minute. Called often, from a single thread.
#pragma once
#include <stdint.h>
#include <sys/resource.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int64_t at_ms;         // when the interval began
    int64_t cpu_us, wakes; // the totals at that time
} meter;

static inline void meter_read(struct rusage *u, int64_t *cpu_us)
{
    getrusage(RUSAGE_SELF, u);
    *cpu_us = ((int64_t)u->ru_utime.tv_sec + u->ru_stime.tv_sec) * 1000000 + u->ru_utime.tv_usec + u->ru_stime.tv_usec;
}

// 1 when an interval is over: percent is of one core, wakes is wake-ups per second.
static inline int meter_step(meter *m, int64_t now_ms, int64_t every_ms, double *percent, double *wakes, long *peak_kb)
{
    if (m->at_ms && now_ms - m->at_ms < every_ms) return 0;
    struct rusage u;
    int64_t cpu;
    meter_read(&u, &cpu);
    const double seconds = (double)(now_ms - m->at_ms) / 1000.0;
    const int done = m->at_ms != 0;
    if (done) {
        *percent = (double)(cpu - m->cpu_us) / seconds / 10000.0;
        *wakes = (double)(u.ru_nvcsw - m->wakes) / seconds;
        *peak_kb = u.ru_maxrss;
    }
    m->at_ms = now_ms, m->cpu_us = cpu, m->wakes = u.ru_nvcsw;
    return done;
}
#ifdef __cplusplus
}
#endif
