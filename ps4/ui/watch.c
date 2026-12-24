// SPDX-License-Identifier: AGPL-3.0-or-later
// Three threads: the request's (watch_serve, sends to the app), the control connection's
// (conn_main) and the packets' (media_main). The gateway starts it: op 20, then STREAM_CREATE
// and STREAM_SERVER_UPDATE. The side that sends a stream is in dcord's src/stream.c.
#include "watch.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cJSON.h>
#include <dave/dave.h>
#include <mbedtls/gcm.h>

#include "gateway.h"
#include "json_num.h"
#include "log.h"
#include "rtp_in.h"
#include "stream.h"
#include "tls.h"
#include "voice.h"
#include "voice_proto.h"
#include "ws.h"

#define IDS 32
#define MAX_USERS 99
#define PT_OPUS 120
#define PT_H264 101
#define PT_H264_RTX 102
#define ANSWER_MS 12000 // how long we wait for Discord to give us the stream
#define PICTURE_MS 15000 // and the first picture

typedef struct { uint8_t type, flags; uint32_t len, ts; uint8_t *data; } record;
#define QUEUE 160 // about a second and a half

typedef struct {
    char key[160], owner[IDS], self[IDS], session[64], server[IDS], endpoint[256], token[256];
    ws_conn ws;
    int udp;
    uint32_t ssrc;
    uint8_t secret[32];
    int64_t seq_ack, hb_ms, next_hb;
    int hb_acked;
    char users[MAX_USERS][IDS];
    int n_users, readds;
    // DAVE (dlock): the control thread changes the keys, the packets' one decrypts
    DAVESessionHandle dave;
    DAVEDecryptorHandle dec[2]; // sound, picture
    int dave_version, pending_version, keyed;
    uint8_t ext_sender[512];
    size_t ext_sender_len;
    // the packets
    pthread_t media;
    int media_on;
    rtp_in *video;
    _Atomic uint32_t video_ssrc;
    uint32_t counter, highest;
    int audio_seq;
    unsigned bytes, undecrypted, sounds;
    char why[160];
} viewer;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER, dlock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static viewer *now;        // the one we are watching (lock)
static int connecting;     // its control thread has started
static _Atomic int stop;   // no longer wanted
static _Atomic int key_wanted; // the app could not decode it
static _Atomic int smaller;    // how many times it asked for a smaller picture
static int busy;           // a watch_serve is running
static record queue[QUEUE];
static int q_head, q_count;
static cJSON *gw_queue[4];
static int gw_count;

static const char *str(const cJSON *o, const char *k) { return cJSON_GetStringValue(cJSON_GetObjectItem(o, k)); }
static void copy(char *to, size_t cap, const char *from) { snprintf(to, cap, "%s", from ? from : ""); }

// ---- gateway-ul

static void gw_push(int op, const char *key)
{
    cJSON *m = cJSON_CreateObject();
    cJSON_AddNumberToObject(m, "op", op);
    cJSON_AddStringToObject(cJSON_AddObjectToObject(m, "d"), "stream_key", key);
    pthread_mutex_lock(&lock);
    if (gw_count < 4) gw_queue[gw_count++] = m, m = NULL;
    pthread_mutex_unlock(&lock);
    cJSON_Delete(m);
    gateway_poke();
}

cJSON *stream_take_gateway(void)
{
    pthread_mutex_lock(&lock);
    cJSON *m = NULL;
    if (gw_count) {
        m = gw_queue[0];
        memmove(gw_queue, gw_queue + 1, (size_t)--gw_count * sizeof *gw_queue);
    }
    pthread_mutex_unlock(&lock);
    return m;
}

// ---- the queue to the app

// lock held. When the app does not keep up, pictures are dropped until a key one.
static void push_locked(uint8_t type, uint8_t flags, uint32_t ts, const void *data, size_t len)
{
    if (q_count == QUEUE || !busy) {
        if (now && now->video && type == 'V') rtp_in_need_key(now->video);
        return;
    }
    record r = {type, flags, (uint32_t)len, ts, malloc(len + 1)};
    if (!r.data) return;
    memcpy(r.data, data, len);
    r.data[len] = 0;
    queue[(q_head + q_count++) % QUEUE] = r;
    pthread_cond_broadcast(&changed);
}

static void say(const char *state, const char *why)
{
    char text[200];
    const int n = snprintf(text, sizeof text, "%s\n%s", state, why);
    LOG("watch: %s %s", state, why);
    pthread_mutex_lock(&lock);
    push_locked('S', 0, 0, text, n < (int)sizeof text ? (size_t)n : sizeof text - 1);
    pthread_mutex_unlock(&lock);
}

