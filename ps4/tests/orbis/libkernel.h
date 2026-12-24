// SPDX-License-Identifier: AGPL-3.0-or-later
// For the tests on the Mac: only what ps4/ui/video.cpp uses of the OpenOrbis header.
#pragma once
#include <stddef.h>
#include <sys/types.h>
extern "C" {
size_t sceKernelGetDirectMemorySize(void);
int sceKernelAllocateDirectMemory(off_t from, off_t to, size_t size, size_t align, int type, off_t *out);
int sceKernelMapDirectMemory(void **at, size_t size, int protection, int flags, off_t physical, size_t align);
int sceKernelLoadStartModule(const char *, std::size_t, const void *, std::uint32_t, void *, int *);
int sceKernelDlsym(int module, const char *name, void **at);
const char *sceKernelGetFsSandboxRandomWord();
int sceKernelMunmap(void *at, std::size_t size);
int sceKernelReleaseDirectMemory(off_t, std::size_t);
int sceKernelUsleep(unsigned us);
}
