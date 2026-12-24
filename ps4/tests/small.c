// SPDX-License-Identifier: AGPL-3.0-or-later
// Three small parts of the core: the volume of each person (after a restart too), the name of the
// running game, read from param.sfo as on the console, and that game in Discord's list.
#include <assert.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../../src/playing.c"
#include "../ui/volumes.c"
#include "../prx/system_look.h"

void log_printf(const char *fmt, ...) { (void)fmt; }
http_response http_get(const char *h, const char *p) { (void)h, (void)p; return (http_response){.status = -1}; }
http_response http_request(const char *m, const char *p, const char *b, const char *t) { (void)m, (void)p, (void)b, (void)t; return (http_response){.status = -1}; }
int http_get_url(const char *u, int (*a)(const char *), unsigned long long l, http_sink s, void *c) { (void)u, (void)a, (void)l, (void)s, (void)c; return -1; }

// The game's id in a list that arrives in pieces of this size; "" when it is not there.
static const char *found(const char *list, const char *name, size_t piece)
{
    static playing_catalog c;
    memset(&c, 0, sizeof c);
    c.name = name;
    const size_t len = strlen(list);
    for (size_t at = 0; at < len && playing_catalog_feed(&c, list + at, len - at < piece ? len - at : piece); at += piece)
        ;
    return c.id;
}

// How busy the cores are, from the time in which their idle threads ran.
static void loads(void)
{
    system_thread all[3] = {{0, 11, {1, 0}, {0, 500000000}}, {0, 99, {5, 0}, {0, 0}}, {0, 12, {2, 0}, {0, 0}}};
    const uint32_t idle[SYSTEM_CORES] = {11, 12};
    system_before before = {0};
    float out[SYSTEM_CORES];
    assert(system_loads(all, 3, idle, 1000000, &before, out) == 0 && out[0] < 0); // nothing to compare with yet
    all[0].user.tv_nsec = 750000000, all[2].system.tv_sec = 1;  // of one second: 0.75 at rest, then all of it
    assert(system_loads(all, 3, idle, 2000000, &before, out) == 2 && out[0] > 24.9f && out[0] < 25.1f && out[1] < 0.1f && out[2] < 0);
    assert(system_loads(all, 3, idle, 3000000, &before, out) == 2 && out[0] > 99.9f && out[1] > 99.9f); // no rest at all
}

