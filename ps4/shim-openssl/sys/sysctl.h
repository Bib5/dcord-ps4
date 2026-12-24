// Missing from OpenOrbis. Only what OpenSSL uses for random numbers when getentropy() does
// not exist; the values are FreeBSD's, as in ps4/ui/system.cpp.
#pragma once
#include <stddef.h>
#define CTL_KERN 1
#define KERN_ARND 37
#ifdef __cplusplus
extern "C"
#endif
int sysctl(const int *mib, unsigned count, void *out, size_t *size, const void *in, size_t in_size);