// ---- the packets

static void send_rtcp(viewer *v, uint8_t *p, size_t len)
{
    uint8_t out[600], nonce[12] = {0}, tag[16];
    if (len < 8 || len + 20 > sizeof out) return;
    const uint32_t n = ++v->counter;
    for (int i = 0; i < 4; i++) nonce[i] = (uint8_t)(n >> (24 - 8 * i));
    mbedtls_gcm_context g;
    mbedtls_gcm_init(&g);
    if (mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, v->secret, 256) == 0 &&
        mbedtls_gcm_crypt_and_tag(&g, MBEDTLS_GCM_ENCRYPT, len - 8, nonce, 12, p, 8, p + 8, out + 8, 16, tag) == 0) {
        memcpy(out, p, 8), memcpy(out + len, tag, 16), memcpy(out + len + 16, nonce, 4);
        send(v->udp, out, len + 20, MSG_NOSIGNAL);
    }
    mbedtls_gcm_free(&g);
}

static size_t rtcp_head(uint8_t *p, int count, int type, size_t len, uint32_t ssrc)
{
    p[0] = (uint8_t)(0x80 | count), p[1] = (uint8_t)type;
    p[2] = (uint8_t)((len / 4 - 1) >> 8), p[3] = (uint8_t)(len / 4 - 1);
    for (int i = 0; i < 4; i++) p[4 + i] = (uint8_t)(ssrc >> (24 - 8 * i));
    return 8;
}
static void be32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (24 - 8 * i)); }

static void ask(viewer *v)
{
    uint16_t seqs[64];
    int key;
    const uint32_t media = v->video_ssrc;
    if (!media) return;
    const size_t n = rtp_in_wants(v->video, tls_now_ms(), seqs, 64, &key);
    uint8_t p[8 + 4 + 64 * 4];
    if (n) { // NACK: one number and 16 more after it
        size_t len = 12;
        be32(p + 8, media);
        for (size_t i = 0; i < n;) {
            const uint16_t first = seqs[i++];
            uint16_t more = 0;
            for (; i < n && (uint16_t)(seqs[i] - first) <= 16; i++) more |= (uint16_t)(1u << (seqs[i] - first - 1));
            p[len] = (uint8_t)(first >> 8), p[len + 1] = (uint8_t)first, p[len + 2] = (uint8_t)(more >> 8), p[len + 3] = (uint8_t)more;
            len += 4;
        }
        rtcp_head(p, 1, 205, len, v->ssrc);
        send_rtcp(v, p, len);
    }
    if (key) { // PLI: a key picture
        rtcp_head(p, 1, 206, 12, v->ssrc);
        be32(p + 8, media);
        send_rtcp(v, p, 12);
    }
}

// We receive, and can take a lot: without this report the server does not know how much to send.
static void report(viewer *v)
{
    uint8_t p[32] = {0};
    const uint32_t media = v->video_ssrc;
    if (!media) return;
    be32(p + 8, media), be32(p + 16, v->highest);
    rtcp_head(p, 1, 201, 32, v->ssrc);
    send_rtcp(v, p, 32);
    uint8_t q[24] = {0}; // REMB: 20 Mbit/s = 78125 << 8
    memcpy(q + 12, "REMB", 4);
    q[16] = 1, q[17] = 8 << 2 | 78125 >> 16, q[18] = (uint8_t)(78125 >> 8), q[19] = (uint8_t)78125;
    be32(q + 20, media);
    rtcp_head(q, 15, 206, 24, v->ssrc);
    send_rtcp(v, q, 24);
}

// Decrypted end to end, into *out (ours, reused). 0: not possible.
static size_t undave(viewer *v, int video, const uint8_t *in, size_t n, uint8_t **out, size_t *cap)
{
    size_t got = 0;
    pthread_mutex_lock(&dlock);
    DAVEDecryptorHandle d = v->dec[video];
    const DAVEMediaType type = video ? DAVE_MEDIA_TYPE_VIDEO : DAVE_MEDIA_TYPE_AUDIO;
    const size_t need = d ? daveDecryptorGetMaxPlaintextByteSize(d, type, n) : 0;
    if (need > *cap) {
        uint8_t *more = realloc(*out, need);
        if (more) *out = more, *cap = need;
    }
    if (d && need <= *cap && daveDecryptorDecrypt(d, type, in, n, *out, *cap, &got) != DAVE_DECRYPTOR_RESULT_CODE_SUCCESS) got = 0;
    pthread_mutex_unlock(&dlock);
    return got;
}

