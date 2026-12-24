// SPDX-License-Identifier: AGPL-3.0-or-later
// Only in the test package (TEST=1): which of the console's capture and encoding libraries a game-signed
// process can load on this firmware, and which of their functions are there. Nothing is called: a
// function of the console taken with the wrong arguments can take the process down.
#include "capture_probe.hpp"

#include "core/save_file.hpp"
#include "platform/ps5/system.hpp"

#include <cstdarg>
#include <cstdio>
#include <string>

#ifndef DCORD_TEST // only the second app carries it; the first one has an empty function
namespace ps4
{
void capture_probe(const char *) {}
}
#else

#ifdef __ORBIS__
extern "C"
{
    std::int64_t sceKernelLoadStartModule(const char *name, std::size_t argc, const void *argv, std::uint32_t flags, void *opt, int *result);
    int sceKernelDlsym(int module, const char *name, void **out);
    const char *sceKernelGetFsSandboxRandomWord(void);
}
#endif

namespace ps4
{

namespace
{
struct Library
{
    const char *module;
    const char *why;
    const char *functions[10]; // the ones that would do the work
};

// What a PS4 game can ask of the system for video. sceVideoRecording is what games themselves call for
// the Share button's recording, so it is the one that could give us an encoded picture.
constexpr Library kLibraries[] = {
    {"libSceVideoRecording.sprx", "records the game's picture (the Share button)",
     {"sceVideoRecordingOpen", "sceVideoRecordingOpen2", "sceVideoRecordingQueryMemSize", "sceVideoRecordingQueryMemSize2", "sceVideoRecordingSetInfo",
      "sceVideoRecordingStart", "sceVideoRecordingStop", "sceVideoRecordingClose", "sceVideoRecordingGetStatus", "sceVideoRecordingCopyBGRAtoNV12"}},
    {"libSceGameLiveStreaming.sprx", "the console's own broadcast",
     {"sceGameLiveStreamingInitialize", "sceGameLiveStreamingGetCurrentStatus", "sceGameLiveStreamingGetCurrentStatus2", "sceGameLiveStreamingEnableLiveStreaming",
      "sceGameLiveStreamingPermitLiveStreaming", "sceGameLiveStreamingSetMaxBitrate", "sceGameLiveStreamingSetMetadata", "sceGameLiveStreamingPermitServerSideRecording",
      "sceGameLiveStreamingGetCurrentBroadcastScreenLayout", nullptr}},
    {"libSceScreenShot.sprx", "one picture of the screen",
     {"sceScreenShotCapture", "sceScreenShotEnable", "sceScreenShotDisable", "sceScreenShotIsDisabled", "sceScreenShotSetOverlayImage", nullptr}},
    {"libSceVencCore.sprx", "the only encoder named in the console's own list of modules",
     {"sceVencCoreSetInputFrame", "sceVencCoreSyncEncode", nullptr}}, // the other names of it are not written down anywhere we could read
    {"libSceVideoNativeExtEssential.sprx", "what the system's own video apps use", {"sceVideoNativeExtEssentialInitialize", nullptr}},
    {"libSceVideoCoreInterface.sprx", "the video pipeline", {nullptr}},
    {"libSceSharePlay.sprx", "Share Play: the picture goes to another console", {"sceSharePlayInitialize", "sceSharePlayGetCurrentConnectionInfo", nullptr}},
    {"libSceRemoteplay.sprx", "Remote Play: the picture goes to a phone or a PC",
     {"sceRemoteplayInitialize", "sceRemoteplayGetConnectionStatus", "sceRemoteplayProhibit", nullptr}},
    {"libSceSocialScreen.sprx", "the second screen, beside the game's", {"sceSocialScreenInitialize", "sceSocialScreenSetMode", nullptr}},
    {"libSceAvcap.sprx", "video from a camera", {nullptr}},
    {"libSceAjm.sprx", "the console's codec engine", {"sceAjmInitialize", "sceAjmModuleRegister", "sceAjmInstanceCreate", nullptr}},
    {"libSceVideodec2.sprx", "the decoder we already use: the probe itself has to show something", {"sceVideodec2QueryDecoderMemorySize", nullptr}},
};

#ifdef __ORBIS__
int load(const char *name, char *where, std::size_t size)
{
    const char *const word = sceKernelGetFsSandboxRandomWord();
    for (int i = 0; i < 3; ++i)
    {
        if (i == 0)
            std::snprintf(where, size, "/system/common/lib/%s", name);
        else if (i == 1)
            std::snprintf(where, size, "/%s/common/lib/%s", word != nullptr ? word : "system", name);
        else
            std::snprintf(where, size, "%s", name);
        if (const int handle = static_cast<int>(sceKernelLoadStartModule(where, 0, nullptr, 0, nullptr, nullptr)); handle >= 0)
            return handle;
    }
    return -1;
}
#endif
} // namespace

// The report is also the memory of what was tried. A library can end the process while it loads, with no
// error to return, and what was not on the disc by then is lost: the first version left an empty file. So
// each name is written, and the file closed, before the library is loaded; the next time it is passed over.
namespace
{
void say(const char *path, const char *format, ...)
{
    if (std::FILE *out = std::fopen(path, "a"); out != nullptr)
    {
        std::va_list args;
        va_start(args, format);
        std::vfprintf(out, format, args);
        va_end(args);
        std::fclose(out);
    }
}
} // namespace

void capture_probe(const char *path)
{
    std::string before;
    hui::save::read_file(path, &before);
    if (before.empty())
        say(path, "What a game-signed process can load on this firmware. Nothing here is called, only looked for.\n"
                  "A library with nothing written under it ended the app while it was being loaded.\n\n");
#ifdef __ORBIS__
    for (const Library &library : kLibraries)
    {
        if (before.find(library.module) != std::string::npos)
            continue;
        say(path, "%s: %s\n", library.module, library.why);
        char where[192];
        const int module = load(library.module, where, sizeof where);
        say(path, "    %s\n", module >= 0 ? "loaded" : "NOT loaded");
        for (const char *const name : library.functions)
        {
            if (name == nullptr || module < 0)
                break;
            void *at = nullptr;
            const int rc = sceKernelDlsym(module, name, &at);
            say(path, "        %-52s %s\n", name, rc == 0 && at != nullptr ? "there" : "missing");
        }
    }
#else
    say(path, "(on the Mac there is nothing to load)\n");
#endif
    hui::sys::log("capture: the libraries are in %s", path);
}

} // namespace ps4
#endif
