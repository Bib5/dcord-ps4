// SPDX-License-Identifier: AGPL-3.0-or-later
// Local Wi-Fi token-entry page, adapted from ps4-discord's wifi_setup.c (which itself follows
// PSCordia's local Wi-Fi setup page, Copyright (c) 2026 PSCordia Contributors, MIT License).
// The token goes only to Discord (GET /users/@me) and then to the session save; never to the log.
#include "wifi_setup.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cJSON.h>

#include "browser_storage.h"
#include "http.h"
#include "log.h"

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define WIFI_MAX_REQUEST 16384u
#define WIFI_MAX_BODY 12288u
#define WIFI_MAX_TOKEN 512u

typedef struct {
    pthread_mutex_t mu;
    pthread_t thread;
    int running;
    int stop;
    int listen_fd;
    char url[160];
    int have_login;
    char token[WIFI_MAX_TOKEN];
    char user[128];
} wifi_state;

static wifi_state g_ws = {
    .mu = PTHREAD_MUTEX_INITIALIZER,
    .listen_fd = -1,
};

static const char *setup_html(void)
{
    static const char kHtml[] =
        "<!DOCTYPE html>\n"
        "<html lang='en'><head><meta charset='utf-8'>\n"
        "<meta name='viewport' content='width=device-width,initial-scale=1'>\n"
        "<title>Dcord PS4 - Wi-Fi Setup</title>\n"
        "<style>\n"
        "*{box-sizing:border-box;margin:0;padding:0}\n"
        "body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;"
        "background:#111214;color:#eef1f8;min-height:100vh;display:flex;align-items:center;"
        "justify-content:center;padding:18px}\n"
        ".card{width:100%;max-width:460px;background:#2b2d31;border:1px solid #3f4147;"
        "border-radius:16px;padding:24px;box-shadow:0 18px 48px rgba(0,0,0,.45)}\n"
        ".top{display:flex;justify-content:space-between;align-items:center;margin-bottom:14px}\n"
        "h1{font-size:21px;font-weight:700;color:#fff}\n"
        ".badge{font-size:11px;font-weight:700;background:#313338;color:#b5bdff;"
        "border:1px solid #5865f2;border-radius:999px;padding:4px 10px}\n"
        ".sub{font-size:13.5px;color:#b5bac1;line-height:1.45;margin-bottom:18px}\n"
        "label{display:block;font-size:12px;font-weight:700;text-transform:uppercase;"
        "letter-spacing:.05em;color:#b5bac1;margin-bottom:6px;margin-top:14px}\n"
        "input{width:100%;background:#1e1f22;color:#fff;border:1px solid #3f4147;"
        "border-radius:10px;padding:12px 14px;font-size:15px;outline:none}\n"
        "input:focus{border-color:#5865f2}\n"
        ".row{display:flex;gap:8px;align-items:center}\n"
        ".row input{flex:1;min-width:0}\n"
        ".ghost{background:#383a40;color:#dbdee1;border:1px solid #4e5058;border-radius:10px;"
        "padding:12px 13px;font-size:13px;cursor:pointer;white-space:nowrap}\n"
        ".btn{width:100%;margin-top:20px;background:#5865f2;color:#fff;border:none;"
        "border-radius:10px;padding:14px;font-size:15px;font-weight:700;cursor:pointer}\n"
        ".btn:disabled{opacity:.6;cursor:wait}\n"
        ".msg{margin-top:14px;padding:12px 14px;border-radius:10px;font-size:13.5px;"
        "display:none;line-height:1.4}\n"
        ".msg.ok{display:block;background:#1d3a2a;border:1px solid #23a55a;color:#8ff0b5}\n"
        ".msg.err{display:block;background:#3a1e20;border:1px solid #da373c;color:#ffb3b5}\n"
        "details{margin-top:18px;background:#232428;border:1px solid #3b3d44;border-radius:10px;"
        "padding:12px 14px;font-size:13px;color:#b5bac1}\n"
        "summary{cursor:pointer;font-weight:600;color:#b5bdff}\n"
        "details ol{margin-top:10px;padding-left:18px;line-height:1.6}\n"
        "code{background:#1e1f22;padding:2px 5px;border-radius:5px;font-size:12px;"
        "color:#e4e9ff;word-break:break-all}\n"
        "</style></head>\n"
        "<body><div class='card'>\n"
        "  <div class='top'><h1>Dcord PS4</h1><span class='badge'>Wi-Fi Setup</span></div>\n"
        "  <p class='sub'>Send your Discord session token directly to your PS4 over your local "
        "Wi-Fi. No FTP, no USB, no captcha.</p>\n"
        "  <form id='f'>\n"
        "    <label for='tok'>Discord token</label>\n"
        "    <div class='row'>\n"
        "      <input id='tok' type='password' autocomplete='off' spellcheck='false' "
        "placeholder='Paste your Discord token...' required>\n"
        "      <button class='ghost' id='show' type='button'>Show</button>\n"
        "    </div>\n"
        "    <button class='btn' id='save' type='submit'>Save &amp; Connect to PS4</button>\n"
        "  </form>\n"
        "  <div id='msg' class='msg'></div>\n"
        "  <details><summary>How do I get my Discord token?</summary>\n"
        "    <ol>\n"
        "      <li>Open Discord on a PC or Mac and sign in to the account you want on this PS4.</li>\n"
        "      <li>Open the Discord desktop app and press <code>Ctrl+Shift+I</code> "
        "(macOS: <code>Cmd+Option+I</code>).</li>\n"
        "      <li>Go to <b>Application</b> &rarr; <b>Local Storage</b> &rarr; "
        "<code>https://discord.com</code> and find the <code>token</code> row.</li>\n"
        "      <li>Copy the value, paste it above and tap <b>Save &amp; Connect to PS4</b>. "
        "The token only travels over your local Wi-Fi.</li>\n"
        "    </ol>\n"
        "  </details>\n"
        "</div>\n"
        "<script>\n"
        "const f=document.getElementById('f'),tok=document.getElementById('tok'),"
        "msg=document.getElementById('msg'),btn=document.getElementById('save'),"
        "show=document.getElementById('show');\n"
        "show.onclick=()=>{tok.type=tok.type==='password'?'text':'password';"
        "show.textContent=tok.type==='password'?'Show':'Hide';};\n"
        "f.onsubmit=async(e)=>{e.preventDefault();msg.className='msg';btn.disabled=true;"
        "btn.textContent='Sending to PS4...';\n"
        " try{const r=await fetch('/save',{method:'POST',"
        "headers:{'Content-Type':'application/json'},body:JSON.stringify({token:tok.value})});\n"
        "  const j=await r.json().catch(()=>({}));\n"
        "  if(r.ok&&j.ok){msg.className='msg ok';msg.textContent="
        "'Saved! Your PS4 is connecting to Discord now. You can close this page.';tok.value='';}\n"
        "  else{msg.className='msg err';"
        "msg.textContent=j.error||('HTTP '+r.status);}\n"
        " }catch(err){msg.className='msg err';"
        "msg.textContent='Could not reach PS4: '+err;}\n"
        " btn.disabled=false;btn.textContent='Save & Connect to PS4';};\n"
        "</script></body></html>\n";
    return kHtml;
}