static void on_picture(void *user, const uint8_t *au, size_t n, uint32_t ts, int key)
{
    static uint8_t *plain; // only the packets' thread
    static size_t cap;
    viewer *v = user;
    const size_t got = undave(v, 1, au, n, &plain, &cap);
    if (!got) {
        v->undecrypted++;
        rtp_in_need_key(v->video);
        return;
    }
    pthread_mutex_lock(&lock);
    push_locked('V', (uint8_t)(key != 0), ts, plain, got);
    pthread_mutex_unlock(&lock);
}

static void on_packet(viewer *v, const uint8_t *in, size_t n)
{
    static uint8_t *sound;
    static size_t cap;
    uint8_t p[2048];
    if (n < 12 || n > sizeof p || (in[1] >= 200 && in[1] <= 207)) return; // RTCP: reports, not needed
    const size_t len = voice_gcm_open(v->secret, in, n, p, sizeof p);
    if (!len) return;
    size_t at = 12 + 4 * (size_t)(p[0] & 15), end = len;
    if (p[0] & 0x10) {
        if (at + 4 > end) return;
        at += 4 + 4 * (size_t)(p[at + 2] << 8 | p[at + 3]);
    }
    if (p[0] & 0x20) end -= p[len - 1] <= len ? p[len - 1] : len;
    if (at >= end) return;
    const int marker = p[1] >> 7, type = p[1] & 127;
    uint16_t seq = (uint16_t)(p[2] << 8 | p[3]);
    const uint32_t ts = (uint32_t)p[4] << 24 | (uint32_t)p[5] << 16 | (uint32_t)p[6] << 8 | p[7];
    v->bytes += (unsigned)n;
    if (type == PT_H264) {
        v->video_ssrc = (uint32_t)p[8] << 24 | (uint32_t)p[9] << 16 | (uint32_t)p[10] << 8 | p[11];
        v->highest = seq < 1000 && (v->highest & 0xffff) > 60000 ? ((v->highest >> 16) + 1) << 16 | seq : (v->highest & 0xffff0000u) | seq;
        rtp_in_packet(v->video, seq, ts, marker, p + at, end - at, tls_now_ms());
    } else if (type == PT_H264_RTX && end - at > 2) { // resent: first its original number
        seq = (uint16_t)(p[at] << 8 | p[at + 1]);
        rtp_in_packet(v->video, seq, ts, marker, p + at + 2, end - at - 2, tls_now_ms());
    } else if (type == PT_OPUS && (v->audio_seq < 0 || (int16_t)(uint16_t)(seq - (uint16_t)v->audio_seq) > 0)) {
        v->audio_seq = seq;
        const size_t got = undave(v, 0, p + at, end - at, &sound, &cap);
        if (!got) return;
        v->sounds++;
        pthread_mutex_lock(&lock);
        push_locked('A', 0, ts, sound, got);
        pthread_mutex_unlock(&lock);
    }
}

static void *media_main(void *arg)
{
    viewer *v = arg;
    int64_t asked = 0, reported = 0, logged = tls_now_ms();
    const int64_t began = logged;
    int seen = 0;
    while (!stop && v->media_on) {
        uint8_t in[2048];
        const ssize_t n = recv(v->udp, in, sizeof in, 0); // at most 10 ms (SO_RCVTIMEO)
        if (n > 0) on_packet(v, in, (size_t)n);
        else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) usleep(10000);
        const int64_t t = tls_now_ms();
        if (atomic_exchange(&key_wanted, 0)) rtp_in_need_key(v->video);
        if (t - asked >= 10) asked = t, ask(v);
        if (t - reported >= 1000) reported = t, report(v);
        if (t - logged >= 5000) {
            const rtp_in_stats s = rtp_in_take_stats(v->video);
            LOG("watch: 5 s: %u packets, %u pictures, %u requested again, %u recovered, %u skipped, %u not decrypted, %u sounds, %u kbit/s",
                s.packets, s.frames, s.asked, s.recovered, s.skipped, v->undecrypted, v->sounds, v->bytes * 8 / 5000);
            seen |= s.packets > 0;
            v->bytes = v->undecrypted = v->sounds = 0;
            logged = t;
            if (!seen && t - began > PICTURE_MS) {
                say("failed", "Discord sends no picture for this stream.");
                seen = 1;
            }
        }
    }
    return NULL;
}

// ---- the control connection

