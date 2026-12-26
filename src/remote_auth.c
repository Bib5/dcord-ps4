#include "remote_auth.h"
#include "json_num.h"
#include "browser_auth.h"
#include "auth_web.h"
#include "props.h"
#include "wifi_setup.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <cJSON.h>
#include <mbedtls/base64.h>
#include <mbedtls/pk.h>
#include <mbedtls/rsa.h>
#include <mbedtls/sha256.h>

#include "http.h"
#include "gateway.h"
#include "log.h"
#include "status.h"
#include "ws.h"

#define REMOTE_AUTH_URL "wss://remote-auth-gateway.discord.gg/?v=2"
#define QR_PREFIX "https://discord.com/ra/"

static atomic_uint cancel_generation;

void remote_auth_restart(void)
{
    atomic_fetch_add(&cancel_generation, 1);
}

unsigned remote_auth_restarts(void)
{
    return atomic_load(&cancel_generation);
}

static int64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

// Standard base64 into out; url=1 gives base64url without padding.
static int b64(char *out, size_t cap, const unsigned char *in, size_t len, int url)
{
    size_t olen;
    if (mbedtls_base64_encode((unsigned char *)out, cap, &olen, in, len) != 0)
        return -1;
    if (url) {
        for (char *p = out; *p; p++)
            *p = *p == '+' ? '-' : *p == '/' ? '_' : *p;
        while (olen > 0 && out[olen - 1] == '=')
            out[--olen] = 0;
    }
    return 0;
}

// RSA-OAEP-SHA256 decrypt of a base64 string. Returns plaintext length or -1.
static int decrypt_b64(mbedtls_pk_context *pk, const char *in, unsigned char *out, size_t cap)
{
    unsigned char ct[512];
    size_t ctlen, olen;
    if (!in || mbedtls_base64_decode(ct, sizeof ct, &ctlen, (const unsigned char *)in, strlen(in)) != 0)
        return -1;
    if (ctlen != mbedtls_pk_get_len(pk))
        return -1;
    if (mbedtls_rsa_rsaes_oaep_decrypt(mbedtls_pk_rsa(*pk), tls_random, NULL, NULL, 0, &olen, ct, out,
                                       cap) != 0)
        return -1;
    return (int)olen;
}

static int send_op(ws_conn *ws, const char *op, const char *key, const char *value)
{
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "op", op);
    if (key)
        cJSON_AddStringToObject(m, key, value);
    char *s = cJSON_PrintUnformatted(m);
    cJSON_Delete(m);
    int r = s ? ws_send(ws, WS_TEXT, s, strlen(s)) : -1;
    free(s);
    return r;
}