// The console's LAN address, from a UDP route lookup (no packets are sent).
static int local_ip(char *out, size_t cap)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in remote, local;
    socklen_t len = sizeof local;

    if (fd < 0)
        return -1;
    memset(&remote, 0, sizeof remote);
#ifndef __linux__
    remote.sin_len = sizeof remote;
#endif
    remote.sin_family = AF_INET;
    remote.sin_port = htons(53);
    (void)inet_pton(AF_INET, "1.1.1.1", &remote.sin_addr);
    if (connect(fd, (struct sockaddr *)&remote, sizeof remote) == 0 &&
        getsockname(fd, (struct sockaddr *)&local, &len) == 0 && local.sin_family == AF_INET) {
        char buf[INET_ADDRSTRLEN];
        if (inet_ntop(AF_INET, &local.sin_addr, buf, sizeof buf) && buf[0] && strcmp(buf, "0.0.0.0") != 0 &&
            strncmp(buf, "127.", 4) != 0) {
            snprintf(out, cap, "%s", buf);
            close(fd);
            return 0;
        }
    }
    close(fd);
    return -1;
}

static int send_all(int fd, const char *p, size_t n)
{
    size_t off = 0;

    while (off < n) {
        ssize_t w = send(fd, p + off, n - off, MSG_NOSIGNAL);
        if (w < 0 && errno == EINTR)
            continue;
        if (w <= 0)
            return -1;
        off += (size_t)w;
    }
    return 0;
}

