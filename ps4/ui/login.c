// SPDX-License-Identifier: AGPL-3.0-or-later
#include "login.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cJSON.h>

#include "browser_storage.h"
#include "http.h"
#include "log.h"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char won[256];                  // the token we got, until the session's thread takes it
static char ticket[600], instance[80]; // the second step (2FA)
static atomic_int waiting;

static const char *str(const cJSON *o, const char *key) { return cJSON_GetStringValue(cJSON_GetObjectItem(o, key)); }

static char *answer(const char *result, const char *message)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "result", result);
    if (message) cJSON_AddStringToObject(o, "message", message);
    char *text = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return text;
}

// Discord puts the reason in errors.<field>._errors[0].message, at any depth.
static const char *reason(const cJSON *o)
{
    const cJSON *e = cJSON_GetArrayItem(cJSON_GetObjectItem(o, "_errors"), 0), *c;
    if (str(e, "message")) return str(e, "message");
    cJSON_ArrayForEach(c, o)
    {
        const char *found = cJSON_IsObject(c) ? reason(c) : NULL;
        if (found) return found;
    }
    return NULL;
}

// Discord's answer to the sign-in or to the code; takes res.
static char *settle(http_response res, const char *what)
{
    cJSON *j = res.body ? cJSON_Parse(res.body) : NULL;
    const char *token = str(j, "token");
    char *out;
    LOG("login: %s, HTTP %d%s", what, res.status, cJSON_IsTrue(cJSON_GetObjectItem(j, "mfa")) ? ", wants a code" : "");
    if (res.status == 200 && token && *token && strlen(token) < sizeof won) {
        pthread_mutex_lock(&lock);
        snprintf(won, sizeof won, "%s", token);
        waiting = 1;
        storage_wipe(ticket, sizeof ticket);
        pthread_mutex_unlock(&lock);
        out = answer("ok", NULL);
    } else if (res.status == 200 && str(j, "ticket")) {
        pthread_mutex_lock(&lock);
        snprintf(ticket, sizeof ticket, "%s", str(j, "ticket"));
        snprintf(instance, sizeof instance, "%s", str(j, "login_instance_id") ? str(j, "login_instance_id") : "");
        pthread_mutex_unlock(&lock);
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "result", "code");
        for (int i = 0; i < 3; i++) {
            static const char *const kinds[] = {"totp", "sms", "backup"};
            cJSON_AddBoolToObject(o, kinds[i], cJSON_IsTrue(cJSON_GetObjectItem(j, kinds[i])));
        }
        out = cJSON_PrintUnformatted(o);
        cJSON_Delete(o);
    } else if (res.body && strstr(res.body, "captcha")) { // not bypassed
        out = answer("captcha", "Discord asked for a captcha, which this console cannot show. Try the QR code, or wait a few "
                                "hours and try again.");
    } else {
        const char *why = reason(cJSON_GetObjectItem(j, "errors"));
        if (!why) why = str(j, "message");
        out = answer("refused", res.status < 0 ? "Could not reach Discord. Check the console's network."
                                : why && *why  ? why
                                               : "Discord did not accept the sign-in.");
    }
    cJSON_Delete(j);
    if (res.body) storage_wipe(res.body, res.body_len);
    free(res.body);
    return out;
}

static http_response post(const char *path, cJSON *body)
{
    char *text = cJSON_PrintUnformatted(body);
    cJSON_Delete(body);
    http_response res = http_request("POST", path, text ? text : "{}", NULL);
    if (text) storage_wipe(text, strlen(text));
    free(text);
    return res;
}

char *login_password(const char *login, const char *password)
{
    if (!login || !*login || !password || !*password) return answer("refused", "Type your email or phone number and your password.");
    cJSON *b = cJSON_CreateObject();
    cJSON_AddStringToObject(b, "login", login);
    cJSON_AddStringToObject(b, "password", password);
    cJSON_AddFalseToObject(b, "undelete");
    cJSON_AddNullToObject(b, "login_source");
    cJSON_AddNullToObject(b, "gift_code_sku_id");
    return settle(post("/auth/login", b), "password");
}

char *login_code(const char *kind, const char *code)
{
    if (!kind || (strcmp(kind, "totp") != 0 && strcmp(kind, "sms") != 0 && strcmp(kind, "backup") != 0) || !code || !*code)
        return answer("refused", "Type the code.");
    char path[40];
    snprintf(path, sizeof path, "/auth/mfa/%s", kind);
    cJSON *b = cJSON_CreateObject();
    pthread_mutex_lock(&lock);
    cJSON_AddStringToObject(b, "ticket", ticket);
    if (instance[0]) cJSON_AddStringToObject(b, "login_instance_id", instance);
    pthread_mutex_unlock(&lock);
    cJSON_AddStringToObject(b, "code", code);
    cJSON_AddNullToObject(b, "login_source");
    cJSON_AddNullToObject(b, "gift_code_sku_id");
    return settle(post(path, b), "code");
}

char *login_sms(void)
{
    cJSON *b = cJSON_CreateObject();
    pthread_mutex_lock(&lock);
    cJSON_AddStringToObject(b, "ticket", ticket);
    pthread_mutex_unlock(&lock);
    http_response res = post("/auth/mfa/sms/send", b);
    cJSON *j = res.body ? cJSON_Parse(res.body) : NULL;
    const char *phone = str(j, "phone");
    char text[120];
    snprintf(text, sizeof text, "Code sent to %s.", phone ? phone : "your phone");
    char *out = res.status == 200 ? answer("sent", text)
                                  : answer("refused", str(j, "message") ? str(j, "message") : "Discord did not send the code.");
    cJSON_Delete(j);
    free(res.body);
    return out;
}

int login_waiting(void) { return waiting; }

int login_take(char *token, size_t cap)
{
    pthread_mutex_lock(&lock);
    const int have = waiting;
    if (have) {
        snprintf(token, cap, "%s", won);
        storage_wipe(won, sizeof won);
        waiting = 0;
    }
    pthread_mutex_unlock(&lock);
    return have;
}