// Exchange the ticket for the encrypted token over REST. The experiments preflight gives the
// anonymous cookies and browser fingerprint Discord expects on the login POST (as the PC does).
static int redeem_ticket(mbedtls_pk_context *pk, const char *ticket, char *out, size_t cap)
{
    if (!ticket || !ticket[0] || strlen(ticket) > 512 || strpbrk(ticket, "\"\\\r\n") != NULL) {
        LOG("remote auth: invalid ticket from gateway");
        return -1;
    }
    char *super = props_header();
    if (!super) {
        LOG("remote auth: out of memory");
        return -1;
    }
    char hdr[4096], cookie[1400] = "", fingerprint[128] = "";
    int result = -1;
    http_response res = {.status = -1};
    char *resp_headers = NULL;

    if (auth_web_exchange_headers(hdr, sizeof hdr, super, NULL, NULL, 0) == 0) {
        res = http_request_extra("GET", "/experiments", NULL, NULL, hdr, &resp_headers);
        if (res.status == 200) {
            if (resp_headers)
                (void)auth_web_cookie_header(resp_headers, cookie, sizeof cookie);
            cJSON *j = res.body && res.body_len ? cJSON_ParseWithLength(res.body, res.body_len) : NULL;
            if (j) {
                cJSON *fp = cJSON_GetObjectItemCaseSensitive(j, "fingerprint");
                if (cJSON_IsString(fp) && fp->valuestring && strlen(fp->valuestring) < sizeof fingerprint)
                    snprintf(fingerprint, sizeof fingerprint, "%s", fp->valuestring);
                cJSON_Delete(j);
            }
        } else {
            LOG("remote auth: experiments preflight HTTP %d", res.status);
        }
        free(resp_headers);
        free(res.body);
        resp_headers = NULL;
        res = (http_response){.status = -1};
    }

    cJSON *b = cJSON_CreateObject();
    cJSON_AddStringToObject(b, "ticket", ticket);
    char *body = cJSON_PrintUnformatted(b);
    cJSON_Delete(b);
    if (!body)
        goto done;
    if (auth_web_exchange_headers(hdr, sizeof hdr, super, cookie, fingerprint, 1) != 0) {
        LOG("remote auth: exchange headers too large");
        free(body);
        goto done;
    }
    res = http_request_extra("POST", "/users/@me/remote-auth/login", body, NULL, hdr, NULL);
    free(body);
    {
        cJSON *j = res.status == 200 && res.body ? cJSON_ParseWithLength(res.body, res.body_len) : NULL;
        if (!j) {
            LOG("remote auth: ticket redeem failed (HTTP %d, %zu bytes)", res.status, res.body_len);
            // Discord wants a captcha this console cannot show (often right after a
            // device was logged out). The PS4 port opens the local Wi-Fi token page.
            if (res.body && strstr(res.body, "captcha-required")) {
                char url[160] = "";
                if (wifi_setup_url(url, sizeof url) && url[0]) {
                    char note[256];
                    snprintf(note, sizeof note,
                             "Discord asked for a captcha. Open %s on your phone to send your Discord token.", url);
                    status_note(note);
                } else {
                    status_note("Discord asked for a captcha, which the QR code cannot show. "
                                "Try your password, or wait a few hours.");
                }
            }
        } else {
            unsigned char tok[256];
            int n = decrypt_b64(pk, cJSON_GetStringValue(cJSON_GetObjectItem(j, "encrypted_token")), tok,
                                sizeof tok - 1);
            if (n > 0 && (size_t)n < cap) {
                memcpy(out, tok, (size_t)n);
                out[n] = 0;
                result = 0;
            } else {
                LOG("remote auth: token decrypt failed");
            }
            cJSON_Delete(j);
        }
    }
    free(res.body);
done:
    free(super);
    return result;
}