static void send_response(int fd, int code, const char *reason, const char *ctype, const char *body, size_t body_len)
{
    char hdr[512];
    int n = snprintf(hdr, sizeof hdr,
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                     "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
                     code, reason, ctype, body_len);
    if (n <= 0 || (size_t)n >= sizeof hdr)
        return;
    if (send_all(fd, hdr, (size_t)n) == 0 && body_len > 0)
        (void)send_all(fd, body, body_len);
    (void)shutdown(fd, SHUT_WR);
}

static void send_json(int fd, int code, const char *reason, const char *json)
{
    send_response(fd, code, reason, "application/json", json, strlen(json));
}

static size_t header_content_length(const char *buf, size_t hdr_end)
{
    const char *p = strstr(buf, "\r\n");

    while (p && (size_t)(p - buf) < hdr_end) {
        const char *line = p + 2;
        if (strncasecmp(line, "Content-Length:", 15) == 0) {
            unsigned long v = strtoul(line + 15, NULL, 10);
            return v > WIFI_MAX_REQUEST ? WIFI_MAX_REQUEST : (size_t)v;
        }
        p = strstr(line, "\r\n");
    }
    return 0;
}

static int read_request(int fd, char *buf, size_t cap, size_t *out_len)
{
    size_t len = 0, hdr_end = 0, content_len = 0;
    int have_hdr = 0;

    while (len + 1 < cap) {
        fd_set rfds;
        struct timeval tv = {3, 0};
        ssize_t n;
        int r;

        FD_ZERO(&rfds);
        FD_SET(fd, &rfds);
        r = select(fd + 1, &rfds, NULL, NULL, &tv);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (r == 0)
            break;
        n = recv(fd, buf + len, cap - 1 - len, 0);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (n == 0)
            break;
        len += (size_t)n;
        buf[len] = '\0';
        if (!have_hdr) {
            char *p = strstr(buf, "\r\n\r\n");
            if (p) {
                hdr_end = (size_t)(p - buf) + 4;
                content_len = header_content_length(buf, hdr_end);
                have_hdr = 1;
            }
        }
        if (have_hdr && len >= hdr_end + content_len)
            break;
        if (have_hdr && content_len > WIFI_MAX_BODY && len >= hdr_end + WIFI_MAX_BODY)
            break;
    }
    *out_len = len;
    return len > 0 && have_hdr;
}

static int clean_token(const char *in, char *out, size_t cap)
{
    const char *s = in, *e;
    size_t n, i;

    if (!in || !out || cap < 32)
        return -1;
    while (*s && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n' || *s == '"' || *s == '\''))
        s++;
    e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n' || e[-1] == '"' ||
                     e[-1] == '\''))
        e--;
    n = (size_t)(e - s);
    if (n < 20 || n >= cap || n >= WIFI_MAX_TOKEN)
        return -1;
    for (i = 0; i < n; i++) {
        const unsigned char c = (unsigned char)s[i];
        if (c <= 0x20 || c >= 0x7f)
            return -1;
    }
    memcpy(out, s, n);
    out[n] = '\0';
    return 0;
}

