// SPDX-License-Identifier: AGPL-3.0-or-later
// A minimal log for the PS4 port: a file (read over FTP) and, on the console, klog.
#include "log.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifdef __ORBIS__
#include <ps4/klog.h>
#endif

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static FILE *file;
static int timed;
static struct timespec began;

// With times (any text), each line starts with the ms since the start.
int log_init(const char *path, const char *times)
{
    timed = times != NULL;
    clock_gettime(CLOCK_MONOTONIC, &began);
    file = fopen(path, "w");
    return file ? 0 : -1;
}

void log_close(void)
{
    pthread_mutex_lock(&lock);
    if (file) fclose(file);
    file = NULL;
    pthread_mutex_unlock(&lock);
}

void log_printf(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    pthread_mutex_lock(&lock);
    if (file) {
        if (timed) {
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            fprintf(file, "[%7ld] ", (long)(now.tv_sec - began.tv_sec) * 1000 + (now.tv_nsec - began.tv_nsec) / 1000000);
        }
        fprintf(file, "%s\n", line);
        fflush(file);
        // The background program can run for days. shortcut: at 2 MB it starts over and what was
        // there is lost; use two files if that part is ever missed.
        if (timed && ftell(file) > 2 << 20 && ftruncate(fileno(file), 0) == 0) {
            rewind(file);
            fprintf(file, "(log resumed)\n");
        }
    }
    pthread_mutex_unlock(&lock);
#ifdef __ORBIS__
    // Klog is a 115200 baud serial line and the writer waits: one line held up the voice thread
    // for ~13 ms. Only the start and the moves into a game go there: only they can hang the console.
    if (!file || !timed || !strncmp(line, "START", 5) || !strncmp(line, "END", 3) ||
        (!strncmp(line, "game:", 5) && strncmp(line, "game: 5 s", 9)))
        klog_printf("[ps4-discord] %s\n", line);
#else
    printf("%s\n", line);
#endif
}
