// SPDX-License-Identifier: GPL-3.0-or-later
// The interface's system services, on the PS4.
#include "dcord_test.h"
#include "mic.hpp"
#include "platform/ps5/sce_module.hpp"
#include "platform/ps5/system.hpp"

#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>

// Only on the PS5; pad.cpp calls it, but the PS4's controller has no other vibration mode.
extern "C" int scePadSetVibrationMode(int, int) { return 0; }

// ---- for the Discord core (C) ----
extern "C"
{
int sysctl(const int *mib, unsigned count, void *out, std::size_t *size, const void *in, std::size_t in_size);

// Like src/platform/entropy_ps5.c (CTL_KERN, KERN_ARND), without <sys/sysctl.h>, which OpenOrbis
// lacks. Not through libSceRandom: the console does not load it by itself.
int mbedtls_hardware_poll(void *, unsigned char *out, std::size_t len, std::size_t *got)
{
    for (*got = 0; *got < len;)
    {
        const int arnd[2] = {1, 37};
        std::size_t n = len - *got < 256 ? len - *got : 256;
        if (sysctl(arnd, 2, out + *got, &n, nullptr, 0) != 0 || n == 0)
        {
            hui::sys::log("random numbers: sysctl failed");
            return -1;
        }
        *got += n;
    }
    return 0;
}

// The console's identifier, from which src/browser_storage.c makes the session's key. The system's
// function cannot be found from a game (sceKernelDlsym refuses), but the kernel gives the same
// value: the two were compared on the console.
int sysctlbyname(const char *name, void *out, std::size_t *size, const void *in, std::size_t in_size);

int sceKernelGetOpenPsId(void *out)
{
    for (const char *name : {"machdep.openpsid", "machdep.openpsid_for_sys"})
    {
        std::size_t size = 16;
        if (sysctlbyname(name, out, &size, nullptr, 0) == 0 && size == 16)
            return 0;
        hui::sys::log("the console's key: %s, error %d", name, errno);
    }
    return -1;
}

// OpenSSL (the encryption of calls) takes its seed from here; musl's version makes a Linux call.
int getentropy(void *out, std::size_t size)
{
    std::size_t got = 0;
    return size <= 256 && mbedtls_hardware_poll(nullptr, static_cast<unsigned char *>(out), size, &got) == 0 ? 0 : -1;
}

// CLOCK_MONOTONIC is 1 in the OpenOrbis headers, but 4 on the console, where 1 is processor time.
int __real_clock_gettime(clockid_t clock, timespec *out);
int __wrap_clock_gettime(clockid_t clock, timespec *out) { return __real_clock_gettime(clock == 1 ? 4 : clock, out); }

void log_printf(const char *format, ...)
{
    char line[512];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(line, sizeof line, format, arguments);
    va_end(arguments);
    hui::sys::log("%s", line);
}
}

namespace hui::ps5
{
void *linked_function(std::string_view name)
{
    if (name == "sceAudioInOpen")
        return reinterpret_cast<void *>(ps4::mic_open);
    if (name == "sceAudioInInput")
        return reinterpret_cast<void *>(ps4::mic_input);
    if (name == "sceAudioInClose")
        return reinterpret_cast<void *>(ps4::mic_close);
    if (name == "sceUserServiceGetForegroundUser")
        return reinterpret_cast<void *>(sceUserServiceGetForegroundUser);
    return nullptr;
}
} // namespace hui::ps5

namespace hui::sys
{

std::int64_t monotonic_us() { return static_cast<std::int64_t>(sceKernelGetProcessTime()); }

void log(const char *format, ...)
{
    static std::mutex lock;
    // The run before stays: if that one crashed, its log is the only one that knows.
    static std::FILE *file = (std::rename("/data/ps4-discord" DCORD_TAG "-app.txt", "/data/ps4-discord" DCORD_TAG "-app-before.txt"),
                              std::fopen("/data/ps4-discord" DCORD_TAG "-app.txt", "w"));
    char line[512];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(line, sizeof line - 1, format, arguments);
    va_end(arguments);
    const long long at = monotonic_us() / 1000;
    const std::lock_guard<std::mutex> guard(lock);
    if (file != nullptr)
    {
        std::fprintf(file, "[%6lld] %s\n", at, line); // ms since the process started
        std::fflush(file);
    }
    // Klog is a 115200 baud serial line and the writer waits: one long line held up a whole frame
    // (12 ms). Only the start and the exit go there.
    if (file == nullptr || std::strncmp(line, "START", 5) == 0 || std::strncmp(line, "END", 3) == 0)
    {
        sceKernelDebugOutText(0, "[ps4-discord] ");
        sceKernelDebugOutText(0, line);
        sceKernelDebugOutText(0, "\n");
    }
}

bool hide_splash_screen() { return sceSystemServiceHideSplashScreen() == 0; }
void sleep_us(std::uint32_t microseconds) { sceKernelUsleep(microseconds); }

void park()
{
    for (;;)
        sceKernelUsleep(100000);
}

#ifdef DCORD_INSIDE
} // namespace hui::sys
namespace dcord { void hide(); }
namespace hui::sys
{
void quit() // only this part of the app ends
{
    log("END: Dcord cannot go on");
    dcord::hide();
    park();
}
#else
void quit()
{
    log("END exit");
    sceSystemServiceLoadExec("exit", nullptr);
    park();
}
#endif

} // namespace hui::sys
