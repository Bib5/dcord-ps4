// SPDX-License-Identifier: AGPL-3.0-or-later
// The program in ps4/prx/ingame.c, with a simulated voice engine, console and plugin: the call moves
// into the game and back, the sound arrives whole, and a call that nobody hears any more ends.
#include <math.h>
#include <pthread.h>
#define RELAY_PORT 19046
#define GAME_LOADING_MS 700
#define GAME_DIED_MS 3000
#define SOUND_STEADY_MS 600
#define SILENT_GAME_MS 6000
#define POWER_MS 50
#define OTHER_PORT 19041 // as in the test app
#define ALONE_MS 1200
#define OTHER_LOOK_MS 200
#define main ingame_main
#include "../prx/ingame.c"
#undef main
#include <assert.h>
#include <sys/wait.h>

// ---- the core
static _Atomic int leaves, gone, stopped, wakes, plugins, sleeping, wanted;
static _Atomic int64_t app_at; // when the app last asked for something
const char *core_key_text(void) { return "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"; }
int app_core_listen(int port) { assert(port == 9041); return socket(AF_INET, SOCK_STREAM, 0); }
int app_core_serve(int fd, int port) { (void)port; close(fd); return 0; }
void app_core_resident(void (*as)(int)) { (void)as; }
int app_core_start(const char *a, const char *b, int c, const char *key) { (void)a, (void)b, (void)c; assert(strstr(key, "/ps4-discord/core.key")); return 0; }
void app_core_stop(void) { stopped = 1; }
void app_core_end(void) { assert(stopped); }
char *(*app_core_system)(void);
int app_core_told(void) { return -1; }
int app_core_asleep(void) { return sleeping; }
void app_core_wake(void) { wakes++; sleeping = 0; }
static _Atomic int rests, made_room, moves;
void bc_call_moved(void) { moves++; }
void app_core_leave(int told) { (void)told; made_room++; }
void app_core_rest(void) { rests++; sleeping = 1; }
int app_user_enter(const char *a, const char *b) { (void)a, (void)b; return 0; }
int voice_wanted(void) { return wanted; }
void voice_leave(void) { leaves++; wanted = 0; }
void vau_app_gone(void) { gone++; }
int64_t tls_now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static _Atomic int muted, deafened, alerts, combo = 0x100004;
void voice_flags(int *m, int *d) { *m = muted, *d = deafened; }
int voice_set_flags(int m, int d)
{
    if (m >= 0) muted = m;
    if (d >= 0) deafened = d;
    return wanted ? 0 : -1;
}
static char shots_of_game[16]; // the game whose screenshots the program watches
void files_start(const char *root) { (void)root; }
const char *files_program;
void files_title(const char *title) { snprintf(shots_of_game, sizeof shots_of_game, "%s", title); }
int prefs_get(const char *key) { return strcmp(key, "mute_combo") == 0 ? combo : strcmp(key, "combo_hold") == 0 ? 4 : 0; }
void notify_system(const char *a, const char *b, const char *c) { (void)a, (void)b, (void)c; alerts++; }
int64_t web_app_silent_ms(void) { return app_at ? tls_now_ms() - app_at : INT64_MAX; }

// ---- the console
static console_state console;
static _Atomic int firmware = 1;
int game_firmware_ok(void) { return firmware; }
void playing_set_firmware(const char *text) { (void)text; } // the status is the core's; this test has none
void console_look(console_state *out) { *out = console; if (!firmware) memset(out, 0, sizeof *out); }
static _Atomic int has_audio = 1, silent; // silent: the sound is started, but the game plays nothing yet
int64_t game_last_sound(const console_state *s) { (void)s; return !has_audio ? -1 : silent ? 0 : tls_now_ms() * 1000; }
static char playing[16];
void playing_set(const char *title, const char *folder) { (void)folder; snprintf(playing, sizeof playing, "%s", title); }
void web_forget_images(void) {}
int game_load_plugin(const console_state *s, const char *plugin) { (void)s; assert(strcmp(plugin, PLUGIN) == 0); plugins++; return 0; }

