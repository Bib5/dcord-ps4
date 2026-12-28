// SPDX-License-Identifier: GPL-3.0-or-later
// Renders dcord's screens with the sample account, on the CPU, to PNG files.
// Usage: ui_snapshots <assets> <output> [width height] [threads]
// ONLY=ps4 in the environment: only the port's screens (screens_of_the_port), without dcord's tour.
// FILM=1: how the screens move, as sheets of small pictures, a refresh of the screen or two apart.
#include "app/art.hpp"
#include "emoji_art.hpp"
#include "app/shell.hpp"
#include "app/text_engine.hpp"
#include "app/tour.hpp"
#include "core/save_file.hpp"
#include "discord/client.hpp"
#include "discord/sample.hpp"
#include "gfx/renderer.hpp"
#include "platform/ps5/system.hpp"
#include "sample_art.hpp"
#include "ui/fonts.hpp"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "third_party/stb/stb_image_write.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

using hui::Action;
using hui::Direction;
using Press = std::function<void(std::uint32_t, Direction)>; // a button, then a frame without one
using Look = std::function<void(const char *)>;

static std::uint32_t bit(Action a) { return hui::action_bit(a); }

// A microphone that "records" what it is told.
struct FakeNotes final : discord::VoiceNotes
{
    Take now;
    bool on = false;
    void record() override { now = {}, now.state = State::recording; }
    void stop() override { now.state = State::ready; }
    void discard() override { now = {}; }
    void sent() override { now = {}; }
    Take take() const override { return now; }
    void play(const std::string &) override { on = !on; }
    void silence() override { on = false; }
    bool playing(std::string &url, float &at) const override { return url.clear(), at = 0.4f, on; }
};

// A stream that shows what it is told.
struct FakeStream final : discord::StreamView
{
    Now shown;
    std::string asked;
    std::string clip;
    int toggles = 0;
    double jumped = 0.0;
    void watch(const std::string &user) override { asked = user, clip.clear(); }
    void play(const std::string &url, std::uint64_t) override { clip = url; }
    void toggle() override { ++toggles; }
    void seek(double by) override { jumped += by; }
    Now now() const override { return shown; }
};

// The voice room, with someone sharing their screen.
static void screens_of_a_stream(discord::Snapshot &s, FakeStream &stream, std::uint32_t texture, const Press &press, const Look &look)
{
    using State = discord::StreamView::State;
    std::vector<discord::VoiceSeat> &seats = s.seats[s.voice.channel_id];
    seats[1].streaming = true;
    press(bit(Action::west), Direction::none); // from Home, into the voice room
    look("voice-live");
    press(0, Direction::right), press(0, Direction::right);
    look("voice-golive-focus");
    s.voice.broadcast = "live", s.voice.broadcast_lines = 720, s.voice.broadcast_fps = 60, s.voice.broadcast_kbps = 4100, s.voice.viewers = 2;
    s.voice.broadcast_sound = 1;
    look("voice-golive-on");
    s.voice.broadcast_sound = 3;
    look("voice-golive-no-sound");
    s.voice.broadcast_note = "Open a game: this method shows only games.";
    look("voice-golive-no-game");
    s.voice.broadcast = "off", s.voice.broadcast_note.clear();
    press(0, Direction::right);
    look("voice-watch-focus");
    const auto wrong = [](const char *what) { std::printf("  ! stream: %s\n", what), std::exit(1); };
    stream.shown.state = State::connecting;
    press(bit(Action::confirm), Direction::none);
    if (stream.asked != seats[1].user_id)
        wrong("did not ask for the one who streams");
    look("watch-opening");
    stream.shown = {State::live, "", texture, 1280, 720};
    look("watch");
    for (int i = 0; i < 10; ++i)
        press(0, Direction::none); // five seconds without a button: only the picture stays
    look("watch-bare");
    s.voice.muted = true;
    look("watch-bare-muted");
    seats[2].streaming = true;
    press(bit(Action::page_next), Direction::none);
    if (stream.asked != seats[2].user_id)
        wrong("R1 did not move to the other one");
    stream.shown = {State::live, "", texture, 1280, 960}; // another shape: black bars at the sides
    look("watch-other");
    stream.shown = {State::failed, "This stream is 2560×1440; the PS4 can play up to 1920×1080."};
    look("watch-failed");
    stream.asked.clear();
    press(bit(Action::confirm), Direction::none);
    if (stream.asked != seats[2].user_id)
        wrong("X did not try again");
    stream.shown = {State::ended, "The stream ended."};
    press(0, Direction::none);
    if (!stream.asked.empty())
        wrong("did not close when it ended");
    look("voice-after-watch");
    stream.shown = {};
    press(bit(Action::confirm), Direction::none);
    press(bit(Action::back), Direction::none); // from the stream back to the room, not out of it
    if (!stream.asked.empty())
        wrong("O did not close it");
    press(bit(Action::confirm), Direction::none);
    s.voice = {}; // the call ended with the stream on the screen
    press(0, Direction::none);
    if (!stream.asked.empty())
        wrong("stayed on after the call");
}

static void expect(bool ok, const char *what)
{
    if (!ok)
        std::printf("  ! %s\n", what), std::exit(1);
}

