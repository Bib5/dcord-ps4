// SPDX-License-Identifier: AGPL-3.0-or-later
// ps4/ui/watch.c end to end: a simulated stream server (scripted control, real UDP), with real DAVE
// between "the one who streams" and us, losses and retransmissions. The pictures of an H.264 file must
// reach the app unchanged; it also writes them to disk, for ffmpeg to decode.
#include "ws.h"
int t_open(ws_conn *ws, const char *url, tls_cancel_fn cancel, void *ctx);
int t_send(ws_conn *ws, int opcode, const void *data, size_t len);
int t_recv(ws_conn *ws, int timeout_ms);
void t_close(ws_conn *ws, uint16_t code);
#define ws_open_cancel t_open
#define ws_send t_send
#define ws_recv t_recv
#define ws_close t_close
#include "../ui/watch.c"
#include "dave/external_sender_wrapper.h"
#include <assert.h>
#include <stdarg.h>
#include <time.h>

#define ME "1234123412341234"
#define OWNER "5678567856785678"
#define SERVER "1190000000000000900"

void log_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    if (getenv("V")) vprintf(fmt, ap), puts("");
    va_end(ap);
}
int64_t tls_now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
void tls_close(tls_conn *c) { (void)c; }
static _Atomic int in_call = 1, pokes;
void gateway_poke(void) { pokes++; }
int voice_wanted(void) { return in_call; }
int voice_current(char g[32], char c[32], char u[32], char s[64])
{
    strcpy(g, "40"), strcpy(c, "42"), strcpy(u, ME), strcpy(s, "session");
    return in_call;
}

// ---- the server: the control
static pthread_mutex_t slock = PTHREAD_MUTEX_INITIALIZER;
typedef struct { int kind; size_t len; uint8_t *data; } message;
static message to_us[32];
static int to_us_n, opened, closed, wanted, ready_said;
static uint8_t secret[32];
static int udp_server = -1;
static DAVEExternalSenderHandle ext;
static DAVESessionHandle owner;
static DAVEEncryptorHandle enc;
static _Atomic int streaming;

static void queue_message(int kind, const void *data, size_t len)
{
    pthread_mutex_lock(&slock);
    message m = {kind, len, malloc(len + 1)};
    memcpy(m.data, data, len), m.data[len] = 0;
    assert(to_us_n < 32);
    to_us[to_us_n++] = m;
    pthread_mutex_unlock(&slock);
}
static void queue_text(const char *s) { queue_message(WS_TEXT, s, strlen(s)); }
static void queue_bin(int op_code, const uint8_t *head, size_t head_n, const uint8_t *p, size_t n)
{
    static uint16_t seq;
    uint8_t *b = malloc(3 + head_n + n);
    b[0] = (uint8_t)(++seq >> 8), b[1] = (uint8_t)seq, b[2] = (uint8_t)op_code;
    if (head_n) memcpy(b + 3, head, head_n);
    memcpy(b + 3 + head_n, p, n);
    queue_message(WS_BINARY, b, 3 + head_n + n);
    free(b);
}
static void nothing(const char *a, const char *b, void *u) { (void)u; printf("  DAVE %s: %s\n", a, b); }