// Validates the token against Discord before it can become the session.
static int validate_token_user(const char *token, char *user, size_t user_cap)
{
    http_response res = http_request("GET", "/users/@me", NULL, token);
    int rc = -1;

    if (res.status == 200 && res.body && res.body_len) {
        cJSON *me = cJSON_ParseWithLength(res.body, res.body_len);
        if (me) {
            cJSON *u = cJSON_GetObjectItemCaseSensitive(me, "username");
            if (cJSON_IsString(u) && u->valuestring && u->valuestring[0] && strlen(u->valuestring) < user_cap) {
                snprintf(user, user_cap, "%s", u->valuestring);
                rc = 0;
            }
            cJSON_Delete(me);
        }
    }
    if (res.body) {
        storage_wipe(res.body, res.body_len);
        free(res.body);
    }
    return rc;
}

static void peer_str(int fd, char *out, size_t cap)
{
    struct sockaddr_in sa;
    socklen_t sl = sizeof sa;
    char buf[INET_ADDRSTRLEN];

    snprintf(out, cap, "?");
    if (getpeername(fd, (struct sockaddr *)&sa, &sl) != 0 || sa.sin_family != AF_INET)
        return;
    if (inet_ntop(AF_INET, &sa.sin_addr, buf, sizeof buf))
        snprintf(out, cap, "%s", buf);
}

static void handle_save(int fd, const char *body, size_t body_len)
{
    char token[WIFI_MAX_TOKEN];
    char user[128];
    char peer[64];

    memset(token, 0, sizeof token);
    user[0] = '\0';
    peer_str(fd, peer, sizeof peer);

    if (body_len == 0 || body_len > WIFI_MAX_BODY) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"Invalid request payload\"}");
        return;
    }
    cJSON *j = cJSON_ParseWithLength(body, body_len);
    if (!j) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"Invalid request payload\"}");
        return;
    }
    cJSON *tj = cJSON_GetObjectItemCaseSensitive(j, "token");
    if (!cJSON_IsString(tj) || !tj->valuestring || clean_token(tj->valuestring, token, sizeof token) != 0) {
        send_json(fd, 400, "Bad Request",
                  "{\"ok\":false,\"error\":\"Token looks too short or invalid. Copy your full "
                  "Discord session token.\"}");
        goto done;
    }
    if (strncasecmp(token, "Bot ", 4) == 0) {
        send_json(fd, 400, "Bad Request",
                  "{\"ok\":false,\"error\":\"Use your Discord user session token, not a bot token.\"}");
        goto done;
    }
    if (validate_token_user(token, user, sizeof user) != 0) {
        LOG("wifi-setup: token from %s rejected by Discord", peer);
        send_json(fd, 401, "Unauthorized",
                  "{\"ok\":false,\"error\":\"Discord rejected that token. Copy your current Discord "
                  "session token and try again.\"}");
        goto done;
    }
    pthread_mutex_lock(&g_ws.mu);
    if (!g_ws.running || g_ws.stop) {
        pthread_mutex_unlock(&g_ws.mu);
        LOG("wifi-setup: login stopped while token from %s was checked", peer);
        send_json(fd, 503, "Service Unavailable",
                  "{\"ok\":false,\"error\":\"The PS4 login screen is no longer waiting. Open the page again.\"}");
        goto done;
    }
    storage_wipe(g_ws.token, sizeof g_ws.token);
    snprintf(g_ws.token, sizeof g_ws.token, "%s", token);
    snprintf(g_ws.user, sizeof g_ws.user, "%s", user);
    g_ws.have_login = 1;
    pthread_mutex_unlock(&g_ws.mu);
    LOG("wifi-setup: token validated for %s via %s", user, peer);
    send_json(fd, 200, "OK", "{\"ok\":true}");
