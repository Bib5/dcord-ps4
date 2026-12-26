// SPDX-License-Identifier: GPL-3.0-or-later
// Discord on the PS4: dcord's screens from app/, drawn on the CPU. dcord's core from src/ runs in the
// background program (core_link.h); the interface talks to it through the local API, as on the PS5.
#include "app_core.h"
#ifndef DCORD_INSIDE
#include "bench.hpp"
#include "capture_probe.hpp"
#endif
#include "dcord_test.h"
#include "core_link.h"
#include "app/art.hpp"
#include "app/shell.hpp"
#include "app/text_engine.hpp"
#include "audio/cues.hpp"
#include "audio/mixer.hpp"
#include "core/input.hpp"
#include "core/inside.hpp"
#include "core/settings.hpp"
#include "core/save_file.hpp"
#include "core/thread_use.hpp"
#include "discord/client.hpp"
#include "discord/emoji.hpp"
#include "emoji_art.hpp"
#include "remote_art.hpp"
#include "stream_view.hpp"
#include "screens/emoji_picker.hpp"
#include "gfx/renderer.hpp"
#include "platform/ps5/audio_out.hpp"
#include "platform/ps5/pad.hpp"
#include "platform/ps5/system.hpp"
#include "platform/ps5/voice_audio.hpp"
#include "ui/fonts.hpp"
#include "../meter.h"
#include "inside.hpp"
#include "video.hpp"
#include "voice_note.hpp"
extern "C"
{
#include "../../src/browser_storage.h"
}

#include <pthread.h>
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#ifndef APP_ROOT // the test on the Mac has others
#define APP_ROOT "/app0"
#define EMOJI_PACK APP_ROOT "/assets/art/emoji.pack"
#define DATA_ROOT "/data"
#endif

static std::string g_assets = APP_ROOT "/assets"; // Dcord's files

#ifdef DCORD_INSIDE
// ---- a part of another app: inside.hpp
namespace
{
dcord::Host host;
std::atomic<bool> screen_wanted{false}, screen_ours{false}, over{false}; // over: it ended and does not come back
std::atomic<bool> in_a_call{false};
std::atomic<int> unread_now{0};
bool begun = false;
} // namespace
static int inside_main();
static void as_owner(int on) // hui::AsOwner for the core's files, in C
{
    static std::optional<hui::AsOwner> owner;
    static std::mutex turn;
    if (on)
        turn.lock(), owner.emplace();
    else
        owner.reset(), turn.unlock();
}

namespace dcord
{
void show(const Host &from)
{
    if (over)
        return;
    screen_wanted = true;
    if (begun)
        return;
    begun = true;
    host = from;
    g_assets = host.assets;
    hui::g_leave = hide, hui::g_leave_to = host.name;
    if (geteuid() == 0)
        hui::g_owner = 1; // the user that apps run as: Dcord as an app of its own reads the same files
    pthread_t thread;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 4u << 20);
    if (pthread_create(&thread, &attr, [](void *) -> void * { return inside_main(), nullptr; }, nullptr) != 0)
        over = true, screen_wanted = false;
    pthread_attr_destroy(&attr);
}
bool shown() { return screen_wanted || screen_ours; }
void hide() { screen_wanted = false; }
Now now() { return {begun, over, in_a_call, unread_now}; }
} // namespace dcord
#endif

extern "C" int sceNetInit(void);
extern "C" int malloc_locks(); // once.cpp
extern "C" int sceUserServiceInitialize(const void *params);
extern "C" int sceUserServiceGetInitialUser(int *user);
// Where an audio output goes (0 = nowhere) and its volume.
struct PortState
{
    std::uint16_t output;
    std::uint8_t channels, reserved0;
    std::int16_t volume;
    std::uint16_t reroutes;
    std::uint64_t reserved[8];
};
extern "C" int sceAudioOutGetPortState(int handle, PortState *state);
extern "C" int sceSystemServiceParamGetInt(int id, int *value);
// As in app/src/main.cpp: in the background (the main menu) or under the PS menu, the app goes on.
struct SystemStatus
{
    std::int32_t events;
    bool ui_overlaid, in_background, cpu_mode7_normal, streaming, out_of_vr_area;
    std::uint8_t reserved[125];
};
extern "C" int sceSystemServiceGetStatus(SystemStatus *status);

