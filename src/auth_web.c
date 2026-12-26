#include "auth_web.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <mbedtls/base64.h>
#include <mbedtls/sha256.h>

#include "props.h"

#define COOKIE_SLOTS 16
#define COOKIE_NAME_MAX 40
#define COOKIE_VALUE_MAX 160

int auth_web_nonce_proof(const unsigned char *nonce, size_t len, char *out, size_t cap)
{
    unsigned char hash[32];
    size_t olen;

    if (mbedtls_sha256(nonce, len, hash, 0) != 0 ||
        mbedtls_base64_encode((unsigned char *)out, cap, &olen, hash, sizeof hash) != 0)
        return -1;
    for (size_t i = 0; i < olen; i++)
        out[i] = out[i] == '+' ? '-' : out[i] == '/' ? '_' : out[i];
    while (olen > 0 && out[olen - 1] == '=')
        out[--olen] = 0;
    return 0;
}

static int ci_contains(const char *hay, size_t hay_len, const char *needle)
{
    const size_t n = strlen(needle);
    if (n == 0)
        return 1;
    for (size_t i = 0; i + n <= hay_len; i++)
        if (strncasecmp(hay + i, needle, n) == 0)
            return 1;
    return 0;
}

static int cookie_name_char(unsigned char c)
{
    return isalnum(c) || c == '_' || c == '-' || c == '.';
}

int auth_web_cookie_header(const char *response_headers, char *out, size_t cap)
{
    struct {
        char name[COOKIE_NAME_MAX];
        char value[COOKIE_VALUE_MAX];
    } jar[COOKIE_SLOTS];
    const char *line = response_headers;
    size_t used = 0;
    int n = 0;

    if (!response_headers || !out || cap == 0)
        return -1;
    out[0] = '\0';
    while (line && *line) {
        const char *eol = strstr(line, "\r\n");
        const size_t len = eol ? (size_t)(eol - line) : strlen(line);
        const char *p = line, *end, *eq;
        size_t nl, vl, k;

        if (len < 12 || strncasecmp(line, "Set-Cookie:", 11) != 0)
            goto next_line;
        if (ci_contains(line, len, "Max-Age=0") || ci_contains(line, len, "max-age=-1"))
            goto next_line;
        p = line + 11;
        end = line + len;
        while (p < end && (*p == ' ' || *p == '\t'))
            p++;
        {
            const char *semi = memchr(p, ';', (size_t)(end - p));
            if (semi)
                end = semi;
        }
        while (end > p && (end[-1] == ' ' || end[-1] == '\t'))
            end--;
        eq = memchr(p, '=', (size_t)(end - p));
        if (!eq || eq == p)
            goto next_line;
        nl = (size_t)(eq - p);
        vl = (size_t)(end - eq - 1);
        if (nl >= COOKIE_NAME_MAX || vl == 0 || vl >= COOKIE_VALUE_MAX)
            goto next_line;
        for (k = 0; k < nl; k++)
            if (!cookie_name_char((unsigned char)p[k]))
                goto next_line;
        for (k = 0; k < vl; k++) {
            const unsigned char c = (unsigned char)eq[1 + k];
            if (c < 0x21 || c > 0x7e || c == ';' || c == '"')
                goto next_line;
        }
        for (int i = 0; i < n; i++) {
            if (strlen(jar[i].name) == nl && memcmp(jar[i].name, p, nl) == 0) {
                memcpy(jar[i].value, eq + 1, vl);
                jar[i].value[vl] = '\0';
                goto next_line;
            }
        }
        if (n < COOKIE_SLOTS) {
            memcpy(jar[n].name, p, nl);
            jar[n].name[nl] = '\0';
            memcpy(jar[n].value, eq + 1, vl);
            jar[n].value[vl] = '\0';
            n++;
        }
next_line:
        if (!eol)
            break;
        line = eol + 2;
    }
    for (int i = 0; i < n; i++) {
        const size_t nl = strlen(jar[i].name), vl = strlen(jar[i].value);
        const size_t need = nl + 1 + vl + (used ? 2 : 0);
        if (used + need + 1 > cap)
            continue;
        if (used) {
            out[used++] = ';';
            out[used++] = ' ';
        }
        memcpy(out + used, jar[i].name, nl);
        used += nl;
        out[used++] = '=';
        memcpy(out + used, jar[i].value, vl);
        used += vl;
        out[used] = '\0';
    }
    return used ? 0 : -1;
}

int auth_web_exchange_headers(char *hdr, size_t cap, const char *super, const char *cookie,
                              const char *fingerprint, int include_content_type)
{
    int n = 0, r;

#define ADD(...)                                                                                \
    do {                                                                                        \
        r = snprintf(hdr + n, cap - (size_t)n, __VA_ARGS__);                                    \
        if (r < 0 || (size_t)r >= cap - (size_t)n)                                              \
            return -1;                                                                          \
        n += r;                                                                                 \
    } while (0)
    if (include_content_type)
        ADD("Content-Type: application/json\r\n");
    ADD("Accept: */*\r\nAccept-Language: en-US,en;q=0.9\r\nUser-Agent: %s\r\n"
        "X-Super-Properties: %s\r\nX-Discord-Locale: en-US\r\n", USER_AGENT, super);
    if (include_content_type)
        ADD("X-Discord-Timezone: UTC\r\nOrigin: https://discord.com\r\n");
    if (fingerprint && fingerprint[0])
        ADD("X-Fingerprint: %s\r\n", fingerprint);
    ADD("Referer: https://discord.com/login\r\nSec-Fetch-Dest: empty\r\n"
        "Sec-Fetch-Mode: cors\r\nSec-Fetch-Site: same-origin\r\n");
    if (cookie && cookie[0])
        ADD("Cookie: %s\r\n", cookie);
#undef ADD
    return 0;
}