static int send_json(viewer *v, cJSON *m)
{
    char *s = cJSON_PrintUnformatted(m);
    cJSON_Delete(m);
    const int r = s ? ws_send(&v->ws, WS_TEXT, s, strlen(s)) : -1;
    free(s);
    return r;
}
static int send_text(viewer *v, char *s)
{
    const int r = s ? ws_send(&v->ws, WS_TEXT, s, strlen(s)) : -1;
    free(s);
    return r;
}
static cJSON *op(int code, cJSON **d)
{
    cJSON *m = cJSON_CreateObject();
    cJSON_AddNumberToObject(m, "op", code);
    *d = cJSON_AddObjectToObject(m, "d");
    return m;
}
static int send_bin(viewer *v, int code, const uint8_t *p, size_t n)
{
    uint8_t *buf = malloc(n + 1);
    const size_t k = buf ? voice_bin_build(buf, n + 1, code, p, n) : 0;
    const int r = k ? ws_send(&v->ws, WS_BINARY, buf, k) : -1;
    free(buf);
    return r;
}
static int fatal(viewer *v, const char *why)
{
    copy(v->why, sizeof v->why, why);
    return -2;
}

static int identify(viewer *v)
{
    cJSON *d, *m = op(0, &d), *s = cJSON_CreateObject();
    cJSON_AddStringToObject(d, "server_id", v->server);
    cJSON_AddStringToObject(d, "user_id", v->self);
    cJSON_AddStringToObject(d, "session_id", v->session);
    cJSON_AddStringToObject(d, "token", v->token);
    cJSON_AddTrueToObject(d, "video");
    cJSON_AddStringToObject(s, "type", "screen");
    cJSON_AddStringToObject(s, "rid", "100");
    cJSON_AddNumberToObject(s, "quality", 100);
    cJSON_AddItemToArray(cJSON_AddArrayToObject(d, "streams"), s);
    cJSON_AddNumberToObject(d, "max_dave_protocol_version", daveMaxSupportedProtocolVersion());
    return send_json(v, m);
}

// Only H.264: the server asks the one who streams for a codec that everyone who watches knows.
static int select_protocol(viewer *v, const char *address, uint16_t port)
{
    cJSON *d, *m = op(1, &d), *data = cJSON_AddObjectToObject(d, "data"), *codecs = cJSON_AddArrayToObject(d, "codecs");
    cJSON *a = cJSON_CreateObject(), *h = cJSON_CreateObject();
    cJSON_AddStringToObject(d, "protocol", "udp");
    cJSON_AddStringToObject(data, "address", address);
    cJSON_AddNumberToObject(data, "port", port);
    cJSON_AddStringToObject(data, "mode", VOICE_MODE_GCM);
    cJSON_AddStringToObject(a, "name", "opus");
    cJSON_AddStringToObject(a, "type", "audio");
    cJSON_AddNumberToObject(a, "priority", 1000);
    cJSON_AddNumberToObject(a, "payload_type", PT_OPUS);
    cJSON_AddItemToArray(codecs, a);
    cJSON_AddStringToObject(h, "name", "H264");
    cJSON_AddStringToObject(h, "type", "video");
    cJSON_AddNumberToObject(h, "priority", 1000);
    cJSON_AddNumberToObject(h, "payload_type", PT_H264);
    cJSON_AddNumberToObject(h, "rtx_payload_type", PT_H264_RTX);
    cJSON_AddTrueToObject(h, "encode");
    cJSON_AddTrueToObject(h, "decode");
    cJSON_AddItemToArray(codecs, h);
    return send_json(v, m);
}

// We want the stream at its full quality; if it is too large for the console, 1080p and then 720p.
static int want_media(viewer *v, uint32_t ssrc)
{
    const int level = smaller, quality = level > 1 ? 50 : 100;
    cJSON *d, *m = op(15, &d);
    cJSON_AddNumberToObject(d, "any", quality);
    if (ssrc) {
        char name[16];
        snprintf(name, sizeof name, "%u", ssrc);
        cJSON_AddNumberToObject(d, name, quality);
        cJSON_AddNumberToObject(cJSON_AddObjectToObject(d, "pixelCounts"), name, level > 1 ? 1280.0 * 720.0 : 1920.0 * 1080.0);
    }
    return send_json(v, m);
}