// A video from a message: open, coming, playing, stopped, at its end, one that cannot be played.
static void screens_of_a_clip(discord::Snapshot &s, FakeStream &stream, std::uint32_t texture, const Press &press, const Look &look)
{
    using State = discord::StreamView::State;
    const auto wait = [&](int frames) { for (int i = 0; i < frames; ++i) press(0, Direction::none); };
    press(0, Direction::down), press(bit(Action::confirm), Direction::none); // the first conversation
    std::string id;
    for (const auto &[channel, list] : s.messages)
        if (id.empty() && channel == s.recent[0].channel_id)
            id = channel;
    std::vector<discord::Message> &talk = discord::edit_messages(s, id);
    discord::Message m = talk.back();
    m.id = "clip", m.content.clear(), m.rich = nullptr, m.reactions.clear(), m.embeds.clear(), m.attachments.clear();
    discord::Attachment a;
    a.name = "that-goal.mp4", a.size_text = "8.4 MB", a.video = true, a.clip_url = "https://cdn.discordapp.com/attachments/1/2/that-goal.mp4", a.bytes = 8400000, a.w = 1280, a.h = 720, a.art = 3;
    m.attachments.push_back(a);
    talk.push_back(m);
    press(0, Direction::none), press(0, Direction::up);
    look("clip-in-chat");
    press(bit(Action::confirm), Direction::none);
    look("clip-menu");
    stream.shown = {State::connecting};
    stream.shown.loaded = 0.43f, stream.shown.waiting = true;
    press(bit(Action::confirm), Direction::none), press(0, Direction::none);
    expect(stream.clip == a.clip_url, "Play video did not ask for it");
    look("clip-loading");
    stream.shown = {State::live, "", texture, 1280, 720, 14.2, 47.0, 0.8f};
    press(0, Direction::none);
    look("clip-playing");
    wait(8);
    look("clip-alone");
    press(bit(Action::page_next), Direction::none), press(0, Direction::left);
    expect(stream.jumped == 0.0, "R1 and Left did not jump forth and back");
    press(bit(Action::confirm), Direction::none);
    expect(stream.toggles == 1, "Cross did not stop it");
    stream.shown.paused = true;
    wait(8);
    look("clip-paused");
    stream.shown = {State::failed, "This clip is HEVC (H.265). The PS4 plays H.264."};
    press(0, Direction::none);
    look("clip-failed");
    press(bit(Action::back), Direction::none), press(0, Direction::none);
    expect(stream.clip.empty(), "closing it did not stop it");
    stream.shown = {};
    press(bit(Action::back), Direction::none);
}

// The people in the call, their menu, friends and the accent colour.
// The time (steady clock, ms) until which someone still writes.
static std::int64_t still_typing()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() + 60000;
}

static void screens_of_people(discord::Snapshot &s, const Press &press, const Look &look)
{
    const auto down = [&](int n) { for (int i = 0; i < n; ++i) press(0, Direction::down); };
    std::vector<discord::VoiceSeat> &seats = s.seats[s.voice.channel_id];
    seats[8].streaming = true; // down, in the second row
    press(bit(Action::west), Direction::none); // the voice room
    press(0, Direction::up);
    look("voice-people");
    seats[8].streaming = false; // nobody to watch: a faint eye
    press(0, Direction::down), press(0, Direction::right), press(0, Direction::right), press(0, Direction::right);
    look("voice-no-screens");
    seats[8].streaming = true;
    press(0, Direction::left), press(0, Direction::left), press(0, Direction::up);
    const std::string who = seats[8].user_id; // the one above the Deafen button
    press(bit(Action::confirm), Direction::none);
    look("person-menu");
    down(3); // Watch, Profile, Message, the volume
    press(0, Direction::right), press(0, Direction::right), press(0, Direction::right);
    expect(discord::volume_of(s, who) == 130, "the volume did not go up to 130");
    look("person-menu-volume");
    down(1);
    press(bit(Action::confirm), Direction::none);
    expect(discord::volume_of(s, who) == 0, "Mute for me did not set the volume to zero");
    press(bit(Action::confirm), Direction::none);
    expect(discord::volume_of(s, who) == 130, "Unmute did not bring the volume back");
    press(bit(Action::confirm), Direction::none);
    down(1); // Remove friend
    press(bit(Action::confirm), Direction::none);
    look("person-menu-remove");
    press(bit(Action::confirm), Direction::none);
    expect(discord::relation(s, who) == discord::Relation::none, "the friend was not removed");
    look("voice-muted-for-me");
    press(bit(Action::confirm), Direction::none);
    down(5); // now: Add friend
    press(bit(Action::confirm), Direction::none);
    expect(discord::relation(s, who) == discord::Relation::asked, "the request was not sent");
    press(0, Direction::down);
    press(bit(Action::back), Direction::none); // from the room, to Home

    const std::string asks = s.friends[3].id;
    s.friends[3].is_friend = false;
    s.asked_us = {asks};
    s.friend_answer = {1, true, "Friend request sent to Nova."};
    press(bit(Action::page_next), Direction::none);
    look("friends");
    s.friend_answer = {2, false, "Nobody has that username. It is the one without spaces, not the display name."};
    press(0, Direction::down);
    look("friends-request");
    press(bit(Action::north), Direction::none);
    look("friends-request-menu");
    press(bit(Action::back), Direction::none);
    press(bit(Action::confirm), Direction::none);
    expect(discord::relation(s, asks) == discord::Relation::friends, "Accept did not work");
    press(0, Direction::up);
    press(bit(Action::confirm), Direction::none);
    look("friends-add");
    press(bit(Action::back), Direction::none);

    // A DM without any message, with someone who is not a friend.
    press(bit(Action::page_prev), Direction::none);
    for (discord::User &u : s.friends)
        if (u.id == s.recent[0].user_id || (!s.recent[0].user_id.empty() && u.id == s.recent[0].user_id))
            u.is_friend = false;
    s.recent[2].time_ms = 0;
    look("home-empty-dm");
    // The conversations, someone writing in one of them.
    for (int i = 0; i < 3; ++i)
        press(bit(Action::page_next), Direction::none);
    s.typing["dm-mira"] = {{"mira", "Mira", still_typing()}};
    press(0, Direction::right);
    look("dms");
    for (int i = 0; i < 3; ++i)
        press(bit(Action::page_prev), Direction::none);
    // "+N" at the end of the friends goes to all of them.
    press(0, Direction::up);
    for (int i = 0; i < 9; ++i)
        press(0, Direction::right);
    look("home-more-friends");
    press(bit(Action::confirm), Direction::none);
    look("home-more-friends-open");
    press(bit(Action::page_prev), Direction::none);

    // A call in a channel with a very long name: it stays in its place, on every page.
    const discord::Voice call = s.voice;
    const std::string server = s.guilds[0].name;
    s.voice.room_name = "Stob roglobu trenificat academic sala sobolan 0 somn 100 mananc 100 nu mai sunt elev", s.voice.muted = true;
    s.guilds[0].name = "The server with the longest name that Discord takes: one hundred letters, all of them needed";
    look("long-call-home");
    for (int i = 0; i < 2; ++i)
        press(bit(Action::page_next), Direction::none);
    press(bit(Action::confirm), Direction::none);
    look("long-call-server");
    press(bit(Action::confirm), Direction::none);
    look("long-call-chat");
    press(bit(Action::back), Direction::none), press(bit(Action::back), Direction::none);
    press(bit(Action::page_next), Direction::none);
    press(bit(Action::confirm), Direction::none);
    look("long-call-dm");
    press(bit(Action::back), Direction::none);
    for (int i = 0; i < 3; ++i)
        press(bit(Action::page_prev), Direction::none);
    s.voice = call, s.guilds[0].name = server;

    // Settings, Appearance: another colour, then one picked from the wheel.
    press(bit(Action::menu), Direction::none);
    press(0, Direction::down), press(0, Direction::right);
    look("appearance");
    press(bit(Action::confirm), Direction::none);
    press(0, Direction::down);
    look("appearance-choices");
    press(bit(Action::confirm), Direction::none);
    look("appearance-blurple");
    for (int i = 0; i < 11; ++i)
        press(0, Direction::right);
    press(0, Direction::down);
    for (int i = 0; i < 12; ++i)
        press(0, Direction::right);
    look("appearance-custom");
    press(bit(Action::back), Direction::none), press(bit(Action::back), Direction::none);
    look("home-green");
    press(bit(Action::menu), Direction::none);
    for (int i = 0; i < 8; ++i)
        press(0, Direction::down);
    look("developer");
    press(0, Direction::right);
    look("developer-rows");
    press(bit(Action::back), Direction::none);
    press(0, Direction::up), press(0, Direction::right), press(0, Direction::down);
    look("share-logs");
    press(bit(Action::confirm), Direction::none);
    s.report = {true, "sent", s.now_ms / 1000 - 3 * 3600, 14};
    look("share-logs-on");
    press(bit(Action::back), Direction::none), press(bit(Action::back), Direction::none);
}

