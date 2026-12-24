// SPDX-License-Identifier: AGPL-3.0-or-later
// ps4/ui/members.c with events like Discord's: the first chunk, the changes, the next chunk, another
// list, and forgetting it once nobody looks any more.
#include "../ui/members.c"
#include <assert.h>

static int64_t now = 1000;
static int pokes;
int64_t tls_now_ms(void) { return now; }
void gateway_poke(void) { pokes++; }
void log_printf(const char *fmt, ...) { (void)fmt; }
int chat_member_color(const char *guild, const cJSON *roles) { (void)guild; return cJSON_GetArraySize(roles) ? 0xff8800 : 0; }
void chat_role_name(const char *guild, const char *role, char *out, size_t cap) { (void)guild; snprintf(out, cap, "VIP %s", role); }

static void event(const char *json)
{
    cJSON *d = cJSON_Parse(json);
    assert(d);
    members_event(d);
    cJSON_Delete(d);
}
static cJSON *seen;
static cJSON *look(int last, long have)
{
    cJSON_Delete(seen);
    char *t = members_json("40", "41", last, have);
    seen = cJSON_Parse(t);
    free(t);
    return seen;
}
static const char *names(void) // "VIP 7:1 ana ben Online:1 | …"
{
    static char out[4000];
    out[0] = 0;
    cJSON *r;
    cJSON_ArrayForEach(r, cJSON_GetObjectItem(seen, "rows"))
        snprintf(out + strlen(out), sizeof out - strlen(out), "%s%s%s ", str(r, "group") ? "[" : "", str(r, "group") ? str(r, "group") : str(r, "name") ? str(r, "name") : "?", str(r, "group") ? "]" : "");
    return out;
}
static void sent(const char *want)
{
    cJSON *o = members_take_subscription();
    char *t = o ? cJSON_PrintUnformatted(cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "subscriptions"), "40"), "channels")) : strdup("-");
    if (strcmp(t, want) != 0) printf("got %s\nexpected %s\n", t, want);
    assert(strcmp(t, want) == 0);
    free(t);
    cJSON_Delete(o);
}
#define M(id, name, more) "{\"member\":{\"user\":{\"id\":\"" id "\",\"username\":\"" name "\"}" more "}}"

