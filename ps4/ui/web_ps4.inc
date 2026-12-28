// SPDX-License-Identifier: AGPL-3.0-or-later
// The API routes of the PS4 port, included in src/web.c so that they can use its replies.
#include <errno.h>
#include <fcntl.h>
#include <poll.h>

#include "files.h"
#include "leaving.h"
#include "login.h"
#include "members.h"
#include "report.h"
#include "volumes.h"
#include "watch.h"

static const char *field(cJSON *in, const char *key) { return cJSON_GetStringValue(cJSON_GetObjectItem(in, key)); }

// {login, password}, then {kind, code}; see login.h.
static void api_login(int c, const char *path, const char *body)
{
    cJSON *in = cJSON_Parse(body ? body : "");
    char *out = strcmp(path, "/api/login/code") == 0  ? login_code(field(in, "kind"), field(in, "code"))
                : strcmp(path, "/api/login/sms") == 0 ? login_sms()
                                                      : login_password(field(in, "login"), field(in, "password"));
    for (cJSON *v = in ? in->child : NULL; v; v = v->next)
        if (cJSON_IsString(v)) memset(v->valuestring, 0, strlen(v->valuestring));
    if (body) memset((char *)body, 0, strlen(body)); // the password does not stay in memory
    cJSON_Delete(in);
    reply_json(c, out);
}

static void api_files(int c, const char *query)
{
    char at[1024] = "", channel[32] = "";
    query_get(query, "at", at, sizeof at);
    query_get(query, "channel", channel, sizeof channel);
    url_decode(at);
    reply_json(c, files_list(at, is_id(channel) ? channel : NULL));
}

// A picture on the console (file:///…), for thumbnails and previews; see files.h.
static void api_local_image(int c, const char *path)
{
    size_t len = 0;
    char *body = files_read(path, &len);
    if (body)
        reply(c, "200 OK", "application/octet-stream", body, len);
    else
        reply(c, "403 Forbidden", "text/plain", "file", 4);
    free(body);
}

// ?url: a video from a message, as it comes from Discord; the app keeps it in a file.
typedef struct { int c; long long sent; } clip_out;
static int clip_piece(void *to, const void *data, size_t len)
{
    static const char ok[] = "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n";
    clip_out *out = to;
    if (out->sent == 0 && send(out->c, ok, sizeof ok - 1, MSG_NOSIGNAL) != (ssize_t)sizeof ok - 1) return 0;
    out->sent += (long long)len;
    // The app takes it as fast as the disc writes; frozen by the console, it does not: then we do not wait for ever.
    for (int idle = 0; len > 0 && idle < 60;) {
        const ssize_t n = core_leaving ? -1 : send(out->c, data, len, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n > 0) {
            data = (const char *)data + n, len -= (size_t)n, idle = 0;
            continue;
        }
        if (core_leaving || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) return 0;
        struct pollfd p = {out->c, POLLOUT, 0};
        if (poll(&p, 1, 500) <= 0) idle++;
    }
    return len == 0;
}

static int clip_host(const char *host)
{
    const size_t n = strlen(host);
    return strcmp(host, "cdn.discordapp.com") == 0 || strcmp(host, "media.discordapp.net") == 0 ||
           (strncmp(host, "images-ext-", 11) == 0 && n > 26 && strcmp(host + n - 15, ".discordapp.net") == 0);
}

static void api_clip(int c, const char *query)
{
    char url[3072] = "";
    clip_out out = {c, 0};
    query_get(query, "url", url, sizeof url);
    url_decode(url);
    const int status = strncmp(url, "https://", 8) == 0 && !strpbrk(url, "\r\n ") ? http_get_url(url, clip_host, 2ull << 30, clip_piece, &out) : -1;
    LOG("clip: HTTP %d, %lld KB", status, out.sent / 1024);
    if (out.sent == 0) reply(c, "502 Bad Gateway", "text/plain", "clip", 4);
}

