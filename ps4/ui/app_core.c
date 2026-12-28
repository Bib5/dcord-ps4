// SPDX-License-Identifier: AGPL-3.0-or-later
#include "app_core.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "browser_storage.h"
#include "chat.h"
#include "core_key.h"
#include "gateway.h"
#include "http.h"
#include "leaving.h"
#include "log.h"
#include "login.h"
#include "notify.h"
#include "prefs.h"
#include "remote_auth.h"
#include "report.h"
#include "status.h"
#include "stream.h"
#include "tls.h"
#include "volumes.h"
#include "voice.h"
#include "voice_audio.h"
#include "web.h"

#define SESSION_NAME "token"
#define STACK (1024 * 1024) // TLS and the large JSON of READY

static char session_dir[256];
static atomic_int closing, asleep, resident;
static void no_change(int on) { (void)on; }
static void (*as_app)(int) = no_change;

int app_core_closing(void) { return closing; }
char *(*app_core_system)(void);

static int spawn(void *(*fn)(void *), void *arg)
{
    pthread_t t;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, STACK);
    int rc = pthread_create(&t, &attr, fn, arg);
    pthread_attr_destroy(&attr);
    return rc == 0 ? 0 : -1;
}

static int tls_result;
static void tls_start(void) { tls_result = tls_global_init(); }
int app_core_tls(void)
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, tls_start);
    return tls_result;
}

int app_core_key(void)
{
    unsigned char raw[32];
    signal(SIGPIPE, SIG_IGN); // a side that closes midway does not stop the app
    if (tls_random(NULL, raw, sizeof raw) != 0)
        return -1;
    return core_key_make(NULL, raw);
}

int app_core_dial(void)
{
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0)
        return -1;
    web_serve_fd(pair[1], 1);
    return pair[0];
}

int app_core_dial_audio(void)
{
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0)
        return -1;
    if (vau_adopt(pair[1]) == 0) // on refusal, pair[1] is already closed
        return pair[0];
    close(pair[0]);
    return -1;
}

int app_core_listen(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
    a.sin_len = sizeof a;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // never on the network
    if (fd < 0) {
        LOG("core: socket, error %d", errno);
        return -1;
    }
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (bind(fd, (struct sockaddr *)&a, sizeof a) != 0)
        LOG("core: bind %d, error %d", port, errno);
    else if (listen(fd, 16) != 0)
        LOG("core: listen, error %d", errno);
    else
        return fd;
    close(fd);
    return -1;
}

static int api_port, told_fd = -1;
static void *serve(void *arg)
{
    for (int fd = (int)(intptr_t)arg; !closing;) {
        if (fd >= 0) {
            web_serve(fd); // returns when the console closes the sockets (e.g. after rest mode)
            close(fd);
        }
        fd = app_core_listen(api_port);
        if (fd < 0)
            sleep(2);
    }
    return NULL;
}

int app_core_serve(int fd, int port)
{
    api_port = port;
    if (fd < 0)
        return -1;
    if (spawn(serve, (void *)(intptr_t)fd) == 0)
        return 0;
    LOG("core: cannot start the API thread");
    close(fd);
    return -1;
}

static void forget_session(void)
{
    char path[320];
    snprintf(path, sizeof path, "%s/" SESSION_NAME, session_dir);
    as_app(1);
    unlink(path);
    as_app(0);
}

static int load_session(char *token, size_t cap)
{
    as_app(1);
    int rc = session_load(session_dir, SESSION_NAME, token, cap), why = errno;
    as_app(0);
    errno = why;
    return rc;
}

static int login(char *token, size_t cap)
{
    for (int wait = 2; !closing && !asleep; wait = wait < 30 ? wait * 2 : 30) {
        const unsigned codes = remote_auth_restarts();
        int in = remote_auth_login(token, cap) == 0 || login_take(token, cap);
        char *state = in ? NULL : status_json(1, NULL);
        const int captcha = state && strstr(state, "captcha");
        free(state);
        if (!in) status_state("login");
        if (captcha) LOG("login: Discord asks for a captcha");
        // After a captcha, another QR code only when the user asks; otherwise it would make things worse.
        for (int i = 0; !in && !closing && !asleep && (captcha ? remote_auth_restarts() == codes : i < wait); i++) {
            if (captcha && load_session(token, cap) == 0) return 0; // the session another start has saved
            sleep(1);
            in = login_take(token, cap);
        }
        if (!in) continue;
        as_app(1);
        const int saved = session_save(session_dir, SESSION_NAME, token) == 0;
        as_app(0);
        if (!saved) LOG("login: the session could not be saved");
        status_note(NULL);
        return 0;
    }
    return -1;
}

static pthread_mutex_t rest_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t rest_over = PTHREAD_COND_INITIALIZER;
static void rest_until_called(void)
{
    pthread_mutex_lock(&rest_lock);
    while (asleep && !closing) pthread_cond_wait(&rest_over, &rest_lock);
    pthread_mutex_unlock(&rest_lock);
}
static void end_rest(atomic_int *flag, int value)
{
    pthread_mutex_lock(&rest_lock);
    *flag = value;
    pthread_cond_broadcast(&rest_over);
    pthread_mutex_unlock(&rest_lock);
}