int t_open(ws_conn *ws, const char *url, tls_cancel_fn cancel, void *ctx)
{
    (void)ws, (void)cancel, (void)ctx;
    assert(strcmp(url, "wss://stream.example/?v=8") == 0);
    opened++;
    queue_text("{\"op\":8,\"d\":{\"heartbeat_interval\":1000}}");
    return 0;
}
void t_close(ws_conn *ws, uint16_t code) { free(ws->msg), ws->msg = NULL; closed = code; }
int t_recv(ws_conn *ws, int timeout_ms)
{
    for (int i = 0; i <= timeout_ms; i += 2) {
        pthread_mutex_lock(&slock);
        if (to_us_n) {
            message m = to_us[0];
            memmove(to_us, to_us + 1, (size_t)--to_us_n * sizeof *to_us);
            pthread_mutex_unlock(&slock);
            free(ws->msg);
            ws->msg = m.data, ws->msg_len = m.len;
            return m.kind;
        }
        pthread_mutex_unlock(&slock);
        usleep(2000);
    }
    return 0;
}
int t_send(ws_conn *ws, int opcode, const void *data, size_t len)
{
    (void)ws;
    if (opcode == WS_BINARY) {
        const uint8_t *p = data;
        if (p[0] != 26) return 0;
        // our key package: the one who streams adds us to the group, we get the "welcome"
        const char *ids[] = {OWNER, ME};
        uint8_t *proposal = NULL, *both = NULL, *commit = NULL, *welcome = NULL;
        size_t a = 0, b = 0, c = 0, d = 0;
        daveExternalSenderProposeAdd(ext, 0, (uint8_t *)p + 1, len - 1, &proposal, &a);
        daveSessionProcessProposals(owner, proposal, a, ids, 2, &both, &b);
        assert(both && b);
        daveExternalSenderSplitCommitWelcome(ext, both, b, &commit, &c, &welcome, &d);
        DAVECommitResultHandle r = daveSessionProcessCommit(owner, commit, c);
        assert(r && !daveCommitResultIsFailed(r));
        daveCommitResultDestroy(r);
        DAVEKeyRatchetHandle k = daveSessionGetKeyRatchet(owner, OWNER);
        daveEncryptorSetKeyRatchet(enc, k);
        daveKeyRatchetDestroy(k);
        const uint8_t transition[2] = {0, 7};
        queue_bin(30, transition, 2, welcome, d);
        daveFree(proposal), daveFree(both), daveFree(commit), daveFree(welcome);
        return 0;
    }
    cJSON *m = cJSON_ParseWithLength(data, len), *d = cJSON_GetObjectItem(m, "d");
    const int code = cJSON_GetObjectItem(m, "op")->valueint;
    char text[1024];
    if (code == 0) {
        assert(strcmp(str(d, "server_id"), SERVER) == 0 && strcmp(str(d, "token"), "token") == 0 && strcmp(str(d, "session_id"), "session") == 0);
        struct sockaddr_in a;
        socklen_t n = sizeof a;
        getsockname(udp_server, (struct sockaddr *)&a, &n);
        snprintf(text, sizeof text, "{\"op\":2,\"d\":{\"ssrc\":77,\"ip\":\"127.0.0.1\",\"port\":%d,\"modes\":[\"aead_aes256_gcm_rtpsize\"],\"streams\":[{\"ssrc\":78,\"rtx_ssrc\":79}]}}", ntohs(a.sin_port));
        queue_text(text);
    } else if (code == 1) {
        char *codecs = cJSON_PrintUnformatted(cJSON_GetObjectItem(d, "codecs"));
        assert(strstr(codecs, "H264") && !strstr(codecs, "AV1") && !strstr(codecs, "H265"));
        free(codecs);
        int at = snprintf(text, sizeof text, "{\"op\":4,\"d\":{\"video_codec\":\"H264\",\"dave_protocol_version\":1,\"mode\":\"aead_aes256_gcm_rtpsize\",\"secret_key\":[");
        for (int i = 0; i < 32; i++) at += snprintf(text + at, sizeof text - (size_t)at, "%s%d", i ? "," : "", secret[i]);
        snprintf(text + at, sizeof text - (size_t)at, "]}}");
        uint8_t *e = NULL;
        size_t n = 0;
        daveExternalSenderGetMarshalledExternalSender(ext, &e, &n);
        queue_bin(25, NULL, 0, e, n);
        daveFree(e);
        queue_text("{\"op\":11,\"d\":{\"user_ids\":[\"" OWNER "\"]}}");
        queue_text(text);
        queue_text("{\"op\":12,\"d\":{\"user_id\":\"" OWNER "\",\"audio_ssrc\":500,\"video_ssrc\":501,\"streams\":[{\"ssrc\":501,\"rtx_ssrc\":502,\"max_framerate\":30,\"max_resolution\":{\"type\":\"source\",\"width\":0,\"height\":0}}]}}");
    } else if (code == 15) {
        wanted += cJSON_GetObjectItem(d, "501") != NULL;
    } else if (code == 23) {
        ready_said = cJSON_GetObjectItem(d, "transition_id")->valueint;
        streaming = 1; // only now does the server send the pictures
    } else if (code == 3) {
        queue_text("{\"op\":6,\"d\":{}}");
    }
    cJSON_Delete(m);
    return 0;
}