done:
    storage_wipe(token, sizeof token);
    cJSON_Delete(j);
}

static void serve_client(int fd)
{
    char *buf = malloc(WIFI_MAX_REQUEST);
    size_t len = 0;

    if (!buf)
        return;
    if (read_request(fd, buf, WIFI_MAX_REQUEST, &len)) {
        if (strncmp(buf, "GET /favicon.ico", 16) == 0) {
            send_response(fd, 204, "No Content", "text/plain", "", 0);
        } else if (strncmp(buf, "POST /save ", 11) == 0 || strncmp(buf, "POST /save?", 11) == 0) {
            char *sep = strstr(buf, "\r\n\r\n");
            if (!sep) {
                send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"Invalid request\"}");
            } else {
                const char *body = sep + 4;
                const size_t body_len = len > (size_t)(body - buf) ? len - (size_t)(body - buf) : 0;
                handle_save(fd, body, body_len);
            }
        } else if (strncmp(buf, "GET ", 4) == 0) {
            const char *html = setup_html();
            send_response(fd, 200, "OK", "text/html; charset=utf-8", html, strlen(html));
        } else {
            send_json(fd, 405, "Method Not Allowed", "{\"ok\":false,\"error\":\"Method not allowed\"}");
        }
    }
    storage_wipe(buf, WIFI_MAX_REQUEST);
    free(buf);
}

static void *server_main(void *arg)
{
    (void)arg;

    for (;;) {
        int stop, lfd;
        fd_set rfds;
        struct timeval tv = {0, 150000};
        int r;

        pthread_mutex_lock(&g_ws.mu);
        stop = g_ws.stop;
        lfd = g_ws.listen_fd;
        pthread_mutex_unlock(&g_ws.mu);
        if (stop || lfd < 0)
            break;
        FD_ZERO(&rfds);
        FD_SET(lfd, &rfds);
        r = select(lfd + 1, &rfds, NULL, NULL, &tv);
        if (r <= 0)
            continue;
        {
            struct sockaddr_in ca;
            socklen_t cl = sizeof ca;
            int cfd = accept(lfd, (struct sockaddr *)&ca, &cl);
            if (cfd < 0)
                continue;
            const int fl = fcntl(cfd, F_GETFL, 0);
            if (fl >= 0 && (fl & O_NONBLOCK))
                (void)fcntl(cfd, F_SETFL, fl & ~O_NONBLOCK);
            struct timeval io = {3, 0};
            (void)setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &io, sizeof io);
            (void)setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &io, sizeof io);
#ifdef SO_NOSIGPIPE
            int yes = 1;
            (void)setsockopt(cfd, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof yes);
#endif
            serve_client(cfd);
            close(cfd);
        }
    }
    return NULL;
}

