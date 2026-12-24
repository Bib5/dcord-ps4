// SPDX-License-Identifier: AGPL-3.0-or-later
// The app frozen by a game: the gateway reconnects at once, with a new session, without the
// interface seeing a disconnection. A plain network drop works as before (resumes the session).
#include <time.h>
static int fake_clock_gettime(clockid_t clock, struct timespec *t);
#define clock_gettime fake_clock_gettime
#include "../../src/gateway.c"
#undef clock_gettime
#include <assert.h>

static int64_t jump_ms;
static int opens, turn_no, freeze, refusing;
static int first_op[4];
static char state_at_open[4][64];

static int fake_clock_gettime(clockid_t clock, struct timespec *t)
{
    int rc = clock_gettime(clock, t);
    t->tv_sec += jump_ms / 1000;
    return rc;
}
int ws_open(ws_conn *ws, const char *url)
{
    (void)url;
    memset(ws, 0, sizeof *ws);
    char *s = status_json(0, NULL);
    cJSON *j = cJSON_Parse(s);
    snprintf(state_at_open[opens], sizeof state_at_open[0], "%s", cJSON_GetStringValue(cJSON_GetObjectItem(j, "state")));
    cJSON_Delete(j);
    free(s);
    first_op[opens++] = -1;
    turn_no = 0;
    return 0;
}
int ws_open_cancel(ws_conn *ws, const char *url, tls_cancel_fn c, void *x) { (void)c, (void)x; return ws_open(ws, url); }
int ws_send(ws_conn *ws, int opcode, const void *data, size_t len)
{
    (void)ws, (void)opcode, (void)len;
    cJSON *m = cJSON_Parse(data);
    if (first_op[opens - 1] < 0) first_op[opens - 1] = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(m, "op"));
    cJSON_Delete(m);
    return 0;
}
int ws_recv(ws_conn *ws, int timeout_ms)
{
    static const char *const script[] = {
        "{\"op\":10,\"d\":{\"heartbeat_interval\":45000}}",
        "{\"op\":0,\"s\":1,\"t\":\"READY\",\"d\":{\"session_id\":\"abc\",\"resume_gateway_url\":\"wss://r.example\",\"user\":{\"id\":\"1\"},\"guilds\":[]}}"};
    (void)timeout_ms;
    if (turn_no < 2) {
        free(ws->msg);
        ws->msg = (unsigned char *)strdup(refusing && turn_no == 1 ? "{\"op\":9,\"d\":false}" : script[turn_no]);
        turn_no++;
        ws->msg_len = strlen((char *)ws->msg);
        return WS_TEXT;
    }
    if (opens == 2) {
        switching = 1; // the second connection is up: done
        return 0;
    }
    if (freeze) jump_ms += 200000;
    return -1; // the socket died
}
int ws_recv_wake(ws_conn *ws, int t, int fd) { (void)fd; return ws_recv(ws, t); }
void ws_close(ws_conn *ws, uint16_t code) { (void)ws, (void)code; }
void ws_cut(ws_conn *ws) { (void)ws; }

static double run(void)
{
    struct timespec a, b;
    opens = 0;
    switching = 0;
    clock_gettime(CLOCK_MONOTONIC, &a);
    assert(gateway_run("t") == GATEWAY_SWITCH && opens == 2);
    clock_gettime(CLOCK_MONOTONIC, &b);
    return (double)(b.tv_sec - a.tv_sec) + (double)(b.tv_nsec - a.tv_nsec) / 1e9;
}

static void *sign_out(void *unused)
{
    usleep(300000);
    gateway_switch(1);
    return unused;
}

int main(void)
{
    gateway_watch_suspend();
    freeze = 1;
    double s = run();
    printf("after the freeze: %.2f s, state %s\n", s, state_at_open[1]);
    assert(first_op[1] == OP_IDENTIFY && strcmp(state_at_open[1], "ready") == 0 && s < 0.5);
    freeze = 0;
    s = run();
    printf("network down: %.2f s, state %s\n", s, state_at_open[1]);
    assert(first_op[1] == OP_RESUME && strcmp(state_at_open[1], "connecting") == 0 && s >= 1);

    // Signing out: Discord has just ended the session, and the gateway is waiting 1-5 s before it
    // asks for a new one. It must let go at once.
    refusing = 1, opens = 0, switching = 0;
    struct timespec a, b;
    pthread_t t;
    clock_gettime(CLOCK_MONOTONIC, &a);
    pthread_create(&t, NULL, sign_out, NULL);
    assert(gateway_run("t") == GATEWAY_SWITCH);
    clock_gettime(CLOCK_MONOTONIC, &b);
    pthread_join(t, NULL);
    s = (double)(b.tv_sec - a.tv_sec) + (double)(b.tv_nsec - a.tv_nsec) / 1e9;
    printf("signing out while Discord refuses the session: %.2f s\n", s);
    assert(opens == 1 && s < 0.8);
    puts("resume_test: ok");
    return 0;
}
