// SPDX-License-Identifier: AGPL-3.0-or-later
// Local Wi-Fi setup page for signing in while the console cannot show a captcha (or the QR
// exchange is refused). A phone or PC on the same network sends a Discord session token to the
// console; the token is validated before the login thread saves it, and never written to a log.
#pragma once
#include <stddef.h>

int wifi_setup_start(void); // 0 when the local page is listening
void wifi_setup_stop(void);
int wifi_setup_url(char *out, size_t cap); // 1 and the URL when the page is up
int wifi_setup_pending(void);              // 1 while a validated token waits for the login thread
// Takes the waiting token (and its username) out; 1 if there was one.
int wifi_setup_take_login(char *token, size_t token_cap, char *user, size_t user_cap);
