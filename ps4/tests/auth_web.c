// SPDX-License-Identifier: AGPL-3.0-or-later
// The browser-like pieces of the QR sign-in: the nonce proof, the anonymous cookie header and
// the exchange headers. No network and no secret.
#include "auth_web.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    char out[512];

    // SHA-256(nonce), base64url without padding: Discord's remote-auth proof.
    assert(auth_web_nonce_proof((const unsigned char *)"nonce", 5, out, sizeof out) == 0);
    assert(strcmp(out, "eDd7UldXtJRCf4kBT5fXmSjzk40U61HiD7XeyYNOswQ") == 0);
    assert(auth_web_nonce_proof((const unsigned char *)"n1", 2, out, sizeof out) == 0);
    assert(strcmp(out, "Z2uLuEznJn3VIN7KSBHI8QpT5jY1LwaYf0L-QlrO3YA") == 0);
    assert(auth_web_nonce_proof((const unsigned char *)"n2", 2, out, sizeof out) == 0);
    assert(strcmp(out, "BICpPS6bCUuJ4I4Bl2CJrBgZOvgCxmtjHMjS3BuujIg") == 0);
    assert(auth_web_nonce_proof((const unsigned char *)"", 0, out, sizeof out) == 0);
    assert(strcmp(out, "47DEQpj8HBSa-_TImW-5JCeuQeRkm5NMpJWZG3hSuFU") == 0);
    assert(auth_web_nonce_proof((const unsigned char *)"nonce", 5, out, 8) == -1); // no room

    // Set-Cookie only: expired ones skipped, last value wins, fields after ';' ignored.
    const char *headers =
        "content-type: application/json\r\n"
        "Set-Cookie: __dcfduid=abc123; Expires=Tue, 23-Dec-2031 16:45:38 GMT; Max-Age=157680000; "
        "Secure; HttpOnly; Path=/\r\n"
        "Set-Cookie: __sdcfduid=def456; Path=/\r\n"
        "Set-Cookie: _cfuvid=xyz-1.0; HttpOnly; SameSite=None\r\n"
        "Set-Cookie: gone=1; Max-Age=0; Path=/\r\n"
        "Set-Cookie: also_gone=1; max-age=-1\r\n"
        "Set-Cookie: __dcfduid=replaced; Path=/\r\n";
    assert(auth_web_cookie_header(headers, out, sizeof out) == 0);
    assert(strcmp(out, "__dcfduid=replaced; __sdcfduid=def456; _cfuvid=xyz-1.0") == 0);
    assert(auth_web_cookie_header("content-type: text/plain\r\n", out, sizeof out) == -1 && out[0] == '\0');
    assert(auth_web_cookie_header(NULL, out, sizeof out) == -1);
    assert(auth_web_cookie_header("Set-Cookie: a=1; Path=/\r\nSet-Cookie: b=2; Path=/\r\n", out, 5) == 0);
    assert(strcmp(out, "a=1") == 0);
    assert(auth_web_cookie_header("Set-Cookie: bad name=1\r\nSet-Cookie: bad=sp ace\r\n"
                                  "Set-Cookie: =value\r\nSet-Cookie: empty=\r\n",
                                  out, sizeof out) == -1);
    assert(auth_web_cookie_header("set-cookie: lower=Works; Path=/\r\n", out, sizeof out) == 0);
    assert(strcmp(out, "lower=Works") == 0);

    // The preflight asks like a browser, without a body and without cookies/fingerprint.
    char hdr[4096];
    assert(auth_web_exchange_headers(hdr, sizeof hdr, "SUPER", NULL, NULL, 0) == 0);
    assert(strstr(hdr, "Accept: */*\r\n") && strstr(hdr, "Accept-Language: en-US,en;q=0.9\r\n"));
    assert(strstr(hdr, "User-Agent: Mozilla/5.0") && strstr(hdr, "X-Super-Properties: SUPER\r\n"));
    assert(strstr(hdr, "X-Discord-Locale: en-US\r\n") && strstr(hdr, "Referer: https://discord.com/login\r\n"));
    assert(strstr(hdr, "Sec-Fetch-Dest: empty\r\n") && strstr(hdr, "Sec-Fetch-Mode: cors\r\n") &&
           strstr(hdr, "Sec-Fetch-Site: same-origin\r\n"));
    assert(!strstr(hdr, "Content-Type:") && !strstr(hdr, "X-Discord-Timezone:") &&
           !strstr(hdr, "X-Fingerprint:") && !strstr(hdr, "Cookie:") && !strstr(hdr, "Origin:"));

    // The ticket POST adds the body type, timezone, origin, fingerprint and anonymous cookies.
    assert(auth_web_exchange_headers(hdr, sizeof hdr, "SUPER", "__dcfduid=abc; __sdcfduid=def",
                                     "FP123", 1) == 0);
    assert(strstr(hdr, "Content-Type: application/json\r\n"));
    assert(strstr(hdr, "X-Discord-Timezone: UTC\r\n") && strstr(hdr, "Origin: https://discord.com\r\n"));
    assert(strstr(hdr, "X-Fingerprint: FP123\r\n"));
    assert(strstr(hdr, "Cookie: __dcfduid=abc; __sdcfduid=def\r\n"));
    assert(auth_web_exchange_headers(hdr, 32, "SUPER", NULL, NULL, 0) == -1);

    puts("auth_web_test: ok");
    return 0;
}