// ---- the server: the packets
static uint8_t *movie;
static size_t movie_len, au_at[2000], au_n;
static voice_rtx_cache *sent;
static struct sockaddr_in us;
static socklen_t us_len;
static uint32_t counter_out;
static uint16_t video_seq = 65300, rtx_seq = 10;
static unsigned lost, nacks, plis, reports, resent;
static int lose = 10; // per thousand

static void sealed_send(const uint8_t *p, size_t n)
{
    uint8_t out[2000];
    const size_t k = voice_gcm_seal(secret, ++counter_out, p, n, out, sizeof out);
    assert(k);
    sendto(udp_server, out, k, 0, (struct sockaddr *)&us, us_len);
}
static void rtp(int pt, uint32_t ssrc, uint16_t seq, uint32_t ts, int marker, const uint8_t *payload, size_t n)
{
    uint8_t p[1600] = {0x90, (uint8_t)(marker << 7 | pt), (uint8_t)(seq >> 8), (uint8_t)seq}; // with an extension, like Discord
    for (int i = 0; i < 4; i++) p[4 + i] = (uint8_t)(ts >> (24 - 8 * i)), p[8 + i] = (uint8_t)(ssrc >> (24 - 8 * i));
    p[12] = 0xbe, p[13] = 0xde, p[15] = 1, p[16] = 0x10, p[17] = 0xff;
    memcpy(p + 20, payload, n);
    sealed_send(p, 20 + n);
}
static uint32_t ts_now;
static void emit(void *u, const uint8_t *p, size_t n, int marker)
{
    (void)u;
    assert(voice_rtx_store(sent, video_seq, ts_now, marker, p, n));
    if (rand() % 1000 < lose) lost++;
    else rtp(PT_H264, 501, video_seq, ts_now, marker, p, n);
    video_seq++;
}
static void hear(void)
{
    uint8_t in[2000], p[2000];
    for (ssize_t n; (n = recvfrom(udp_server, in, sizeof in, MSG_DONTWAIT, (struct sockaddr *)&us, &us_len)) > 0;) {
        if (n == 74 && in[0] == 0 && in[1] == 1) { // who we are
            uint8_t rep[74] = {0, 2, 0, 70};
            memcpy(rep + 4, in + 4, 4), strcpy((char *)rep + 8, "127.0.0.1");
            memcpy(rep + 72, &us.sin_port, 2);
            sendto(udp_server, rep, 74, 0, (struct sockaddr *)&us, us_len);
            continue;
        }
        const size_t len = voice_gcm_open_rtcp(secret, in, (size_t)n, p, sizeof p);
        assert(len >= 8);
        rtcp_stats st = {0};
        uint16_t again[RTCP_NACK_MAX];
        size_t count = 0;
        assert(rtcp_parse_nacks(p, len, 501, &st, again, RTCP_NACK_MAX, &count) == 0);
        nacks += (unsigned)count, plis += st.pli, reports += st.reports;
        for (size_t i = 0; i < count; i++) {
            const voice_rtx_packet *old = voice_rtx_find(sent, again[i]);
            uint8_t r[1400];
            if (!old) continue;
            const size_t k = voice_rtx_build(old, PT_H264_RTX, 502, rtx_seq++, r, sizeof r);
            if (rand() % 100 < 90) sealed_send(r, k), resent++;
        }
    }
}
static void *sfu(void *speed)
{
    static uint8_t big[2 << 20];
    us_len = sizeof us;
    while (!streaming) hear(), usleep(500);
    for (size_t i = 0; i < au_n; i++) {
        size_t n = 0;
        ts_now = (uint32_t)i * 3000;
        assert(daveEncryptorEncrypt(enc, DAVE_MEDIA_TYPE_VIDEO, 501, movie + au_at[i], au_at[i + 1] - au_at[i], big, sizeof big, &n) == DAVE_ENCRYPTOR_RESULT_CODE_SUCCESS);
        h264_packetize(big, n, VOICE_VIDEO_MTU, emit, NULL);
        uint8_t opus[60], secret_opus[200];
        for (int k = 0; k < 60; k++) opus[k] = (uint8_t)(i + (size_t)k);
        assert(daveEncryptorEncrypt(enc, DAVE_MEDIA_TYPE_AUDIO, 500, opus, 60, secret_opus, sizeof secret_opus, &n) == DAVE_ENCRYPTOR_RESULT_CODE_SUCCESS);
        rtp(PT_OPUS, 500, (uint16_t)i, (uint32_t)i * 960, 0, secret_opus, n);
        for (int k = 0; k < (int)(intptr_t)speed; k++) hear(), usleep(1000);
    }
    for (int k = 0; k < 300; k++) hear(), usleep(2000); // the last retransmissions
    return NULL;
}