int main(void)
{
    loads();
    char root[] = "/tmp/small-test-XXXXXX", file[300], user[24];
    assert(mkdtemp(root));
    volumes_start(root);
    assert(volumes_get("7") == 100);
    volumes_set("7", 130), volumes_set("8", 0), volumes_set("9", 999), volumes_set("10", -5);
    assert(volumes_get("7") == 130 && volumes_get("8") == 0 && volumes_get("9") == VOLUME_MAX && volumes_get("10") == 0);
    volumes_set("8", 100); // as at the start: no longer remembered
    count = 0;
    volumes_start(root);
    assert(count == 3 && volumes_get("7") == 130 && volumes_get("8") == 100);
    cJSON *j = volumes_json();
    assert(cJSON_GetArraySize(j) == 3 && cJSON_GetObjectItem(j, "7")->valueint == 130);
    cJSON_Delete(j);
    for (int i = 0; i < 300; i++) snprintf(user, sizeof user, "%d", 1000 + i), volumes_set(user, 50);
    assert(count == PEOPLE && volumes_get("1299") == 50 && volumes_get("1000") == 100);

    // param.sfo with two keys: APP_VER and TITLE.
    static const char keys[] = "APP_VER\0TITLE", title[] = "Grand Theft Auto V";
    unsigned char sfo[200] = {0, 'P', 'S', 'F', 1, 1};
    const uint32_t head[3] = {52, 68, 2}, first[4] = {0 | 0x0204 << 16, 6, 8, 0}, second[4] = {8 | 0x0204 << 16, sizeof title, 128, 8};
    memcpy(sfo + 8, head, 12), memcpy(sfo + 20, first, 16), memcpy(sfo + 36, second, 16);
    memcpy(sfo + 52, keys, sizeof keys), memcpy(sfo + 68, "01.00", 6), memcpy(sfo + 76, title, sizeof title);
    snprintf(file, sizeof file, "%s/CUSA00419", root), mkdir(file, 0700);
    snprintf(file, sizeof file, "%s/CUSA00419/param.sfo", root);
    FILE *f = fopen(file, "wb");
    assert(f && fwrite(sfo, 1, sizeof sfo, f) == sizeof sfo && fclose(f) == 0);
    char open[16], name[128];
    playing_now(open, name, sizeof name);
    assert(!open[0] && !name[0]);
    playing_set("CUSA00419", root);
    playing_now(open, name, sizeof name);
    assert(strcmp(open, "CUSA00419") == 0 && strcmp(name, title) == 0);
    playing_set("CUSA99999", root); // no file: nothing is better than a code
    playing_now(open, name, sizeof name);
    assert(!name[0]);
    playing_set("", root);
    playing_now(open, name, sizeof name);
    assert(!open[0] && !name[0]);

#define ICON ",\"icon_hash\":\"0123456789abcdef0123456789abcdef\"}"
    static const char list[] = " [{\"id\":\"1\",\"name\":\"Overwatch\",\"aliases\":[\"a \\\"quoted\\\" {name\"]" ICON
                               ",{\"id\":\"2\",\"name\":\"Call of Duty\\u00ae: Ghosts\"" ICON ",{\"id\":\"3\",\"name\":\"Minecraft Dungeons\"" ICON
                               ",{\"id\":\"4\",\"name\":\"GTA 5\",\"aliases\":[\"x\",\"GRAND THEFT AUTO V\"],\"executables\":[{\"name\":\"}]\\\\\"}]" ICON
                               ",{\"id\":\"5\",\"name\":\"\xe5\xa1\x8a\xe9\xad\x82\"" ICON ",{\"id\":\"6\",\"name\":\"No picture\",\"icon_hash\":null}"
                               ",{\"id\":\"7\",\"name\":\"1943\"" ICON "] {\"id\":\"8\",\"name\":\"After the end\"" ICON;
    for (size_t piece = 1; piece < sizeof list; piece++) {
        assert(strcmp(found(list, "overwatch", piece), "1") == 0);
        assert(strcmp(found(list, "Call of Duty\xc2\xae: Ghosts", piece), "2") == 0 && strcmp(found(list, "Call of Duty: Ghosts", piece), "2") == 0);
        assert(strcmp(found(list, title, piece), "4") == 0 && strcmp(found(list, "1943", piece), "7") == 0);
        assert(strcmp(found(list, "\xe5\xa1\x8a\xe9\xad\x82", piece), "5") == 0); // no plain letters: every game is read
        assert(!found(list, "Minecraft", piece)[0] && !found(list, "No picture", piece)[0] && !found(list, "After the end", piece)[0]);
    }
    assert(!found("<html>[{\"id\":\"1\",\"name\":\"Overwatch\"" ICON "]", "Overwatch", 4096)[0]); // an error page
    char *big = malloc(140000);
    assert(big);
    const int start = sprintf(big, "[{\"id\":\"1\",\"name\":\"Overwatch\",\"x\":\"");
    memset(big + start, 'x', 70000);
    strcpy(big + start + 70000, "\"" ICON ",{\"id\":\"2\",\"name\":\"Overwatch\"" ICON "]"); // the first is too long: skipped
    for (size_t piece = 1000; piece < 80000; piece += 7777)
        assert(strcmp(found(big, "Overwatch", piece), "2") == 0);
    free(big);
    // What Discord is told while a game runs: the name in bold, the two lines under it, the cover and the
    // time. Nothing at all when no game is open.
    assert(playing_activity("", "mp:external/x", 1000) == NULL);
    playing_set_firmware("14.02");
    cJSON *a = playing_activity(title, "mp:external/abc/photo.png", 1700000000000);
    char *said = cJSON_PrintUnformatted(a);
    const char *want = "{\"type\":0,\"name\":\"Grand Theft Auto V\",\"details\":\"Playing on PlayStation 4\",\"state\":\"Firmware 14.02\","
                       "\"timestamps\":{\"start\":1700000000000},\"application_id\":\"" PLAYING_APP_ID "\","
                       "\"assets\":{\"large_image\":\"mp:external/abc/photo.png\",\"large_text\":\"Grand Theft Auto V\"}}";
    if (strcmp(said, want) != 0)
        return printf("FAIL the status is\n  %s\nand it should be\n  %s\n", said, want), 1;
    free(said), cJSON_Delete(a);
    playing_set_firmware(""); // another console: the line is left out rather than guessed
    a = playing_activity(title, "", 0);
    said = cJSON_PrintUnformatted(a);
    const char *bare = "{\"type\":0,\"name\":\"Grand Theft Auto V\",\"details\":\"Playing on PlayStation 4\",\"application_id\":\"" PLAYING_APP_ID "\"}";
    if (strcmp(said, bare) != 0)
        return printf("FAIL without a firmware or a cover the status is\n  %s\nand it should be\n  %s\n", said, bare), 1;
    free(said), cJSON_Delete(a);

    snprintf(file, sizeof file, "rm -r '%s'", root);
    puts(system(file) == 0 ? "small_test: ok" : "small_test: the folder was left behind");
    return 0;
}