static int on_ready(viewer *v, cJSON *d)
{
    int gcm = 0;
    cJSON *m;
    cJSON_ArrayForEach(m, cJSON_GetObjectItem(d, "modes")) gcm |= cJSON_IsString(m) && strcmp(m->valuestring, VOICE_MODE_GCM) == 0;
    if (!gcm) return fatal(v, "Discord's stream server offered no setup Dcord supports.");
    v->ssrc = (uint32_t)json_int(d, "ssrc", 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)json_int(d, "port", 0))};
    char address[64];
    uint16_t port = 0;
    v->udp = inet_pton(AF_INET, str(d, "ip") ? str(d, "ip") : "", &a.sin_addr) == 1 ? socket(AF_INET, SOCK_DGRAM, 0) : -1;
    struct timeval wait = {.tv_sec = 1};
    if (v->udp >= 0) {
        setsockopt(v->udp, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
        // A key picture comes all at once; the console may refuse a buffer that is too large.
        int room = 1 << 20;
        while (setsockopt(v->udp, SOL_SOCKET, SO_RCVBUF, &room, sizeof room) != 0 && room > 1 << 16) room /= 2;
        LOG("watch: %d KB for packets", room >> 10);
    }
    int found = 0;
    if (v->udp >= 0 && connect(v->udp, (struct sockaddr *)&a, sizeof a) == 0) {
        uint8_t req[74], rep[74];
        voice_ip_discovery_request(req, v->ssrc);
        for (int i = 0; i < 5 && !found && !stop; i++)
            found = send(v->udp, req, sizeof req, 0) == (ssize_t)sizeof req && recv(v->udp, rep, sizeof rep, 0) == (ssize_t)sizeof rep &&
                    voice_ip_discovery_parse(rep, sizeof rep, address, &port) == 0;
    }
    if (!found) return fatal(v, "Could not reach Discord's stream server.");
    wait = (struct timeval){.tv_usec = 10000};
    setsockopt(v->udp, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    return select_protocol(v, address, port) == 0 ? 0 : -1;
}

static void dave_failed(const char *source, const char *reason, void *user)
{
    (void)user;
    LOG("watch: DAVE %s: %s", source ? source : "?", reason ? reason : "?");
}

// dlock held. The keys of the one who streams, from the current group.
static void take_keys(viewer *v)
{
    for (int i = 0; i < 2; i++) {
        if (!v->dec[i]) v->dec[i] = daveDecryptorCreate();
        if (!v->dec[i]) continue;
        daveDecryptorTransitionToPassthroughMode(v->dec[i], v->dave_version == 0);
        DAVEKeyRatchetHandle r = v->dave && v->dave_version > 0 && v->keyed ? daveSessionGetKeyRatchet(v->dave, v->owner) : NULL;
        if (r) {
            daveDecryptorTransitionToKeyRatchet(v->dec[i], r);
            daveKeyRatchetDestroy(r);
        }
    }
}

// dlock held.
static void dave_start(viewer *v, int version)
{
    v->dave_version = v->pending_version = version;
    if (version > 0 && !v->dave) v->dave = daveSessionCreate(NULL, "", dave_failed, NULL);
    if (version > 0 && v->dave) { // the stream's group: rtc_server_id - 1
        daveSessionInit(v->dave, (uint16_t)version, strtoull(v->server, NULL, 10) - 1, v->self);
        if (v->ext_sender_len) daveSessionSetExternalSender(v->dave, v->ext_sender, v->ext_sender_len);
    }
    take_keys(v);
}

static int send_key_package(viewer *v)
{
    uint8_t *kp = NULL;
    size_t len = 0;
    pthread_mutex_lock(&dlock);
    if (v->dave) daveSessionGetMarshalledKeyPackage(v->dave, &kp, &len);
    pthread_mutex_unlock(&dlock);
    const int r = kp ? send_bin(v, 26, kp, len) : 0;
    daveFree(kp);
    return r;
}

static int on_session(viewer *v, cJSON *d)
{
    cJSON *k = cJSON_GetObjectItem(d, "secret_key");
    if (cJSON_GetArraySize(k) != 32) return fatal(v, "Discord's stream server sent a bad key.");
    for (int i = 0; i < 32; i++) v->secret[i] = (uint8_t)json_item_int(cJSON_GetArrayItem(k, i), 0);
    pthread_mutex_lock(&dlock);
    dave_start(v, (int)json_int(d, "dave_protocol_version", 0));
    pthread_mutex_unlock(&dlock);
    LOG("watch: session ready, picture %s, DAVE %d", str(d, "video_codec") ? str(d, "video_codec") : "?", v->dave_version);
    if (!v->media_on) {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 512 * 1024);
        v->media_on = 1;
        if (pthread_create(&v->media, &attr, media_main, v) != 0) v->media_on = 0;
        pthread_attr_destroy(&attr);
        if (!v->media_on) return fatal(v, "Not enough memory to watch.");
    }
    return want_media(v, v->video_ssrc) == 0 ? send_key_package(v) : -1;
}

