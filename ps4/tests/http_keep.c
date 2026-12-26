// SPDX-License-Identifier: AGPL-3.0-or-later
// src/http.c with a simulated server: the connection is reused, the body is whole however it is
// split, and a message is never sent twice.
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/tls.h"

typedef struct {
    const char *data;
    size_t len;
} bytes;
#define TEXT(s) {s, sizeof(s) - 1}

// Connection k answers with replies[k][0], [1]… in turn; after the last one the server closes.
static bytes replies[4][8];
static int connects, requests, quiet = 1, step = 1 << 20;
static int64_t fake_now;

typedef struct {
    int k, reply;
    size_t at;
} link_state;
static link_state links[4];
static char wrote[300000]; // what was sent to the server
static size_t wrote_len;

static int64_t t_now(void) { return fake_now; }
static int t_connect(tls_conn *c, const char *host, const char *port, int64_t deadline)
{
    (void)host, (void)port;
    memset(c, 0, sizeof *c);
    c->deadline_ms = deadline;
    c->cancel_ctx = &links[connects];
    links[connects] = (link_state){.k = connects, .reply = -1};
    connects++;
    return 0;
}
static int t_write(tls_conn *c, const void *data, size_t len)
{
    link_state *l = c->cancel_ctx;
    if (wrote_len + len < sizeof wrote) memcpy(wrote + wrote_len, data, len), wrote_len += len, wrote[wrote_len] = 0;
    if (len > 8 && memchr(data, ' ', 8)) { // the request line, not the body
        l->reply++;
        l->at = 0;
        requests++;
    }
    return 0;
}
static int t_read(tls_conn *c, void *buf, size_t len)
{
    link_state *l = c->cancel_ctx;
    const bytes *b = &replies[l->k][l->reply];
    if (!b->data || l->at >= b->len) return 0;
    size_t n = b->len - l->at < len ? b->len - l->at : len;
    if (n > (size_t)step) n = (size_t)step;
    memcpy(buf, b->data + l->at, n);
    l->at += n;
    return (int)n;
}
static int t_quiet(tls_conn *c) { (void)c; return quiet; }
static int closes;
static void t_close(tls_conn *c) { (void)c; closes++; }
static void t_deadline(tls_conn *c, int64_t ms) { c->deadline_ms = ms; }

#define tls_now_ms t_now
#define tls_connect_deadline t_connect
#define tls_write_all t_write
#define tls_read t_read
#define tls_quiet t_quiet
#define tls_close t_close
#define tls_set_deadline t_deadline
#include "../../src/http.c"

char *props_header(void) { return strdup(""); }
void log_printf(const char *fmt, ...) { (void)fmt; }

static void reset(void)
{
    for (int i = 0; i < IDLE_MAX; i++) free(idle[i]), idle[i] = NULL;
    memset(replies, 0, sizeof replies);
    connects = requests = 0;
    quiet = 1;
    fake_now = 1000;
}
static void get(int status, const char *body, size_t len)
{
    http_response r = http_get("cdn.example", "/x");
    assert(r.status == status);
    if (status > 0) assert(r.body_len == len && memcmp(r.body, body, len) == 0 && r.body[len] == 0);
    else assert(!r.body);
    free(r.body);
}

static char heard[400000];
static size_t heard_len, heard_max;
static int hear_piece(void *user, const void *data, size_t len)
{
    assert(user == heard && len && heard_len + len <= sizeof heard);
    memcpy(heard + heard_len, data, len);
    return (heard_len += len) < heard_max; // 0: enough
}
static int any_host(const char *host) { return strcmp(host, "list.example") == 0; }
static int download(const char *answer, size_t len, unsigned long long limit)
{
    reset();
    replies[0][0] = (bytes){answer, len};
    heard_len = 0, wrote_len = 0;
    return http_get_url("https://list.example/games", any_host, limit, hear_piece, heard);
}

static long long told;
static int stop_after = 1 << 30;
static int progress(void *ctx, long long sent)
{
    assert(ctx == &told && sent > told);
    told = sent;
    return sent < stop_after;
}