// ---- the test
static char root[] = "/tmp/ingame-test-XXXXXX";
static _Atomic int polling = 1;
static void *app_polls(void *unused) // the app, while it is on screen
{
    (void)unused;
    for (;; usleep(50000))
        if (polling) app_at = tls_now_ms();
    return NULL;
}
static void *program(void *unused)
{
    (void)unused;
    char *argv[] = {"ingame", root, NULL};
    assert(ingame_main(2, argv) == 0);
    return NULL;
}
#define WAIT(cond, ms) do { int n_ = 0; while (!(cond)) { assert(n_++ < (ms)); usleep(1000); } } while (0)
static int engine;
static void read_all(void *out, size_t n)
{
    for (size_t at = 0; at < n;) {
        struct pollfd p = {.fd = engine, .events = POLLIN};
        assert(poll(&p, 1, 3000) == 1);
        ssize_t got = recv(engine, (char *)out + at, n - at, 0);
        assert(got > 0);
        at += (size_t)got;
    }
}
static void frame(uint8_t type, uint8_t flags, const void *data, unsigned n)
{
    uint8_t header[4];
    voice_relay_header(header, type, flags, n);
    assert(send(engine, header, 4, 0) == 4 && send(engine, data, n, 0) == (ssize_t)n);
}
static int listener;
static int relay_comes(int ms)
{
    struct pollfd p = {.fd = listener, .events = POLLIN};
    if (poll(&p, 1, ms) != 1) return 0;
    engine = accept(listener, NULL, NULL);
    char hello[66];
    read_all(hello, sizeof hello);
    assert(hello[0] == '@' && hello[1] == VOICE_RELAY_VERSION && memcmp(hello + 2, core_key_text(), 64) == 0);
    assert(send(engine, "OK", 2, 0) == 2);
    return 1;
}

static void decisions(void)
{
    // games: PS1 ones and ports too; not the console, not Dcord, not what is not a title ID
    assert(game_title("CUSA16602") && game_title("SCUS00000") && game_title("SMOB00064"));
    assert(!game_title("IFPS00001") && !game_title("IFPS00002") && !game_title("ITEM00001")); // home screens
    assert(!game_title("NPXS20001") && !game_title("DCPS00001") && !game_title("DCPS00002") && !game_title("") && !game_title("CUSA1660") && !game_title("cusa16602"));
    const int64_t t = 1000000;
    game_state g = {0};
    assert(keep_call(&g, t - 500, t));     // on screen
    assert(!keep_call(&g, t - 5000, t));   // closed, no game
    g.console.app_present = 1;
    assert(keep_call(&g, t - 5000, t));    // in the console's menu
    assert(!keep_call(&g, t - 61000, t));  // forgotten there
    // another home screen: the PS button closed our app, and a game is chosen there
    g = (game_state){.console = {.launcher_present = 1}};
    assert(keep_call(&g, t - 40000, t) && !keep_call(&g, t - 61000, t));
    g = (game_state){.console = {.game = 1, .launcher_present = 1}, .since = t - 1000};
    assert(keep_call(&g, t - 41000, t) && !keep_call(&g, t - 62000, t));
    g.console.launcher_present = 0;
    assert(!keep_call(&g, t - 41000, t));
    g = (game_state){.console = {.game = 1, .app_present = 1}, .since = 10, .last = t};
    assert(keep_call(&g, t - 900000, t));  // in a game, for any length of time
    g.console.app_present = 0;
    assert(!keep_call(&g, t - 5000, t));   // closed by the user, with the game already running
    g.since = t - 3000;
    assert(keep_call(&g, t - 5000, t));    // closed by the console, when the game started
    g.since = 10, g.carrying = 1;
    assert(keep_call(&g, t - 900000, t));  // the call was already heard in the game
    g.console.game = 0, g.last = t - 30000;
    assert(keep_call(&g, t - 900000, t));  // between two games
    g.last = t - 61000;
    assert(!keep_call(&g, t - 900000, t)); // the game closed a minute ago
}