static size_t recognized(viewer *v, const char *ids[MAX_USERS + 1])
{
    size_t n = 0;
    int me = 0;
    for (int i = 0; i < v->n_users; i++) {
        ids[n++] = v->users[i];
        me |= strcmp(v->users[i], v->self) == 0;
    }
    if (!me) ids[n++] = v->self;
    return n;
}
static void user(viewer *v, const char *id, int here)
{
    int i = 0;
    while (i < v->n_users && strcmp(v->users[i], id) != 0) i++;
    if (here && i == v->n_users && i < MAX_USERS) copy(v->users[v->n_users++], IDS, id);
    else if (!here && i < v->n_users) memmove(v->users[i], v->users[i + 1], (size_t)(--v->n_users - i) * IDS);
}

static void on_binary(viewer *v, const uint8_t *msg, size_t len)
{
    voice_bin b;
    if (voice_bin_parse(msg, len, &b) != 0) return;
    if (b.seq >= 0) v->seq_ack = b.seq;
    const char *ids[MAX_USERS + 1];
    const size_t n = recognized(v, ids);
    if (b.op == 25) {
        pthread_mutex_lock(&dlock);
        if (b.len <= sizeof v->ext_sender) memcpy(v->ext_sender, b.payload, v->ext_sender_len = b.len);
        if (v->dave) daveSessionSetExternalSender(v->dave, b.payload, b.len);
        pthread_mutex_unlock(&dlock);
    } else if (b.op == 27 && v->dave && b.len >= 2) {
        uint8_t *out = NULL;
        size_t out_len = 0;
        pthread_mutex_lock(&dlock);
        daveSessionProcessProposals(v->dave, b.payload, b.len, ids, n, &out, &out_len);
        pthread_mutex_unlock(&dlock);
        if (out && out_len) send_bin(v, 28, out, out_len);
        if (out) daveFree(out);
    } else if ((b.op == 29 || b.op == 30) && v->dave && b.len >= 2) {
        const int64_t id = b.payload[0] << 8 | b.payload[1];
        int failed;
        pthread_mutex_lock(&dlock);
        if (b.op == 29) {
            DAVECommitResultHandle r = daveSessionProcessCommit(v->dave, b.payload + 2, b.len - 2);
            failed = !r || daveCommitResultIsFailed(r);
            if (r) daveCommitResultDestroy(r);
        } else {
            DAVEWelcomeResultHandle r = daveSessionProcessWelcome(v->dave, b.payload + 2, b.len - 2, ids, n);
            failed = !r;
            if (r) daveWelcomeResultDestroy(r);
        }
        if (!failed) v->keyed = 1, take_keys(v);
        pthread_mutex_unlock(&dlock);
        LOG("watch: DAVE %s %s, %d in stream", b.op == 29 ? "commit" : "welcome", failed ? "refused" : "ok", v->n_users);
        if (failed) {
            if (v->readds++ < 3) send_text(v, voice_json_transition(31, id));
            return;
        }
        v->readds = 0;
        if (id) send_text(v, voice_json_transition(23, id));
    }
}

static int on_text(viewer *v, const char *json)
{
    cJSON *m = cJSON_Parse(json), *d = cJSON_GetObjectItem(m, "d"), *u;
    if (!m) return 0;
    v->seq_ack = json_int(m, "seq", v->seq_ack);
    int r = 0;
    switch ((int)json_int(m, "op", -1)) {
    case 8:
        v->hb_ms = json_int(d, "heartbeat_interval", 5000);
        if (v->hb_ms < 1000) v->hb_ms = 1000;
        v->next_hb = tls_now_ms() + v->hb_ms;
        break;
    case 2: r = on_ready(v, d); break;
    case 4: r = on_session(v, d); break;
    case 6: v->hb_acked = 1; break;
    case 11:
        cJSON_ArrayForEach(u, cJSON_GetObjectItem(d, "user_ids")) if (cJSON_IsString(u)) user(v, u->valuestring, 1);
        break;
    case 12: // someone's picture: here it is the one who streams
        if (str(d, "user_id")) user(v, str(d, "user_id"), 1);
        if (json_int(d, "video_ssrc", 0) > 0) {
            v->video_ssrc = (uint32_t)json_int(d, "video_ssrc", 0);
            const cJSON *s = cJSON_GetArrayItem(cJSON_GetObjectItem(d, "streams"), 0), *size = cJSON_GetObjectItem(s, "max_resolution");
            LOG("watch: picture %dx%d (%s), %d fps", (int)json_int(size, "width", 0), (int)json_int(size, "height", 0), str(size, "type") ? str(size, "type") : "?", (int)json_int(s, "max_framerate", 0));
            r = want_media(v, v->video_ssrc);
        }
        break;
    case 13:
        if (str(d, "user_id")) user(v, str(d, "user_id"), 0);
        break;
    case 21: { // moving to another DAVE version
        const int64_t id = json_int(d, "transition_id", 0);
        v->pending_version = (int)json_int(d, "protocol_version", 0);
        if (id) {
            r = send_text(v, voice_json_transition(23, id));
            break;
        }
    } // fallthrough: id 0 applies at once
    case 22:
        pthread_mutex_lock(&dlock);
        v->dave_version = v->pending_version;
        take_keys(v);
        pthread_mutex_unlock(&dlock);
        break;
    case 24: // epoch 1: another group, from zero
        if (json_int(d, "epoch", 0) == 1) {
            pthread_mutex_lock(&dlock);
            if (v->dave) daveSessionDestroy(v->dave);
            v->dave = NULL, v->keyed = 0, v->readds = 0;
            dave_start(v, (int)json_int(d, "protocol_version", 0));
            pthread_mutex_unlock(&dlock);
            r = send_key_package(v);
        }
        break;
    default: break;
    }
    cJSON_Delete(m);
    return r;
}

