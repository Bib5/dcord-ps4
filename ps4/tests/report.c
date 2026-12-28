// SPDX-License-Identifier: AGPL-3.0-or-later
// "Share logs": what leaves the console. Real logs with things in them that must not go, and the thread that sends.
// report_test [folder of real logs]: only shows what would go from there.
#define REPORT_MS 5
#define SETTLE_MS 60
#define AGAIN_MS 200
#include "../ui/report.c"

#include <assert.h>
#include <stdarg.h>

const char *files_program = "Dec 28 2026 17:00:00";
static _Atomic int on, in_call, closing, puts_seen, answer = 201;
static char sent[1 << 20];
static long sent_size;
int prefs_get(const char *key) { return strcmp(key, "send_logs") == 0 && on; }
int voice_wanted(void) { return in_call; }
int app_core_closing(void) { return closing; }
int64_t tls_now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
void log_printf(const char *f, ...) { (void)f; }
int http_put_file(const char *url, const char *type, int fd, long long size, int (*progress)(void *, long long), void *ctx)
{
    assert(strcmp(url, "https://reports.example/v1/report") == 0 && strncmp(type, "text/plain", 10) == 0);
    sent_size = read(fd, sent, sizeof sent - 1);
    assert(sent_size == size && progress(ctx, size));
    sent[sent_size] = 0;
    puts_seen++;
    return answer;
}
static void console(char *out, size_t cap) { snprintf(out, cap, "firmware 11.00, PS4 Pro"); }
static void nobody(int o) { (void)o; }

static void put(const char *folder, const char *name, const char *text)
{
    char path[300];
    snprintf(path, sizeof path, "%s/%s", folder, name);
    FILE *f = fopen(path, "w");
    assert(f && fputs(text, f) >= 0);
    fclose(f);
}
static void line(const char *in, int ours, const char *want) // want NULL: it stays here
{
    char now[LINE];
    snprintf(now, sizeof now, "%s", in);
    const int goes = report_line(now, ours);
    if (goes != (want != NULL) || (want && strcmp(now, want))) {
        printf("FAIL \"%s\"\n  gives \"%s\" (%d)\n  not   \"%s\"\n", in, now, goes, want ? want : "(nothing)");
        exit(1);
    }
}
static void until(_Atomic int *what, int value)
{
    for (int i = 0; i < 2000 && *what != value; i++) usleep(1000);
    if (*what != value) printf("FAIL still %d, not %d\n", *what, value), exit(1);
}