// Is the app the one on the screen? If not, the core uses the console's notifications.
static void look_in_front(discord::Client &client, ps4::Stream &stream)
{
    SystemStatus status{};
    if (sceSystemServiceGetStatus(&status) != 0)
        return;
#ifdef DCORD_INSIDE
    // The PS button took the user to the console's menu and from there back to the other app: to its own screen.
    static bool was_behind;
    if (was_behind && !status.in_background)
        dcord::hide();
    was_behind = status.in_background;
    const bool front = !status.in_background && !status.ui_overlaid && screen_ours;
#else
    const bool front = !status.in_background && !status.ui_overlaid;
#endif
    if (front != client.front())
        hui::sys::log("on screen: %s (background %d, under the menu %d)", front ? "yes" : "no", status.in_background, status.ui_overlaid);
    client.set_front(front);
    stream.set_visible(!status.in_background);
}

// The difference from UTC in the console's settings: 4 is the time zone, 5 the summer time.
static int utc_minutes()
{
    int zone = 0, summer = 0;
    if (sceSystemServiceParamGetInt(4, &zone) != 0)
        zone = 0;
    if (sceSystemServiceParamGetInt(5, &summer) != 0)
        summer = 0;
    return zone + (summer != 0 ? 60 : 0);
}

// Without the background program, the core runs here.
static void own_core()
{
    int user = 0;
    sceUserServiceInitialize(nullptr);
    sceUserServiceGetInitialUser(&user);
    if (app_core_start(DATA_ROOT "/ps4-discord", DATA_ROOT "/ps4-discord-ui", user, nullptr) != 0)
        return hui::sys::log("core: did not start");
    hui::ps5::g_voice_dial = app_core_dial_audio;
    discord::g_core_dial = app_core_dial;
}

// A job on its own thread; wait() waits for it.
class Task
{
  public:
    explicit Task(std::function<void()> work) : work_(std::move(work))
    {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 1u << 20);
        started_ = pthread_create(&thread_, &attr, [](void *self) -> void * { return static_cast<Task *>(self)->work_(), nullptr; }, this) == 0;
        pthread_attr_destroy(&attr);
        if (!started_)
            work_();
    }
    Task(const Task &) = delete;
    Task &operator=(const Task &) = delete;
    void wait()
    {
        if (started_)
            pthread_join(thread_, nullptr);
        started_ = false;
    }

  private:
    std::function<void()> work_;
    pthread_t thread_{};
    bool started_ = false;
};

// The mean and the maximum of some durations, written to the log now and then.
struct Spent
{
    double total = 0, worst = 0;
    int count = 0;
    void add(std::int64_t from, std::int64_t to)
    {
        const double ms = static_cast<double>(to - from) / 1000.0;
        total += ms, worst = std::max(worst, ms), ++count;
    }
};

// When the console reached our code; what comes before is the loading of the program.
static std::int64_t loaded_us;
__attribute__((constructor)) static void mark_loaded() { loaded_us = hui::sys::monotonic_us(); }

