#pragma once
#include <stddef.h>

// Atomic owner-only session persistence, as directory/name, encrypted to this console (see
// browser_storage.c). Returns -1 without replacing on failure; never writes the token in the clear.
int session_save(const char *directory, const char *name, const char *token);
// The session saved as directory/name: 0, or 1 when it was still in the clear (an older
// build's file; save it again), -1 when missing, damaged or not this console's.
int session_load(const char *directory, const char *name, char *out, size_t cap);
// Any other data, sealed the same way and back, in memory: a cache that means nothing off this console.
// malloc'd; NULL when it fails, or when it is damaged, under another name or not this console's.
void *sealed_make(const char *name, const void *data, size_t len, size_t *out);
void *sealed_open(const char *name, const void *sealed, size_t len, size_t *out);
// Zeroes a secret; unlike a plain memset, never optimised away.
void storage_wipe(void *p, size_t n);