// ---- the app
static int app_fd;
static void *serve_main(void *arg) { watch_serve((int)(intptr_t)arg, OWNER); shutdown((int)(intptr_t)arg, SHUT_RDWR); close((int)(intptr_t)arg); return NULL; }
static pthread_t open_app(void)
{
    int pair[2];
    pthread_t t;
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    app_fd = pair[0];
    pthread_create(&t, NULL, serve_main, (void *)(intptr_t)pair[1]);
    char line[200];
    size_t n = 0;
    while (n < 4 || memcmp(line + n - 4, "\r\n\r\n", 4) != 0) assert(recv(app_fd, line + n++, 1, 0) == 1);
    return t;
}
static int read_record(uint8_t *type, uint8_t *flags, uint32_t *ts, uint8_t **data, uint32_t *len)
{
    uint8_t h[WATCH_HEAD];
    if (recv(app_fd, h, sizeof h, MSG_WAITALL) != sizeof h) return 0;
    *type = h[0], *flags = h[1];
    memcpy(len, h + 4, 4), memcpy(ts, h + 8, 4);
    *data = realloc(*data, *len + 1);
    assert(recv(app_fd, *data, *len, MSG_WAITALL) == (ssize_t)*len);
    (*data)[*len] = 0;
    return 1;
}
static void gateway(const char *type, const char *json)
{
    cJSON *d = cJSON_Parse(json);
    stream_on_dispatch(type, d);
    cJSON_Delete(d);
}
static int op_taken(const char *key)
{
    cJSON *m = stream_take_gateway();
    const int code = m ? cJSON_GetObjectItem(m, "op")->valueint : 0;
    assert(!m || strcmp(str(cJSON_GetObjectItem(m, "d"), "stream_key"), key) == 0);
    cJSON_Delete(m);
    return code;
}

