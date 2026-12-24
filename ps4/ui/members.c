// SPDX-License-Identifier: AGPL-3.0-or-later
#include "members.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chat.h"
#include "gateway.h"
#include "json_num.h"
#include "log.h"
#include "tls.h"

#define CHUNK 100
#define MOST 1000 // rows kept; in a large server the rest are offline
#define FORGET_MS 15000

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char guild_[24], channel_[24]; // which list we want
static int chunks = 1;                // how many chunks we asked for
static int dirty;                     // the subscription has to be sent (again)
static int64_t asked_ms;              // when the app last asked
static cJSON *rows[MOST];             // {"group"} or {"member"}, as they come; NULL = not known yet
static int count;                     // how many rows the list has, as far as we know
static cJSON *groups;                 // how many are in each: the rows themselves only have the group's id
static int members_total, online;
static char list_id[40]; // whose it is: channels with the same rights have the same list
static long version = 1;

static const char *str(const cJSON *o, const char *key) { return cJSON_GetStringValue(cJSON_GetObjectItem(o, key)); }

static void clear(void)
{
    for (int i = 0; i < MOST; i++) cJSON_Delete(rows[i]), rows[i] = NULL;
    count = members_total = online = 0;
    cJSON_Delete(groups), groups = NULL;
    list_id[0] = 0;
    version++;
}

void members_reset(void)
{
    pthread_mutex_lock(&lock);
    dirty = guild_[0] != 0;
    pthread_mutex_unlock(&lock);
}

cJSON *members_take_subscription(void)
{
    cJSON *out = NULL;
    pthread_mutex_lock(&lock);
    const int forget = guild_[0] && tls_now_ms() - asked_ms > FORGET_MS; // nobody looks any more
    if (guild_[0] && (dirty || forget)) {
        out = cJSON_CreateObject();
        cJSON *g = cJSON_AddObjectToObject(cJSON_AddObjectToObject(out, "subscriptions"), guild_), *c;
        cJSON_AddTrueToObject(g, "typing");
        cJSON_AddTrueToObject(g, "activities");
        cJSON_AddTrueToObject(g, "threads");
        c = cJSON_AddObjectToObject(g, "channels");
        if (!forget) {
            // The web client always asks for the first chunk and at most two more, those it shows.
            cJSON *ranges = cJSON_AddArrayToObject(c, channel_);
            for (int i = 0; i < chunks; i++)
                if (i == 0 || i >= chunks - 2) {
                    const int range[2] = {i * CHUNK, i * CHUNK + CHUNK - 1};
                    cJSON_AddItemToArray(ranges, cJSON_CreateIntArray(range, 2));
                }
        } else {
            guild_[0] = channel_[0] = 0;
            clear();
        }
        dirty = 0;
    }
    pthread_mutex_unlock(&lock);
    return out;
}

static void set_row(int at, cJSON *item)
{
    if (at < 0 || at >= MOST) return;
    cJSON_Delete(rows[at]);
    rows[at] = item ? cJSON_Duplicate(item, 1) : NULL;
}

void members_event(cJSON *d)
{
    pthread_mutex_lock(&lock);
    const char *guild = str(d, "guild_id"), *id = str(d, "id");
    if (!guild || strcmp(guild, guild_) != 0) goto done;
    // Of another channel in the server (left from before): only a SYNC from zero changes the list.
    cJSON *ops = cJSON_GetObjectItem(d, "ops"), *op, *g;
    const cJSON *first = cJSON_GetArrayItem(ops, 0);
    if (id && list_id[0] && strcmp(id, list_id) != 0 &&
        (!first || strcmp(str(first, "op") ? str(first, "op") : "", "SYNC") != 0)) goto done;
    if (id && strcmp(id, list_id) != 0) {
        clear();
        snprintf(list_id, sizeof list_id, "%s", id);
    }
    members_total = (int)json_int(d, "member_count", members_total);
    online = (int)json_int(d, "online_count", online);
    cJSON_ArrayForEach(op, ops)
    {
        const char *what = str(op, "op") ? str(op, "op") : "";
        const int at = (int)json_int(op, "index", -1);
        cJSON *range = cJSON_GetObjectItem(op, "range"), *item = cJSON_GetObjectItem(op, "item");
        const int from = (int)json_item_int(cJSON_GetArrayItem(range, 0), -1), to = (int)json_item_int(cJSON_GetArrayItem(range, 1), -1);
        if (strcmp(what, "SYNC") == 0 && cJSON_GetArraySize(range) == 2 && from >= 0) {
            int i = from;
            cJSON_ArrayForEach(g, cJSON_GetObjectItem(op, "items")) set_row(i++, g);
            for (; i <= to && i < MOST; i++) set_row(i, NULL);
        } else if (strcmp(what, "INVALIDATE") == 0 && cJSON_GetArraySize(range) == 2 && from >= 0) {
            for (int i = from; i <= to && i < MOST; i++) set_row(i, NULL);
        } else if (strcmp(what, "UPDATE") == 0) {
            set_row(at, item);
        } else if (strcmp(what, "INSERT") == 0 && at >= 0 && at < MOST) {
            cJSON_Delete(rows[MOST - 1]);
            memmove(rows + at + 1, rows + at, (size_t)(MOST - 1 - at) * sizeof *rows);
            rows[at] = NULL;
            set_row(at, item);
        } else if (strcmp(what, "DELETE") == 0 && at >= 0 && at < MOST) {
            cJSON_Delete(rows[at]);
            memmove(rows + at, rows + at + 1, (size_t)(MOST - 1 - at) * sizeof *rows);
            rows[MOST - 1] = NULL;
        }
    }
    // The length: the groups (with a title each) and their members.
    if (cJSON_IsArray(cJSON_GetObjectItem(d, "groups"))) {
        count = 0;
        cJSON_ArrayForEach(g, cJSON_GetObjectItem(d, "groups")) count += 1 + (int)json_int(g, "count", 0);
        cJSON_Delete(groups);
        groups = cJSON_Duplicate(cJSON_GetObjectItem(d, "groups"), 1);
    }
    version++;
done:
    pthread_mutex_unlock(&lock);
}