// The screens that dcord's tour does not have.
static void screens_of_the_port(discord::Snapshot &s, FakeNotes &notes, const Press &press, const Look &look)
{
    const auto type = [&](int row_from_top, int col) // from row 2, column 0, where the keyboard opens
    {
        for (int r = 2; r != row_from_top; r += row_from_top > r ? 1 : -1)
            press(0, row_from_top > r ? Direction::down : Direction::up);
        for (int c = 0; c < col; ++c)
            press(0, Direction::right);
        press(bit(Action::confirm), Direction::none);
    };
    const discord::Snapshot account = s;
    s.connection = discord::Connection::signing_in;
    s.login_qr_size = 25;
    for (int i = 0; i < 25 * 25; ++i) // a pattern, not a real code
        s.login_qr += (i * 7 + i / 25 * 3 + (i * i) % 11) % 5 < 2 ? '1' : '0';
    press(0, Direction::none);
    look("login");
    press(bit(Action::confirm), Direction::none);
    type(2, 3);
    look("login-email");
    press(bit(Action::jump_next), Direction::none); // on to the password
    type(2, 1);
    press(bit(Action::page_prev), Direction::none); // Shift
    press(bit(Action::confirm), Direction::none);
    look("login-password-keys");
    press(bit(Action::jump_next), Direction::none);
    look("login-filled");
    press(bit(Action::confirm), Direction::none);
    look("login-waiting");
    s.login_reply = {s.login_reply.seq + 1, "refused", "Login or password is invalid."};
    press(0, Direction::none);
    look("login-refused");
    press(bit(Action::confirm), Direction::none);
    s.login_reply = {s.login_reply.seq + 1, "code", "", true, true, true};
    press(0, Direction::none);
    look("login-code");
    s = account;
    s.restart_needed = true;
    press(0, Direction::none);
    look("restart");
    press(bit(Action::confirm), Direction::none);
    s.restart_needed = false;
    press(bit(Action::back), Direction::none);
    look("home-quit-ps4");
    press(bit(Action::west), Direction::none);
    look("home-logout");
    press(bit(Action::back), Direction::none);

    // A chat: the + menu, the files, the tray, the voice message.
    using Kind = discord::FileItem::Kind;
    const auto file = [](Kind kind, const char *name, const char *path, std::int64_t size, const char *when = "", const char *game = "")
    {
        discord::FileItem f;
        f.kind = kind, f.name = name, f.path = path, f.size = size, f.when = when, f.game = game;
        return f;
    };
    const auto listed = [&](const char *at, std::vector<discord::FileItem> items)
    {
        auto l = std::make_shared<discord::FileList>();
        l->at = at, l->items = std::move(items);
        s.files = l;
        press(0, Direction::none);
    };
    for (int i = 0; i < 3; ++i) // Recent conversations, #general
        press(0, i == 0 ? Direction::down : Direction::down);
    press(bit(Action::confirm), Direction::none);
    look("chat-start");
    s.shot.id = 1, s.shot.left_s = 1690;
    s.shot.file = file(Kind::image, "20261223_202508_00794936.jpg", "/user/a.jpg", 127184, "23 Dec 2026, 20:25", "Grand Theft Auto V");
    press(0, Direction::none);
    look("chat-tray");
    press(bit(Action::jump_prev), Direction::none);
    look("chat-attach");
    press(bit(Action::confirm), Direction::none);
    listed("", {file(Kind::folder, "Screenshots", "shots:", 0), file(Kind::folder, "Videos", "videos:", 0), file(Kind::folder, "USB 1", "/mnt/usb0", 0),
                file(Kind::folder, "Storage", "/data", 0)});
    std::vector<discord::FileItem> shots;
    static const char *const games[] = {"Grand Theft Auto V", "Minecraft: PlayStation 4 Edition", "Dcord"};
    for (int i = 0; i < 23; ++i)
        shots.push_back(file(Kind::image, "a.jpg", ("/user/s" + std::to_string(i)).c_str(), i == 7 ? 20 << 20 : 300000 + i * 9000, "23 Dec 2026, 20:25", games[i % 3]));
    listed("shots:", shots);
    press(bit(Action::confirm), Direction::none);
    press(0, Direction::down);
    press(0, Direction::right);
    press(bit(Action::confirm), Direction::none);
    press(0, Direction::right);
    press(bit(Action::confirm), Direction::none); // too large
    look("files-screenshots");
    press(bit(Action::page_next), Direction::none);
    press(bit(Action::page_next), Direction::none);
    listed("/mnt/usb0", {file(Kind::folder, "holiday pictures ☀", "/mnt/usb0/p", 0), file(Kind::image, "coperta.png", "/mnt/usb0/c.png", 1 << 20),
                         file(Kind::audio, "song.mp3", "/mnt/usb0/m.mp3", 7 << 20), file(Kind::video, "clip lung.mp4", "/mnt/usb0/v.mp4", 88 << 20),
                         file(Kind::other, "notes.txt", "/mnt/usb0/n.txt", 900)});
    press(0, Direction::down);
    press(bit(Action::confirm), Direction::none);
    look("files-usb");
    press(bit(Action::jump_next), Direction::none);
    look("chat-tray-files");
    press(bit(Action::jump_next), Direction::none);
    look("chat-uploading");
    press(bit(Action::jump_prev), Direction::none);
    press(0, Direction::down);
    press(0, Direction::down);
    press(bit(Action::confirm), Direction::none);
    s.voice = {};
    press(bit(Action::back), Direction::none);
    press(bit(Action::jump_prev), Direction::none);
    press(0, Direction::down);
    press(0, Direction::down);
    press(bit(Action::confirm), Direction::none);
    notes.now.seconds = 3.4f;
    for (int i = 0; i < 34; ++i)
        notes.now.waveform.push_back(static_cast<std::uint8_t>(40 + (i * 53) % 215));
    look("record");
    press(bit(Action::confirm), Direction::none);
    press(bit(Action::west), Direction::none);
    look("record-ready");
    press(bit(Action::confirm), Direction::none);
    look("chat-voice-sent");

    // Embeds and markdown, read from Discord's JSON exactly as in the app.
    std::string id, raw;
    for (const auto &[channel, list] : s.messages)
        if (!list->empty() && list->back().attachments.size() == 1)
            id = channel;
    if (std::ifstream in("ps4/tests/embeds.json"); in)
        raw.assign(std::istreambuf_iterator<char>(in), {});
    std::vector<discord::Message> &list = discord::edit_messages(s, id);
    list.clear();
    s.invites["abc123"] = {discord::Invite::State::ready, "abc123", "", "77", "PS4 Community", "", "", "general", 1284, 21350};
    s.invites["old"] = {discord::Invite::State::invalid, "old"};
    s.now_ms = 1792400000000;
    std::istringstream lines(raw);
    for (std::string line, title; std::getline(lines, line);)
    {
        if (line.rfind("// ", 0) == 0)
        {
            title = line.substr(3);
            continue;
        }
        if (line.empty())
            continue;
        list.assign(1, discord::read_message(line, s.me.id));
        press(0, Direction::none);
        look(title.c_str());
    }
    // The member list, in the chat and on the server's page, and a profile.
    const std::string guild = s.guilds[0].id;
    auto members = std::make_shared<discord::MemberList>();
    members->members = 1284, members->online = 312;
    const auto group = [&](const char *name, int count)
    {
        discord::MemberRow r;
        r.kind = discord::MemberRow::Kind::group, r.name = name, r.count = count;
        members->rows.push_back(r);
    };
    const auto member = [&](const char *name, const char *doing, std::uint32_t color, discord::Presence p, bool bot = false)
    {
        discord::MemberRow r;
        r.kind = discord::MemberRow::Kind::member, r.name = r.user.name = name, r.user.activity = doing, r.color = color, r.bot = bot;
        r.user.id = "50" + std::to_string(members->rows.size()), r.user.presence = p, r.user.art = static_cast<int>(members->rows.size()) % 12;
        members->rows.push_back(r);
    };
    using P = discord::Presence;
    group("Moderators", 3);
    member("Andrea", "Playing Grand Theft Auto V", 0xf1c40f, P::online);
    member("Alexander with a very long name indeed", "", 0xf1c40f, P::dnd);
    member("Carl-bot", "Watching 312 people", 0x5865f2, P::online, true);
    group("Online", 309);
    for (const char *name : {"Marco", "Zoë", "Joanna", "Søren", "Kenji", "Leo"})
        member(name, name[0] == 'I' ? "Listening to Spotify" : "", 0, name[0] == 'K' ? P::idle : P::online);
    group("Offline", 972);
    member("Noah", "", 0x2ecc71, P::offline);
    member("Zoe", "", 0, P::offline);
    members->rows.resize(members->rows.size() + 6);
    members->guild_id = guild;
    const auto profile = std::make_shared<discord::Profile>();
    profile->state = discord::Profile::State::ready, profile->id = "501", profile->guild_id = guild;
    profile->name = "Andrea", profile->username = "andrea.plays", profile->pronouns = "she/her", profile->has_accent = true, profile->accent = 0x7a3ff2;
    profile->bio = std::make_shared<discord::Rich>(discord::parse_markdown("I play a bit of everything on **PS4** and PS5 🎮\nWrite to me if you want a *heist*: https://example.com", {}));
    profile->created_ms = 1500000000000, profile->joined_ms = 1690000000000;
    profile->badges = {{"a", "Nitro"}, {"b", "Boost"}, {"c", "Quest"}};
    for (const auto &[name, color] : std::initializer_list<std::pair<const char *, std::uint32_t>>{{"Moderators", 0xf1c40f}, {"Booster", 0xf47fff}, {"GTA", 0x2ecc71}, {"Announcements", 0}, {"Over 18", 0}})
        profile->roles.push_back({name, color});
    profile->mutual_guilds = {guild, s.guilds.size() > 1 ? s.guilds[1].id : guild}, profile->mutual_friends = 4;
    press(0, Direction::right);
    look("chat-members-loading");
    s.members = members;
    press(0, Direction::down);
    press(0, Direction::down);
    // Someone writes there, and what was said is not all from today.
    s.typing[id] = {{"9", "Andrea", still_typing()}, {"10", "Marco", still_typing()}};
    std::vector<discord::Message> &talk = discord::edit_messages(s, id);
    const discord::Message any = talk.back();
    talk.clear();
    for (const auto &[said, days] : {std::pair{"The oldest one here", 40.0}, std::pair{"Yesterday's", 1.0}, std::pair{"A long one, from today, that has to end before the members: it goes on and on until it takes a second line, and then some more.", 0.01}})
    {
        discord::Message m;
        m.id = std::string("old-") + said, m.channel_id = id, m.author_id = any.author_id, m.author_name = any.author_name, m.content = said;
        m.time_ms = s.now_ms - static_cast<std::int64_t>(days * 86400000.0);
        talk.push_back(m);
    }
    press(0, Direction::none);
    look("chat-members");
    const discord::Voice quiet = s.voice;
    s.voice = discord::sample_snapshot().voice;
    const bool muted = s.voice.muted;
    press(bit(Action::back), Direction::none); // the message bar, then the call's buttons at its left
    press(0, Direction::left);
    look("chat-call-buttons");
    press(bit(Action::confirm), Direction::none);
    expect(s.voice.muted != muted, "Left of the message bar is not Mute");
    press(bit(Action::confirm), Direction::none);
    press(0, Direction::right), press(0, Direction::right), press(0, Direction::right); // Deafen, Leave, the message bar
    look("chat-from-buttons");
    s.voice = quiet;
    {
        const std::vector<discord::Guild> few = s.guilds; // an account in 27 servers, each with its emoji
        for (int i = 0; i < 27; ++i)
        {
            discord::Guild g = few[static_cast<std::size_t>(i) % few.size()];
            g.id = "many-" + std::to_string(i), g.emojis.clear();
            for (int e = 0; e < 12; ++e)
                g.emojis.emplace_back().id = std::to_string(9000 + 100 * i + e), g.emojis.back().name = "emoji" + std::to_string(e);
            s.guilds.push_back(g);
        }
        press(bit(Action::l3), Direction::none);
        for (int i = 0; i < 14; ++i)
            press(bit(Action::page_next), Direction::none);
        look("picker-many-servers");
        for (int i = 0; i < 16; ++i)
            press(bit(Action::page_next), Direction::none);
        look("picker-last-category");
        press(bit(Action::back), Direction::none);
        s.guilds = few;
    }
    press(0, Direction::right); // the members again
    press(0, Direction::up);
    press(0, Direction::up);
    press(bit(Action::confirm), Direction::none);
    look("profile-loading");
    s.profile = profile;
    press(0, Direction::none);
    look("profile");
    const auto full = std::make_shared<discord::Profile>(*profile);
    full->bio = nullptr, full->badges.clear(), full->mutual_friends = 0;
    for (int i = 0; i < 12; ++i)
        full->roles.push_back({"Role " + std::to_string(i), 0x10101u * static_cast<unsigned>(40 + 15 * i)});
    s.profile = full;
    press(0, Direction::none);
    look("profile-many-roles");
    s.profile = profile;
    press(bit(Action::back), Direction::none);
    press(bit(Action::back), Direction::none);
    press(bit(Action::back), Direction::none);
    press(bit(Action::page_next), Direction::none);
    press(bit(Action::page_next), Direction::none);
    press(bit(Action::confirm), Direction::none);
    look("server");
    {
        const std::vector<discord::Guild> plain = s.guilds; // decorated names, as many servers have them
        const char *const names[] = {"👋𝘄𝗲𝗹𝗰𝗼𝗺𝗲", "📢・𝐀𝐧𝐧𝐨𝐮𝐧𝐜𝐞𝐦𝐞𝐧𝐭𝐬", "『💬』general", "💻┃ᴄᴏɴꜱᴏʟᴇ-ᴄʜᴀᴛ", "🏆│𝓪𝓬𝓱𝓲𝓮𝓿𝓮𝓶𝓮𝓷𝓽𝓼", "╭・𝕣𝕠𝕠𝕞", "╰✦𝚖𝚎𝚖𝚎𝚜 ★⋆ ①Ⓐ"};
        for (discord::Guild &guild : s.guilds)
            for (std::size_t i = 0; i < guild.channels.size(); ++i)
                guild.channels[i].name = names[i % std::size(names)];
        press(0, Direction::none);
        look("server-decorated");
        press(0, Direction::right), press(0, Direction::right), press(0, Direction::right), press(0, Direction::right);
        look("server-decorated-more");
        press(0, Direction::left), press(0, Direction::left), press(0, Direction::left), press(0, Direction::left);
        s.guilds = plain;
        press(0, Direction::none);
    }
    press(bit(Action::north), Direction::none);
    press(0, Direction::down);
    look("server-members");
    press(bit(Action::back), Direction::none);
    press(bit(Action::back), Direction::none);
}

