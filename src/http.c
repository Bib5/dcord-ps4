#include "http.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <pthread.h>
#include <unistd.h>
#include <zlib.h>

#include "log.h"
#include "props.h"
#include "tls.h"

#define API_HOST "discord.com"
#define API_BASE "/api/v9"
#define HTTP_MAX_REPLY (16 << 20)

// Overall monotonic transaction deadlines so slow trickling peers cannot hold
// worker threads indefinitely under per-I/O timeouts. Large downloads renew an
// idle deadline on progress, with a separate absolute cap.
static int http_exchange_timeout_ms = 30000;
static int http_download_small_timeout_ms = 60000;
static int http_download_idle_timeout_ms = 60000;
static int http_download_large_timeout_ms = 2 * 60 * 60 * 1000;

// ---- connections kept open: a new one costs a name lookup, three round trips and a key
// exchange, most of the time of a small request. Replies are framed (HTTP/1.1), so the
// connection serves the next request to the same host.
#define IDLE_MAX 8
#define IDLE_MS 300000    // Discord closes a quiet connection after about 400 s (measured)
#define REUSED_WAIT_MS 4000 // a read over an old connection: no answer by then, try a new one
typedef struct {
    tls_conn tls;
    char host[256];
    int64_t used_ms;
} http_conn;
static http_conn *idle[IDLE_MAX];
static pthread_mutex_t idle_lock = PTHREAD_MUTEX_INITIALIZER;

static void conn_free(http_conn *c)
{
    if (!c)
        return;
    tls_close(&c->tls);
    free(c);
}

// The most recent quiet connection to host that is still up, or NULL. Closes the stale ones.
static http_conn *conn_take(const char *host)
{
    for (;;) {
        http_conn *found = NULL, *old = NULL;
        pthread_mutex_lock(&idle_lock);
        int at = -1;
        for (int i = 0; i < IDLE_MAX; i++) {
            if (!idle[i])
                continue;
            if (tls_now_ms() - idle[i]->used_ms > IDLE_MS) {
                old = idle[i];
                idle[i] = NULL;
                break;
            }
            if (strcmp(idle[i]->host, host) == 0 && (at < 0 || idle[i]->used_ms > idle[at]->used_ms))
                at = i;
        }
        if (!old && at >= 0) {
            found = idle[at];
            idle[at] = NULL;
        }
        pthread_mutex_unlock(&idle_lock);
        if (!old && (!found || tls_quiet(&found->tls)))
            return found;
        conn_free(old ? old : found); // expired, or closed by the server meanwhile
    }
}

void http_close_idle(void)
{
    for (int i = 0; i < IDLE_MAX; i++) {
        pthread_mutex_lock(&idle_lock);
        http_conn *c = idle[i];
        idle[i] = NULL;
        pthread_mutex_unlock(&idle_lock);
        if (c) conn_free(c);
    }
}

static void conn_keep(http_conn *c)
{
    c->used_ms = tls_now_ms();
    pthread_mutex_lock(&idle_lock);
    int at = 0;
    for (int i = 0; i < IDLE_MAX; i++) {
        if (!idle[i]) {
            at = i;
            break;
        }
        if (idle[i]->used_ms < idle[at]->used_ms)
            at = i;
    }
    http_conn *old = idle[at];
    idle[at] = c;
    pthread_mutex_unlock(&idle_lock);
    conn_free(old);
}

typedef struct {
    http_conn *c;
    char *buf; // NUL-terminated at len
    size_t len, cap;
} reply_in;

// More of the reply: bytes read, 0 at the end, -1 (transport, deadline, over HTTP_MAX_REPLY).
static int more(reply_in *in)
{
    if (in->cap - in->len < 4096) {
        char *p = in->cap < HTTP_MAX_REPLY ? realloc(in->buf, in->cap * 2) : NULL; // no reply grows the core without end
        if (!p) {
            LOG("http: reply from %s over %d MiB or out of memory", in->c->host, HTTP_MAX_REPLY >> 20);
            return -1;
        }
        in->buf = p;
        in->cap *= 2;
    }
    int r = tls_read(&in->c->tls, in->buf + in->len, in->cap - in->len - 1);
    if (r > 0)
        in->len += (size_t)r;
    in->buf[in->len] = 0;
    return r < 0 ? -1 : r;
}

// Value of a header in head (NUL-terminated after its last line), or NULL.
static const char *header_value(const char *head, const char *name)
{
    const size_t n = strlen(name);
    for (const char *p = strstr(head, "\r\n"); p; p = strstr(p + 2, "\r\n"))
        if (strncasecmp(p + 2, name, n) == 0 && p[2 + n] == ':')
            return p + 3 + n + strspn(p + 3 + n, " \t");
    return NULL;
}

