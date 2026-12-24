// SPDX-License-Identifier: AGPL-3.0-or-later
// ps4/ui/json_trim.c: what stays of a small READY, cut into chunks of every size, and broken input
// (it comes from the network) that must not leave the memory bounds.
#include "json_trim.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *trim(const char *in, size_t n, size_t chunk)
{
    json_trim t;
    json_trim_start(&t);
    char *all = calloc(1, 3 * n + 200);
    size_t w = 0;
    for (size_t at = 0; at < n; at += chunk) {
        const size_t k = n - at < chunk ? n - at : chunk;
        char *part = malloc(k), *out = malloc(JSON_TRIM_ROOM(k)); // exact sizes, for the address sanitizer
        memcpy(part, in + at, k);
        const size_t got = json_trim_feed(&t, out, part, k);
        assert(got <= JSON_TRIM_ROOM(k) && w + got < 3 * n + 200);
        memcpy(all + w, out, got);
        w += got;
        free(part), free(out);
    }
    return all;
}
static void expect(const char *in, const char *want)
{
    for (size_t chunk = 1; chunk <= strlen(in); chunk++) {
        char *got = trim(in, strlen(in), chunk);
        if (strcmp(got, want) != 0) {
            printf("FAIL, chunks of %zu\n  got       %s\n  expected  %s\n", chunk, got, want);
            exit(1);
        }
        free(got);
    }
}

int main(void)
{
    static const char ready[] =
        "{\"t\":\"READY\",\"s\":1,\"op\":0,\"d\":{\"v\":9,\"user\":{\"bio\":\"a \\\"b\\\" }\",\"id\":\"1\",\"flags\":0}, \"experiments\" : [[1,2],{\"a\":[]}],"
        "\"a key that is much longer than any that we ever read, from Discord\":[1],\"esc\\\"aped\":{\"id\":1},"
        "\"guilds\":[{\"id\":\"2\",\"threads\":[{\"id\":\"9\"}],\"properties\":{\"name\":\"x \\\\\",\"features\":[\"Y\"]},\"channels\":[{\"id\":\"3\",\"flags\":1,\"name\":\"a\\\"b\","
        "\"permission_overwrites\":[{\"id\":\"4\",\"type\":0}]},{\"type\" : 2 }],\"roles\":[]},{\"id\":\"5\",\"unavailable\":true}],\"calls\":[],\"session_id\":null}}";
    expect(ready, "{\"t\":\"READY\",\"s\":1,\"op\":0,\"d\":{\"user\":{\"id\":\"1\"},"
                  "\"guilds\":[{\"id\":\"2\",\"properties\":{\"name\":\"x \\\\\"},\"channels\":\"[{\\\"id\\\":\\\"3\\\",\\\"name\\\":\\\"a\\\\\\\"b\\\","
                  "\\\"permission_overwrites\\\":[{\\\"id\\\":\\\"4\\\",\\\"type\\\":0}]},{\\\"type\\\":2 }]\",\"roles\":[]},{\"id\":\"5\",\"unavailable\":true}],\"calls\":[],\"session_id\":null}}");
    // Any other message, and one whose type comes too late to know, stay whole.
    static const char other[] = "{\"t\":\"MESSAGE_CREATE\",\"s\":2,\"op\":0,\"d\":{\"content\":\"} ] \\\" {\",\"x\": [1, 2]}}";
    expect(other, other);
    static const char late[] = "{\"op\":0,\"d\":{\"experiments\":[1]},\"t\":\"READY\"}";
    expect(late, late);
    static const char ack[] = "{\"t\":null,\"s\":null,\"op\":11,\"d\":null}";
    expect(ack, ack);

    srand(7);
    static const char odd[] = "{}[]\",:\\ 1n";
    for (int i = 0; i < 200000; i++) {
        char bad[sizeof ready];
        size_t n = sizeof ready - 1;
        memcpy(bad, ready, sizeof ready);
        for (int k = 1 + rand() % 6; k; k--) bad[25 + (size_t)rand() % (n - 25)] = odd[(size_t)rand() % (sizeof odd - 1)];
        if (i % 3 == 0) n = (size_t)rand() % n + 1;
        free(trim(bad, n, 1 + (size_t)rand() % n));
    }
    puts("json_trim_test: ok");
    return 0;
}
