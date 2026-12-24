// SPDX-License-Identifier: AGPL-3.0-or-later
// What the console and the background program use, for Settings, Developer. Nothing is read unless
// that page asks: the console's own numbers cost a walk over all its threads.
#pragma once
#include <stdint.h>
#include <time.h>
#ifdef __cplusplus
extern "C" {
#endif
#define SYSTEM_CORES 8

// {"cpu_temp", "soc_temp" (Celsius), "cores": [percent], "memory", "ram", "vram": {"total", "free"} (MB),
//  "program": {"cpu" (percent of one core), "wakes" (a second), "mb" (at the most), "ours"}}
// What the console does not say is missing.
char *system_json(void);

// What the console is doing, as its system tells its own programs: SYSTEM_WORKING, SYSTEM_SUSPENDING...
// -1: it does not say. The numbers are the PS5's (drakmor/shadowmountplus); the log shows the PS4's.
enum { SYSTEM_TURNING_OFF = 100, SYSTEM_SUSPENDING = 300, SYSTEM_ON_STANDBY = 500, SYSTEM_WORKING = 1000 };
int system_state(void);
#ifndef __ORBIS__
extern _Atomic int system_state_simulated; // the tests on the Mac
#endif

// One entry of sceKernelGetCpuUsage: how long a thread has run.
typedef struct {
    int32_t kind;
    uint32_t id;
    struct timespec user, system;
} system_thread;
typedef struct {
    int64_t at_us, rested_us[SYSTEM_CORES];
} system_before;
// How busy each core was since `before`: what is left of the time in which its idle thread ran.
// Percent, -1 unknown; returns how many are known.
int system_loads(const system_thread *all, int n, const uint32_t idle[SYSTEM_CORES], int64_t at_us, system_before *before, float out[SYSTEM_CORES]);
#ifdef __cplusplus
}
#endif
