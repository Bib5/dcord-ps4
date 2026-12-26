// SPDX-License-Identifier: AGPL-3.0-or-later
// Browser-like pieces of Discord's QR sign-in: the nonce proof and the anonymous web-session
// headers/cookies around the remote-auth ticket exchange.
#pragma once
#include <stddef.h>

// Unpadded base64url(SHA256(nonce)): what Discord expects as `proof` in nonce_proof.
int auth_web_nonce_proof(const unsigned char *nonce, size_t len, char *out, size_t cap);

// Cookies from response headers: Set-Cookie lines, skipping expired ones, last value wins.
// Returns 0 and a "name=value; name=value" Cookie header in out, or -1 when there are none.
int auth_web_cookie_header(const char *response_headers, char *out, size_t cap);

// Browser-like headers for GET /experiments (include_content_type=0) or the ticket exchange POST
// (include_content_type=1). Returns 0, or -1 when the headers do not fit.
int auth_web_exchange_headers(char *hdr, size_t cap, const char *super, const char *cookie,
                              const char *fingerprint, int include_content_type);
