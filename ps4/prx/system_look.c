// SPDX-License-Identifier: AGPL-3.0-or-later
#include "system_look.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <cJSON.h>

#include "../meter.h"
#include "heap.h"
#include "log.h"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static int64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

int system_loads(const system_thread *all, int n, const uint32_t idle[SYSTEM_CORES], int64_t at_us, system_before *before, float out[SYSTEM_CORES])
{
    const int64_t took = at_us - before->at_us;
    const int first = before->at_us == 0;
    int cores = 0;
    for (int c = 0; c < SYSTEM_CORES; c++) {
        out[c] = -1.0f;
        for (int i = 0; idle[c] && i < n; i++) {
            if (all[i].id != idle[c]) continue;
            const int64_t rested = (all[i].user.tv_sec + all[i].system.tv_sec) * 1000000ll + (all[i].user.tv_nsec + all[i].system.tv_nsec) / 1000;
            if (!first && took > 0) {
                const float load = 100.0f * (1.0f - (float)(rested - before->rested_us[c]) / (float)took);
                out[c] = load < 0.0f ? 0.0f : load > 100.0f ? 100.0f : load;
                cores++;
            }
            before->rested_us[c] = rested;
            break;
        }
    }
    before->at_us = at_us;
    return cores;
}

#ifndef __ORBIS__
_Atomic int system_state_simulated = -1;
int system_state(void) { return system_state_simulated; }
#endif

#ifdef __ORBIS__
#include <ps4/kernel.h>
#include <sys/types.h>
#include <sys/sysctl.h>

// Looked up by name, not linked: on a firmware without one of them the program has to start all the same.
static intptr_t libkernel(const char *name) { return kernel_dynlib_dlsym(-1, 0x2001, name); }

static int (*cpu_temperature)(int *);
static int (*soc_temperature)(int, int *);
static int (*thread_times)(system_thread *, int *);
static int (*thread_name)(uint32_t, char *);
static int (*page_tables)(int, int, int *, int *);

// An event flag of the system: we open it by name and only look, no bit of it changes.
int system_state(void)
{
    static int (*poll_flag)(intptr_t, uint64_t, unsigned, uint64_t *);
    static intptr_t flag;
    static int tried, said;
    enum { ANY_BIT = 2 };
    if (!tried) {
        tried = 1;
        int (*open_flag)(intptr_t *, const char *) = (int (*)(intptr_t *, const char *))libkernel("sceKernelOpenEventFlag");
        poll_flag = (int (*)(intptr_t, uint64_t, unsigned, uint64_t *))libkernel("sceKernelPollEventFlag");
        const int rc = open_flag && poll_flag ? open_flag(&flag, "SceSystemStateMgrInfo") : -1;
        if (rc != 0) LOG("power: the console does not say its state (0x%x)", (unsigned)rc), poll_flag = NULL;
    }
    if (!poll_flag) return -1;
    uint64_t bits = 0;
    const int rc = poll_flag(flag, UINT64_MAX, ANY_BIT, &bits);
    if (rc != 0) {
        if (!said) said = 1, LOG("power: the console's state cannot be read (0x%x)", (unsigned)rc);
        return -1;
    }
    return (int)(bits & 0xffff);
}

static long pages(const char *name)
{
    unsigned value = 0;
    size_t size = sizeof value;
    return sysctlbyname(name, &value, &size, NULL, 0) == 0 && size == sizeof value ? (long)value : -1;
}
static void put_memory(cJSON *o, const char *name, long total_mb, long free_mb)
{
    if (total_mb <= 0 || free_mb < 0 || free_mb > total_mb) return;
    cJSON *m = cJSON_AddObjectToObject(o, name);
    cJSON_AddNumberToObject(m, "total", (double)total_mb);
    cJSON_AddNumberToObject(m, "free", (double)free_mb);
}

