// SPDX-License-Identifier: GPL-3.0-or-later
// What a frame costs while a page with pictures scrolls, in instructions, on one thread:
// A picture is cut to the size it is drawn at, so the same one at two sizes is two pictures. A face is
// shown in five places at most (Home's row at 156, a card at 124, the call at 152, a message at 72, a
// dock at 52), and that is fine. Many more sizes means something asks for it while it moves: a request
// and a decode for each step of the way, and the initial in its place until each one arrives.
constexpr int kSizes = 5;
// scroll [servers|friends|dms|chat|menu|channels|emoji|home|voice] [seconds], for finding where the work goes. With check in place of the seconds, every
// frame is also drawn from nothing, without what was kept from the ones before: the pictures have to be the same.
#include "app/shell.hpp"
#include "app/text_engine.hpp"
#include "core/save_file.hpp"
#include "core/tween.hpp"
#include "discord/sample.hpp"
#include "gfx/font.hpp"
#include "gfx/renderer.hpp"
#include "gfx/shaper.hpp"

#include <libproc.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <map>

using namespace hui;

static double instructions()
{
    rusage_info_v4 r{};
    proc_pid_rusage(getpid(), RUSAGE_INFO_V4, reinterpret_cast<rusage_info_t *>(&r));
    return static_cast<double>(r.ri_instructions);
}