int main(int argc, char **argv)
{
    if (argc > 1) return report_write(stdout, argv[1], NULL) > 0 ? 0 : 1;

    // What is useful goes as it is.
    line("[  2172] use: 7.04% of one core, 524 wake-ups/s, CUSA16602, call yes", 0, "[  2172] use: 7.04% of one core, 524 wake-ups/s, CUSA16602, call yes");
    line("[ 18733] encoder: output 0x7003, 720 lines at 30: 0x0\n", 0, "[ 18733] encoder: output 0x7003, 720 lines at 30: 0x0");
    line("[  5067] 200 frames: draw 1.8 ms (max 7.1), from button to screen 10.3 (17.7), 6 presses", 0, "[  5067] 200 frames: draw 1.8 ms (max 7.1), from button to screen 10.3 (17.7), 6 presses");
    line("START core at fe060", 0, "START core at fe060");
    // Who someone is, whom they talk to and what they play by name does not, whichever line it is in.
    line("[  2269] gateway: READY as someone", 0, NULL);
    line("[ 48666] gateway: playing Super Meat Boy Forever", 0, NULL);
    line("playing: not in Discord catalog: Minecraft (4, started=1)", 0, NULL);
    line("[ 1] rest: GET /invites/secretplace: Discord answered 404, code 10006", 0, NULL);
    line("[ 1] files: holiday with Ana.jpg, 120 KB", 0, NULL);
    line("[ 18246] stream: asked for guild:123456789012345678:223456789012345678:323456789012345678", 0, NULL);
    line("[ 1] [HUI] pad open user=0x1a6702ab handle=50595072", 0, NULL);
    line("[ 1] a kind of line nobody has looked at", 0, NULL);
    line("[ 1] use: Zo\xc3\xab", 0, NULL);
    line("[ 1] voice: DAVE missing key user 123456789012345678 ssrc 31589, re-add 1/3", 0, "[ 1] voice: DAVE missing key user # ssrc 31589, re-add 1/3");
    line("[ 2] tls: connect to gateway.discord.gg (162.159.135.234, 1 of 4) failed: refused", 0, "[ 2] tls: connect to gateway.discord.gg (#, 1 of 4) failed: refused");
    line("[ 2] core: on 10.1.2.3:9041", 0, "[ 2] core: on #:9041");
    line("[ 3] gateway: READY, 27 guilds, 129 DMs, resume via wss://gateway-us-east1-b.discord.gg", 0, "[ 3] gateway: READY, 27 guilds, 129 DMs, resume via #");
    line("[ 4] core: MTIzNDU2Nzg5MDEyMzQ1Njc4" "." "GabcDE" "." "aBcDeFgHiJkLmNoPqRsTuVwXyZ0123456789", 0, "[ 4] core: #"); // made up, and in pieces: GitHub refuses a push with a whole one
    line("[ 5] share: 1.2.3, version 14.02.0.1.7", 0, "[ 5] share: 1.2.3, version 14.02.0.1.7"); // not addresses
    line("aout_open 0x20000005", 1, "aout_open 0x20000005");
    line("", 1, NULL);

    char root[] = "/tmp/dcord-report-XXXXXX", state_file[80];
    assert(mkdtemp(root));
    snprintf(state_file, sizeof state_file, "%s/state", root);
    put(root, "ps4-discord-app.txt", "[ 1] START app, loaded in 1155 ms\n[ 2] [CLIENT] send to 123456789012345678 failed (400/0)\n[ 3] step: screen\n");
    char *big = malloc(1 << 20);
    int at = 0;
    for (int i = 0; i < 5000; i++) at += snprintf(big + at, (1 << 20) - (size_t)at, "[%6d] game: 5 s: %d grains played, microphone 313, peak 0\n[%6d] gateway: MESSAGE_CREATE s=%d\n", i, i, i, i);
    put(root, "ps4-discord-background.txt", big);
    put(root, "ps4-discord-token.txt", "not a log\n");
    put(root, "orbita-crash.txt", "signal 11, main at 4034c0\ninfo 00: 000000000000000b\ncontext 010: 736563726574206d\ncontext 0b0: 0000000000403512\nstack +00018: 0000000004034012\n");

    // The file: a head, then every log that has something, the long one without its middle.
    report_console = console;
    unsigned long long seen[REPORT_LOGS] = {0};
    char path[300];
    snprintf(path, sizeof path, "build/ui-mac/report-sample.txt"); // tools/reports/test.mjs takes it from here
    FILE *f = fopen(path, "w+");
    assert(report_write(f, root, seen) == 2 + 5000 + 3);
    const long size = ftell(f);
    rewind(f);
    char *text = calloc(1, (size_t)size + 1);
    assert(fread(text, 1, (size_t)size, f) == (size_t)size);
    fclose(f);
    static const char begins[] = "Dcord PS4 report 1\nversion: development (Dec 28 2026 17:00:00)\nconsole: firmware 11.00, PS4 Pro\n== ps4-discord-app.txt\n[ 1] START app";
    assert(strncmp(text, begins, sizeof begins - 1) == 0);
    assert(strstr(text, " 0 grains") && strstr(text, "159 grains") && !strstr(text, " 160 grains") && strstr(text, "(4140 lines left out)\n") && strstr(text, " 4300 grains") && strstr(text, "4999 grains"));
    assert(!strstr(text, "MESSAGE_CREATE") && !strstr(text, "12345678901") && !strstr(text, "not a log"));
    assert(strstr(text, "signal 11, main at 4034c0\ncontext 0b0: 403512\nstack +00018: 4034012\n") && !strstr(text, "736563726574206d"));
    assert(size < 80 * 1024);
    // The same logs do not go twice.
    snprintf(path, sizeof path, "%s/again", root);
    f = fopen(path, "w");
    assert(report_write(f, root, seen) == 0);
    fclose(f);
    puts("ok: only the lines that may go, cleaned, and each log once");

    // The thread. Off: nothing, ever.
    report_url = "https://reports.example/v1/report";
    assert(report_start(root, state_file, nobody) == 0);
    usleep(150000);
    assert(puts_seen == 0 && state == OFF && !sent_at);
    in_call = 1, on = 1;
    until(&state, WAITING);
    usleep(50000);
    assert(puts_seen == 0); // not in the middle of a call
    in_call = 0;
    until(&puts_seen, 1), until(&state, SENT);
    snprintf(path, sizeof path, "%s/ps4-discord-report.txt", root);
    f = fopen(path, "r");
    assert(f && fread(big, 1, 1 << 20, f) == (size_t)sent_size && memcmp(big, sent, (size_t)sent_size) == 0); // the file is what went
    fclose(f);
    // Off and on again at once, and with nothing new: not another one.
    on = 0, until(&state, OFF), on = 1, until(&state, SENT);
    usleep(300000);
    assert(puts_seen == 1);
    // A day later, with a new line, to a server that is down: it says so, and tries again.
    put(root, "ps4-discord-app.txt", "[ 1] START app, loaded in 990 ms\n");
    answer = 503, sent_at = sent_at - 2 * DAY;
    until(&state, FAILED);
    const int tried = puts_seen;
    assert(tried == 2);
    answer = 201;
    until(&state, SENT);
    assert(puts_seen == 3 && strstr(sent, "990 ms") && !strstr(sent, "ps4-discord-background.txt")); // only what is new
    closing = 1;
    usleep(100000);
    // Another start of the program knows when the last one was.
    const long long when = sent_at;
    sent_at = 0;
    unsigned long long again[REPORT_LOGS] = {0};
    load(again);
    assert(sent_at == when && again[0]);
    cJSON *o = report_json();
    char *json = cJSON_PrintUnformatted(o);
    assert(strstr(json, "\"available\":true,\"state\":\"sent\""));
    puts("ok: off until it is asked for, once a day, never in a call, and again after an error");
    return 0;
}
