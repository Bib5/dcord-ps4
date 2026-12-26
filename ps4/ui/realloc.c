// SPDX-License-Identifier: AGPL-3.0-or-later
// realloc for the app, instead of OpenOrbis' (musl). That one makes a large block (over 224 KB) smaller with
// mremap(), which the PS4 does not have; it then copies the whole old block into the new, smaller one and writes
// over whatever comes after it. A big account's list, written out by cJSON, does exactly that: with the core in the
// app (no PayLoader) the app crashed a moment later, in malloc (26 Dec 2026). Every call in the app comes here
// (--wrap=realloc; in ps4/ui/inside.hpp's build the name is changed), and check_libs.py looks that it does.
#include <stdlib.h>
#include <string.h>

size_t malloc_usable_size(void *p); // <malloc.h>, which the Mac of the test has not
void *__wrap_realloc(void *p, size_t n);
void *__wrap_realloc(void *p, size_t n)
{
    if (!p) return malloc(n);
    const size_t room = malloc_usable_size(p);
    if (n <= room && n > room / 2) return p; // it fits, and there is not much to give back
    void *const new = malloc(n);
    if (!new) return n <= room ? p : NULL;
    memcpy(new, p, n < room ? n : room);
    free(p);
    return new;
}