static int remote_auth_attempt(char *out, size_t cap, unsigned generation)
{
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    unsigned char der[600], *spki;
    char pub_b64[800], fingerprint[64];
    int spki_len, result = -1;

    LOG("remote auth: generating key");
    if (mbedtls_pk_setup(&pk, mbedtls_pk_info_from_type(MBEDTLS_PK_RSA)) != 0 ||
        mbedtls_rsa_gen_key(mbedtls_pk_rsa(pk), tls_random, NULL, 2048, 65537) != 0 ||
        mbedtls_rsa_set_padding(mbedtls_pk_rsa(pk), MBEDTLS_RSA_PKCS_V21, MBEDTLS_MD_SHA256) != 0 ||
        (spki_len = mbedtls_pk_write_pubkey_der(&pk, der, sizeof der)) <= 0) {
        LOG("remote auth: key setup failed");
        mbedtls_pk_free(&pk);
        return -1;
    }
    spki = der + sizeof der - spki_len; // pk_write_*_der writes at the end of the buffer
    unsigned char hash[32];
    mbedtls_sha256(spki, (size_t)spki_len, hash, 0);
    b64(pub_b64, sizeof pub_b64, spki, (size_t)spki_len, 0);
    b64(fingerprint, sizeof fingerprint, hash, sizeof hash, 1);

    ws_conn ws;
    if (ws_open(&ws, REMOTE_AUTH_URL) != 0) {
        tls_close(&ws.tls);
        mbedtls_pk_free(&pk);
        return -1;
    }
    int64_t next_beat = 0, deadline = now_ms() + 30000; // until HELLO sets the real one
    char qr_url[128] = "";
    bool qr_shown = false;
    int interval = 0, acked = 1;
    char ticket[512] = "";
    for (;;) {
        if (atomic_load(&cancel_generation) != generation || browser_auth_pending() || gateway_switching())
            break;
        int64_t now = now_ms(), wake = next_beat && next_beat < deadline ? next_beat : deadline;
        if (now >= deadline) {
            LOG("remote auth: QR expired");
            break;
        }
        int wait_ms = (int)(wake - now);
        int r = ws_recv(&ws, wait_ms > 1000 ? 1000 : wait_ms);
        if (atomic_load(&cancel_generation) != generation)
            break;
        if (r == 0) {
            if (next_beat && now_ms() >= next_beat) {
                if (!acked) {
                    LOG("remote auth: heartbeat not acked");
                    break;
                }
                acked = 0;
                send_op(&ws, "heartbeat", NULL, NULL);
                next_beat += interval;
            }
            continue;
        }
        if (r != WS_TEXT) {
            LOG("remote auth: connection ended (%d)", r); // diagnostics: silent core exit 2026-12-02
            break; // closed or error; pending_login is handled before the server closes
        }

        cJSON *m = cJSON_Parse((const char *)ws.msg);
        const char *op = cJSON_GetStringValue(cJSON_GetObjectItem(m, "op"));
        if (!op) {
            cJSON_Delete(m);
            continue;
        }
        if (strcmp(op, "hello") == 0) {
            interval = (int)json_int(m, "heartbeat_interval", 0);
            deadline = now_ms() + (int64_t)json_int(m, "timeout_ms", 120000); // missing: Discord's 2 min
            next_beat = now_ms() + (int64_t)(interval * (rand() / (RAND_MAX + 1.0)));
            send_op(&ws, "init", "encoded_public_key", pub_b64);
        } else if (strcmp(op, "nonce_proof") == 0) {
            unsigned char nonce[256];
            char proof[400];
            int n = decrypt_b64(&pk, cJSON_GetStringValue(cJSON_GetObjectItem(m, "encrypted_nonce")),
                                nonce, sizeof nonce);
            if (n < 0 || auth_web_nonce_proof(nonce, (size_t)n, proof, sizeof proof) != 0) {
                LOG("remote auth: nonce decrypt failed");
                cJSON_Delete(m);
                break;
            }
            send_op(&ws, "nonce_proof", "proof", proof);
        } else if (strcmp(op, "pending_remote_init") == 0) {
            const char *fp = cJSON_GetStringValue(cJSON_GetObjectItem(m, "fingerprint"));
            if (!fp || strcmp(fp, fingerprint) != 0) {
                LOG("remote auth: fingerprint mismatch");
                cJSON_Delete(m);
                break;
            }
            snprintf(qr_url, sizeof qr_url, QR_PREFIX "%s", fp);
            status_qr(qr_url);
            status_state("login");
            if (!qr_shown) {
                LOG("remote auth: QR shown in the app");
                qr_shown = true;
            }
        } else if (strcmp(op, "pending_ticket") == 0) {
            LOG("remote auth: scanned, approve on the phone"); // whose phone stays out of the log
            status_qr(NULL);
            status_state("scanned");
        } else if (strcmp(op, "pending_login") == 0) {
            const char *t = cJSON_GetStringValue(cJSON_GetObjectItem(m, "ticket"));
            snprintf(ticket, sizeof ticket, "%s", t ? t : "");
            cJSON_Delete(m);
            break;
        } else if (strcmp(op, "cancel") == 0) {
            LOG("remote auth: cancelled on the phone");
            cJSON_Delete(m);
            break;
        } else if (strcmp(op, "heartbeat_ack") == 0) {
            acked = 1;
        }
        cJSON_Delete(m);
    }
    ws_close(&ws, 1000);
    status_qr(NULL);

    if (atomic_load(&cancel_generation) == generation && !browser_auth_pending() &&
        !gateway_switching() && ticket[0] && redeem_ticket(&pk, ticket, out, cap) == 0 &&
        atomic_load(&cancel_generation) == generation) {
        LOG("remote auth: logged in");
        status_note(NULL);
        result = 0;
    }
    mbedtls_pk_free(&pk);
    return result;
}

int remote_auth_login(char *out, size_t cap)
{
    for (;;) {
        unsigned generation = atomic_load(&cancel_generation);
        int result = remote_auth_attempt(out, cap, generation);
        if (atomic_load(&cancel_generation) == generation)
            return result;
        if (cap)
            out[0] = 0;
        status_qr(NULL);
        status_note(NULL);
        status_state("login");
        if (browser_auth_pending() || gateway_switching())
            return -1;
    }
}