// One movement: a button, then sixteen moments after it, on a sheet of 4 x 4.
struct Film
{
    const char *name;
    std::vector<std::pair<std::uint32_t, Direction>> before; // to get there, half a second each
    std::pair<std::uint32_t, Direction> now;
    int every = 2; // frames between two pictures
    void (*happens)(discord::Snapshot &) = nullptr; // Discord's part, with the button
};
// Someone writes in every conversation.
static void message_arrives(discord::Snapshot &s)
{
    for (auto &[channel, list] : s.messages)
        if (list && !list->empty())
        {
            auto more = std::make_shared<std::vector<discord::Message>>(*list);
            discord::Message m = more->front();
            m.id = "arrived", m.content = "One more thing: the raid starts at nine.", m.rich.reset(), m.time_ms = more->back().time_ms + 1000;
            m.attachments.clear(), m.reactions.clear(), m.embeds.clear(), m.stickers.clear();
            more->push_back(m);
            list = more;
        }
}
// Someone starts to talk.
static void someone_talks(discord::Snapshot &s)
{
    for (discord::VoiceSeat &seat : s.seats[s.voice.channel_id])
        seat.speaking = !seat.speaking;
    for (discord::User &u : s.friends)
        u.speaking = !u.speaking;
}
static void microphone(discord::Snapshot &s) { s.voice.mic_level = 0.9f - s.voice.mic_level * 0.5f; }
// The first of the call goes, and someone new comes.
static void call_changes(discord::Snapshot &s)
{
    std::vector<discord::VoiceSeat> &seats = s.seats[s.voice.channel_id];
    for (const discord::User &u : s.friends)
        if (std::none_of(seats.begin(), seats.end(), [&](const discord::VoiceSeat &v) { return v.user_id == u.id; }))
        {
            discord::VoiceSeat seat;
            seat.user_id = u.id;
            seats.push_back(seat);
            break;
        }
    seats.erase(seats.begin());
}
static std::vector<Film> films()
{
    const std::pair<std::uint32_t, Direction> right{0, Direction::right}, left{0, Direction::left}, up{0, Direction::up}, down{0, Direction::down};
    const std::pair<std::uint32_t, Direction> cross{bit(Action::confirm), Direction::none}, circle{bit(Action::back), Direction::none}, square{bit(Action::west), Direction::none},
        r1{bit(Action::page_next), Direction::none}, options{bit(Action::menu), Direction::none}, triangle{bit(Action::north), Direction::none}, l2{bit(Action::jump_prev), Direction::none};
    const std::pair<std::uint32_t, Direction> none{0, Direction::none}, l3{bit(Action::l3), Direction::none};
    return {
        {"home-right", {left}, right, 1},
        {"home-down", {}, down, 1},
        {"home-tab", {}, r1, 1},
        {"home-quit", {}, circle, 1},
        {"home-quit-no", {circle}, circle, 1},
        {"home-to-chat", {down}, cross, 2},
        {"chat-to-home", {down, cross}, circle, 1},
        {"chat-up", {down, cross}, up, 1},
        {"chat-menu", {down, cross, up}, cross, 1},
        {"chat-keyboard", {down, cross}, cross, 1},
        {"keyboard-key", {down, cross, cross, down}, down, 1},
        {"chat-files", {down, cross}, l2, 1},
        {"home-to-server", {r1, r1, down}, cross, 2},
        {"home-to-settings", {}, options, 1},
        {"settings-down", {options}, down, 1},
        {"servers-down", {r1, r1, down, down}, down, 1},
        {"settings-rows", {options}, right, 1},
        {"home-to-voice", {}, square, 1},
        {"voice-up", {square}, up, 1},
        {"voice-person", {square, up}, cross, 1},
        {"friend-menu", {up}, triangle, 1},
        {"friend-profile", {up, triangle}, cross, 1},
        {"chat-arrives", {down, cross}, none, 1, message_arrives},
        {"voice-changes", {square}, none, 2, call_changes},
        {"voice-talk", {square}, none, 1, someone_talks},
        {"voice-microphone", {square}, none, 1, microphone},
        {"chat-talk", {down, cross}, none, 1, someone_talks},
        {"home-talk", {}, none, 1, someone_talks},
        {"server-chat", {r1, r1, cross}, cross, 2},
        {"server-channels", {r1, r1, cross, cross, options}, down, 1},
        {"server-members", {r1, r1, cross}, triangle, 1},
        {"chat-emoji", {down, cross}, l3, 1},
    };
}