static int unwanted(void *ctx)
{
    (void)ctx;
    return stop;
}

static void *conn_main(void *arg)
{
    viewer *v = arg;
    char url[400];
    int code = -1;
    snprintf(url, sizeof url, "wss://%s/?v=8", v->endpoint);
    if (ws_open_cancel(&v->ws, url, unwanted, NULL) == 0) {
        code = identify(v);
        v->hb_acked = 1;
        for (int asked = 0; code == 0 && !stop;) {
            const int64_t t = tls_now_ms();
            if (asked != smaller && v->video_ssrc) {
                asked = smaller;
                LOG("watch: too large for the console; asking for a smaller one (%d)", asked);
                if (want_media(v, v->video_ssrc) != 0) {
                    code = -1;
                    break;
                }
            }
            if (v->next_hb && t >= v->next_hb) {
                if (!v->hb_acked || send_text(v, voice_json_heartbeat(t, v->seq_ack)) != 0) {
                    code = -1;
                    break;
                }
                v->hb_acked = 0, v->next_hb = t + v->hb_ms;
            }
            const int got = ws_recv(&v->ws, 100);
            if (got == WS_CLOSE) code = v->ws.close_code ? v->ws.close_code : -1;
            else if (got < 0) code = -1;
            else if (got == WS_BINARY) on_binary(v, v->ws.msg, v->ws.msg_len);
            else if (got == WS_TEXT) code = on_text(v, (const char *)v->ws.msg);
        }
        ws_close(&v->ws, 1000);
    } else {
        tls_close(&v->ws.tls);
    }
    if (!stop) {
        LOG("watch: the connection ended (%d)", code);
        say(code == 4014 || code == 4022 ? "ended" : "failed", code == -2 ? v->why : code == 4014 || code == 4022 ? "The stream ended." : "Lost Discord's stream server.");
    }
    return NULL;
}

// ---- Discord gives us the stream

static pthread_t conn_thread;

void stream_on_dispatch(const char *type, cJSON *d)
{
    const char *key = str(d, "stream_key"), *ended = NULL;
    pthread_mutex_lock(&lock);
    viewer *v = now;
    if (!v || !key || strcmp(key, v->key) != 0) {
        pthread_mutex_unlock(&lock);
        return;
    }
    if (strcmp(type, "STREAM_CREATE") == 0) copy(v->server, sizeof v->server, str(d, "rtc_server_id"));
    if (strcmp(type, "STREAM_SERVER_UPDATE") == 0) copy(v->endpoint, sizeof v->endpoint, str(d, "endpoint")), copy(v->token, sizeof v->token, str(d, "token"));
    if (strcmp(type, "STREAM_DELETE") == 0 && !cJSON_IsTrue(cJSON_GetObjectItem(d, "unavailable"))) {
        const char *why = str(d, "reason") ? str(d, "reason") : "";
        ended = strcmp(why, "stream_full") == 0    ? "The stream is full."
                : strcmp(why, "unauthorized") == 0 ? "Discord does not let this account watch it."
                                                   : "The stream ended.";
        LOG("watch: Discord closed the stream (%s)", why);
    }
    if (!connecting && v->server[0] && v->endpoint[0] && v->token[0]) {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 512 * 1024);
        connecting = pthread_create(&conn_thread, &attr, conn_main, v) == 0;
        pthread_attr_destroy(&attr);
    }
    pthread_mutex_unlock(&lock);
    if (ended) say("ended", ended);
}