// Joins the chunks of the body that starts at body. The offset where it then ends, or 0.
static size_t unchunk(reply_in *in, size_t body)
{
    size_t out = body, at = body;
    for (;;) {
        char *eol;
        while (!(eol = strstr(in->buf + at, "\r\n")))
            if (in->len - at > 256 || more(in) <= 0)
                return 0;
        char *stop;
        const unsigned long size = strtoul(in->buf + at, &stop, 16);
        if (stop == in->buf + at || size > HTTP_MAX_REPLY)
            return 0;
        at = (size_t)(eol - in->buf) + 2;
        if (size == 0)
            break;
        while (in->len - at < size + 2)
            if (more(in) <= 0)
                return 0;
        memmove(in->buf + out, in->buf + at, size);
        out += size;
        at += size + 2;
    }
    for (;;) { // trailers, then an empty line
        char *eol;
        while (!(eol = strstr(in->buf + at, "\r\n")))
            if (in->len - at > 4096 || more(in) <= 0)
                return 0;
        const size_t next = (size_t)(eol - in->buf) + 2;
        if (next == at + 2) {
            if (next != in->len) // bytes past the reply: not a connection to reuse
                in->c->used_ms = -1;
            return out;
        }
        at = next;
    }
}

// One request over c. *answered: any byte came back; *keep: c can take another request.
// *headers_out, when given, receives a malloc'd copy of the response head (NULL on failure).
static http_response hear(http_conn *c, int64_t deadline, int *answered, int *keep, char **headers_out)
{
    http_response res = {.status = -1};
    *answered = *keep = 0;
    if (headers_out)
        *headers_out = NULL;
    reply_in in = {.c = c, .cap = 16384, .buf = malloc(16384)};
    if (!in.buf)
        return res;
    in.buf[0] = 0;
    char *end;
    while (!(end = strstr(in.buf, "\r\n\r\n")))
        if (more(&in) <= 0) {
            *answered = in.len > 0;
            free(in.buf);
            return res;
        }
    *answered = 1;
    tls_set_deadline(&c->tls, deadline);
    const size_t start = (size_t)(end - in.buf) + 4;
    int status = 0;
    const char was = in.buf[start - 2];
    in.buf[start - 2] = 0;
    sscanf(in.buf, "HTTP/%*s %d", &status);
    const char *length = header_value(in.buf, "Content-Length"), *coding = header_value(in.buf, "Transfer-Encoding"),
               *connection = header_value(in.buf, "Connection");
    const int chunked = coding && strncasecmp(coding, "chunked", 7) == 0;
    const int close = strncmp(in.buf, "HTTP/1.1", 8) != 0 || (connection && strncasecmp(connection, "close", 5) == 0);
    const unsigned long long size = length ? strtoull(length, NULL, 10) : 0;
    in.buf[start - 2] = was;

    size_t stop = 0; // where the body ends, once all of it is here
    if (status == 204 || status == 304) {
        stop = start;
    } else if (chunked) {
        stop = unchunk(&in, start);
    } else if (length && size <= HTTP_MAX_REPLY) {
        int r = 1;
        while (in.len - start < size && (r = more(&in)) > 0) {
        }
        stop = r > 0 ? start + (size_t)size : 0;
    } else if (!length) { // ends at close
        int r;
        while ((r = more(&in)) > 0) {
        }
        stop = r == 0 ? in.len : 0;
    }
    if (!stop) {
        free(in.buf);
        return res;
    }
    *keep = !close && (chunked ? c->used_ms >= 0 : (length || status == 204 || status == 304) && in.len == stop);
    in.buf[stop] = 0;
    if (headers_out) {
        char *head = malloc(start + 1);
        if (head) {
            memcpy(head, in.buf, start);
            head[start] = 0;
            *headers_out = head;
        }
    }
    res = http_parse_reply(in.buf, stop);
    if (res.status < 0)
        LOG("http: bad response from %s", c->host);
    return res;
}

static http_response talk(http_conn *c, const char *head, size_t head_len, const char *body, int64_t deadline,
                          int *answered, int *keep, char **headers_out)
{
    *answered = *keep = 0;
    if (headers_out)
        *headers_out = NULL;
    if (tls_write_all(&c->tls, head, head_len) != 0 || (body && tls_write_all(&c->tls, body, strlen(body)) != 0))
        return (http_response){.status = -1};
    return hear(c, deadline, answered, keep, headers_out);
}

