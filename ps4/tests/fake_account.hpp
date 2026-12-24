// SPDX-License-Identifier: AGPL-3.0-or-later
// For the tests on the Mac: a simulated Discord (instead of src/http.c) and a fake, connected account.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

#include <unistd.h>

extern "C"
{
#include "chat.h"
#include "http.h"
#include "prefs.h"
#include "status.h"
#include "tls.h"
#include "voice.h"
#include "voice_relay.h"
const char *core_key_text(void);
}

static std::mutex lock;
static std::string sent, histories; // the message that was sent; the channels whose history was requested

static http_response reply(int status, const char *body)
{
    http_response r = {};
    r.status = status;
    r.body = strdup(body);
    r.body_len = std::strlen(body);
    return r;
}
static void (*told_typing)(const char *path); // someone was told that we write there
extern "C" http_response http_request(const char *method, const char *path, const char *json, const char *token)
{
    const std::lock_guard<std::mutex> guard(lock);
    if (std::strstr(path, "/typing") != nullptr && std::strcmp(method, "POST") == 0 && told_typing != nullptr)
        return told_typing(path), reply(204, "");
    // The password sign-in, with 2FA.
    if (std::strcmp(path, "/auth/login") == 0)
        return std::strstr(json, "\"password\":\"good-password\"")
                   ? reply(200, "{\"mfa\":true,\"totp\":true,\"sms\":false,\"backup\":true,\"ticket\":\"ticket\"}")
                   : reply(400, "{\"message\":\"Invalid Form Body\",\"errors\":{\"login\":{\"_errors\":[{\"message\":\"Login or password is invalid.\"}]}}}");
    if (std::strcmp(path, "/auth/mfa/totp") == 0)
        return std::strstr(json, "\"code\":\"123456\"") ? reply(200, "{\"token\":\"fake.token\"}")
                                                         : reply(400, "{\"message\":\"Invalid two-factor code\"}");
    if (token == nullptr || std::strcmp(token, "fake.token") != 0)
        return reply(401, "{}");
    if (std::strcmp(path, "/users/@me/relationships") == 0) // a friend by name
        return std::strstr(json, "\"username\":\"ana.b\",\"discriminator\":null") ? reply(204, "")
                                                                               : reply(400, "{\"message\":\"No users with DiscordTag exist\",\"code\":80004}");
    if (std::strcmp(path, "/users/@me/relationships/5") == 0)
        return std::strcmp(method, "DELETE") == 0 && json == nullptr ? reply(204, "") : reply(400, "{\"captcha_key\":[\"captcha-required\"]}");
    if (std::strcmp(method, "POST") == 0 && std::strcmp(path, "/channels/30/messages") == 0)
    {
        if (std::strstr(json, "refused"))
            return reply(403, "{\"message\":\"Cannot send messages to this user\",\"code\":50007}");
        sent = json;
        return reply(200, "{\"id\":\"1190000000000000012\",\"channel_id\":\"30\",\"type\":0,\"content\":\"hello\",\"author\":{\"id\":\"1\",\"username\":\"me\"}}");
    }
    if (std::strcmp(path, "/channels/30/attachments") == 0)
        return reply(200, "{\"attachments\":[{\"id\":0,\"upload_url\":\"https://up/a\",\"upload_filename\":\"g/a\"}]}");
    if (std::strcmp(path, "/invites/good") == 0) // joining: Discord asks for a captcha
        return reply(400, "{\"captcha_key\":[\"captcha-required\"],\"captcha_service\":\"hcaptcha\"}");
    if (std::strncmp(path, "/invites/good?", 14) == 0)
        return reply(200, "{\"code\":\"good\",\"guild\":{\"id\":\"77\",\"name\":\"The Community\",\"icon\":\"abc\"},\"channel\":{\"name\":\"general\"},"
                          "\"approximate_member_count\":50,\"approximate_presence_count\":7}");
    if (std::strncmp(path, "/invites/", 9) == 0)
        return reply(404, "{\"message\":\"Unknown Invite\",\"code\":10006}");
    if (std::strncmp(path, "/users/2/profile?", 17) == 0)
        return reply(200, "{\"user\":{\"id\":\"2\",\"username\":\"ana\",\"global_name\":\"Ana\",\"avatar\":\"x\"},\"user_profile\":{\"bio\":\"**hello**\",\"pronouns\":\"she\",\"banner\":\"b1\",\"accent_color\":255},"
                          "\"badges\":[{\"id\":\"premium\",\"icon\":\"i1\",\"description\":\"Nitro\"}],\"guild_member\":{\"nick\":\"Ana on the server\",\"roles\":[\"44\",\"45\"],\"joined_at\":\"2024-01-02T03:04:05.000000+00:00\"},"
                          "\"guild_member_profile\":{\"bio\":\"\"},\"mutual_guilds\":[{\"id\":\"40\"}],\"mutual_friends_count\":3}");
    if (std::strncmp(path, "/channels/", 10) == 0 && std::strstr(path, "/messages?"))
        histories += std::string(path + 10, std::strcspn(path + 10, "/")) + " ";
    if (std::strncmp(path, "/channels/30/messages?", 22) == 0)
        return reply(200, "[{\"id\":\"1190000000000000010\",\"channel_id\":\"30\",\"type\":0,\"content\":\"old message: caf\\u00e9\",\"timestamp\":\"2026-12-22T20:00:00.0+00:00\",\"author\":{\"id\":\"2\",\"username\":\"ana\"}}]");
    return reply(200, "[]");
}
static std::string put; // the uploaded file
extern "C" void http_close_idle(void) {}
extern "C" int http_put_file(const char *url, const char *, int fd, long long size, int (*progress)(void *, long long), void *ctx)
{
    char part[4096];
    const std::lock_guard<std::mutex> guard(lock);
    put.clear();
    for (ssize_t n; (n = read(fd, part, sizeof part)) > 0; progress(ctx, static_cast<long long>(put.size())))
        put.append(part, static_cast<std::size_t>(n));
    return std::strcmp(url, "https://up/a") == 0 && static_cast<long long>(put.size()) == size ? 200 : 400;
}
// A one-pixel WebP picture, padded to 60 KB; "fake" in the address: not a picture.
static int fetched;
extern "C" int http_get_url(const char *, int (*)(const char *), unsigned long long, http_sink, void *) { return -1; } // the list of games
extern "C" http_response http_get(const char *, const char *path)
{
    static const unsigned char kWebp[] = {'R', 'I', 'F', 'F', 0x1a, 0, 0, 0, 'W', 'E', 'B', 'P', 'V', 'P', '8', 'L', 0x0d, 0, 0,
                                          0, 0x2f, 0, 0, 0, 0x10, 0x07, 0x10, 0x11, 0x11, 0x88, 0x88, 0xfe, 0x07, 0};
    const std::lock_guard<std::mutex> guard(lock);
    ++fetched;
    if (std::strstr(path, "fake"))
        return reply(200, "not a picture");
    http_response r = {};
    r.status = 200;
    r.body_len = 60000;
    r.body = static_cast<char *>(std::calloc(1, r.body_len + 1));
    std::memcpy(r.body, kWebp, sizeof kWebp);
    return r;
}