static void look_at_console(cJSON *o)
{
    static int looked;
    static uint32_t idle[SYSTEM_CORES];
    static system_before before;
    const int first = !looked;
    if (first) {
        looked = 1;
        cpu_temperature = (int (*)(int *))libkernel("sceKernelGetCpuTemperature");
        soc_temperature = (int (*)(int, int *))libkernel("sceKernelGetSocSensorTemperature");
        thread_times = (int (*)(system_thread *, int *))libkernel("sceKernelGetCpuUsage");
        thread_name = (int (*)(uint32_t, char *))libkernel("sceKernelGetThreadName");
        page_tables = (int (*)(int, int, int *, int *))libkernel("get_page_table_stats");
    }
    int cpu = 0, soc = 0;
    const int cpu_rc = cpu_temperature ? cpu_temperature(&cpu) : -1, soc_rc = soc_temperature ? soc_temperature(0, &soc) : -1;
    if (cpu_rc == 0 && cpu > 0 && cpu < 130) cJSON_AddNumberToObject(o, "cpu_temp", cpu);
    if (soc_rc == 0 && soc > 0 && soc < 130) cJSON_AddNumberToObject(o, "soc_temp", soc);

    enum { MOST = 3072 };
    system_thread *all = thread_times ? malloc(MOST * sizeof *all) : NULL;
    int n = MOST;
    const int times_rc = all ? thread_times(all, &n) : -1;
    if (times_rc == 0 && n > 0 && n <= MOST) {
        for (int i = 0; first && thread_name && i < n; i++) {
            char name[64] = "";
            int core = -1;
            if (thread_name(all[i].id, name) == 0 && sscanf(name, "SceIdleCpu%d", &core) == 1 && core >= 0 && core < SYSTEM_CORES) idle[core] = all[i].id;
        }
        float load[SYSTEM_CORES];
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        if (system_loads(all, n, idle, t.tv_sec * 1000000ll + t.tv_nsec / 1000, &before, load) > 0) {
            cJSON *cores = cJSON_AddArrayToObject(o, "cores");
            for (int c = 0; c < SYSTEM_CORES; c++)
                if (load[c] >= 0.0f) cJSON_AddItemToArray(cores, cJSON_CreateNumber((int)(load[c] * 10.0f) / 10.0));
        }
    }
    free(all);

    // All the memory, when the system says; else what the page tables of the running game's kind say.
    const long size = pages("hw.pagesize"), total = pages("vm.stats.vm.v_page_count"), unused = pages("vm.stats.vm.v_free_count");
    int ram = 0, ram_free = 0, video = 0, video_free = 0;
    const int ram_rc = page_tables ? page_tables(1, 1, &ram, &ram_free) : -1, video_rc = page_tables ? page_tables(1, 2, &video, &video_free) : -1;
    if (size > 0 && total > 0 && unused >= 0) put_memory(o, "memory", total / 1024 * size / 1024, unused / 1024 * size / 1024);
    if (ram_rc == 0) put_memory(o, "ram", ram, ram_free);
    if (video_rc == 0) put_memory(o, "vram", video, video_free);
    if (first)
        LOG("system: cpu %d (%d), soc %d (%d), threads %d (%d), idle %d %d %d %d %d %d %d %d, pages of %ld: %ld free %ld, ram %d free %d (%d), vram %d free %d (%d)",
            cpu, cpu_rc, soc, soc_rc, n, times_rc, idle[0] != 0, idle[1] != 0, idle[2] != 0, idle[3] != 0, idle[4] != 0, idle[5] != 0, idle[6] != 0, idle[7] != 0,
            size, total, unused, ram, ram_free, ram_rc, video, video_free, video_rc);
}
#else
static void look_at_console(cJSON *o) { (void)o; }
#endif

char *system_json(void)
{
    pthread_mutex_lock(&lock);
    cJSON *o = cJSON_CreateObject(), *p;
    look_at_console(o);
    static meter used; // ours, since the last question
    static double percent, wakes;
    static long peak;
    meter_step(&used, now_ms(), 900, &percent, &wakes, &peak);
    const heap_state heap = heap_look();
    p = cJSON_AddObjectToObject(o, "program");
    cJSON_AddNumberToObject(p, "cpu", (int)(percent * 10.0) / 10.0);
    cJSON_AddNumberToObject(p, "wakes", (int)wakes);
    cJSON_AddNumberToObject(p, "mb", (double)(peak / 1024));
    cJSON_AddNumberToObject(p, "ours", (int)((double)heap.held / (1 << 20) * 10.0) / 10.0);
    pthread_mutex_unlock(&lock);
    char *text = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return text;
}