// A walk through the app for the README, as raw 960 x 540 RGB pictures, 30 a second (TOUR=<file>).
struct Walk
{
    std::uint32_t button;
    Direction nav;
    int frames; // of 1/60 s, until the next one
    void (*happens)(discord::Snapshot &) = nullptr;
};
static const std::vector<Walk> &walk()
{
    constexpr Direction none = Direction::none;
    const std::uint32_t cross = bit(Action::confirm), circle = bit(Action::back), square = bit(Action::west), options = bit(Action::menu);
    static const std::vector<Walk> steps = {
        {0, none, 40}, {0, Direction::right, 24}, {0, Direction::right, 24}, {0, Direction::left, 24}, {0, Direction::down, 26}, {0, Direction::right, 22}, {0, Direction::left, 26},
        {cross, none, 60}, {0, none, 54, message_arrives}, {0, Direction::up, 22}, {0, Direction::up, 22}, {cross, none, 50}, {circle, none, 24}, {circle, none, 44},
        {square, none, 50}, {0, Direction::up, 24}, {0, Direction::right, 20}, {0, Direction::right, 24}, {cross, none, 56}, {circle, none, 22}, {circle, none, 16}, {circle, none, 44},
        {options, none, 44}, {0, Direction::down, 26}, {0, Direction::right, 40}, {cross, none, 34}, {0, Direction::down, 14}, {0, Direction::down, 26}, {cross, none, 36},
        {circle, none, 26}, {circle, none, 70},
    };
    return steps;
}

