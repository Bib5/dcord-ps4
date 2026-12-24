// SPDX-License-Identifier: AGPL-3.0-or-later
// The trusted roots inside the program (tools/roots.py makes them from the bundle of ps4/deps.sh).
#pragma once
#include <stddef.h>

typedef struct {
    const unsigned char *der;
    size_t size;
    const unsigned char *subject; // its name as encoded, inside der
    size_t subject_size;
} root_place;
extern const root_place roots[];
extern const size_t roots_count;