int main(int argc, char **argv)
{
    assert(argc > 2);
    FILE *f = fopen(argv[1], "rb"), *out = fopen(argv[2], "wb");
    assert(f && out);
    fseek(f, 0, SEEK_END), movie_len = (size_t)ftell(f), rewind(f);
    movie = malloc(movie_len);
    assert(fread(movie, 1, movie_len, f) == movie_len);
    fclose(f);
    for (size_t i = 0; i + 5 < movie_len; i++) // each picture starts with a delimiter (NAL 9)
        if (movie[i] == 0 && movie[i + 1] == 0 && movie[i + 2] == 0 && movie[i + 3] == 1 && (movie[i + 4] & 31) == 9) au_at[au_n++] = i;
    au_at[au_n] = movie_len;
    srand(7);
    for (int i = 0; i < 32; i++) secret[i] = (uint8_t)(i * 7 + 1);
    sent = calloc(1, sizeof *sent);
    udp_server = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    const int room = 4 << 20;
    setsockopt(udp_server, SOL_SOCKET, SO_SNDBUF, &room, sizeof room);
    assert(bind(udp_server, (struct sockaddr *)&a, sizeof a) == 0);
    const uint64_t group = strtoull(SERVER, NULL, 10) - 1;
    ext = daveExternalSenderCreate(group);
    owner = daveSessionCreate(NULL, "", nothing, NULL);
    uint8_t *e = NULL;
    size_t n = 0;
    daveExternalSenderGetMarshalledExternalSender(ext, &e, &n);
    daveSessionSetExternalSender(owner, e, n);
    daveFree(e);
    daveSessionInit(owner, 1, group, OWNER);
    enc = daveEncryptorCreate();
    daveEncryptorAssignSsrcToCodec(enc, 501, DAVE_CODEC_H264);
    daveEncryptorAssignSsrcToCodec(enc, 500, DAVE_CODEC_OPUS);
    daveEncryptorSetPassthroughMode(enc, false);

    static const char key[] = "guild:40:42:" OWNER;
    uint8_t type, flags, *data = NULL;
    uint32_t ts, len;
    pthread_t server, app = open_app();
    assert(read_record(&type, &flags, &ts, &data, &len) && type == 'S' && strstr((char *)data, "connecting"));
    while (!pokes) usleep(1000);
    assert(op_taken(key) == 20 && op_taken(key) == 0);
    pthread_create(&server, NULL, sfu, (void *)(intptr_t)8);
    gateway("STREAM_CREATE", "{\"stream_key\":\"guild:1:2:3\",\"rtc_server_id\":\"5\"}"); // someone else's
    gateway("STREAM_CREATE", "{\"stream_key\":\"guild:40:42:" OWNER "\",\"rtc_server_id\":\"" SERVER "\"}");
    assert(!opened);
    gateway("STREAM_SERVER_UPDATE", "{\"stream_key\":\"guild:40:42:" OWNER "\",\"endpoint\":\"stream.example\",\"token\":\"token\"}");

    size_t pictures = 0, sounds = 0, holes = 0;
    int64_t last = -1;
    while (read_record(&type, &flags, &ts, &data, &len)) {
        if (type == 'A') {
            sounds++;
            assert(len == 60 && data[0] == (uint8_t)(ts / 960) && data[59] == (uint8_t)(ts / 960 + 59));
        } else if (type == 'V') {
            const size_t i = ts / 3000;
            assert((int64_t)i > last && i < au_n);
            // The same NAL units; the start codes are all four bytes now.
            size_t x = 0, y = 0, xn, yn;
            for (;;) {
                const uint8_t *p = h264_next_nal(movie + au_at[i], au_at[i + 1] - au_at[i], &x, &xn), *q = h264_next_nal(data, len, &y, &yn);
                assert(!p == !q);
                if (!p) break;
                assert(xn == yn && memcmp(p, q, xn) == 0);
            }
            if ((int64_t)i != last + 1) assert(flags & 1), holes++;
            last = (int64_t)i;
            pictures++;
            fwrite(data, 1, len, out);
            if (i + 1 == au_n) gateway("STREAM_DELETE", "{\"stream_key\":\"guild:40:42:" OWNER "\",\"reason\":\"stream_ended\"}");
        } else {
            assert(strstr((char *)data, "The stream ended."));
        }
    }
    fclose(out);
    pthread_join(app, NULL), close(app_fd);
    pthread_join(server, NULL);
    printf("     %zu of %zu pictures, %zu gaps, %zu sounds; %u packets lost, %u requested, %u resent, %u keys requested, %u reports\n", pictures, au_n, holes, sounds, lost, nacks, resent, plis, reports);
    assert(pictures * 100 >= au_n * 95 && sounds * 100 >= au_n * 97 && lost > 10 && resent > 10 && plis >= 1 && reports >= 1);
    assert(wanted >= 1 && ready_said == 7 && closed == 1000 && op_taken(key) == 19);

    // The app closes while we connect: everything is cleaned up quickly, and Discord is told.
    opened = 0;
    app = open_app();
    assert(read_record(&type, &flags, &ts, &data, &len));
    const int64_t began = tls_now_ms();
    close(app_fd);
    pthread_join(app, NULL);
    assert(tls_now_ms() - began < 1500 && op_taken(key) == 20 && op_taken(key) == 19 && !opened);
    // Without a call: says why, without asking for anything.
    in_call = 0;
    app = open_app();
    assert(read_record(&type, &flags, &ts, &data, &len) && strstr((char *)data, "Join the call first."));
    assert(!read_record(&type, &flags, &ts, &data, &len));
    pthread_join(app, NULL), close(app_fd);
    assert(op_taken(key) == 0);
    free(data), free(movie), free(sent);
    daveEncryptorDestroy(enc), daveSessionDestroy(owner), daveExternalSenderDestroy(ext);
    puts("watch_test: ok");
    return 0;
}