int main(void)
{
    static const bytes sized = TEXT("HTTP/1.1 200 OK\r\ncontent-length: 5\r\n\r\nhello"),
                       chunked = TEXT("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nab\0\r\n0A;x=1\r\n0123\r\n6789\r\n0\r\nT: v\r\n\r\n"),
                       empty = TEXT("HTTP/1.1 204 No Content\r\n\r\n"), old = TEXT("HTTP/1.0 200 OK\r\n\r\nhello"),
                       closing = TEXT("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 5\r\n\r\nhello"),
                       cut = TEXT("HTTP/1.1 200 OK\r\nContent-Length: 9\r\n\r\nhello"),
                       cut_chunk = TEXT("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhel"),
                       extra = TEXT("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhelloHTTP");
    for (step = 1; step < 100000; step *= 7) { // from one byte per read to everything at once
        reset(); // the same connection, any kind of answer
        replies[0][0] = sized, replies[0][1] = chunked, replies[0][2] = empty, replies[0][3] = sized;
        get(200, "hello", 5);
        get(200, "ab\0" "0123\r\n6789", 13);
        get(204, "", 0);
        get(200, "hello", 5);
        assert(connects == 1 && requests == 4);

        reset(); // those that close are not reused
        replies[0][0] = closing, replies[1][0] = old, replies[2][0] = extra, replies[3][0] = sized;
        for (int i = 0; i < 4; i++) get(200, "hello", 5);
        assert(connects == 4);

        reset(); // cut in half: an error, not a short body
        replies[0][0] = cut, replies[1][0] = cut_chunk;
        get(-1, NULL, 0);
        get(-1, NULL, 0);
    }

    reset(); // the console goes to sleep: nothing stays open, and the next request opens its own
    replies[0][0] = sized, replies[1][0] = sized;
    get(200, "hello", 5);
    closes = 0;
    http_close_idle();
    assert(closes == 1);
    http_close_idle();
    assert(closes == 1);
    get(200, "hello", 5);
    assert(connects == 2 && requests == 2);

    reset(); // closed by the server while idle: noticed before we write
    replies[0][0] = sized, replies[1][0] = sized;
    get(200, "hello", 5);
    quiet = 0;
    get(200, "hello", 5);
    assert(connects == 2 && requests == 2);

    reset(); // closed just as we write: a read is repeated…
    replies[0][0] = sized, replies[1][0] = sized;
    get(200, "hello", 5);
    get(200, "hello", 5);
    assert(connects == 2 && requests == 3);

    reset(); // …a message, never
    replies[0][0] = sized, replies[1][0] = sized;
    get(200, "hello", 5);
    snprintf(idle[0]->host, sizeof idle[0]->host, "discord.com");
    http_response r = http_request("POST", "/channels/1/messages", "{\"content\":\"hello\"}", "t");
    assert(r.status == -1 && !r.body && connects == 1 && requests == 2);

    reset(); // too old
    replies[0][0] = sized, replies[0][1] = sized, replies[1][0] = sized;
    get(200, "hello", 5);
    fake_now += IDLE_MS + 1;
    get(200, "hello", 5);
    assert(connects == 2);

    reset(); // another host, another connection
    replies[0][0] = sized, replies[1][0] = sized;
    get(200, "hello", 5);
    r = http_get("other.example", "/x");
    assert(r.status == 200 && connects == 2);
    free(r.body);

    // The remote-auth exchange: response headers come out, and extra headers replace defaults.
    reset();
    wrote_len = 0, wrote[0] = 0;
    static const bytes with_cookie = TEXT("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n"
                                           "Set-Cookie: __dcfduid=abc; Path=/\r\n\r\n{}");
    replies[0][0] = with_cookie;
    char *heads = NULL;
    r = http_request_extra("GET", "/experiments", NULL, NULL,
                           "Accept: */*\r\nX-Super-Properties: SUPER\r\nX-Test: 1\r\n", &heads);
    assert(r.status == 200 && r.body_len == 2 && memcmp(r.body, "{}", 2) == 0);
    assert(heads && strstr(heads, "Set-Cookie: __dcfduid=abc; Path=/\r\n"));
    assert(strstr(wrote, "GET /api/v9/experiments HTTP/1.1\r\n") && strstr(wrote, "X-Super-Properties: SUPER\r\n"));
    assert(strstr(wrote, "X-Test: 1\r\n"));
    assert(strstr(wrote, "Origin: https://discord.com") != NULL); // still added when not supplied
    {
        const char *p = wrote;
        int seen = 0;
        while ((p = strstr(p, "X-Super-Properties:")) != NULL) seen++, p++;
        assert(seen == 1); // the extra header replaces, not duplicates, the default
    }
    free(heads);
    free(r.body);

    reset();
    wrote_len = 0, wrote[0] = 0;
    static const bytes post_reply = TEXT("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\n{}");
    replies[0][0] = post_reply;
    r = http_request_extra("POST", "/users/@me/remote-auth/login", "{\"ticket\":\"t\"}", NULL,
                           "Content-Type: application/json\r\nX-Super-Properties: SUPER\r\n"
                           "Cookie: __dcfduid=abc; __sdcfduid=def\r\n", NULL);
    assert(r.status == 200 && r.body_len == 2);
    assert(strstr(wrote, "POST /api/v9/users/@me/remote-auth/login HTTP/1.1\r\n"));
    assert(strstr(wrote, "Content-Type: application/json\r\n") && strstr(wrote, "Content-Length: 14\r\n"));
    assert(strstr(wrote, "Cookie: __dcfduid=abc; __sdcfduid=def\r\n") &&
           strstr(wrote, "\r\n\r\n{\"ticket\":\"t\"}"));
    {
        const char *p = wrote;
        int seen_cookie = 0, seen_type = 0;
        while ((p = strstr(p, "Cookie:")) != NULL) seen_cookie++, p++;
        p = wrote;
        while ((p = strstr(p, "Content-Type:")) != NULL) seen_type++, p++;
        assert(seen_cookie == 1 && seen_type == 1);
    }
    free(r.body);

    // A long list, plain or packed by the server: the same bytes, the limit is on what comes out.
    static char list[300000], reply[400000];
    uint32_t dice = 1;
    for (size_t i = 0; i < sizeof list; i++) dice = dice * 1103515245 + 12345, list[i] = (char)('a' + (dice >> 16) % 26 * (dice >> 28 < 5));
    for (int pack = 0; pack < 2; pack++) {
        size_t head_len = (size_t)snprintf(reply, sizeof reply, "HTTP/1.1 200 OK\r\n%s\r\n", pack ? "content-encoding: gzip\r\n" : ""), len = head_len;
        if (pack) {
            z_stream z = {0};
            assert(deflateInit2(&z, 9, Z_DEFLATED, 16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY) == Z_OK);
            z.next_in = (Bytef *)list, z.avail_in = sizeof list, z.next_out = (Bytef *)reply + len, z.avail_out = (uInt)(sizeof reply - len);
            assert(deflate(&z, Z_FINISH) == Z_STREAM_END);
            len += z.total_out;
            deflateEnd(&z);
            assert(len < sizeof list / 2);
        } else {
            memcpy(reply + len, list, sizeof list), len += sizeof list;
        }
        for (step = pack ? 1 : 7; step < 100000; step *= 7) {
            heard_max = sizeof heard;
            assert(download(reply, len, sizeof list) == 200 && heard_len == sizeof list && memcmp(heard, list, sizeof list) == 0);
            assert(strstr(wrote, "\r\nAccept-Encoding: gzip\r\n"));
            assert(download(reply, len, sizeof list - 1) == -1);
            heard_max = 1000; // found what it looked for
            assert(download(reply, len, sizeof list) == -1 && heard_len < 40000 && memcmp(heard, list, heard_len) == 0);
        }
        if (pack) {
            heard_max = sizeof heard;
            assert(download(reply, len - 1, sizeof list) == -1 && download(reply, len / 2, sizeof list) == -1); // cut short
            memset(reply + head_len + 2000, 0xff, 500); // damaged
            assert(download(reply, len, sizeof list) == -1);
        }
    }
    step = 1 << 20;

    // A file uploaded in pieces: whole, in order, with progress; stopped on request; odd addresses refused.
    char path[] = "/tmp/http-put-XXXXXX";
    int fd = mkstemp(path);
    static char body[200001];
    for (size_t i = 0; i < sizeof body; i++) body[i] = (char)('a' + i * i % 23);
    assert(fd >= 0 && write(fd, body, sizeof body) == sizeof body);
    static const bytes stored = TEXT("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n"), full = TEXT("HTTP/1.1 503 Busy\r\nContent-Length: 0\r\n\r\n");
    static const char head[] = "PUT /loc?id=7 HTTP/1.1\r\nHost: up.example\r\n";
    reset();
    replies[0][0] = stored, replies[1][0] = full, replies[2][0] = stored;
    wrote_len = 0, lseek(fd, 0, SEEK_SET);
    assert(http_put_file("https://up.example/loc?id=7", "image/png", fd, sizeof body, progress, &told) == 200 && told == sizeof body);
    char *start = strstr(wrote, "\r\n\r\n");
    assert(strncmp(wrote, head, sizeof head - 1) == 0 && strstr(wrote, "Content-Length: 200001\r\n") && start &&
           wrote_len == (size_t)(start + 4 - wrote) + sizeof body && memcmp(start + 4, body, sizeof body) == 0);
    told = 0, lseek(fd, 0, SEEK_SET);
    assert(http_put_file("https://up.example/loc", "image/png", fd, sizeof body, NULL, NULL) == 503);
    stop_after = 70000, lseek(fd, 0, SEEK_SET);
    assert(http_put_file("https://up.example/loc", "image/png", fd, sizeof body, progress, &told) == -1 && told < (long long)sizeof body);
    assert(http_put_file("http://up.example/loc", "image/png", fd, 1, NULL, NULL) == -1);
    assert(http_put_file("https://up.example/a b", "image/png", fd, 1, NULL, NULL) == -1);
    close(fd), unlink(path);
    reset();
    puts("http_keep_test: ok");
    return 0;
}
