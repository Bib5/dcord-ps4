// SPDX-License-Identifier: AGPL-3.0-or-later
// The console's side of venc.h: its libraries, found by name, and memory that the video chip can reach.
// Which output, size and rate mean what was read from Sony's own service that shares the screen (SceAvCapture).
#ifdef __ORBIS__
#include "venc.h"

#include <string.h>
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

int venc_screen(int lines, int fps)
{
    enum { WHOLE = 0x7001, HALF = 0x7003 }; // an output of its own, at 60 or at 30; 0x7002 is the console's recording
    typedef struct { uint32_t size; uint8_t encoding, range, colours, depth; uint64_t rate, lines, rest; } mode; // 0xff: any
    static int (*change)(uint64_t output, const void *, const void *, const mode *, const uint32_t *source, uint64_t flags);
    static uint64_t on;
    if (!change) {
        int (*init)(void) = NULL;
        const int library = sceKernelLoadStartModule("/system/common/lib/libSceAvSetting.sprx", 0, NULL, 0, NULL, NULL);
        if (library < 0) return library;
        void *at = NULL;
        int rc = sceKernelDlsym(library, "sceAvSettingInit", &at);
        if (rc) return rc < 0 ? rc : -rc;
        memcpy(&init, &at, sizeof at);
        if ((rc = init()) < 0) return rc; // it is told once: again is no error
        if ((rc = sceKernelDlsym(library, "sceAvSettingChangeOutputMode2", &at))) return rc < 0 ? rc : -rc;
        memcpy(&change, &at, sizeof at);
    }
    const uint32_t source = 0; // all that is on the screen
    if (on) { // also before another size
        const mode none = {.size = sizeof none};
        const int rc = change(on, NULL, NULL, &none, NULL, 0);
        LOG("encoder: output 0x%llx off: 0x%x", (unsigned long long)on, (unsigned)rc);
        on = 0;
        if (!lines) return rc;
    }
    if (!lines) return 0;
    mode want;
    memset(&want, 0xff, sizeof want);
    want.size = sizeof want, want.encoding = 4, want.range = 1, want.colours = lines >= 540 ? 5 : 4; // BT.709, BT.601
    want.rate = fps > 30 ? 3 : 6, want.lines = lines >= 720 ? 9 : lines >= 540 ? 0x82 : 0x80;
    const uint64_t output = fps > 30 ? WHOLE : HALF;
    const int rc = change(output, NULL, NULL, &want, &source, 0);
    LOG("encoder: output 0x%llx, %d lines at %d: 0x%x", (unsigned long long)output, lines, fps, (unsigned)rc);
    if (rc >= 0) on = output;
    return rc;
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
