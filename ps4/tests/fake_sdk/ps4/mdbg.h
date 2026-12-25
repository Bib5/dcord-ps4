#pragma once
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
int mdbg_copyout(pid_t, intptr_t, void *, size_t);