int wifi_setup_start(void)
{
    static const uint16_t ports[] = {8088u, 8089u, 8090u};
    char ip[64], url[160];
    int lfd = -1, rc;
    unsigned port = 0;
    pthread_attr_t attr;

    wifi_setup_stop();
    if (local_ip(ip, sizeof ip) != 0) {
        LOG("wifi-setup: no LAN IP address available");
        return -1;
    }
    for (size_t i = 0; i < sizeof ports / sizeof ports[0]; i++) {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        struct sockaddr_in sa;
        int yes = 1;
        if (fd < 0)
            continue;
        (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
#ifdef SO_NOSIGPIPE
        (void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof yes);
#endif
        memset(&sa, 0, sizeof sa);
#ifndef __linux__
        sa.sin_len = sizeof sa;
#endif
        sa.sin_family = AF_INET;
        sa.sin_port = htons(ports[i]);
        sa.sin_addr.s_addr = htonl(INADDR_ANY);
        if (bind(fd, (struct sockaddr *)&sa, sizeof sa) == 0 && listen(fd, 8) == 0) {
            lfd = fd;
            port = ports[i];
            break;
        }
        close(fd);
    }
    if (lfd < 0) {
        LOG("wifi-setup: could not bind local port 8088-8090");
        return -1;
    }
    {
        const int fl = fcntl(lfd, F_GETFL, 0);
        if (fl >= 0)
            (void)fcntl(lfd, F_SETFL, fl | O_NONBLOCK);
    }
    snprintf(url, sizeof url, "http://%s:%u", ip, port);
    pthread_mutex_lock(&g_ws.mu);
    g_ws.listen_fd = lfd;
    g_ws.stop = 0;
    g_ws.running = 1;
    g_ws.have_login = 0;
    storage_wipe(g_ws.token, sizeof g_ws.token);
    g_ws.user[0] = '\0';
    snprintf(g_ws.url, sizeof g_ws.url, "%s", url);
    pthread_mutex_unlock(&g_ws.mu);

    pthread_attr_init(&attr);
    (void)pthread_attr_setstacksize(&attr, 512u * 1024u);
    rc = pthread_create(&g_ws.thread, &attr, server_main, NULL);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        pthread_mutex_lock(&g_ws.mu);
        g_ws.running = 0;
        g_ws.stop = 1;
        g_ws.listen_fd = -1;
        g_ws.url[0] = '\0';
        pthread_mutex_unlock(&g_ws.mu);
        close(lfd);
        LOG("wifi-setup: pthread_create failed: %d", rc);
        return -1;
    }
    LOG("wifi-setup: local token page ready at %s", url);
    return 0;
}

void wifi_setup_stop(void)
{
    pthread_t th;
    int join = 0, lfd;

    pthread_mutex_lock(&g_ws.mu);
    if (g_ws.running) {
        g_ws.stop = 1;
        g_ws.running = 0;
        th = g_ws.thread;
        join = 1;
    }
    lfd = g_ws.listen_fd;
    g_ws.url[0] = '\0';
    g_ws.have_login = 0;
    storage_wipe(g_ws.token, sizeof g_ws.token);
    g_ws.user[0] = '\0';
    pthread_mutex_unlock(&g_ws.mu);
    if (join) {
        if (lfd >= 0)
            (void)shutdown(lfd, SHUT_RDWR);
        (void)pthread_join(th, NULL);
    }
    if (lfd >= 0)
        close(lfd);
    pthread_mutex_lock(&g_ws.mu);
    g_ws.listen_fd = -1;
    pthread_mutex_unlock(&g_ws.mu);
}

int wifi_setup_url(char *out, size_t cap)
{
    int ok = 0;

    if (!out || cap == 0)
        return 0;
    out[0] = '\0';
    pthread_mutex_lock(&g_ws.mu);
    if (g_ws.url[0]) {
        snprintf(out, cap, "%s", g_ws.url);
        ok = 1;
    }
    pthread_mutex_unlock(&g_ws.mu);
    return ok;
}

int wifi_setup_pending(void)
{
    int pending;

    pthread_mutex_lock(&g_ws.mu);
    pending = g_ws.have_login && g_ws.token[0] != '\0';
    pthread_mutex_unlock(&g_ws.mu);
    return pending;
}

int wifi_setup_take_login(char *token, size_t token_cap, char *user, size_t user_cap)
{
    int got = 0;

    if (!token || token_cap == 0)
        return 0;
    token[0] = '\0';
    pthread_mutex_lock(&g_ws.mu);
    if (g_ws.have_login && g_ws.token[0] && strlen(g_ws.token) < token_cap) {
        snprintf(token, token_cap, "%s", g_ws.token);
        if (user && user_cap)
            snprintf(user, user_cap, "%s", g_ws.user);
        storage_wipe(g_ws.token, sizeof g_ws.token);
        g_ws.user[0] = '\0';
        g_ws.have_login = 0;
        got = 1;
    }
    pthread_mutex_unlock(&g_ws.mu);
    return got;
}
