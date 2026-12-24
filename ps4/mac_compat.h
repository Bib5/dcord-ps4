// Only for the tests on the Mac: dcord uses getrandom, which exists only on Linux.
#pragma once
#include <stdlib.h>
#include <sys/types.h>
static inline ssize_t getrandom(void *out, size_t n, unsigned flags)
{
    (void)flags;
    arc4random_buf(out, n);
    return (ssize_t)n;
}