// Sends head (and body) to host, over an open connection when there is one.
static http_response exchange(const char *host, const char *head, size_t head_len, const char *body,
                              char **headers_out)
{
    http_response res = {.status = -1};
    if (headers_out)
        *headers_out = NULL;
    const int64_t deadline = tls_now_ms() + http_exchange_timeout_ms;
    // Only a read is safe to repeat: anything else may have been carried out.
    const int repeatable = strncmp(head, "GET ", 4) == 0;
    for (http_conn *c = conn_take(host);; c = NULL) {
        const int reused = c != NULL;
        if (reused) {
            tls_set_deadline(&c->tls, repeatable ? tls_now_ms() + REUSED_WAIT_MS : deadline);
            c->used_ms = 0;
        } else {
            c = calloc(1, sizeof *c);
            if (!c)
                return res;
            snprintf(c->host, sizeof c->host, "%s", host);
            if (tls_connect_deadline(&c->tls, host, "443", deadline) != 0) {
                conn_free(c);
                return res;
            }
        }
        int answered, keep;
        res = talk(c, head, head_len, body, deadline, &answered, &keep, headers_out);
        if (keep)
            conn_keep(c);
        else
            conn_free(c);
        // Without an answer, the quiet connection was already gone.
        if (res.status >= 0 || !reused || answered || !repeatable)
            return res;
    }
}

http_response http_parse_reply(char *buf, size_t len)
{
    http_response res = {.status = -1};
    char *start = strstr(buf, "\r\n\r\n");
    if (sscanf(buf, "HTTP/%*s %d", &res.status) != 1 || !start) {
        free(buf);
        res.status = -1;
        return res;
    }
    start += 4;
    res.body_len = len - (size_t)(start - buf);
    memmove(buf, start, res.body_len + 1);
    res.body = buf;
    return res;
}

// Non-zero when extra's CRLF-terminated lines already supply this header name.
static int extra_has(const char *extra, const char *name)
{
    const size_t n = strlen(name);
    for (const char *p = extra ? extra : ""; *p;) {
        const char *eol = strstr(p, "\r\n");
        const size_t len = eol ? (size_t)(eol - p) : strlen(p);
        if (len > n && strncasecmp(p, name, n) == 0 && p[n] == ':')
            return 1;
        if (!eol)
            break;
        p = eol + 2;
    }
    return 0;
}

static int append_fmt(char *buf, size_t cap, size_t *used, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + *used, cap - *used, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= cap - *used)
        return -1;
    *used += (size_t)n;
    return 0;
}

http_response http_request_extra(const char *method, const char *path, const char *json, const char *token,
                                 const char *extra_headers, char **response_headers)
{
    if (response_headers)
        *response_headers = NULL;
    char *props = extra_has(extra_headers, "X-Super-Properties") ? NULL : props_header();
    char auth[300] = "";
    if (token)
        snprintf(auth, sizeof auth, "Authorization: %s\r\n", token);
    char head[8192], body_headers[160] = "";
    size_t used = 0, body_used = 0;
    if (append_fmt(head, sizeof head, &used, "%s %s%s HTTP/1.1\r\nHost: %s\r\n", method, API_BASE, path, API_HOST) != 0)
        goto too_large;
    if (!extra_has(extra_headers, "User-Agent") &&
        append_fmt(head, sizeof head, &used, "User-Agent: %s\r\n", USER_AGENT) != 0)
        goto too_large;
    if (!extra_has(extra_headers, "Accept") && append_fmt(head, sizeof head, &used, "Accept: */*\r\n") != 0)
        goto too_large;
    if (json && !extra_has(extra_headers, "Content-Type") &&
        append_fmt(body_headers, sizeof body_headers, &body_used, "Content-Type: application/json\r\n") != 0)
        goto too_large;
    if ((json || strcmp(method, "GET") != 0) && !extra_has(extra_headers, "Content-Length") &&
        append_fmt(body_headers, sizeof body_headers, &body_used, "Content-Length: %zu\r\n",
                   json ? strlen(json) : (size_t)0) != 0)
        goto too_large;
    if (body_used && append_fmt(head, sizeof head, &used, "%s", body_headers) != 0)
        goto too_large;
    if (!extra_has(extra_headers, "Origin") &&
        append_fmt(head, sizeof head, &used, "Origin: https://discord.com\r\n") != 0)
        goto too_large;
    if (!extra_has(extra_headers, "X-Discord-Locale") &&
        append_fmt(head, sizeof head, &used, "X-Discord-Locale: en-US\r\n") != 0)
        goto too_large;
    if (!extra_has(extra_headers, "X-Super-Properties") && props &&
        append_fmt(head, sizeof head, &used, "X-Super-Properties: %s\r\n", props) != 0)
        goto too_large;
    if (extra_headers && append_fmt(head, sizeof head, &used, "%s", extra_headers) != 0)
        goto too_large;
    if (append_fmt(head, sizeof head, &used, "%s\r\n", auth) != 0)
        goto too_large;
    free(props);
    return exchange(API_HOST, head, used, json, response_headers);
too_large:
    free(props);
    return (http_response){.status = -1};
}