// ---- the app

static int send_all(int fd, const void *data, size_t n)
{
    for (const char *p = data; n > 0;) {
        const ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
        if (w <= 0) return -1;
        p += w, n -= (size_t)w;
    }
    return 0;
}

static int send_record(int fd, const record *r)
{
    uint8_t head[WATCH_HEAD] = {r->type, r->flags};
    for (int i = 0; i < 4; i++) head[4 + i] = (uint8_t)(r->len >> 8 * i), head[8 + i] = (uint8_t)(r->ts >> 8 * i);
    return send_all(fd, head, sizeof head) == 0 && send_all(fd, r->data, r->len) == 0 ? 0 : -1;
}

void watch_serve(int fd, const char *user_id)
{
    static const char ok[] = "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n";
    char guild[32], channel[32];
    viewer *v = calloc(1, sizeof *v);
    if (send_all(fd, ok, sizeof ok - 1) != 0 || !v) {
        free(v);
        return;
    }
    pthread_mutex_lock(&lock);
    if (busy) stop = 1; // the previous one makes room
    while (busy) pthread_cond_wait(&changed, &lock);
    busy = 1, stop = key_wanted = smaller = 0, connecting = 0;
    pthread_mutex_unlock(&lock);

    v->udp = -1, v->seq_ack = -1, v->audio_seq = -1;
    v->video = rtp_in_new(on_picture, v);
    copy(v->owner, sizeof v->owner, user_id);
    const int in_call = voice_current(guild, channel, v->self, v->session);
    if (in_call && v->video) {
        snprintf(v->key, sizeof v->key, guild[0] ? "guild:%s:%s:%s" : "call:%s%s:%s", guild, channel, user_id);
        user(v, user_id, 1);
        pthread_mutex_lock(&lock);
        now = v;
        pthread_mutex_unlock(&lock);
        say("connecting", "");
        gw_push(20, v->key);
    } else {
        say("failed", "Join the call first.");
    }
    const int64_t began = tls_now_ms();
    int told = 0, gone = !in_call;
    for (int64_t looked = 0; !stop;) {
        record r = {0};
        pthread_mutex_lock(&lock);
        if (q_count == 0) {
            struct timespec until;
            clock_gettime(CLOCK_REALTIME, &until);
            until.tv_nsec += 100000000;
            if (until.tv_nsec >= 1000000000) until.tv_sec++, until.tv_nsec -= 1000000000;
            pthread_cond_timedwait(&changed, &lock, &until);
        }
        if (q_count) r = queue[q_head], q_head = (q_head + 1) % QUEUE, q_count--;
        const int answered = connecting;
        pthread_mutex_unlock(&lock);
        if (r.data) {
            const int failed = send_record(fd, &r) != 0;
            gone |= r.type == 'S' && strncmp((const char *)r.data, "connecting", 10) != 0;
            free(r.data);
            if (failed) break;
        } else if (gone) {
            break; // and the last word is gone
        }
        const int64_t t = tls_now_ms();
        if (t - looked > 100) { // the app closed, or we left the call
            char byte = 0;
            looked = t;
            if (recv(fd, &byte, 1, MSG_DONTWAIT) == 0 || !voice_wanted()) break;
            if (byte == 'K') key_wanted = 1;
            if (byte == 'L') smaller++, key_wanted = 1;
        }
        if (!answered && !told && in_call && t - began > ANSWER_MS) told = 1, say("failed", "Discord did not open the stream.");
    }
    stop = 1;
    pthread_mutex_lock(&lock);
    now = NULL;
    const int joined = connecting;
    pthread_mutex_unlock(&lock);
    if (in_call) gw_push(19, v->key);
    if (joined) pthread_join(conn_thread, NULL);
    if (v->media_on) v->media_on = 0, pthread_join(v->media, NULL);
    if (v->udp >= 0) close(v->udp);
    for (int i = 0; i < 2; i++)
        if (v->dec[i]) daveDecryptorDestroy(v->dec[i]);
    if (v->dave) daveSessionDestroy(v->dave);
    rtp_in_free(v->video);
    free(v->ws.msg);
    memset(v, 0, sizeof *v);
    free(v);
    pthread_mutex_lock(&lock);
    while (q_count) free(queue[q_head].data), q_head = (q_head + 1) % QUEUE, q_count--;
    busy = 0;
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
    LOG("watch: done");
}