int main(int argc, char **argv)
{
    const std::string what = argc > 1 ? argv[1] : "servers";
    const bool check = argc > 2 && std::strcmp(argv[2], "check") == 0;
    const int seconds = check ? 0 : argc > 2 ? std::atoi(argv[2]) : 3;
    gfx::Renderer renderer;
    renderer.init(1);
    gfx::Font font[4];
    ui::Fonts fonts;
    ui::FontRef *refs[4] = {&fonts.regular, &fonts.semibold, &fonts.display, &fonts.mono};
    const char *names[4] = {"nunito-sans-regular", "nunito-sans-bold", "nunito-sans-extrabold", "dejavu-sans-mono"};
    for (int i = 0; i < 4; ++i)
    {
        std::string data;
        if (!save::read_file(std::string("app/assets/fonts/") + names[i] + ".huifont", &data) || !font[i].load(data))
            return 1;
        *refs[i] = {&font[i], renderer.batch().create_font_texture(font[i])};
    }
    fonts.pixel = fonts.hand = fonts.regular;
    gfx::Shaper shaper;
    app::attach_text_engine(shaper, renderer, "app/assets/fonts", {&font[0], &font[1], &font[2], &font[3]});
    shaper.per_frame = 1 << 20;
    discord::Snapshot s = discord::sample_snapshot();
    const std::vector<discord::Guild> few = s.guilds;
    for (int i = 0; i < 21; ++i)
    {
        discord::Guild g = few[static_cast<std::size_t>(i) % few.size()];
        g.id = "more-" + std::to_string(i);
        s.guilds.push_back(g);
    }
    for (discord::User &u : s.friends) // everyone has a face from the network, as a real account does
        u.avatar_url = "https://x/avatars/" + u.id + ".webp?size=128";
    for (discord::Guild &g : s.guilds)
        g.icon_url = "https://x/icons/" + g.id + ".webp?size=128", g.banner_url = "https://x/banners/" + g.id + ".webp?size=600";
    for (discord::Guild &g : s.guilds) // more channels than fit, each of them somewhere in between with something unread
        for (int i = static_cast<int>(g.channels.size()); i < 40 && !g.channels.empty(); ++i)
        {
            discord::Channel c = g.channels[0];
            c.id = g.id + "-c" + std::to_string(i), c.name = "channel-" + std::to_string(i), c.unread = i % 7 == 3 ? i : 0, c.has_unread = i % 3 == 0;
            g.channels.push_back(c);
        }
    for (int i = 0; i < 30; ++i) // and more friends and conversations
    {
        discord::User u = s.friends[static_cast<std::size_t>(i) % s.friends.size()];
        u.id = "f" + std::to_string(i), u.name = "Friend " + std::to_string(i);
        s.friends.push_back(u);
        discord::Conversation c = s.dms[static_cast<std::size_t>(i) % s.dms.size()];
        c.channel_id = "d" + std::to_string(i), c.title = u.name;
        s.dms.push_back(c);
    }
    for (discord::Room &r : s.live_rooms)
        r.art_url = "https://x/banners/" + r.guild_id + ".webp?size=600";
    for (auto &[channel, list] : s.messages) // long lines, and a picture now and then
    {
        std::vector<discord::Message> &talk = discord::edit_messages(s, channel);
        const discord::Message any = talk.empty() ? discord::Message{} : talk.back();
        talk.clear();
        for (int i = 0; i < 50; ++i)
        {
            discord::Message m;
            m.id = "m" + std::to_string(i), m.channel_id = channel, m.author_id = "p" + std::to_string(i % 9), m.author_name = "User " + std::to_string(i % 9);
            m.time_ms = s.now_ms - (50 - i) * 600000, m.content = "Message " + std::to_string(i) + ", long enough to fill its whole line on the screen, with a little more behind it.";
            if (i % 4 == 1)
            {
                discord::Attachment a;
                a.name = "photo.jpg", a.image = true, a.url = "https://media/" + std::to_string(i) + ".jpg", a.w = 1920, a.h = 1080;
                m.attachments.push_back(a);
            }
            talk.push_back(m);
        }
        (void)any;
    }
    app::ArtSet art;
    std::map<std::string, app::ArtSet::Remote> pictures;
    std::map<std::string, std::vector<std::string>> sizes; // the picture, and at what sizes it was asked for
    art.remote = [&](const std::string &url)
    {
        app::ArtSet::Remote &r = pictures[url];
        if (r.texture == 0)
        {
            const std::size_t at = url.rfind("#fit=");
            if (at != std::string::npos)
                sizes[url.substr(0, at)].push_back(url.substr(at + 5));
            int w = 128, h = 128;
            if (const std::size_t at = url.rfind("#fit="); at != std::string::npos)
                std::sscanf(url.c_str() + at, "#fit=%dx%d", &w, &h);
            std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
            for (std::size_t i = 0; i < rgba.size(); ++i)
                rgba[i] = i % 4 == 3 ? 255 : static_cast<std::uint8_t>(i * 7 + pictures.size() * 31);
            r = {renderer.batch().create_texture(w, h, rgba.data()), w, h, 1, 1, 0.0f};
        }
        return r;
    };
    const std::function<void(const discord::Request &)> submit = [&](const discord::Request &r) { discord::apply_sample(s, r); };
    app::Shell shell(fonts, s, art, submit, "/tmp", renderer.glass_texture());
    shell.set_reduced_motion(false);
    std::vector<std::uint32_t> pixels[2] = {std::vector<std::uint32_t>(1920 * 1080), std::vector<std::uint32_t>(1920 * 1080)};
    std::vector<std::uint32_t> plain(1920 * 1080);
    int frames = 0, pieces = 0, worst = 0, apart = 0;
    double drawing = 0, most = 0; // the dearest single frame
    const auto step = [&](std::uint32_t button, Direction nav)
    {
        InputFrame in;
        in.pressed = in.held = button, in.nav = nav;
        shell.update(in, 1.0f / 60.0f);
        shell.compose(renderer);
        shaper.upload(renderer.batch());
        const double before = instructions(), at_first = drawing;
        pieces += renderer.present({pixels[frames & 1].data(), 1920, 1080, 1920, true}, true);
        drawing += instructions() - before;
        most = std::max(most, drawing - at_first);
        if (check)
        {
            const std::vector<std::uint32_t> &shown = pixels[frames & 1];
            renderer.present({plain.data(), 1920, 1080, 1920, false}, false);
            for (std::size_t i = 0; i < plain.size(); ++i)
                for (int c = 0; c < 24 && plain[i] != shown[i]; c += 8)
                    if (const int d = std::abs(static_cast<int>(plain[i] >> c & 255u) - static_cast<int>(shown[i] >> c & 255u)); d > 0)
                        worst = std::max(worst, d), apart += d > 8;
        }
        ++frames;
    };
    const auto wait = [&](int n) { while (n-- > 0) step(0, Direction::none); };
    const auto button = [](Action a) { return action_bit(a); };
    wait(60);
    shell.set_reduced_motion(false);
    if (what == "servers")
        step(button(Action::page_next), Direction::none), wait(30), step(button(Action::page_next), Direction::none), wait(60), step(0, Direction::down);
    else if (what == "friends" || what == "dms")
        for (int i = 0; i < (what == "dms" ? 3 : 1); ++i)
            step(button(Action::page_next), Direction::none), wait(30);
    else if (what == "chat" || what == "menu" || what == "channels" || what == "emoji")
    {
        step(0, Direction::down), wait(20), step(button(Action::confirm), Direction::none), wait(60);
        if (what == "menu")
            step(0, Direction::up), wait(30); // onto a message
        else if (what != "chat")
            step(button(what == "channels" ? Action::menu : Action::l3), Direction::none), wait(60);
    }
    else if (what == "voice") // people who talk in turns, on the call's own page
    {
        s.voice.state = discord::VoiceState::connected, s.voice.guild_id = s.guilds[0].id, s.voice.channel_id = s.guilds[0].rooms[0].id;
        step(button(Action::confirm), Direction::none), wait(30), step(button(Action::confirm), Direction::none), wait(60);
        step(0, Direction::up), wait(30); // from the buttons of the call up to the faces
    }
    wait(60);
    frames = pieces = 0, drawing = most = 0;
    const double from = instructions();
    timespec a{}, b{};
    clock_gettime(CLOCK_MONOTONIC, &a);
    do
    {
        for (int i = 0; i < 8 && what == "voice"; ++i)
        {
            std::vector<discord::VoiceSeat> &seats = s.seats[s.voice.channel_id];
            for (std::size_t k = 0; k < seats.size(); ++k)
                seats[k].speaking = (static_cast<int>(k) + i) % 3 == 0;
            step(0, i % 2 ? Direction::left : Direction::right); // the focus from face to face
            wait(21);
            if (!check)
                continue;
            // A card over the page that goes away again: for one picture it covers everything, and under it is the
            // same page as before. This is how black boxes came around the outlines (kept.cpp).
            s.connection = discord::Connection::reconnecting, wait(20);
            s.connection = discord::Connection::ready, wait(25);
        }
        for (int i = 0; i < 6 && what == "menu"; ++i) // a list of options opens, the focus goes down it, it closes
            step(button(Action::confirm), Direction::none), wait(12), step(0, Direction::down), wait(12), step(button(Action::back), Direction::none), wait(12);
        for (const Direction way : {Direction::down, Direction::up})
            for (int i = 0; i < 14 && what != "voice" && what != "menu"; ++i)
                step(0, what == "chat" ? (way == Direction::down ? Direction::up : Direction::down) : what == "home" ? (i % 2 ? Direction::left : Direction::right) : way), wait(10);
        clock_gettime(CLOCK_MONOTONIC, &b);
    } while (b.tv_sec - a.tv_sec < seconds);
    const double all = instructions() - from, ms = (static_cast<double>(b.tv_sec - a.tv_sec) * 1e3 + static_cast<double>(b.tv_nsec - a.tv_nsec) / 1e6) / frames;
    if (check)
    {
        const auto *worst_url = &*sizes.begin();
        for (const auto &one : sizes)
            if (one.second.size() > worst_url->second.size())
                worst_url = &one;
        const int many = sizes.empty() ? 0 : static_cast<int>(worst_url->second.size());
        std::printf("scroll_test: %s, %d frames, at most %d of 255 from a fresh drawing, %d values by more than 8; %zu pictures, one of them at %d sizes, %u pieces kept but not drawn (kept_test)\n",
                    what.c_str(), frames, worst, apart, pictures.size(), many, renderer.unfilled());
        if (many > kSizes)
        {
            std::printf("FAIL %s is asked for at %d sizes:", worst_url->first.c_str(), many);
            for (const std::string &one : worst_url->second) std::printf(" %s", one.c_str());
            std::printf("\n");
        }
        return apart == 0 && many <= kSizes ? 0 : 1;
    }
    std::printf("%s: %d frames, %.2f M instructions a frame (%.2f of them drawing, the dearest %.2f), %.2f ms, %.0f pieces\n", what.c_str(), frames, all / frames / 1e6, drawing / frames / 1e6, most / 1e6, ms, static_cast<double>(pieces) / frames);
}