static void *session(void *unused)
{
    static char token[256];
    (void)unused;
    while (!closing) {
        if (asleep) {
            rest_until_called();
            continue;
        }
        gateway_switch(0);
        status_session_begin();
        if (load_session(token, sizeof token) != 0) {
            LOG("core: no session that can be read (error %d)", errno);
            if (login(token, sizeof token) != 0)
                continue; // stopped, or asleep
        }
        chat_set_token(token);
        int code = gateway_run(token);
        storage_wipe(token, sizeof token);
        LOG("core: the connection ended (%d)", code);
        if (code == GATEWAY_SWITCH && resident) { // "Quit" or "Sign out": the current account leaves the memory
            chat_reset();
            status_account_reset();
            status_state("starting");
            continue;
        }
        if (code != 4004) {
            char note[128];
            snprintf(note, sizeof note, "Discord closed the session (code %d). Quit and start the app again.", code);
            status_note(note);
            status_state("stopped");
            if (!resident)
                break;
            while (!closing && !asleep) // "Quit" and a new start of the app try again
                usleep(200000);
            continue;
        }
        forget_session(); // rejected by Discord
        chat_reset();
        status_account_reset();
    }
    return NULL;
}

void app_core_files(void (*files)(int)) { as_app = files; }
void app_core_resident(void (*files)(int))
{
    resident = 1;
    as_app = files;
}
void app_core_wake(void)
{
    if (asleep) LOG("core: the app is back");
    end_rest(&asleep, 0);
}
int app_core_asleep(void) { return asleep; }
int app_core_outlives(void) { return resident; }

// The console's notifications, only when the app is not on screen: there it shows its own banners.
// urgent: 0 a message (thinned out), 1 at once (a call), 2 news from the call we are in.
static void alert(const char *context, const char *text, const char *icon, int urgent)
{
    if (web_app_on_screen() || !prefs_get("notify_system") || (urgent == 2 && (!voice_wanted() || notify_quiet_now())))
        return;
    if (urgent)
        notify_system(context, text, icon);
    else
        notify_message(context, text, icon);
}

int app_core_start(const char *dir, const char *prefs_dir, int user, const char *key_file)
{
    snprintf(session_dir, sizeof session_dir, "%s", dir);
    as_app(1);
    prefs_load(prefs_dir, user);
    if (prefs_get("ps4_port") < 1) { // versions without "Playing …" turned it off at every start
        prefs_set("share_game", 1);
        prefs_set("ps4_port", 1);
    }
    as_app(0);
    gateway_watch_suspend();
    if (app_core_tls() != 0) {
        LOG("core: TLS does not start");
        return -1;
    }
    LOG("core: TLS ready");
    if (app_core_key() != 0) {
        LOG("core: cannot make the API key");
        return -1;
    }
    if (key_file) {
        as_app(1);
        if (core_key_save(key_file) != 0)
            LOG("core: the key does not reach the app (%d)", errno);
        as_app(0);
    }
    volumes_start(prefs_dir);
    voice_init(prefs_dir);
    stream_init();
    chat_set_alert(alert);
    char logs[256], sent[280];
    snprintf(logs, sizeof logs, "%s", dir);
    char *const end = strrchr(logs, '/'); // the logs are next to the session's folder
    if (end) *end = 0;
    snprintf(sent, sizeof sent, "%s/report", prefs_dir);
    if (end && report_start(logs, sent, as_app) != 0) LOG("report: its thread does not start");
    LOG("core: API ready");
    return spawn(session, NULL);
}

// ---- the end of the background program
void app_core_leave(int told)
{
    told_fd = told;
    core_leaving = 1;
}
int app_core_told(void) { return told_fd; }
void app_core_end(void)
{
    core_leaving = 1;
    voice_mute_shutdown();
    chat_leave();
    tls_leave();
    notify_leave();
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)api_port)};
    a.sin_len = sizeof a;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const int fd = socket(AF_INET, SOCK_STREAM, 0); // the API waits for a connection: here is one
    if (fd < 0) return;
    connect(fd, (struct sockaddr *)&a, sizeof a);
    close(fd);
}

// ---- needed by web.c
int core_sign_out(void)
{
    char token[256];
    chat_token(token, sizeof token);
    if (!token[0])
        return 0;
    http_response r = http_post_json("/auth/logout", "{\"provider\":null,\"voip_provider\":null}", token);
    storage_wipe(token, sizeof token);
    free(r.body);
    return (r.status >= 200 && r.status < 300) || r.status == 401 ? 0 : -1; // 401: it was already closed
}
static void disconnect(void)
{
    stream_golive(0, NULL);
    stream_wait_stopped(2000);
    voice_leave();
    voice_wait_stopped(2000);
    for (int i = 0; i < 100 && voice_request_pending(); i++) // the "we left" message goes out through the gateway
        usleep(20000);
    gateway_switch(1);
    stream_forget_gateway();
}
void app_core_stop(void)
{
    disconnect();
    end_rest(&closing, 1);
}
void core_quit(int forget_token)
{
    if (forget_token)
        forget_session();
    if (!resident) {
        app_core_stop();
        return;
    }
    asleep = !forget_token;
    disconnect();
    web_quit_done();
}
void app_core_rest(void)
{
    asleep = 1;
    disconnect();
    http_close_idle();
}
void core_end_calls(void) { voice_leave(); }