int main(int argc, char **argv)
{
    using namespace hui;
    if (argc < 3)
        return 2;
    const std::string assets = argv[1], output = argv[2];
    const int width = argc > 4 ? std::atoi(argv[3]) : 1920, height = argc > 4 ? std::atoi(argv[4]) : 1080;
    gfx::Renderer renderer;
    gfx::Font font[4];
    ui::Fonts fonts;
    ui::FontRef *refs[4] = {&fonts.regular, &fonts.semibold, &fonts.display, &fonts.mono};
    const char *names[4] = {"nunito-sans-regular", "nunito-sans-bold", "nunito-sans-extrabold", "dejavu-sans-mono"};
    renderer.init(argc > 5 ? std::atoi(argv[5]) : 1);
    for (int i = 0; i < 4; ++i)
    {
        std::string data;
        if (!save::read_file(assets + "/fonts/" + names[i] + ".huifont", &data) || !font[i].load(data))
            return std::fprintf(stderr, "font: %s\n", names[i]), 1;
        *refs[i] = {&font[i], renderer.batch().create_font_texture(font[i])};
    }
    fonts.pixel = fonts.hand = fonts.regular; // of other themes, as in main.cpp
    gfx::Shaper shaper;
    app::attach_text_engine(shaper, renderer, assets + "/fonts", {&font[0], &font[1], &font[2], &font[3]});
    shaper.per_frame = 1 << 20; // each picture has all its letters
    ps4::EmojiArt emoji(renderer.batch(), 1 << 20);
    emoji.load("build/ui-mac/emoji.pack");
    app::ArtSet art;
    art.emoji_cell = [&emoji](int at) { return emoji.get(at); };
    ps4::SampleArt pictures_of(renderer, art);
    discord::Snapshot snapshot = discord::sample_snapshot();
    snapshot.overlay_state = "resident"; // the background program is running
    snapshot.prefs.mute_combo = 0x100004, snapshot.prefs.deafen_combo = 0x100002;
    snapshot.report = {true, "off", 0, 0};
    pictures_of.fill(snapshot);
    const std::function<void(const discord::Request &)> submit = [&](const discord::Request &r)
    { discord::apply_sample(snapshot, r); };
    const std::string data_root = output + "/.data";
    save::ensure_directory(output);
    save::ensure_directory(data_root);
    std::remove((data_root + "/settings.bin").c_str());
    app::Shell shell(fonts, snapshot, art, submit, data_root, renderer.glass_texture());
    shell.set_version("ps4");
    const bool still = std::getenv("MOTION") == nullptr;
    shell.set_reduced_motion(still);

    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height)), before;
    const gfx::Surface out{pixels.data(), width, height, width};
    constexpr float kDt = 1.0f / 60.0f;
    // A second surface, updated only where something changed, has to look the same.
    std::vector<std::uint32_t> kept(pixels.size());
    const gfx::Surface kept_out{kept.data(), width, height, width};
    int pictures = 0, moving = 0, stale = 0, bands = 0;
    double total = 0, worst = 0;
    const auto frame = [&]
    {
        shell.compose(renderer);
        shaper.upload(renderer.batch());
        const std::int64_t start = sys::monotonic_us();
        renderer.present(out);
        return static_cast<double>(sys::monotonic_us() - start) / 1000.0;
    };
    InputFrame idle;
    idle.connected = true;
    const auto picture = [&](const std::string &name)
    {
        const double ms = frame();
        total += ms;
        worst = std::max(worst, ms);
        ++pictures;
        bands += renderer.present(kept_out, true);
        if (kept != pixels)
            ++stale, std::printf("  ! the partial redraw differs: %s\n", name.c_str());
        const std::string path = output + "/" + name + ".png";
        stbi_write_png(path.c_str(), width, height, 4, pixels.data(), width * 4);
        std::printf("%-46s %6.2f ms %5zu forme\n", name.c_str(), ms, renderer.last_instances());
    };

    if (const char *file = std::getenv("TOUR"))
    {
        std::FILE *out_file = std::fopen(file, "wb");
        app::Shell on(fonts, snapshot, art, submit, data_root, renderer.glass_texture());
        on.set_reduced_motion(false);
        on.set_version("ps4");
        int count = 0;
        std::vector<std::uint8_t> small(static_cast<std::size_t>(width / 2) * static_cast<std::size_t>(height / 2) * 3);
        const auto step = [&](const InputFrame &input)
        {
            on.update(input, kDt);
            pictures_of.fill(snapshot);
            on.compose(renderer);
            shaper.upload(renderer.batch());
            renderer.present(kept_out, true);
        };
        for (int i = 0; i < 90; ++i)
            step(idle);
        for (const Walk &w : walk())
            for (int i = 0; i < w.frames; ++i, ++count)
            {
                InputFrame input = idle;
                if (i == 0)
                    input.pressed = input.held = w.button, input.nav = w.nav;
                if (i == 0 && w.happens != nullptr)
                    w.happens(snapshot);
                step(input);
                if (count % 2 != 0)
                    continue;
                for (int y = 0; y < height / 2; ++y)
                    for (int x = 0; x < width / 2; ++x)
                        for (int c = 0; c < 3; ++c)
                        {
                            const auto at = [&](int dx, int dy) { return kept[static_cast<std::size_t>((y * 2 + dy) * width + x * 2 + dx)] >> (8 * c) & 255; };
                            small[static_cast<std::size_t>((y * width / 2 + x) * 3 + c)] = static_cast<std::uint8_t>((at(0, 0) + at(1, 0) + at(0, 1) + at(1, 1) + 2) / 4);
                        }
                std::fwrite(small.data(), 1, small.size(), out_file);
            }
        std::fclose(out_file);
        std::printf("%d pictures, %.1f s\n", (count + 1) / 2, count / 60.0);
        return 0;
    }
    if (std::getenv("FILM") != nullptr)
    {
        const discord::Snapshot account = snapshot;
        FakeNotes notes;
        art.voice_notes = &notes;
        const char *only = std::getenv("ONLY");
        for (const Film &film : films())
        {
            if (only != nullptr && std::string(film.name).find(only) == std::string::npos)
                continue;
            snapshot = account;
            if (std::string(film.name) == "servers-down") // enough of them to scroll
                for (int i = 0; i < 3; ++i)
                    for (discord::Guild g : account.guilds)
                        g.id += "-" + std::to_string(i), snapshot.guilds.push_back(g);
            std::remove((data_root + "/settings.bin").c_str());
            app::Shell on(fonts, snapshot, art, submit, data_root, renderer.glass_texture());
            on.set_reduced_motion(false);
            on.set_version("ps4");
            const auto step = [&](const InputFrame &input)
            {
                on.update(input, kDt);
                pictures_of.fill(snapshot);
                on.compose(renderer);
                shaper.upload(renderer.batch());
                const std::int64_t start = sys::monotonic_us();
                const int drawn = renderer.present(kept_out, true);
                return std::pair(static_cast<double>(sys::monotonic_us() - start) / 1000.0, drawn);
            };
            const auto press = [&](std::pair<std::uint32_t, Direction> what)
            {
                InputFrame input = idle;
                input.pressed = input.held = what.first;
                input.nav = what.second;
                return step(input);
            };
            for (int i = 0; i < 60; ++i)
                step(idle);
            for (const auto &what : film.before)
            {
                press(what);
                for (int i = 0; i < 40; ++i)
                    step(idle);
            }
            constexpr int kW = 480, kH = 270, kSide = 4;
            std::vector<std::uint32_t> sheet(static_cast<std::size_t>(kW * kSide * kH * kSide));
            double ms = 0;
            int frames = 0, tiles = 0, busy = 0;
            for (int at = 0; at < kSide * kSide * film.every; ++at)
            {
                tween::busy = false;
                if (at == 0 && film.happens != nullptr)
                    film.happens(snapshot);
                const auto [took, drawn] = at == 0 ? press(film.now) : step(idle);
                ms += took, ++frames, tiles += drawn, busy += tween::busy;
                if (at % film.every != 0)
                    continue;
                const int k = at / film.every;
                for (int y = 0; y < kH; ++y)
                    for (int x = 0; x < kW; ++x)
                    {
                        // the mean of 4 x 4 pixels
                        unsigned sum[3] = {};
                        for (int dy = 0; dy < 4; ++dy)
                            for (int dx = 0; dx < 4; ++dx)
                                for (int c = 0; c < 3; ++c)
                                    sum[c] += kept[static_cast<std::size_t>((y * 4 + dy) * width + x * 4 + dx)] >> (8 * c) & 255;
                        sheet[static_cast<std::size_t>((k / kSide * kH + y) * kW * kSide + k % kSide * kW + x)] =
                            0xff000000u | sum[0] / 16 | sum[1] / 16 << 8 | sum[2] / 16 << 16;
                    }
            }
            int rest = 0; // frames until nothing moves any more
            for (; rest < 200; ++rest)
            {
                tween::busy = false;
                step(idle);
                if (!tween::busy)
                    break;
            }
            stbi_write_png((output + "/film-" + film.name + ".png").c_str(), kW * kSide, kH * kSide, 4, sheet.data(), kW * kSide * 4);
            std::printf("%-20s %5.2f ms a frame, %4d pieces, at rest after %d frames\n", film.name, ms / frames, tiles / frames, frames - (rest == 0 ? frames - busy : 0) + rest);
        }
        return 0;
    }
    {
        const discord::Snapshot account = snapshot;
        FakeNotes notes;
        art.voice_notes = &notes;
        FakeStream stream;
        art.stream = &stream;
        std::optional<app::Shell> port;
        const Press press = [&](std::uint32_t buttons, Direction nav)
        {
            InputFrame input = idle;
            input.pressed = input.held = buttons;
            input.nav = nav;
            port->update(input, kDt);
            for (int i = 0; i < 30; ++i) // half a second: the transitions between screens end
                port->update(idle, kDt);
        };
        const Look look = [&](const char *name)
        {
            pictures_of.fill(snapshot);
            port->compose(renderer);
            shaper.upload(renderer.batch());
            renderer.present(out);
            const std::string path = output + "/ps4-" + name + ".png";
            stbi_write_png(path.c_str(), width, height, 4, pixels.data(), width * 4);
            std::printf("ps4-%s\n", name);
        };
        port.emplace(fonts, snapshot, art, submit, data_root, renderer.glass_texture());
        port->set_reduced_motion(still);
        port->set_version("ps4");
        screens_of_the_port(snapshot, notes, press, look);
        // An ordinary computer screen: the tour already has one, drawn at the first frame.
        snapshot = account;
        port.emplace(fonts, snapshot, art, submit, data_root, renderer.glass_texture());
        port->set_reduced_motion(still);
        press(0, Direction::none);
        port->compose(renderer), shaper.upload(renderer.batch()), renderer.present(out);
        std::vector<std::uint8_t> desk(1280 * 720 * 4);
        for (int y = 0; y < 720; ++y)
            for (int x = 0; x < 1280; ++x)
                std::memcpy(&desk[static_cast<std::size_t>(y * 1280 + x) * 4], &pixels[static_cast<std::size_t>(y * height / 720) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x * width / 1280)], 4);
        const std::uint32_t film = renderer.batch().create_texture(1280, 720, desk.data());
        screens_of_a_stream(snapshot, stream, film, press, look);
        snapshot = account;
        port.emplace(fonts, snapshot, art, submit, data_root, renderer.glass_texture());
        port->set_version("ps4");
        screens_of_a_clip(snapshot, stream, film, press, look);
        snapshot = account;
        port.emplace(fonts, snapshot, art, submit, data_root, renderer.glass_texture());
        port->set_reduced_motion(still);
        port->set_version("ps4");
        press(0, Direction::none);
        screens_of_people(snapshot, press, look);
        snapshot = account;
        std::remove((data_root + "/settings.bin").c_str());
        art.voice_notes = nullptr;
        art.stream = nullptr;
    }
    if (const char *only = std::getenv("ONLY"); only != nullptr && std::string(only) == "ps4")
        return 0;
    app::Tour tour(shell, "Dcord");
    for (long i = 0; !tour.finished() && i < 60 * 60 * 60; ++i)
    {
        const InputFrame input = tour.step(kDt);
        shell.update(input, kDt);
        if (tour.capture().empty())
        {
            shell.rehearse();
            if (i % 20 == 0) // and the states between pictures
            {
                shell.compose(renderer);
                shaper.upload(renderer.batch());
                renderer.present(kept_out, true);
            }
            continue;
        }
        discord::sample_picture(snapshot, tour.capture());
        pictures_of.fill(snapshot);
        picture(tour.capture());
        // Without animations, a screen left alone does not change from one frame to the next.
        before = pixels;
        frame();
        if (pixels != before)
        {
            ++moving;
            std::printf("  ! moves by itself: %s\n", tour.capture().c_str());
        }
        tour.capture_done();
    }
    std::printf("partial redraw: %d different, %.0f%% of the pieces\n", stale, 100.0 * bands / std::max(1, pictures * ((height + 23) / 24)));
    std::printf("%d screens, mean %.2f ms, max %.2f ms, %d move\n", pictures, total / std::max(1, pictures), worst, moving);
    return pictures == 0 || stale > 0;
}
