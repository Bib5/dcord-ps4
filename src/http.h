// One-shot HTTPS requests to discord.com/api/v9.
#pragma once
#include <stddef.h>

typedef struct {
    int status;  // HTTP status, or -1 on transport failure
    char *body;  // NUL-terminated (binary bodies too: use body_len), caller frees
    size_t body_len;
} http_response;

// Request to path under /api/v9 (e.g. "/channels/1/messages?limit=50").
// json is the request body or NULL; token may be NULL.
http_response http_request(const char *method, const char *path, const char *json, const char *token);
#define http_post_json(path, json, token) http_request("POST", path, json, token)

// As http_request, with extra CRLF-terminated request headers (NULL for none; they replace the
// default User-Agent/Accept/Origin/X-Discord-Locale/X-Super-Properties lines when present).
// If response_headers is non-NULL it receives the response header block, malloc'd; free it.
http_response http_request_extra(const char *method, const char *path, const char *json, const char *token,
                                 const char *extra_headers, char **response_headers);

// GET https://host/path with no Discord headers (CDN images). Body may be binary.
http_response http_get(const char *host, const char *path);
// A whole HTTP/1.0 reply (len bytes, buf[len] == 0) into status and body; takes buf (freed
// when it is not a reply: status -1, no header end).
http_response http_parse_reply(char *buf, size_t len);

// Closes the connections kept for the next request.
void http_close_idle(void);

// GET an https URL, following up to 3 redirects to a host allowed(host) accepts, and hand
// the body to sink in pieces (sink returns 0 to stop). Refuses a body over limit bytes.
// Returns the final HTTP status, or -1 (transport, a refused redirect, the limit, sink).
typedef int (*http_sink)(void *user, const void *data, size_t len);
int http_get_url(const char *url, int (*allowed)(const char *host), unsigned long long limit, http_sink sink,
                 void *user);
// Splits https://host/path (host < 256, path < 3072 bytes). 0 on success.
int http_split_url(const char *url, char host[256], char path[3072]);

// PUT size bytes of fd to an https address Discord gave for an upload, without Discord headers.
// progress hears how many are sent and returns 0 to stop. The HTTP status, or -1.
int http_put_file(const char *url, const char *type, int fd, long long size, int (*progress)(void *, long long), void *ctx);