#ifdef DCORD_INSIDE
static int inside_main()
#else
int main()
#endif
{
    using namespace hui;
#ifdef DCORD_INSIDE
    core_link_files = as_owner;
    app_core_files(as_owner);
#endif
    sys::log("START app%s, loaded in %lld ms", DCORD_TAG, static_cast<long long>(loaded_us / 1000));
#ifdef __ORBIS__
    sys::log("memory: %s between threads", malloc_locks() ? "locked" : "NOT LOCKED"); // once.cpp
#endif
    const std::string &assets = g_assets, data_root = DATA_ROOT "/ps4-discord-ui";
    static std::string program_file; // the thread that sends it reads the name later
    program_file = assets + "/ingame.z";
#ifndef DCORD_INSIDE
    // Asked from the computer, only once. Not access(): in the app it says that the file does not exist.
    if (unlink(DATA_ROOT "/ps4-discord-ui/bench") == 0)
        sys::log("measurement: %d", ps4::bench(assets, data_root + "/bench-data", DATA_ROOT "/ps4-discord-bench.txt"));
    // The plugin watches what a game gives libSceVideoOut only if the second app was the last one opened.
#ifdef DCORD_TEST
    if (const int mark = open(DATA_ROOT "/ps4-discord-screen", O_WRONLY | O_CREAT | O_TRUNC, 0644); mark >= 0)
        close(mark);
    // What the console has for capturing and encoding a picture. Only when asked from the computer (push.py
    // test capture): the app ended right here, both times it was started on the console (25.12.2026).
    Task capture([]
                 {
                     if (unlink(DATA_ROOT "/ps4-discord-ui/capture") == 0)
                         ps4::capture_probe(DATA_ROOT "/ps4-discord" DCORD_TAG "-capture.txt");
                 });
#else
    unlink(DATA_ROOT "/ps4-discord-screen");
#endif
#endif
    // First the account: as it was the last time, and from the background program if that runs already.
    sys::log("network: 0x%x", static_cast<unsigned>(sceNetInit()));
    discord::Client client;
    bool linked = false;
    std::string program;
    if (save::read_file(assets + "/ingame.txt", &program))
        client.expect_program(program);
    Task account([&]
                 {
                     client.recall({[]
                                    {
                                        const AsOwner owner;
                                        std::string kept;
                                        std::size_t n = 0;
                                        void *home = save::read_file(DATA_ROOT "/ps4-discord/home", &kept, 4u << 20) ? sealed_open("home", kept.data(), kept.size(), &n) : nullptr;
                                        std::string out(static_cast<const char *>(home), home != nullptr ? n : 0);
                                        std::free(home);
                                        return out;
                                    },
                                    [](const std::string &home)
                                    {
                                        const AsOwner owner;
                                        if (home.empty())
                                            return void(unlink(DATA_ROOT "/ps4-discord/home"));
                                        std::size_t n = 0;
                                        void *sealed = sealed_make("home", home.data(), home.size(), &n);
                                        const std::string failed = sealed == nullptr ? "not sealed" : save::write_atomic(DATA_ROOT "/ps4-discord/home", {static_cast<const char *>(sealed), n});
                                        if (!failed.empty())
                                            sys::log("the last Home was not kept: %s", failed.c_str());
                                        std::free(sealed);
                                    }});
                     linked = core_link_ready(DATA_ROOT "/ps4-discord/core.key") != 0;
                     if (linked && !program.empty() && core_link_replace(program.c_str()) != 0)
                         linked = false, sys::log("core link: the background program is from another version; it leaves");
                     client.start();
                 });

    // For the first frame: the screen, the controller and the fonts, at the same time.
    ps4::Video video;
    ps5::Pad pad;
    bool opened = false;
    Task devices([&]
                 {
#ifdef DCORD_INSIDE
                     opened = video.borrow(host.video, host.first_picture);
                     pad.borrow(host.pad, host.user);
#else
                     opened = video.open();
                     sys::log("step: screen");
                     pad.open();
#endif
                 });
    gfx::Shaper shaper;
    gfx::Renderer renderer;
    renderer.init(6); // the cores that a game gets
    gfx::Font font[4];
    ui::Fonts fonts;
    ui::FontRef *refs[4] = {&fonts.regular, &fonts.semibold, &fonts.display, &fonts.mono};
    const char *names[4] = {"nunito-sans-regular", "nunito-sans-bold", "nunito-sans-extrabold", "dejavu-sans-mono"};
    for (int i = 0; i < 4; ++i)
    {
        std::string data;
        if (!save::read_file(assets + "/fonts/" + names[i] + ".huifont", &data) || !font[i].load(data))
        {
            sys::log("font missing: %s", names[i]);
            sys::quit();
        }
        *refs[i] = {&font[i], renderer.batch().create_font_texture(font[i])};
    }
    fonts.pixel = fonts.hand = fonts.regular; // of other themes; the Discord screens do not use them
    app::attach_text_engine(shaper, renderer, assets + "/fonts", {&font[0], &font[1], &font[2], &font[3]});
    sys::log("step: fonts");
    save::ensure_directory(data_root);
    screens::EmojiPicker::set_store(data_root + "/emoji-recent.txt");
    discord::Snapshot snapshot;
    app::ArtSet art;
    art.emoji_pending = true;
    account.wait();
    if (linked)
        sys::log("core link: the background program is already running");
    else // only now: two reading at once make the disc several times slower
        core_link_start(DATA_ROOT "/ps4-discord/core.key", program_file.c_str(), own_core);
    ps4::RemoteArt remote(client, renderer.batch());
    remote.attach(art);
    const std::function<void(const discord::Request &)> submit = [&client](const discord::Request &r) { client.submit(r); };
    app::Shell shell(fonts, snapshot, art, submit, data_root, renderer.glass_texture());
    shell.set_version("PS4");
    devices.wait();
    if (!opened)
        sys::quit();
    ps5::AudioOut audio_out, call_out; // they stop after what they play
    std::atomic<bool> own_port{false}; // the call has its own output
    ps5::VoiceAudio voice;
    voice.start(pad.user(), [&] { (own_port ? call_out : audio_out).wake(); });
    ps4::VoiceNote notes([&client](const std::string &url) { return client.fetch(url); }, data_root, pad.user());
    art.voice_notes = &notes;
    ps4::Stream stream([&client](const std::string &path) { return client.open(path); }, [&client](const std::string &url) { return client.clip(url); }, renderer.batch(), data_root);
    art.stream = &stream;
    sys::log("step: interface");

    // The rest comes after the first frame and the background program: the emoji, the sounds and the audio outputs.
    ps4::EmojiArt emoji(renderer.batch());
    std::atomic<bool> emoji_ready{false};
    audio::Mixer mixer, call_mixer;
    audio::SoundBank sounds;
    std::atomic<bool> sound_ready{false};
    std::vector<audio::CueEvent> waiting; // the sounds asked for until then
    const auto load_sounds = [&]
    {
        // The call has its own output, to the user's headset; if it does not open, it goes out with the rest.
        call_mixer.attach_voice(&voice.playback());
        own_port = call_out.start(call_mixer, pad.user());
        if (!own_port)
            mixer.attach_voice(&voice.playback());
        mixer.attach_stream(0, &notes.playback());
        mixer.set_stream_gain(0, 1.0f, 0.0f);
        mixer.attach_stream(1, &stream.playback());
        mixer.set_stream_gain(1, 1.0f, 0.0f);
        audio_out.start(mixer);
        const auto bank = sounds.load(assets + "/audio/sfx");
        sys::log("sounds: %d, rejected %d", bank.files, bank.rejected);
        sound_ready = true;
    };
    const auto load_emoji = [&]
    {
#ifdef DCORD_INSIDE
        const std::string pack = assets + "/art/emoji.pack";
#else
        const std::string pack = EMOJI_PACK;
#endif
        sys::log("emoji: %s", emoji.load(pack.c_str()) ? "ready" : "missing");
        emoji_ready = true;
    };
    std::string font_path, font_data;
    std::atomic<bool> font_ready{false};
    std::optional<Task> sounds_task, emoji_task, font_task;
    client.set_front(true);
    const int offset = utc_minutes();

    // Nothing remembered, but the background program runs: the account comes at once, so the first frame
    // shows it directly.
    client.take(snapshot);
    for (int i = 0; linked && i < 300 && snapshot.me.id.empty(); ++i)
    {
        sys::sleep_us(1000);
        client.take(snapshot);
    }
    bool have_account = !snapshot.me.id.empty() && !snapshot.remembered;
#ifdef DCORD_INSIDE
    if (g_owner >= 0)
        sys::log("files: as user %d, %s", g_owner, g_owner_error == 0 ? "back and forth works" : g_owner_error == 1 ? "REFUSED" : "no way back");
#endif
    sys::log("step: account %s", have_account ? "ready" : snapshot.remembered ? "remembered" : "not yet");

    InputTracker tracker;
    InputFrame idle; // time passes, nobody presses anything
    PadSample samples[64];
    std::size_t have = 0;
    std::uint32_t buttons = 0;
    Direction stick = Direction::none;
    std::int64_t last = sys::monotonic_us(), pressed = 0, audio_log = 0, looked = 0;
    Spent drawing, reacting; // drawing: until the picture leaves for the screen; reacting: the same, from the button
    int shown = 0, frames = 0;
    meter used{}, now_used{};
    discord::SystemLook own;                   // the app's part of Settings, Developer
    int look_frames = 0;                       // pictures since it was last worked out, and what they took
    double look_ms = 0.0;
    std::int64_t own_cpu = thread_cpu_us();
    int film_w = 0, film_h = 0;                // of the film that the interface has room for
    std::int64_t composed = 0;                 // when the last screen was composed
    constexpr std::int64_t kRefresh = 16667;   // the time between two refreshes of the screen, in us
    std::int64_t taken = 0, lead = kRefresh;   // when the screen took our last picture; what the next one needs to be ready
    bool sent = false;                         // a picture is on its way to the screen
    int still = 0;                             // frames in a row in which nothing changed on the screen
    bool moving = false;                       // something is on its way: the next frame comes with the next refresh
    std::int64_t rest = 1000000;               // until what changes with the time alone, when nothing else does
    std::int64_t touched = last, level_at = 0; // the last button; the last read of the microphone, for its bar
    unsigned scrolls = 0;                      // the frames in which a list moved, and when the last one was
    std::int64_t scrolled = 0;
    float level = 0.0f;
    // A film alone on the screen, of up to 720p: the console enlarges it. With text over it the picture is a large one.
    const auto show = [&](bool &changed)
    {
        const ps4::Film &f = stream.film();
        const bool small = shell.settings().console_enlarges && f.width <= ps4::Video::kSmallWidth && f.height <= ps4::Video::kSmallHeight && renderer.only_film() && video.small();
        stream.fit(small ? ps4::Video::kSmallWidth : ps4::Video::kWidth, small ? ps4::Video::kSmallHeight : ps4::Video::kHeight);
        return video.show(renderer, changed, small);
    };
    while (!client.quit_wanted() && !app_core_closing())
    {
#ifdef DCORD_INSIDE
        if (screen_ours && !screen_wanted) // back to the other app, once our last picture is on the screen
        {
            for (int i = 0; video.busy() && i < 200; ++i)
                sys::sleep_us(500);
            client.set_front(false);
            stream.set_visible(false);
            notes.stop();
            screen_ours = false;
            sys::log("the screen is the other app's");
        }
        else if (!screen_ours && screen_wanted)
        {
            while (pad.read(samples) == std::size(samples)) // what was pressed there is not for us
            {
            }
            have = 0, buttons = 0, stick = Direction::none, pressed = 0;
            tracker = InputTracker();
            video.again();
            screen_ours = true, sent = false, still = 0;
            client.set_front(true);
            touched = last = sys::monotonic_us(), looked = 0;
            sys::log("the screen is ours");
        }
        in_a_call = snapshot.voice.active();
        unread_now = snapshot.unread_total;
        if (!screen_ours) // nothing is drawn or read, but a call goes on
        {
            const std::int64_t at = sys::monotonic_us();
            if (at - looked > 500000)
                looked = at, look_in_front(client, stream);
            if (client.pending())
                client.take(snapshot);
            const bool in_call = snapshot.voice.state == discord::VoiceState::connected, hearing = !snapshot.voice.deafened;
            voice.set_wanted(in_call, in_call && hearing && !snapshot.voice.muted && !snapshot.voice.system_mute, in_call && hearing);
            audio_out.set_look(1000);
            sys::sleep_us(33000);
            continue;
        }
#endif
        // A frame when something happens: a button, new data, a picture. While something moves, one for
        // each refresh of the screen; at rest one a second, for what depends on the time.
        const std::int64_t now = sys::monotonic_us();
        if (now - looked > 500000)
        {
            looked = now, look_in_front(client, stream);
            double percent, wakes;
            long peak;
            if (meter_step(&used, now / 1000, 60000, &percent, &wakes, &peak))
            {
                const std::int64_t own = thread_cpu_us();
                sys::log("use: %.1f%% of one core (main thread %.1f%%), %.0f wake-ups/s, memory at most %ld MB; %d frames, call %s, stream %s", percent,
                         static_cast<double>(own - own_cpu) / 600000.0, wakes, peak / 1024, frames, snapshot.voice.active() ? "yes" : "no",
                         stream.now().state != discord::StreamView::State::live ? "no" : video.shows_small() ? "yes, for the console to enlarge" : "yes");
                sys::log("use by thread, %%: main %.2f, %s", static_cast<double>(own - own_cpu) / 600000.0, ThreadUse::said(percent - static_cast<double>(own - own_cpu) / 600000.0, 60000000).c_str());
                if (const auto [whole, changes] = client.take_reads(); whole + changes > 0)
                    sys::log("account: read whole %d times, %d changes by themselves", whole, changes);
                own_cpu = own, frames = 0;
            }
        }
        const std::size_t before = have;
        have += pad.read(std::span(samples).subspan(have));
        for (std::size_t i = before; i < have; ++i)
        {
            const Direction to = InputTracker::stick_direction(samples[i]);
            if ((samples[i].buttons != buttons || to != stick) && pressed == 0) // when the console saw it, not when we looked
                pressed = samples[i].timestamp_us + 100000 > static_cast<std::uint64_t>(now) && samples[i].timestamp_us < static_cast<std::uint64_t>(now) ? static_cast<std::int64_t>(samples[i].timestamp_us) : now;
            buttons = samples[i].buttons;
            stick = to;
            if (buttons != 0 || to != Direction::none || pressed != 0)
                touched = now;
        }
        // With animations a picture leaves for each refresh of the screen. The next one is drawn as late as
        // it can still make its refresh, so that it starts from the latest buttons.
        if (have < std::size(samples))
        {
            const bool busy = sent && video.busy();
            if (sent && !busy)
            {
                // The moment itself: then one sleep reaches up to the next picture. The controller keeps what is pressed.
                const std::int64_t at = video.moved();
                sent = false, taken = at > now - 3 * kRefresh && at <= now ? at : now;
            }
            if (busy || (moving && now < taken + kRefresh - lead))
            {
                const std::int64_t left = taken + (busy ? 2 : 1) * kRefresh - lead - now;
                sys::sleep_us(static_cast<std::uint32_t>(std::clamp<std::int64_t>(left, 300, kRefresh)));
                continue;
            }
        }
        if (shown > 0 && !sounds_task && !core_link_reading()) // the disc is free
        {
            emoji_task.emplace(load_emoji);
            sounds_task.emplace(load_sounds);
        }
        // Japanese, Chinese, Korean and Arabic: the console's fonts, which only the background program can read.
        const bool font_came = font_task && font_ready;
        if (font_came)
        {
            font_task->wait();
            font_task.reset();
            sys::log("font %s: %zu KB", font_path.c_str(), font_data.size() / 1024);
            shaper.bring(font_path, std::move(font_data));
        }
        if (have_account && !font_task && shaper.missing(&font_path))
        {
            font_ready = false;
            font_task.emplace([&] { font_data = client.fetch("file://" + font_path), font_ready = true; });
        }
        const bool news = client.pending(), pictures = remote.update() || emoji.update() || font_came, film = stream.update();
        const bool held = buttons != 0 || stick != Direction::none; // repeats by itself
        const std::int64_t pause = moving ? 0 : held || still < 2 ? 16000 : rest;
        const bool played = client.front() && remote.play(); // a GIF is at its next frame: draws, but nothing else moves
        const bool awake = pressed != 0 || news || pictures || played || shown == 0;
        // Only a new picture of the stream: the interface stays as it is, without composing it again.
        const bool meter_moved = now - level_at > 50000 && std::fabs(voice.mic_level() - level) > 0.004f;
        if (film && !awake && !meter_moved && now - last < pause && film_w > 0 && film_w == stream.film().width && film_h == stream.film().height)
        {
            if (bool shown_now = false; !show(shown_now))
                break;
            ps4::VideoDecoder::frame_done();
            sent = true;
            ++frames;
            continue;
        }
        if (!awake && !film && !meter_moved && now - last < pause && have < std::size(samples))
        {
            // The controller remembers what was pressed; we read it often only while it is used.
            const std::int64_t quiet = now - touched;
            sys::sleep_us(static_cast<std::uint32_t>(std::clamp<std::int64_t>(last + pause - now, 500, quiet < 3000000 ? 4000 : quiet < 30000000 || stream.film().width > 0 ? 16000 : 33000)));
            continue;
        }
        // The time in which nothing moved passes before what is new, so that the new starts from zero.
        std::int64_t spent = now - last;
        tween::busy = false, tween::wake = 1.0f;
        if (spent > 50000)
        {
            shell.update(idle, static_cast<float>(std::min<std::int64_t>(spent - 16667, 1200000)) / 1e6f);
            const auto &cues = shell.feedback().cues;
            waiting.insert(waiting.end(), cues.begin(), cues.end());
            spent = 16667;
        }
        else if (spent > 12000 && spent < 21000)
            spent = 16667; // one refresh, whatever the clock says: steps of the same size look smooth
        if (news)
            client.take(snapshot);
        if (snapshot.system.known) // Settings, Developer
        {
            long most = 0;
            double percent = 0.0, wakes = 0.0;
            if (meter_step(&now_used, now / 1000, 1000, &percent, &wakes, &most))
                own.app_cpu = static_cast<float>(percent), own.app_wakes = static_cast<int>(wakes), own.app_mb = static_cast<int>(most / 1024),
                own.app_frames = look_frames, own.app_drawing = look_frames > 0 ? static_cast<float>(look_ms / look_frames) : 0.0f, look_frames = 0, look_ms = 0.0;
            snapshot.system.app_cpu = own.app_cpu, snapshot.system.app_wakes = own.app_wakes, snapshot.system.app_mb = own.app_mb;
            snapshot.system.app_frames = own.app_frames, snapshot.system.app_drawing = own.app_drawing;
        }
        const float dt = static_cast<float>(spent) / 1e6f;
        last = now;
        const InputFrame input = tracker.update(std::span<const PadSample>(samples, have), static_cast<std::uint64_t>(now));
        idle.connected = input.connected;
        have = 0;
        const bool step = input.pressed != 0 || input.released != 0 || input.nav != Direction::none || !input.typed.empty();
        const bool in_call = snapshot.voice.state == discord::VoiceState::connected, hearing = !snapshot.voice.deafened;
        std::string note;
        float at = 0.0f;
        // What plays by itself: a voice message, a clip, the sound of a stream that has some. The rest wakes the outputs when it comes.
        const discord::StreamView::Now showing = stream.now();
        const bool clip_plays = showing.state == discord::StreamView::State::live && showing.length > 0.0 && !showing.paused;
        audio_out.set_look(notes.playing(note, at) || clip_plays || stream.playback().available() > 0 ? 10 : 1000);
        voice.set_wanted(in_call, in_call && hearing && !snapshot.voice.muted && !snapshot.voice.system_mute, in_call && hearing);
        if (now - level_at > 50000)
            level_at = now, level = voice.mic_level();
        snapshot.voice.mic_level = level;
        stream.set_deaf(snapshot.voice.deafened);
        notes.set_gain(static_cast<float>(snapshot.prefs.mic_gain) / 5.0f);
        if (snapshot.voice.active())
            notes.stop(); // the call needs the microphone
        if (in_call && sound_ready && now > audio_log)
        {
            ps5::AudioOut &out = own_port ? call_out : audio_out;
            PortState port = {}, main_port = {};
            sceAudioOutGetPortState(out.handle(), &port);
            sceAudioOutGetPortState(audio_out.handle(), &main_port);
            sys::log("call, output %s: %llu grains, %llu errors, peak %d, linked to 0x%x, volume %d; menu: peak %d, linked to 0x%x",
                     own_port ? "voice" : "shared", static_cast<unsigned long long>(out.grains()),
                     static_cast<unsigned long long>(out.errors()), out.take_peak(), port.output, port.volume,
                     audio_out.take_peak(), main_port.output);
            audio_log = now + 10000000;
        }
        if (art.emoji_pending && emoji_ready)
        {
            art.emoji_cell = [&emoji](int at) { return emoji.get(at); };
            art.emoji_pending = false;
        }
        snapshot.utc_offset_minutes = offset;
        shell.update(input, dt);
        if (shell.take_settings_changed())
        {
            InputSettings settings = tracker.settings();
            settings.swap_confirm = shell.settings().swap_confirm;
            tracker.set_settings(settings);
            mixer.set_bus_gain(audio::Bus::sfx, Settings::gain(shell.settings().sfx_volume));
            mixer.set_bus_gain(audio::Bus::ui, Settings::gain(shell.settings().ui_volume));
        }
        const app::Feedback &feedback = shell.feedback();
        waiting.insert(waiting.end(), feedback.cues.begin(), feedback.cues.end());
        if (sound_ready)
        {
            for (const audio::CueEvent &event : waiting)
                sounds.play(mixer, event.set == audio::SoundSet::count ? shell.sound_set() : event.set, event);
            if (!waiting.empty())
                audio_out.wake();
            waiting.clear();
        }
        if (shell.settings().haptics && feedback.rumble_strength > 0.0f)
            pad.rumble(feedback.rumble_strength, feedback.rumble_seconds);
        pad.tick(dt);
        // A button held down repeats nine times a second; between repeats the screen stays still.
        if (held && !awake && !step && !film && feedback.cues.empty() && still >= 2 && now - composed < 64000)
            continue;
        composed = now;
        shell.compose(renderer);
        shaper.upload(renderer.batch());
        bool changed = false;
        if (!show(changed))
            break;
        film_w = stream.film().width, film_h = stream.film().height;
        moving = tween::busy;
        rest = std::clamp<std::int64_t>(static_cast<std::int64_t>(tween::wake * 1e6f), 16000, 1000000);
        // The microphone's bar does not mean that the rest moves.
        if (pressed != 0 || news || pictures || step || (changed && !meter_moved && !played) || feedback.rumble_strength > 0.0f)
            still = 0;
        else if (++still == 3)
            renderer.rest();
        if (scrolls != renderer.page_moves())
            scrolls = renderer.page_moves(), scrolled = now;
        else if (scrolled != 0 && now - scrolled > 10000000)
            renderer.rest_pages(), scrolled = 0;
        if (!changed)
            taken = now + lead; // nothing to show, yet something moves: the next one still comes a refresh later
        if (changed)
        {
            ++frames;
#ifdef DCORD_INSIDE
            if (shown > 0 && shown < 6)
                sys::log("picture %d", shown + 1);
#endif
            ps4::VideoDecoder::frame_done();
            const std::int64_t left_us = sys::monotonic_us();
            sent = true;
            lead = std::clamp<std::int64_t>(std::max((left_us - now) * 3 / 2 + 2000, lead - 60), 5000, kRefresh);
            if (shown++ == 0)
            {
                sys::hide_splash_screen();
                sys::log("first screen: drawn in %.1f ms", static_cast<double>(left_us - now) / 1000.0);
            }
            else
            {
                if (!have_account && !snapshot.me.id.empty() && !snapshot.remembered)
                {
                    have_account = true;
                    sys::log("account up to date");
                }
                drawing.add(now + video.waited(), left_us);
                ++look_frames, look_ms += static_cast<double>(left_us - now - video.waited()) / 1000.0;
                if (pressed != 0)
                    reacting.add(pressed, left_us);
            }
            if (drawing.count == 200)
            {
                sys::log("200 frames: draw %.1f ms (max %.1f), from button to screen %.1f (%.1f), %d presses", drawing.total / 200, drawing.worst,
                         reacting.total / std::max(1, reacting.count), reacting.worst, reacting.count);
                drawing = reacting = {};
            }
        }
        pressed = 0;
    }
#ifdef DCORD_INSIDE
    sys::log("END inside");
    screen_ours = screen_wanted = false, over = true;
#endif
    if (discord::g_core_dial.load() != nullptr)
        app_core_stop(); // the core in the app: leaves the call, so that Discord knows at once
    if (sounds_task)
        sounds_task->wait();
    if (emoji_task)
        emoji_task->wait();
    voice.stop();
    call_out.stop();
    audio_out.stop();
    pad.close();
    sys::quit();
}