http_response http_request(const char *method, const char *path, const char *json, const char *token)
{
    return http_request_extra(method, path, json, token, NULL, NULL);
}

http_response http_get(const char *host, const char *path)
{
    char head[2048];
    int n = snprintf(head, sizeof head, "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: %s\r\n\r\n", path, host,
                     USER_AGENT);
    if (n <= 0 || (size_t)n >= sizeof head)
        return (http_response){.status = -1};
    return exchange(host, head, (size_t)n, NULL, NULL);
}

int http_split_url(const char *url, char host[256], char path[3072])
{
    if (strncmp(url, "https://", 8) != 0)
        return -1;
    const char *h = url + 8, *slash = strchr(h, '/');
    size_t n = slash ? (size_t)(slash - h) : strlen(h);
    if (n == 0 || n >= 256 || strcspn(h, ":@?#") < n || strlen(slash ? slash : "/") >= 3072)
        return -1;
    memcpy(host, h, n);
    host[n] = 0;
    snprintf(path, 3072, "%s", slash ? slash : "/");
    return 0;
}

// One GET: the head is read into buf, then the body goes to sink. 3xx: Location in loc.
// A piece of a gzip reply, unpacked into sink. *got counts what comes out. 0: over limit, damaged, or sink is done.
static int unpack(z_stream *z, char *data, size_t len, unsigned long long *got, unsigned long long limit,
                  http_sink sink, void *user)
{
    char part[16384];
    z->next_in = (Bytef *)data;
    z->avail_in = (uInt)len;
    do {
        z->next_out = (Bytef *)part;
        z->avail_out = sizeof part;
        const int r = inflate(z, Z_NO_FLUSH);
        const size_t n = sizeof part - z->avail_out;
        if ((r != Z_OK && r != Z_STREAM_END && r != Z_BUF_ERROR) || (*got += n) > limit || (n && !sink(user, part, n)))
            return 0;
    } while (z->avail_out == 0);
    return 1;
}

static int get_once(const char *host, const char *path, unsigned long long limit, http_sink sink, void *user,
                    char *loc, size_t loc_cap, int64_t deadline, int idle_ms)
{
    if (tls_now_ms() >= deadline)
        return -1;
    char head[4096]; // GitHub's redirect carries a signed query of about 1 KB
    int n = snprintf(head, sizeof head, "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: %s\r\nAccept: */*\r\n"
                                             "Accept-Encoding: gzip\r\n\r\n", path, host, USER_AGENT);
    if (n <= 0 || (size_t)n >= sizeof head)
        return -1;
    int64_t read_deadline = deadline;
    if (idle_ms && tls_now_ms() + idle_ms < read_deadline)
        read_deadline = tls_now_ms() + idle_ms;
    tls_conn c;
    if (tls_connect_deadline(&c, host, "443", read_deadline) != 0 || tls_write_all(&c, head, (size_t)n) != 0) {
        tls_close(&c);
        return -1;
    }
    char buf[16384];
    size_t len = 0;
    char *end = NULL;
    int status = -1, packed = 0;
    z_stream z = {0};
    unsigned long long got = 0;
    for (;;) {
        if (tls_now_ms() >= deadline) {
            status = -1;
            break;
        }
        int r = tls_read(&c, buf + len, sizeof buf - 1 - len);
        if (r < 0) {
            status = -1;
            break;
        }
        if (r == 0) {
            z.next_out = (Bytef *)buf;
            if (packed && (z.avail_out = 0, inflate(&z, Z_FINISH)) != Z_STREAM_END)
                status = -1; // cut short
            break;
        }
        if (idle_ms) {
            read_deadline = tls_now_ms() + idle_ms;
            if (read_deadline > deadline) read_deadline = deadline;
            tls_set_deadline(&c, read_deadline);
        }
        len += (size_t)r;
        buf[len] = 0;
        if (!end) {
            if (!(end = strstr(buf, "\r\n\r\n"))) {
                if (len == sizeof buf - 1)
                    break; // a head this long is no reply of ours
                continue;
            }
            end += 4;
            if (sscanf(buf, "HTTP/%*s %d", &status) != 1)
                break;
            if (status >= 300 && status < 400) {
                const char *l = strstr(buf, "\r\nLocation: ");
                if (!l)
                    l = strstr(buf, "\r\nlocation: ");
                size_t ln = l ? strcspn(l + 12, "\r\n") : 0;
                if (!l || ln >= loc_cap)
                    status = -1;
                else
                    snprintf(loc, loc_cap, "%.*s", (int)ln, l + 12);
                break;
            }
            if (status != 200)
                break;
            end[-2] = 0;
            const char *coding = header_value(buf, "Content-Encoding");
            packed = coding && strncasecmp(coding, "gzip", 4) == 0;
            if (packed && inflateInit2(&z, 16 + MAX_WBITS) != Z_OK) {
                packed = 0;
                status = -1;
                break;
            }
            size_t body = len - (size_t)(end - buf);
            memmove(buf, end, body);
            len = body;
        }
        if (packed ? !unpack(&z, buf, len, &got, limit, sink, user) : (got += len) > limit || (len && !sink(user, buf, len))) {
            status = -1;
            break;
        }
        len = 0;
    }
    if (packed)
        inflateEnd(&z);
    tls_close(&c);
    return end ? status : -1;
}