// An invite: which server it is (GET), or joining it (POST), only when the user asks.
static void api_invite(int c, int join, const char *query, const char *body)
{
    char code[80] = "", path[160];
    cJSON *in = join ? cJSON_Parse(body ? body : "") : NULL;
    if (join)
        snprintf(code, sizeof code, "%s", field(in, "code") ? field(in, "code") : "");
    else
        query_get(query, "code", code, sizeof code);
    cJSON_Delete(in);
    if (!*code || code[strspn(code, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_")]) {
        reply(c, "400 Bad Request", "text/plain", "code", 4);
        return;
    }
    snprintf(path, sizeof path, "/invites/%s%s", code, join ? "" : "?with_counts=true&with_expiration=true");
    reply_rest(c, rest(join ? "POST" : "GET", path, join ? "{}" : NULL));
}

// ?guild&channel&last&version: the member list; see members.h.
static void api_members(int c, const char *query)
{
    char guild[32] = "", channel[32] = "", last[16] = "0", version[24] = "0";
    query_get(query, "guild", guild, sizeof guild);
    query_get(query, "channel", channel, sizeof channel);
    query_get(query, "last", last, sizeof last);
    query_get(query, "version", version, sizeof version);
    if (!is_id(guild) || !is_id(channel)) {
        reply(c, "400 Bad Request", "text/plain", "guild", 5);
        return;
    }
    reply_json(c, members_json(guild, channel, atoi(last), atol(version)));
}

// ?user&guild: someone's profile, as the PC client sees it when you click on them.
static void api_profile(int c, const char *query)
{
    char user[32] = "", guild[32] = "", path[200];
    query_get(query, "user", user, sizeof user);
    query_get(query, "guild", guild, sizeof guild);
    if (!is_id(user)) {
        reply(c, "400 Bad Request", "text/plain", "user", 4);
        return;
    }
    const int at = snprintf(path, sizeof path, "/users/%s/profile?type=popout&with_mutual_guilds=true&with_mutual_friends_count=true", user);
    if (is_id(guild)) snprintf(path + at, sizeof path - (size_t)at, "&guild_id=%s", guild);
    http_response res = rest("GET", path, NULL);
    // The roles come only as numbers; we know the names and colours.
    cJSON *body = is_id(guild) && res.status == 200 ? cJSON_Parse(res.body) : NULL;
    if (body) {
        cJSON_AddItemToObject(body, "roles_here", chat_roles(guild, cJSON_GetObjectItem(cJSON_GetObjectItem(body, "guild_member"), "roles")));
        free(res.body);
        res.body = cJSON_PrintUnformatted(body);
        res.body_len = res.body ? strlen(res.body) : 0;
        cJSON_Delete(body);
    }
    reply_rest(c, res);
}

// {action, user} or {action: "add", name}: friends and blocks, only when the user asks
// (docs.discord.food/resources/relationships). The change then comes as an event.
static void api_friend(int c, const char *body)
{
    cJSON *in = cJSON_Parse(body ? body : ""), *out = cJSON_CreateObject();
    const char *action = field(in, "action"), *user = field(in, "user"), *name = field(in, "name"), *method = NULL;
    char path[80] = "/users/@me/relationships";
    if (user && is_id(user)) snprintf(path, sizeof path, "/users/@me/relationships/%s", user);
    else user = NULL;
    if (action && !strcmp(action, "add") && !user && name && *name) {
        method = "POST";
        cJSON_AddStringToObject(out, "username", name);
        cJSON_AddNullToObject(out, "discriminator");
    } else if (action && user && (!strcmp(action, "add") || !strcmp(action, "accept"))) {
        method = "PUT";
        if (!strcmp(action, "accept")) cJSON_AddTrueToObject(out, "confirm_stranger_request");
    } else if (action && user && !strcmp(action, "block")) {
        method = "PUT";
        cJSON_AddNumberToObject(out, "type", 2);
    } else if (action && user && !strcmp(action, "remove")) {
        method = "DELETE";
    }
    char *json = cJSON_PrintUnformatted(out);
    if (method) reply_rest(c, rest(method, path, strcmp(method, "DELETE") ? json : NULL));
    else reply(c, "400 Bad Request", "text/plain", "action", 6);
    free(json);
    cJSON_Delete(out);
    cJSON_Delete(in);
}

// {user, percent}
static void api_volume(int c, const char *body)
{
    cJSON *in = cJSON_Parse(body ? body : "");
    const char *user = field(in, "user");
    const int ok = user && is_id(user) && strlen(user) < 24 && cJSON_IsNumber(cJSON_GetObjectItem(in, "percent"));
    if (ok) {
        volumes_set(user, (int)json_int(in, "percent", 100));
        reply_ok(c);
    } else {
        reply(c, "400 Bad Request", "text/plain", "user", 4);
    }
    cJSON_Delete(in);
}

// 1 if the route is ours.
static int route_ps4(int c, int post, const char *path, const char *query, const char *body)
{
    if (post && strncmp(path, "/api/login", 10) == 0)
        api_login(c, path, body);
    else if (!post && strcmp(path, "/api/files") == 0)
        api_files(c, query);
    else if (post && strcmp(path, "/api/upload") == 0)
        reply_json(c, files_upload(body));
    else if (!post && strcmp(path, "/api/uploads") == 0)
        reply_json(c, files_status());
    else if (!post && strcmp(path, "/api/members") == 0)
        api_members(c, query);
    else if (!post && strcmp(path, "/api/system") == 0)
        reply_json(c, app_core_system ? app_core_system() : NULL);
    else if (!post && strcmp(path, "/api/clip") == 0)
        api_clip(c, query);
    else if (!post && strcmp(path, "/api/watch") == 0) {
        char user[32] = "";
        query_get(query, "user", user, sizeof user);
        if (is_id(user)) watch_serve(c, user);
        else reply(c, "400 Bad Request", "text/plain", "user", 4);
    } else if (!post && strcmp(path, "/api/profile") == 0)
        api_profile(c, query);
    else if (strcmp(path, "/api/invite") == 0)
        api_invite(c, post, query, body);
    else if (post && strcmp(path, "/api/friend") == 0)
        api_friend(c, body);
    else if (post && strcmp(path, "/api/volume") == 0)
        api_volume(c, body);
    else if (post && strcmp(path, "/api/shot/used") == 0) {
        files_shot_used();
        reply_ok(c);
    } else if (post && strcmp(path, "/api/leave") == 0) { // the version of the app's own program: ours goes if it is another
        if (!app_core_outlives() || !body || !*body || strcmp(body, files_program) == 0) reply(c, "409 Conflict", "text/plain", "staying", 7);
        else if (acknowledge_quit(c)) app_core_leave(fcntl(c, F_DUPFD, 3)); // it closes when we are gone: the app waits for that
    }
    else
        return 0;
    return 1;
}
