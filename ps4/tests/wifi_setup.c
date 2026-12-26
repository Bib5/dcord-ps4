// SPDX-License-Identifier: AGPL-3.0-or-later
// The local Wi-Fi token page, with Discord's /users/@me answer simulated: the page loads, bad
// tokens are refused, a valid token waits for the login thread, and no token reaches the log.
#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cJSON.h>
#include "http.h"
#include "log.h"
#include "browser_storage.h"

#include "../ui/wifi_setup.c"

static char logged[4000];
static int asked, good;
static const char *const kToken = "mfa.TESTTOKEN_abcdefghijklmnopqrstuvwxyz0123456789";

void log_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    const size_t n = strlen(logged);
    vsnprintf(logged + n, sizeof logged - n, fmt, ap);
    va_end(ap);
}
void storage_wipe(void *p, size_t n) { memset(p, 0, n); }
http_response http_request(const char *method, const char *path, const char *json, const char *token)
{
    (void)json;
    assert(strcmp(method, "GET") == 0 && strcmp(path, "/users/@me") == 0 && token && token[0]);
    asked++;
    good = strcmp(token, kToken) == 0;
    if (!good)
        return (http_response){.status = 401, .body = strdup("{\"message\":\"401: Unauthorized\"}"), .body_len = 29};
    const char *b = "{\"id\":\"1\",\"username\":\"TestUser\",\"discriminator\":\"0\"}";
    return (http_response){.status = 200, .body = strdup(b), .body_len = strlen(b)};
}

// One HTTP/1.1 request to the local server; returns the status and copies the body.
static int request(int port, const char *method, const char *path, const char *body, char *out, size_t cap)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
    a.sin_len = sizeof a;
    assert(fd >= 0 && inet_pton(AF_INET, "127.0.0.1", &a.sin_addr) == 1);
    assert(connect(fd, (struct sockaddr *)&a, sizeof a) == 0);
    struct timeval tv = {.tv_sec = 5};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    char text[2048];
    int n = snprintf(text, sizeof text,
                     "%s %s HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n"
                     "%s%s\r\n%s",
                     method, path, body ? "Content-Type: application/json\r\n" : "",
                     body ? "" : "", body ? body : "");
    if (body) {
        char with_len[2200];
        n = snprintf(with_len, sizeof with_len,
                     "%s %s HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n"
                     "Content-Type: application/json\r\nContent-Length: %zu\r\n\r\n%s",
                     method, path, strlen(body), body);
        assert(n > 0 && (size_t)n < sizeof with_len);
        assert(send(fd, with_len, (size_t)n, 0) == n);
    } else {
        assert(n > 0 && (size_t)n < sizeof text);
        assert(send(fd, text, (size_t)n, 0) == n);
    }
    char reply[20000];
    size_t got = 0;
    for (;;) {
        ssize_t r = recv(fd, reply + got, sizeof reply - 1 - got, 0);
        if (r <= 0)
            break;
        got += (size_t)r;
        if (got + 1 >= sizeof reply)
            break;
    }
    close(fd);
    reply[got] = 0;
    int status = 0;
    assert(sscanf(reply, "HTTP/1.1 %d", &status) == 1);
    char *sep = strstr(reply, "\r\n\r\n");
    assert(sep);
    snprintf(out, cap, "%s", sep + 4);
    return status;
}

int main(void)
{
    char url[160], body[20000];
    assert(wifi_setup_start() == 0);
    assert(wifi_setup_url(url, sizeof url) == 1);
    unsigned port = 0;
    assert(strstr(url, "http://") == url && sscanf(url + 7, "%*[^:]:%u", &port) == 1 && port >= 8088 && port <= 8090);

    assert(request((int)port, "GET", "/", NULL, body, sizeof body) == 200);
    assert(strstr(body, "<title>Dcord PS4 - Wi-Fi Setup</title>") && strstr(body, "Save &amp; Connect to PS4"));
    assert(request((int)port, "GET", "/favicon.ico", NULL, body, sizeof body) == 204);
    assert(request((int)port, "PUT", "/save", NULL, body, sizeof body) == 405);

    // Empty/short and bot tokens never reach Discord.
    assert(request((int)port, "POST", "/save", "{\"token\":\"short\"}", body, sizeof body) == 400);
    assert(request((int)port, "POST", "/save", "{\"token\":\"Bot mfa.TESTTOKEN_abcdefghijklmnopqrst\"}", body,
                   sizeof body) == 400);
    assert(asked == 0 && !wifi_setup_pending());

    // Discord's 401 leaves the login thread waiting.
    assert(request((int)port, "POST", "/save", "{\"token\":\"mfa.WRONGTOKEN_abcdefghijklmnopqrstuvwxyz\"}", body,
                   sizeof body) == 401);
    assert(asked == 1 && !wifi_setup_pending());

    // A valid token is validated, queued, then taken once by the login thread.
    char req[512];
    snprintf(req, sizeof req, "{\"token\":\"%s\"}", kToken);
    assert(request((int)port, "POST", "/save", req, body, sizeof body) == 200);
    assert(strstr(body, "\"ok\":true") && asked == 2 && wifi_setup_pending());
    char token[512], user[128];
    assert(wifi_setup_take_login(token, sizeof token, user, sizeof user) == 1);
    assert(strcmp(token, kToken) == 0 && strcmp(user, "TestUser") == 0);
    assert(!wifi_setup_pending() && !wifi_setup_take_login(token, sizeof token, user, sizeof user));

    wifi_setup_stop();
    assert(wifi_setup_url(url, sizeof url) == 0);
    assert(!strstr(logged, kToken) && !strstr(logged, "WRONGTOKEN"));
    puts("wifi_setup_test: ok");
    return 0;
}
