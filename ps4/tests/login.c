// SPDX-License-Identifier: AGPL-3.0-or-later
// The password sign-in, with Discord's answers simulated. Nothing secret reaches the log.
#include "../ui/login.h"
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cJSON.h>
#include "http.h"

static char logged[4000], asked[600], path_[80];
static http_response next;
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
    assert(strcmp(method, "POST") == 0 && !token);
    snprintf(path_, sizeof path_, "%s", path);
    snprintf(asked, sizeof asked, "%s", json);
    return next;
}
static void will(int status, const char *body) { next = (http_response){status, body ? strdup(body) : NULL, body ? strlen(body) : 0}; }
static void check(char *got, const char *want)
{
    if (strcmp(got, want) != 0) printf("got %s\nexpected %s\n", got, want);
    assert(strcmp(got, want) == 0);
    free(got);
}

int main(void)
{
    char token[256];
    assert(!login_waiting() && !login_take(token, sizeof token));

    will(400, "{\"message\":\"Invalid Form Body\",\"code\":50035,\"errors\":{\"login\":{\"_errors\":[{\"code\":\"INVALID_LOGIN\",\"message\":\"Login or password is invalid.\"}]}}}");
    check(login_password("me@example.com", "wrong\"1"), "{\"result\":\"refused\",\"message\":\"Login or password is invalid.\"}");
    cJSON *sent = cJSON_Parse(asked);
    assert(strcmp(path_, "/auth/login") == 0 && strcmp(cJSON_GetObjectItem(sent, "password")->valuestring, "wrong\"1") == 0);
    cJSON_Delete(sent);

    will(400, "{\"captcha_key\":[\"captcha-required\"],\"captcha_sitekey\":\"x\"}");
    char *captcha = login_password("me@example.com", "good-password");
    assert(strstr(captcha, "\"captcha\"") && !login_waiting());
    free(captcha);

    will(-1, NULL);
    check(login_password("me@example.com", "good-password"), "{\"result\":\"refused\",\"message\":\"Could not reach Discord. Check the console's network.\"}");
    check(login_password("", "x"), "{\"result\":\"refused\",\"message\":\"Type your email or phone number and your password.\"}");

    will(200, "{\"user_id\":\"1\",\"mfa\":true,\"sms\":true,\"totp\":true,\"backup\":false,\"ticket\":\"TICKET\",\"login_instance_id\":\"inst\"}");
    check(login_password("me@example.com", "good-password"), "{\"result\":\"code\",\"totp\":true,\"sms\":true,\"backup\":false}");
    will(200, "{\"phone\":\"+*******89\"}");
    check(login_sms(), "{\"result\":\"sent\",\"message\":\"Code sent to +*******89.\"}");
    assert(strcmp(path_, "/auth/mfa/sms/send") == 0 && strstr(asked, "TICKET"));
    will(400, "{\"message\":\"Invalid two-factor code\",\"code\":60008}");
    check(login_code("totp", "000000"), "{\"result\":\"refused\",\"message\":\"Invalid two-factor code\"}");
    check(login_code("../../x", "1"), "{\"result\":\"refused\",\"message\":\"Type the code.\"}");
    will(200, "{\"token\":\"TOKEN.fals\"}");
    check(login_code("totp", "123456"), "{\"result\":\"ok\"}");
    assert(strcmp(path_, "/auth/mfa/totp") == 0 && strstr(asked, "\"ticket\":\"TICKET\"") && strstr(asked, "\"login_instance_id\":\"inst\"") && strstr(asked, "123456"));
    assert(login_waiting() && login_take(token, sizeof token) && strcmp(token, "TOKEN.fals") == 0);
    assert(!login_waiting() && !login_take(token, sizeof token));

    static const char *const secrets[] = {"good-password", "wrong", "example", "TOKEN", "TICKET", "123456"};
    for (int i = 0; i < 6; i++) assert(!strstr(logged, secrets[i]));
    puts("login_test: ok");
    return 0;
}