int http_get_url(const char *url, int (*allowed)(const char *host), unsigned long long limit, http_sink sink,
                 void *user)
{
    const int64_t deadline = tls_now_ms() +
                             (limit <= (2u << 20) ? http_download_small_timeout_ms : http_download_large_timeout_ms);
    char host[256] = "", path[3072], loc[3072];
    snprintf(loc, sizeof loc, "%s", url);
    for (int hops = 0; hops < 4; hops++) {
        if (tls_now_ms() >= deadline)
            return -1;
        if (http_split_url(loc, host, path) != 0 || !allowed(host)) {
            LOG("http: refused %s", host);
            return -1;
        }
        int status = get_once(host, path, limit, sink, user, loc, sizeof loc, deadline,
                              limit <= (2u << 20) ? 0 : http_download_idle_timeout_ms);
        if (status < 300 || status >= 400)
            return status;
    }
    return -1;
}

int http_put_file(const char *url, const char *type, int fd, long long size, int (*progress)(void *, long long), void *ctx)
{
    char host[128];
    const char *rest = strncmp(url, "https://", 8) == 0 && !strpbrk(url, "\r\n ") ? url + 8 : NULL;
    const size_t hlen = rest ? strcspn(rest, "/") : 0;
    if (hlen == 0 || hlen >= sizeof host)
        return -1;
    memcpy(host, rest, hlen);
    host[hlen] = 0;
    enum { CHUNK = 64 * 1024, WAIT_MS = 30000 }; // the deadline moves on with every piece sent
    http_conn *c = calloc(1, sizeof *c);
    char *buf = malloc(CHUNK);
    int status = -1, open = 0;
    if (c && buf && tls_connect_deadline(&c->tls, host, "443", tls_now_ms() + WAIT_MS) == 0) {
        open = 1;
        snprintf(c->host, sizeof c->host, "%s", host);
        const int n = snprintf(buf, CHUNK, "PUT %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: %s\r\nContent-Type: %s\r\n"
                                           "Content-Length: %lld\r\nConnection: close\r\n\r\n",
                               rest + hlen, host, USER_AGENT, type, size);
        int ok = n > 0 && n < CHUNK && tls_write_all(&c->tls, buf, (size_t)n) == 0;
        for (long long sent = 0; ok && sent < size;) {
            const ssize_t r = read(fd, buf, size - sent < CHUNK ? (size_t)(size - sent) : CHUNK);
            tls_set_deadline(&c->tls, tls_now_ms() + WAIT_MS);
            ok = r > 0 && tls_write_all(&c->tls, buf, (size_t)r) == 0;
            sent += ok ? r : 0;
            ok = ok && (!progress || progress(ctx, sent));
        }
        if (ok) {
            int answered, keep;
            http_response res = hear(c, tls_now_ms() + WAIT_MS, &answered, &keep, NULL);
            status = res.status;
            free(res.body);
        }
    }
    if (open)
        conn_free(c);
    else
        free(c);
    free(buf);
    return status;
}