static void fake_account()
{
    status_session_begin();
    chat_set_token("fake.token");
    cJSON *ready = cJSON_Parse(
        "{\"user\":{\"id\":\"1\",\"username\":\"me\"},\"users\":[{\"id\":\"2\",\"username\":\"ana\"}],"
        "\"private_channels\":[{\"id\":\"30\",\"type\":1,\"recipient_ids\":[\"2\"],\"last_message_id\":\"1190000000000000010\"}],"
        "\"guilds\":[{\"id\":\"40\",\"properties\":{\"name\":\"Server\",\"owner_id\":\"1\"},\"roles\":[{\"id\":\"40\",\"permissions\":\"3214336\",\"position\":0},{\"id\":\"44\",\"name\":\"Small\",\"permissions\":\"0\",\"position\":1,\"color\":255},{\"id\":\"45\",\"name\":\"Large\",\"permissions\":\"0\",\"position\":2,\"color\":65280}],"
        "\"channels\":[{\"id\":\"41\",\"type\":0,\"name\":\"general\"},{\"id\":\"42\",\"type\":2,\"name\":\"Voice\"},"
        "{\"id\":\"43\",\"type\":2,\"name\":\"Closed\"}]}]}");
    chat_dispatch("READY", ready);
    cJSON_Delete(ready);
    status_state("ready");
}