static void check(void)
{
    decisions();
    char path[256];
    listener = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(RELAY_PORT), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    assert(bind(listener, (struct sockaddr *)&a, sizeof a) == 0 && listen(listener, 4) == 0);
    pthread_t t, polls;
    app_at = tls_now_ms();
    pthread_create(&polls, NULL, app_polls, NULL);
    pthread_create(&t, NULL, program, NULL);

    // The app is on screen, in a call; a game is behind it: nobody touches the game.
    wanted = 1;
    console = (console_state){.game = 1, .title = "CUSA00001", .app_present = 1};
    assert(!relay_comes(2500) && !plugins && !gone);

    // The user goes into the game: the plugin loads once, the call moves there.
    polling = 0;
    int64_t from = tls_now_ms();
    assert(relay_comes(5000) && plugins == 1 && gone == 1);
    printf("from the app to the game: %d ms\n", (int)(tls_now_ms() - from));

    // playback: 40 frames of 960 = 150 grains, in order
    snprintf(path, sizeof path, "%s/ps4-discord-voice.pcm", root);
    int ring = open(path, O_RDONLY);
    uint32_t pcm[960], v = 0, seen = 0, expect = 0, pos;
    for (int f = 0; f < 40; f++) {
        for (int i = 0; i < 960; i++) pcm[i] = v++;
        frame('P', 0, pcm, sizeof pcm);
        const uint32_t want = v / GRAIN;
        WAIT(pread(ring, &pos, 4, 0) == 4 && pos == want, 3000);
        for (; seen < pos; seen++) {
            uint32_t grain[GRAIN];
            assert(pread(ring, grain, sizeof grain, 4 + (seen % RING) * PLAY_BYTES) == PLAY_BYTES);
            for (int i = 0; i < GRAIN; i++) assert(grain[i] == expect++);
        }
    }

    // microphone: only after the engine allows it; when it takes it back, a confirmation follows
    const uint8_t generation[4] = {9, 0, 0, 0};
    frame('C', 3, generation, 4);
    snprintf(path, sizeof path, "%s/ps4-discord-mic.pcm", root);
    int mic = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    pos = 0;
    pwrite(mic, &pos, 4, 0);
    sleep(1); // the program looks for the file every 100 turns
    int16_t loud[GRAIN];
    for (int i = 0; i < GRAIN; i++) loud[i] = (int16_t)lrint(1000 * sin(2 * M_PI * i / 16)); // 1 kHz
    for (int n = 0; n < 100; n++) {
        pwrite(mic, loud, sizeof loud, 4 + (pos % RING) * MIC_BYTES);
        pos++;
        pwrite(mic, &pos, 4, 0);
        struct { uint8_t h[4]; int16_t pcm[3 * GRAIN]; } got;
        read_all(&got, sizeof got);
        assert(got.h[0] == 'M' && (got.h[2] | got.h[3] << 8) == (int)sizeof got.pcm);
        int peak = 0;
        for (int i = 0; i < 3 * GRAIN; i++) peak = got.pcm[i] > peak ? got.pcm[i] : peak;
        assert(n == 0 || (peak > 980 && peak < 1020));
    }
    frame('C', 0, generation, 4);
    uint8_t ack[8];
    read_all(ack, 8);
    assert(ack[0] == 'A' && memcmp(ack + 4, generation, 4) == 0);

    // The mute combination: the setting reaches the plugin, and each press it counts changes the state
    // once, is heard and shows a notification.
    snprintf(path, sizeof path, "%s/" KEYS_FILE, root);
    int keys_file = open(path, O_RDWR);
    keys_shared shared;
    WAIT(pread(keys_file, &shared, sizeof shared, 0) == sizeof shared && shared.combo[0] == 0x100004 && shared.hold_ms == 400, 2000);
    assert(strcmp(playing, console.title) == 0 && playing[0]);
    combo = 0x208;
    WAIT(pread(keys_file, &shared, sizeof shared, 0) == sizeof shared && shared.combo[0] == 0x208 && !shared.presses[0], 2000);
    uint32_t presses[2] = {1, 0};
    pwrite(keys_file, presses, sizeof presses, offsetof(keys_shared, presses));
    WAIT(muted == 1 && alerts == 1, 1000);
    static int16_t quiet[2 * 960];
    frame('P', 0, quiet, sizeof quiet);
    frame('P', 0, quiet, sizeof quiet);
    seen = pos = 0;
    WAIT(pread(ring, &pos, 4, 0) == 4 && pos > v / GRAIN + 4, 3000);
    int loudest = 0;
    for (uint32_t g = v / GRAIN; g < pos; g++) {
        int16_t grain[2 * GRAIN];
        assert(pread(ring, grain, sizeof grain, 4 + (g % RING) * PLAY_BYTES) == PLAY_BYTES);
        for (int i = 0; i < 2 * GRAIN; i++) loudest = abs(grain[i]) > loudest ? abs(grain[i]) : loudest;
    }
    assert(loudest > 2000 && loudest < 5000);
    presses[0] = 2, presses[1] = 7; // deafen again, after the plugin counted on
    pwrite(keys_file, presses, sizeof presses, offsetof(keys_shared, presses));
    WAIT(deafened == 1 && alerts == 2, 1000);
    usleep(200000);
    assert(muted == 1 && alerts == 2);

    // the engine drops the link: it comes back by itself
    close(engine);
    assert(relay_comes(2000) && plugins == 1);

    // Back in the app: the link closes at once, and the call stays.
    from = tls_now_ms();
    polling = 1;
    char byte;
    assert(recv(engine, &byte, 1, 0) == 0);
    printf("from the game to the app: %d ms\n", (int)(tls_now_ms() - from));
    close(engine);
    assert(!leaves);

    // In the game again: the plugin is already there.
    from = tls_now_ms();
    polling = 0;
    assert(relay_comes(3000) && plugins == 1);
    printf("back in the game: %d ms\n", (int)(tls_now_ms() - from));

    // The call ends (in the app or in Discord): nothing goes to the game any more.
    wanted = 0;
    assert(recv(engine, &byte, 1, 0) == 0);
    close(engine);

    // Another game: it plays no sound while it loads, so the plugin stays out (that is how GTA V crashed).
    polling = 1;
    usleep(300000);
    wanted = 1, has_audio = 0;
    console = (console_state){.game = 2, .title = "CUSA00002", .app_present = 1};
    polling = 0;
    assert(!relay_comes(1500) && plugins == 1); // the game has not started its sound yet
    has_audio = 1, silent = 1;
    assert(!relay_comes(1500) && plugins == 1); // started, but still silent
    silent = 0;
    assert(relay_comes(3000) && plugins == 2);

    // The user closes it right away: not a crash.
    console = (console_state){.app_present = 1};
    assert(recv(engine, &byte, 1, 0) == 0);
    close(engine);
    usleep(500000);
    assert(!strikes("CUSA00002"));

    // A game that stays silent gets the plugin too, later.
    silent = 1;
    from = tls_now_ms();
    console = (console_state){.game = 3, .title = "CUSA00003", .app_present = 1};
    assert(relay_comes(9000) && plugins == 3 && tls_now_ms() - from > 5500);
    silent = 0;

    // And one crashes: the console writes a report while it is still listed. Next time we wait longer.
    snprintf(path, sizeof path, "%s/sce_coredumps", root);
    mkdir(path, 0777);
    snprintf(path, sizeof path, "%s/sce_coredumps/CUSA00003_1798047251", root);
    mkdir(path, 0777);
    usleep(2500000);
    rmdir(path);
    console = (console_state){.app_present = 1};
    assert(recv(engine, &byte, 1, 0) == 0);
    close(engine);
    console = (console_state){.game = 4, .title = "CUSA00003", .app_present = 1};
    assert(!relay_comes(3000) && plugins == 3);
    assert(strikes("CUSA00003") == 1 && strikes("CUSA00002") == 0);
    wanted = 0;

    // "Quit": sleeps until the app starts again, not at its last requests.
    polling = 1;
    usleep(300000);
    sleeping = 1;
    usleep(1000000);
    assert(!wakes);
    WAIT(wakes == 1 && !sleeping, 4000);

    // The console goes to sleep: disconnected once, and back with the console, not with standby.
    polling = 0;
    usleep(300000);
    system_state_simulated = SYSTEM_WORKING;
    usleep(400000);
    assert(!rests && !sleeping);
    system_state_simulated = SYSTEM_SUSPENDING;
    WAIT(rests == 1 && sleeping, 1000);
    system_state_simulated = SYSTEM_ON_STANDBY;
    usleep(400000);
    assert(rests == 1 && sleeping && wakes == 1);
    system_state_simulated = SYSTEM_WORKING;
    WAIT(wakes == 2 && !sleeping, 1000);
    // After "Quit" it is disconnected already, and stays so when the console is back.
    sleeping = 1;
    system_state_simulated = SYSTEM_SUSPENDING;
    usleep(400000);
    system_state_simulated = SYSTEM_WORKING;
    usleep(400000);
    assert(rests == 1 && wakes == 2 && sleeping);
    sleeping = 0;
    system_state_simulated = -1; // a console that does not say
    usleep(400000);
    assert(rests == 1 && !sleeping);
    polling = 1;

    // Another firmware: no plugin ever; the call ends with the app, and a notification says why.
    firmware = 0, wanted = 1, silent = 0;
    usleep(300000);
    const int before = alerts;
    assert(!leaves);
    polling = 0;
    WAIT(leaves == 1 && alerts == before + 1, 3000);
    assert(plugins == 3);

    // The test app's program, without its app and without a call, a game on the screen: it stays, or Discord would no
    // longer show the game. It makes room only for the first app's program.
    firmware = 1;
    console = (console_state){.game = 5, .title = "CUSA00004"};
    usleep(2500000);
    assert(!made_room && !strcmp(playing, "CUSA00004"));
    struct sockaddr_in at = {.sin_family = AF_INET, .sin_port = htons(OTHER_PORT), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    const int other = socket(AF_INET, SOCK_STREAM, 0);
    setsockopt(other, SOL_SOCKET, SO_REUSEADDR, &(int){1}, sizeof(int));
    assert(bind(other, (struct sockaddr *)&at, sizeof at) == 0 && listen(other, 8) == 0);
    WAIT(made_room, 1000);
    close(other);

    stop = 1;
    pthread_join(t, NULL);
    assert(stopped && leaves == 1);
    assert(moves >= 4 && moves % 2 == 0); // into a game and out of it, each time
    exit(0);
}

int main(void)
{
    assert(mkdtemp(root));
    char cmd[300];
    snprintf(cmd, sizeof cmd, "%s/ps4-discord", root);
    mkdir(cmd, 0700);
    pid_t p = fork();
    if (p == 0) check();
    int status;
    waitpid(p, &status, 0);
    snprintf(cmd, sizeof cmd, "cat %s/ps4-discord-background.txt; rm -rf %s", root, root);
    system(cmd);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    puts("ingame_test: ok");
    return 0;
}
