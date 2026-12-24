// SPDX-License-Identifier: AGPL-3.0-or-later
// Replaces src/core_key.c: the local API's key stays in memory; the background program leaves it for
// the app in a file in the session's folder (0700), read only by its user.
#include "core_key.h"

#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

// Two places: whoever reads the key sees a whole one, the old or the new.
static char keys[2][CORE_KEY_LEN + 1];
static atomic_int current;

static void publish(const char *text)
{
    const int next = !current;
    memcpy(keys[next], text, CORE_KEY_LEN);
    current = next;
}

int core_key_make(const char *dir, const unsigned char raw[32])
{
    (void)dir;
    char text[CORE_KEY_LEN + 1];
    for (int i = 0; i < 32; i++)
        snprintf(text + 2 * i, 3, "%02x", raw[i]);
    publish(text);
    return 0;
}
const char *core_key_text(void) { return keys[current]; }
void core_key_keep(void) {}
const char *core_key_error(void) { return ""; }
int core_key_ok(const char *s, size_t n)
{
    const char *key = core_key_text();
    unsigned char diff = key[0] == 0 || n != CORE_KEY_LEN;
    for (size_t i = 0; i < CORE_KEY_LEN && i < n; i++)
        diff |= (unsigned char)(s[i] ^ key[i]);
    return diff == 0;
}

int core_key_save(const char *path)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    int ok = fd >= 0 && write(fd, core_key_text(), CORE_KEY_LEN) == CORE_KEY_LEN;
    if (fd >= 0) close(fd);
    return ok ? 0 : -1;
}

int core_key_load(const char *path)
{
    char text[CORE_KEY_LEN + 1] = "";
    int fd = open(path, O_RDONLY);
    int ok = fd >= 0 && read(fd, text, CORE_KEY_LEN) == CORE_KEY_LEN &&
             strspn(text, "0123456789abcdef") == CORE_KEY_LEN;
    if (fd >= 0) close(fd);
    if (ok && strcmp(text, core_key_text()) != 0) publish(text);
    return ok ? 0 : -1;
}