int main(void)
{
    sent("-");
    look(0, 0);
    assert(pokes == 1);
    sent("{\"41\":[[0,99]]}");
    sent("-"); // only once
    event("{\"guild_id\":\"99\",\"id\":\"everyone\",\"ops\":[],\"groups\":[{\"id\":\"online\",\"count\":5}]}"); // alt server
    assert(cJSON_GetArraySize(cJSON_GetObjectItem(look(0, 0), "rows")) == 0);
    event("{\"guild_id\":\"40\",\"id\":\"everyone\",\"member_count\":180,\"online_count\":3,\"groups\":[{\"id\":\"7\",\"count\":1},{\"id\":\"online\",\"count\":2},{\"id\":\"offline\",\"count\":175}],"
          "\"ops\":[{\"op\":\"SYNC\",\"range\":[0,99],\"items\":[{\"group\":{\"id\":\"7\",\"count\":1}},"
          M("1", "ana", ",\"nick\":\"Ana M.\",\"roles\":[\"7\"],\"presence\":{\"status\":\"dnd\",\"activities\":[{\"type\":0,\"name\":\"GTA V\"},{\"type\":4,\"name\":\"Custom\",\"state\":\"working\"}]}") ","
          "{\"group\":{\"id\":\"online\",\"count\":2}}," M("2", "ben", ",\"presence\":{\"status\":\"online\",\"activities\":[{\"type\":2,\"name\":\"Spotify\"}]}") "," M("3", "dan", "") ","
          "{\"group\":{\"id\":\"offline\",\"count\":175}}]}]}");
    look(0, 0);
    assert(strncmp(names(), "[VIP 7] Ana M. [Online] ben dan [Offline] ? ? ", 46) == 0 && cJSON_GetArraySize(cJSON_GetObjectItem(seen, "rows")) == 100);
    cJSON *ana = cJSON_GetArrayItem(cJSON_GetObjectItem(seen, "rows"), 1), *ben = cJSON_GetArrayItem(cJSON_GetObjectItem(seen, "rows"), 3);
    assert(strcmp(str(ana, "status"), "dnd") == 0 && strcmp(str(ana, "doing"), "working") == 0 && cJSON_GetObjectItem(ana, "color")->valueint == 0xff8800);
    assert(strcmp(str(ben, "doing"), "Listening to Spotify") == 0 && !cJSON_GetObjectItem(ben, "color"));
    assert(cJSON_GetObjectItem(seen, "count")->valueint == 180 && cJSON_GetObjectItem(seen, "online")->valueint == 3 && cJSON_GetObjectItem(seen, "total")->valueint == 181);
    const long v = cJSON_GetObjectItem(seen, "version")->valueint;
    assert(!cJSON_GetObjectItem(look(0, v), "rows")); // nothing new: only the version

    // ben leaves the list, someone takes the place, Ana changes the nickname
    event("{\"guild_id\":\"40\",\"id\":\"everyone\",\"groups\":[{\"id\":\"7\",\"count\":1},{\"id\":\"online\",\"count\":2},{\"id\":\"offline\",\"count\":175}],\"ops\":["
          "{\"op\":\"DELETE\",\"index\":3},{\"op\":\"INSERT\",\"index\":4,\"item\":" M("5", "eva", "") "},{\"op\":\"UPDATE\",\"index\":1,\"item\":" M("1", "ana", ",\"nick\":\"Ana\"") "}]}");
    look(0, 0);
    assert(strncmp(names(), "[VIP 7] Ana [Online] dan eva [Offline] ? ", 41) == 0);
    event("{\"guild_id\":\"40\",\"id\":\"everyone\",\"ops\":[{\"op\":\"INVALIDATE\",\"range\":[3,4]}]}");
    look(0, 0);
    assert(strncmp(names(), "[VIP 7] Ana [Online] ? ? [Offline] ", 35) == 0);
    // broken indices: ignored
    event("{\"guild_id\":\"40\",\"id\":\"everyone\",\"ops\":[{\"op\":\"INSERT\",\"index\":-1},{\"op\":\"DELETE\",\"index\":99999},{\"op\":\"SYNC\",\"range\":[-5,2000000]},{\"op\":\"UPDATE\"},{\"op\":\"INSERT\",\"index\":999,\"item\":{}}]}");

    pokes = 0;
    look(85, 0); // near the end: the next chunk
    assert(pokes == 1 && cJSON_GetArraySize(cJSON_GetObjectItem(seen, "rows")) == 181);
    sent("{\"41\":[[0,99],[100,199]]}");
    look(180, 0); // the list has only 181 rows
    sent("-");
    members_reset(); // a new session
    sent("{\"41\":[[0,99],[100,199]]}");
    // another channel, with other rights: old events do not mix in, the new SYNC replaces everything
    event("{\"guild_id\":\"40\",\"id\":\"abc\",\"ops\":[{\"op\":\"DELETE\",\"index\":0}]}");
    look(0, 0);
    assert(strncmp(names(), "[VIP 7] Ana", 11) == 0);
    event("{\"guild_id\":\"40\",\"id\":\"abc\",\"groups\":[{\"id\":\"online\",\"count\":1}],\"ops\":[{\"op\":\"SYNC\",\"range\":[0,99],\"items\":[{\"group\":{\"id\":\"online\",\"count\":1}}," M("9", "zoe", "") "]}]}");
    look(0, 0);
    assert(strcmp(names(), "[Online] zoe ") == 0);
    now += FORGET_MS + 1; // the panel was closed
    sent("{}");
    sent("-");
    clear();
    cJSON_Delete(seen);
    puts("member_list_test: ok");
    return 0;
}
