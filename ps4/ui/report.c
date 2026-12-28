// SPDX-License-Identifier: AGPL-3.0-or-later
#include "report.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <cJSON.h>

#include "app_core.h"
#include "dcord_test.h"
#include "files.h"
#include "http.h"
#include "leaving.h"
#include "log.h"
#include "prefs.h"
#include "tls.h"
#include "voice.h"

#ifndef DCORD_VERSION
#define DCORD_VERSION "development"
#endif

const char *report_url = DCORD_REPORT_URL;
void (*report_console)(char *out, size_t cap);

// ---- which lines may go
// A kind of line is on this list only after a look at everything the programs write that begins like that. Not here, on
// purpose: names of games and people, invites, files, what Discord said in words, users of the console.
static const char *const kKinds[] = {
    "START", "END", "step:", "first screen", "network:", "video:", "use:", "use by thread", "system:", "power:", "game:", "encoder:", "share:", "sound:",
    "stream: viewers", "stream: sent", "stream: frame", "stream: session", "stream: ready", "stream: media", "stream: DAVE", "stream: connection", "stream: op", "stream:  ",
    "watch: 5 s", "watch: picture", "watch: session", "watch: DAVE", "watch: ended", "watch: done", "watch: Discord closed",
    "voice audio:", "voice mic:", "voice relay: playback", "voice relay: connected", "voice relay: disconnected",
    "voice: session up", "voice: DAVE", "voice: connection ended", "voice: op", "call, output", "microphone:", "account", "core link:", "core:", "tls:",
    "gateway: HELLO", "gateway: READY,", "gateway: RESUMED", "gateway: identify", "gateway: connection ended", "gateway: suspended", "gateway: bad json", "gateway: server asked", "gateway: invalid session",
    "emoji:", "sounds:", "on screen:", "the screen is", "[HUI] voice link", "[HUI] audio", "[CLIENT] the core's first answer", "[CLIENT] core not answering", "(log resumed)",
};