// What someone is doing, in short: the status they wrote, otherwise the game.
static void activity(const cJSON *presence, char *out, size_t cap)
{
    static const char *const verbs[] = {"Playing ", "Streaming ", "Listening to ", "Watching ", "", "Competing in "};
    const cJSON *a;
    out[0] = 0;
    cJSON_ArrayForEach(a, cJSON_GetObjectItem(presence, "activities"))
    {
        const int type = (int)json_int(a, "type", 0);
        const char *name = str(a, "name"), *state = str(a, "state");
        if (type == 4 && state && *state) {
            snprintf(out, cap, "%s", state);
            return;
        }
        if (!out[0] && type >= 0 && type <= 5 && type != 4 && name) snprintf(out, cap, "%s%s", verbs[type], name);
    }
}

char *members_json(const char *guild, const char *channel, int last, long have)
{
    int poke = 0;
    pthread_mutex_lock(&lock);
    asked_ms = tls_now_ms();
    if (strcmp(guild, guild_) != 0 || strcmp(channel, channel_) != 0) {
        if (strcmp(guild, guild_) != 0) clear();
        snprintf(guild_, sizeof guild_, "%s", guild);
        snprintf(channel_, sizeof channel_, "%s", channel);
        chunks = 1;
        dirty = poke = 1;
    }
    // Twenty rows before the end of what we know, we ask for the next chunk too.
    const int need = (last + 20) / CHUNK + 1;
    if (need > chunks && chunks * CHUNK < count && chunks * CHUNK < MOST) {
        chunks++;
        dirty = poke = 1;
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "version", (double)version);
    if (have != version) {
        cJSON_AddStringToObject(o, "guild", guild_);
        cJSON_AddStringToObject(o, "channel", channel_);
        cJSON_AddNumberToObject(o, "count", members_total);
        cJSON_AddNumberToObject(o, "online", online);
        cJSON_AddNumberToObject(o, "total", count);
        cJSON *list = cJSON_AddArrayToObject(o, "rows");
        const int known = count < MOST ? count : MOST;
        for (int i = 0; i < known && i < chunks * CHUNK; i++) {
            cJSON *r = cJSON_CreateObject();
            const cJSON *g = cJSON_GetObjectItem(rows[i], "group"), *m = cJSON_GetObjectItem(rows[i], "member");
            if (g) {
                const char *id = str(g, "id") ? str(g, "id") : "";
                char name[64];
                if (strcmp(id, "online") == 0) snprintf(name, sizeof name, "Online");
                else if (strcmp(id, "offline") == 0) snprintf(name, sizeof name, "Offline");
                else chat_role_name(guild_, id, name, sizeof name);
                cJSON_AddStringToObject(r, "group", name);
                const cJSON *said = g;
                cJSON *one;
                cJSON_ArrayForEach(one, groups)
                    if (str(one, "id") && strcmp(str(one, "id"), id) == 0) said = one;
                cJSON_AddNumberToObject(r, "count", (double)json_int(said, "count", 0));
            } else if (m) {
                const cJSON *u = cJSON_GetObjectItem(m, "user"), *p = cJSON_GetObjectItem(m, "presence");
                const char *nick = str(m, "nick"), *name = str(u, "global_name");
                char doing[128];
                activity(p, doing, sizeof doing);
                cJSON_AddStringToObject(r, "id", str(u, "id") ? str(u, "id") : "");
                cJSON_AddStringToObject(r, "name", nick && *nick ? nick : name && *name ? name : str(u, "username") ? str(u, "username") : "");
                cJSON_AddStringToObject(r, "avatar", str(u, "avatar") ? str(u, "avatar") : "");
                cJSON_AddStringToObject(r, "status", str(p, "status") ? str(p, "status") : "offline");
                if (doing[0]) cJSON_AddStringToObject(r, "doing", doing);
                if (cJSON_IsTrue(cJSON_GetObjectItem(u, "bot"))) cJSON_AddTrueToObject(r, "bot");
                const int color = chat_member_color(guild_, cJSON_GetObjectItem(m, "roles"));
                if (color) cJSON_AddNumberToObject(r, "color", color);
            }
            cJSON_AddItemToArray(list, r); // {} while the row has not come yet
        }
    }
    pthread_mutex_unlock(&lock);
    if (poke) gateway_poke();
    char *text = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return text;
}
