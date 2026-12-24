// SPDX-License-Identifier: AGPL-3.0-or-later
#include "volumes.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

#include "log.h"

#define PEOPLE 128 // the oldest one makes room
static struct { char user[24]; int percent; } people[PEOPLE];
static int count;
static char path[256];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static int find(const char *user)
{
    for (int i = 0; i < count; i++)
        if (strcmp(people[i].user, user) == 0) return i;
    return -1;
}

static void put(const char *user, int percent)
{
    const int at = find(user);
    if (at >= 0) memmove(&people[at], &people[at + 1], (size_t)(--count - at) * sizeof *people);
    if (percent == 100) return;
    if (count == PEOPLE) memmove(people, people + 1, (size_t)--count * sizeof *people);
    snprintf(people[count].user, sizeof people[count].user, "%s", user);
    people[count++].percent = percent < 0 ? 0 : percent > VOLUME_MAX ? VOLUME_MAX : percent;
}

void volumes_start(const char *folder)
{
    char user[24];
    int percent;
    snprintf(path, sizeof path, "%s/volume.txt", folder);
    FILE *f = fopen(path, "r");
    pthread_mutex_lock(&lock);
    while (f && fscanf(f, "%23s %d", user, &percent) == 2) put(user, percent);
    pthread_mutex_unlock(&lock);
    if (f) fclose(f);
}

void volumes_set(const char *user, int percent)
{
    pthread_mutex_lock(&lock);
    put(user, percent);
    FILE *f = path[0] ? fopen(path, "w") : NULL;
    for (int i = 0; f && i < count; i++) fprintf(f, "%s %d\n", people[i].user, people[i].percent);
    if (path[0] && (!f || fclose(f) != 0)) LOG("volumes: cannot write them");
    pthread_mutex_unlock(&lock);
}

int volumes_get(const char *user)
{
    pthread_mutex_lock(&lock);
    const int at = find(user), percent = at < 0 ? 100 : people[at].percent;
    pthread_mutex_unlock(&lock);
    return percent;
}

cJSON *volumes_json(void)
{
    cJSON *o = cJSON_CreateObject();
    pthread_mutex_lock(&lock);
    for (int i = 0; i < count; i++) cJSON_AddNumberToObject(o, people[i].user, people[i].percent);
    pthread_mutex_unlock(&lock);
    return o;
}