static int digit(char c) { return c >= '0' && c <= '9'; }
static int word(char c) { return digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-' || c == '+' || c == '=' || c == '/' || c == '.'; }

// Four numbers with dots between them: how long, or 0.
static size_t address(const char *s)
{
    size_t n = 0;
    for (int part = 0; part < 4; part++) {
        size_t k = 0;
        while (digit(s[n + k])) k++;
        if (k < 1 || k > 3) return 0;
        n += k;
        if (part < 3 && s[n++] != '.') return 0;
    }
    return s[n] == '.' || digit(s[n]) ? 0 : n;
}

int report_line(char *line, int ours)
{
    line[strcspn(line, "\r\n")] = 0;
    for (const char *p = line; *p; p++)
        if (*p < ' ' || *p > '~') return 0; // our own words are plain; a name may not be
    if (!*line) return 0;
    const char *what = line;
    if (*what == '[' && strspn(what + 1, " 0123456789") == strcspn(what + 1, "]")) { // "[  1234] "
        what += strcspn(what, "]") + 1;
        what += strspn(what, " ");
    }
    int allowed = ours || (digit(*what) && strstr(what, " frames: draw"));
    for (size_t i = 0; !allowed && i < sizeof kKinds / sizeof *kKinds; i++) allowed = strncmp(what, kKinds[i], strlen(kKinds[i])) == 0;
    if (!allowed) return 0;
    // Whatever the line is about: no number as long as those of Discord, no address, no key.
    char *to = line;
    for (const char *p = line; *p;) {
        const int begins = p == line || !word(p[-1]);
        size_t n = 0, digits = 0, letters = 0;
        if (begins) {
            while (word(p[n])) digits += (size_t)digit(p[n]), letters += (size_t)!digit(p[n]), n++;
            const size_t ip = address(p);
            if (strncmp(p + n, "://", 3) == 0 || ip || (n >= 32 && digits && letters)) {
                if (!ip) n = strcspn(p, " ,;)'\"");
                *to++ = '#', p += ip && p[ip] == ':' ? ip : n;
                continue;
            }
        }
        n = 0;
        while (digit(p[n])) n++;
        if (n >= 15) {
            *to++ = '#', p += n;
            continue;
        }
        if (!n) n = 1;
        memmove(to, p, n), to += n, p += n;
    }
    *to = 0;
    return 1;
}

// ---- the logs
static const struct { const char *name; int ours; } kLogs[REPORT_LOGS] = {
    {"ps4-discord" DCORD_SPACE "-app.txt", 0}, {"ps4-discord" DCORD_SPACE "-app-before.txt", 0},
#ifndef DCORD_TEST // the one inside another app shares everything with the first app
    {"ps4-discord-inside-app.txt", 0}, {"ps4-discord-inside-app-before.txt", 0},
#endif
    {"ps4-discord" DCORD_SPACE "-background.txt", 0}, {"ps4-discord" DCORD_SPACE "-background-before.txt", 0},
    {"ps4-discord" DCORD_SPACE "-inject-prx.txt", 1}, {"ps4-discord" DCORD_SPACE "-mic.txt", 1}, {"ps4-discord" DCORD_SPACE "-crashed.txt", 1},
#ifndef DCORD_TEST
    {"orbita-frames.txt", 1}, {"orbita-crash.txt", 1},
#endif
};
enum { FIRST = 160, LAST = 700, LINE = 512 }; // of a long log: how it began and how it ended

// A crash is written down with all that the processor held, which can be a piece of anything. Only the places in the
// program stay: "main at" says where it is, and a value near it is a place.
static int crash_line(char *line, size_t cap, unsigned long long *base) // base: where main is
{
    char *at = strstr(line, "main at ");
    if (strncmp(line, "signal ", 7) == 0 && at) return *base = strtoull(at + 8, NULL, 16), 1;
    at = strstr(line, ": ");
    const unsigned long long v = at ? strtoull(at + 2, NULL, 16) : 0, from = *base > 0x2000000 ? *base - 0x2000000 : 0;
    if (!*base || v <= 0x10000 || v < from || v >= *base + 0x4000000) return 0;
    snprintf(at + 2, cap - (size_t)(at + 2 - line), "%llx\n", v); // shorter: without its zeros
    return 1;
}

int report_write(FILE *out, const char *root, unsigned long long seen[REPORT_LOGS])
{
    char console[80] = "not known", path[300], line[LINE];
    if (report_console) report_console(console, sizeof console);
    fprintf(out, "Dcord PS4 report 1\nversion: " DCORD_VERSION "%s%s%s\nconsole: %s\n", *files_program ? " (" : "", files_program, *files_program ? ")" : "", console);
    int total = 0;
    for (int i = 0; i < REPORT_LOGS && kLogs[i].name; i++) {
        snprintf(path, sizeof path, "%s/%s", root, kLogs[i].name);
        FILE *in = fopen(path, "r");
        if (!in) continue;
        const int crash = strstr(kLogs[i].name, "-crash.txt") != NULL;
        unsigned long long mark = 14695981039346656037ull, base = 0; // FNV-1a
        int lines = 0, from = 0;
        for (int writing = 0; writing < 2; writing++) {
            int n = 0;
            base = 0;
            rewind(in);
            while (fgets(line, sizeof line, in)) {
                if (!writing)
                    for (const char *p = line; *p; p++) mark = (mark ^ (unsigned char)*p) * 1099511628211ull;
                if (!strchr(line, '\n')) { // a longer one is not one of ours
                    int c;
                    while ((c = fgetc(in)) != EOF && c != '\n') {}
                    if (c == EOF && !*line) break;
                    if (strlen(line) == sizeof line - 1) continue;
                }
                if ((crash && !crash_line(line, sizeof line, &base)) || !report_line(line, kLogs[i].ours)) continue;
                n++;
                if (writing && (n <= FIRST || n > from)) fprintf(out, "%s\n", line);
                if (writing && n == FIRST && from > FIRST) fprintf(out, "(%d lines left out)\n", from - FIRST);
            }
            if (writing) break;
            lines = n, from = lines > FIRST + LAST ? lines - LAST : 0;
            if (!lines || (seen && seen[i] == mark)) break;
            if (seen) seen[i] = mark;
            fprintf(out, "== %s\n", kLogs[i].name);
            total += lines;
        }
        fclose(in);
    }
    return total;
}

// ---- once a day
#ifndef REPORT_MS
#define REPORT_MS 2000 // how often it looks
#define SETTLE_MS 180000 // after the start: then the log says how it went
#define AGAIN_MS 3600000 // after it could not be sent
#endif
enum { DAY = 20 * 3600, SOON = 600 };
enum { OFF, WAITING, SENDING, SENT, FAILED };
static const char *const kStates[] = {"off", "waiting", "sending", "sent", "failed"};
static _Atomic int state;
static _Atomic long long sent_at;
static _Atomic int sent_kb, answered;
static char logs[200], state_path[300];
static void (*as_app)(int);

static void load(unsigned long long seen[REPORT_LOGS])
{
    long long at = 0;
    int kb = 0;
    as_app(1);
    FILE *f = fopen(state_path, "r");
    as_app(0);
    if (!f) return;
    if (fscanf(f, "%lld %d", &at, &kb) == 2)
        for (int i = 0; i < REPORT_LOGS && fscanf(f, "%llx", &seen[i]) == 1; i++) {}
    fclose(f);
    if (at > 0 && at <= (long long)time(NULL)) sent_at = at, sent_kb = kb; // the console's clock can have been put back
}
static void save(const unsigned long long seen[REPORT_LOGS])
{
    as_app(1);
    FILE *f = fopen(state_path, "w");
    as_app(0);
    if (!f) return;
    fprintf(f, "%lld %d", (long long)sent_at, (int)sent_kb);
    for (int i = 0; i < REPORT_LOGS; i++) fprintf(f, " %llx", seen[i]);
    fprintf(f, "\n");
    fclose(f);
}

static int still_on(void *unused, long long sent)
{
    (void)unused, (void)sent;
    return prefs_get("send_logs") && !core_leaving && !app_core_closing();
}
// 1 when they arrived, 0 when not. Nothing new to say counts as arrived.
static int send_logs(unsigned long long seen[REPORT_LOGS])
{
    char path[300];
    unsigned long long now[REPORT_LOGS];
    memcpy(now, seen, sizeof now);
    snprintf(path, sizeof path, "%s/ps4-discord" DCORD_SPACE "-report.txt", logs);
    FILE *f = fopen(path, "w+");
    if (!f) return LOG("report: the file cannot be made"), 0;
    fchmod(fileno(f), 0666); // the app and the background program are not the same user
    const int lines = report_write(f, logs, now);
    const long size = fflush(f) == 0 ? ftell(f) : -1;
    int ok = lines == 0;
    if (lines > 0 && size > 0 && lseek(fileno(f), 0, SEEK_SET) == 0) {
        answered = http_put_file(report_url, "text/plain; charset=us-ascii", fileno(f), size, still_on, NULL);
        ok = answered >= 200 && answered < 300;
        LOG("report: %d lines, %ld KB: HTTP %d", lines, size / 1024, (int)answered);
    }
    fclose(f);
    if (!ok) return 0;
    if (lines > 0) sent_kb = (int)((size + 1023) / 1024);
    sent_at = (long long)time(NULL);
    memcpy(seen, now, sizeof now);
    save(seen);
    return 1;
}

static void *run(void *unused)
{
    (void)unused;
    static unsigned long long seen[REPORT_LOGS];
    load(seen);
    int was = prefs_get("send_logs");
    for (int64_t next = tls_now_ms() + SETTLE_MS; !core_leaving && !app_core_closing(); usleep(REPORT_MS * 1000)) {
        const int on = prefs_get("send_logs"), just = on && !was;
        was = on;
        const long long ago = (long long)time(NULL) - sent_at;
        if (!on) {
            state = OFF;
            continue;
        }
        if (just) next = tls_now_ms(); // they want to see that it works
        if (state != FAILED || just) state = sent_at ? SENT : WAITING;
        if (tls_now_ms() < next || (ago >= 0 && ago < (just ? SOON : DAY)) || voice_wanted()) continue;
        state = SENDING;
        state = send_logs(seen) ? SENT : FAILED;
        next = tls_now_ms() + AGAIN_MS;
    }
    return NULL;
}

int report_start(const char *root, const char *path, void (*files)(int))
{
    if (!*report_url) return 0;
    snprintf(logs, sizeof logs, "%s", root);
    snprintf(state_path, sizeof state_path, "%s", path);
    as_app = files;
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&a, 1 << 20); // TLS
    const int rc = pthread_create(&t, &a, run, NULL);
    pthread_attr_destroy(&a);
    return rc ? -1 : 0;
}

cJSON *report_json(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "available", *report_url != 0);
    cJSON_AddStringToObject(o, "state", kStates[state]);
    cJSON_AddNumberToObject(o, "at", (double)sent_at);
    cJSON_AddNumberToObject(o, "kb", sent_kb);
    cJSON_AddNumberToObject(o, "http", answered);
    return o;
}
