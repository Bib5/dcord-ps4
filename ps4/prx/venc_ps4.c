// SPDX-License-Identifier: AGPL-3.0-or-later
// The console's side of venc.h: its library, found by name, and memory that the video chip can reach.
#ifdef __ORBIS__
#include "venc.h"

#include <sys/types.h>

#include "log.h"

int sceKernelLoadStartModule(const char *path, size_t args, const void *argp, uint32_t flags, void *opt, int *result);
int sceKernelDlsym(int handle, const char *name, void **at);
size_t sceKernelGetDirectMemorySize(void);
int sceKernelAllocateDirectMemory(off_t from, off_t to, size_t size, size_t align, int type, off_t *physical);
int sceKernelAllocateMainDirectMemory(size_t size, size_t align, int type, off_t *physical);
int sceKernelMapNamedDirectMemory(void **at, size_t size, int prot, int flags, off_t physical, size_t align, const char *name);
int sceKernelReleaseDirectMemory(off_t physical, size_t size);
int sceKernelMunmap(void *at, size_t size);
int sceKernelHasNeoMode(void);

void *venc_symbol(const char *name)
{
    static int library; // once loaded it stays: the next Go Live, and a newer version of this program, find it there
    if (library <= 0) {
        // The PS4 Pro has a library of its own; only the ordinary one was tried on the Mac.
        const char *const path = sceKernelHasNeoMode() ? "/system/priv/lib/libSceVencCoreForNeo.sprx" : "/system/priv/lib/libSceVencCore.sprx";
        LOG("encoder: loading %s", path); // if the console stops here, the log says where
        library = sceKernelLoadStartModule(path, 0, NULL, 0, NULL, NULL);
        LOG("encoder: the library: 0x%x", (unsigned)library);
    }
    void *at = NULL;
    return library > 0 && sceKernelDlsym(library, name, &at) == 0 ? at : NULL;
}

void *venc_memory(size_t size, uint64_t *physical)
{
    void *at = NULL;
    off_t p = 0;
    int rc = sceKernelAllocateDirectMemory(0, (off_t)sceKernelGetDirectMemorySize(), size, 0x10000, 0, &p);
    if (rc) {
        LOG("encoder: no direct memory: 0x%x", (unsigned)rc);
        rc = sceKernelAllocateMainDirectMemory(size, 0x10000, 0, &p);
    }
    if (rc) {
        LOG("encoder: no main memory either: 0x%x", (unsigned)rc);
        return NULL;
    }
    rc = sceKernelMapNamedDirectMemory(&at, size, 0x33, 0, p, 0x10000, "DcordEncoder"); // 0x33: the processor and the chip read and write
    if (rc) {
        LOG("encoder: its memory cannot be mapped: 0x%x", (unsigned)rc);
        sceKernelReleaseDirectMemory(p, size);
        return NULL;
    }
    *physical = (uint64_t)p;
    return at;
}
void venc_give_back(void *p, size_t size, uint64_t physical)
{
    sceKernelMunmap(p, size);
    sceKernelReleaseDirectMemory((off_t)physical, size);
}
#endif
