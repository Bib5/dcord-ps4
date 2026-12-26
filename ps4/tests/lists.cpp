// SPDX-License-Identifier: AGPL-3.0-or-later
// app/src/discord/lists.cpp: what comes first on Home, and what a new message moves. And movie.cpp:
// a moving picture gives the same frames as ffmpeg, at its own pace, again and again.
#include "discord/client.hpp"
#include "discord/lists.hpp"
#include "discord/movie.hpp"
#include "core/tween.hpp"
#include "screens/motion.hpp"

#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <fstream>
#include <iterator>

using namespace discord;

static bool ok = true;
static void check(const char *what, bool good)
{
    std::printf("%s %s\n", good ? "OK  " : "FAIL", what);
    ok &= good;
}
static std::string order(const Snapshot &s)
{
    std::string out;
    for (const Conversation &c : s.recent)
        out += c.channel_id + " ";
    return out;
}
static std::string file(const std::string &path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

static void lists()
{
    Snapshot s;
    s.me.id = "1";
    Guild loud, quiet;
    loud.id = "10", loud.name = "Loud", quiet.id = "20", quiet.name = "Quiet";
    const auto channel = [](const char *id, std::int64_t last, bool every, bool muted, bool unread, int mentions)
    {
        Channel c;
        c.id = id, c.name = id, c.last_ms = last, c.every = every, c.muted = muted, c.has_unread = unread, c.unread = mentions;
        return c;
    };
    loud.channels = {channel("every", 500, true, false, true, 0), channel("only-mentions", 900, false, false, true, 0), channel("called", 700, false, false, true, 2)};
    quiet.channels = {channel("muted", 990, true, true, false, 0), channel("muted-called", 980, true, true, false, 3)};
    s.guilds = {loud, quiet};
    for (int i = 0; i < 12; ++i)
    {
        Conversation c;
        c.channel_id = "dm" + std::to_string(i), c.user_id = std::to_string(100 + i), c.time_ms = 600 - 10 * i, c.unread = i == 11 ? 1 : 0;
        s.dms.push_back(c);
    }
    list_recent(s);
    // Never a muted channel, nor one that is only not read; an old conversation that is not read has its place.
    check("only what called for us, by time", order(s) == "called dm0 dm1 dm2 dm3 dm4 every dm11 ");
    check("muted servers count for nothing", s.guilds[1].unread == 0 && s.guilds[0].unread == 2 && s.unread_total == 3);

    const std::string before = order(s);
    check("an ordinary message moves nothing", note_message(s, {"10", "only-mentions", 2000, false, 0, 0}) && order(s) == before && s.guilds[0].channels[1].has_unread);
    note_message(s, {"10", "called", 2100, false, 0, 2});
    check("nor one in a channel that called before", order(s) == before);
    note_message(s, {"20", "muted", 2200, false, -1, 0});
    check("a muted channel stays dark", order(s) == before && !s.guilds[1].channels[0].has_unread);
    note_message(s, {"10", "only-mentions", 2300, false, 2, 1});
    check("a mention comes first", s.recent[0].channel_id == "only-mentions" && s.recent[0].mention && s.recent[0].time_ms == 2300);
    note_message(s, {"", "dm9", 2400, false, 3, 1});
    check("so does a direct message", s.recent[0].channel_id == "dm9" && s.dms[0].channel_id == "dm9" && s.dms[0].unread == 1);
    const std::string held = order(s);
    note_read(s, "dm9", 2400);
    check("reading it moves nothing", order(s) == held && s.dms[0].unread == 0);
    note_read(s, "called", 2100);
    check("a channel that was read leaves", order(s).find("called") == std::string::npos && s.guilds[0].channels[2].unread == 0);
    note_message(s, {"10", "only-mentions", 2500, true, -1, 0});
    check("our own message reads its channel", !s.guilds[0].channels[1].has_unread && s.guilds[0].unread == 0);
    check("an unknown conversation says so", !note_message(s, {"", "new", 1, false, 3, 1}) && note_message(s, {"10", "a-thread", 1, false, 1, 0}));

    s.typing["dm0"] = {{"2", "Ana", 1000}, {"3", "Mihai", 3000}};
    check("typing ends after its time", typing_in(s, "dm0", 500).size() == 2 && typing_in(s, "dm0", 2000) == std::vector<std::string>{"Mihai"} && typing_in(s, "dm1", 0).empty());

    // What the client makes of messages, for the lines that stand for them.
    const auto line = [](const std::string &content, const std::string &more = "")
    { return preview_text(read_message(R"({"id":"1190000000000000010","channel_id":"30","type":0,"content":")" + content + R"(","author":{"id":"2","username":"ana"})" + more + "}", "1")); };
    check("only a link", line("https://example.com/a/b?c=1") == "sent a link");
    check("words around a link stay", line("look https://example.com/a at this") == "look at this" && line("no link") == "no link");
    const std::string tenor = R"(,"embeds":[{"type":"gifv","url":"https://tenor.com/view/x","thumbnail":{"url":"https://media.tenor.com/5dhfw7W12VUAAAAD/funny-cat.png","proxy_url":"https://images-ext-1.discordapp.net/external/k/https/media.tenor.com/5dhfw7W12VUAAAAD/funny-cat.png","width":361,"height":498}}])";
    check("a GIF", line("https://tenor.com/view/x", tenor) == "sent a GIF");
    const Message gif = read_message(R"({"id":"1190000000000000010","type":0,"content":"https://tenor.com/view/x","author":{"id":"2"})" + tenor + "}", "1");
    check("Tenor's moving picture is found", gif.embeds.size() == 1 && gif.embeds[0]->pictures[0].film == "https://media.tenor.com/5dhfw7W12VUAAAA1/funny-cat.webp");
    const Message giphy = read_message(R"({"id":"1190000000000000010","type":0,"content":"x","author":{"id":"2"},"embeds":[{"type":"gifv","thumbnail":{"url":"https://media4.giphy.com/media/v1.Y2lk/3o7TKSjRrfIPjeiVyM/giphy_s.gif","proxy_url":"https://images-ext-1.discordapp.net/x","width":10,"height":10}}]})", "1");
    check("GIPHY's too", giphy.embeds[0]->pictures[0].film == "https://media.giphy.com/media/3o7TKSjRrfIPjeiVyM/200w.webp");
    const Message shot = read_message(R"({"id":"1190000000000000010","type":0,"content":"","author":{"id":"2"},"attachments":[{"id":"1","filename":"a.gif","content_type":"image/gif","url":"https://cdn.discordapp.com/a.gif?ex=1","proxy_url":"https://media.discordapp.net/a.gif?ex=1","width":10,"height":10},{"id":"2","filename":"b.png","content_type":"image/png","proxy_url":"https://media.discordapp.net/b.png","width":10,"height":10}]})", "1");
    check("an attached GIF moves, a PNG does not", shot.attachments[0].moving && !shot.attachments[1].moving);
    const Message joined = read_message(R"({"id":"1190000000000000010","type":46,"content":"","author":{"id":"2"}})", "1");
    check("system messages have words", joined.content == "The poll has ended.");
}

// frames.rgba: every frame as ffmpeg decodes it.
static void movies(const std::string &folder, const char *name, int w, int h, int count, int ms_each, double most_off)
{
    const std::string data = file(folder + "/" + name), wanted = file(folder + "/" + name + ".rgba");
    const std::size_t size = static_cast<std::size_t>(w) * h * 4;
    std::unique_ptr<Movie> movie = Movie::open(data, 4096);
    std::string what = std::string(name) + ": ";
    if (movie == nullptr || wanted.size() != size * count)
        return check((what + "opens").c_str(), false);
    double off = 0.0;
    bool pace = movie->width() == w && movie->height() == h;
    std::vector<std::uint8_t> rgba;
    for (int i = 0; i < 2 * count + 1; ++i) // and once more round
    {
        const int ms = movie->next(rgba);
        pace &= ms == ms_each && rgba.size() == size;
        const char *is = wanted.data() + size * (i % count);
        double sum = 0.0;
        for (std::size_t k = 0; k < rgba.size() && k < size; ++k)
            sum += k % 4 == 3 ? 0.0 : std::fabs(static_cast<double>(rgba[k]) - static_cast<unsigned char>(is[k]));
        off = std::max(off, sum / static_cast<double>(size));
    }
    std::printf("     %s %d x %d, %d frames of %d ms, at most %.2f of 255 from ffmpeg's, %.1f MB kept\n", name, w, h, count, ms_each, off, static_cast<double>(movie->bytes()) / 1e6);
    check((what + "the frames and their pace").c_str(), pace && off <= most_off);
    movie = Movie::open(data, w / 2);
    check((what + "smaller").c_str(), movie != nullptr && movie->width() == w / 2 && movie->next(rgba) == ms_each && rgba.size() == static_cast<std::size_t>(w / 2) * movie->height() * 4);
    // Cut short or damaged: no crash, and never for ever.
    std::srand(5);
    for (int i = 0; i < 300; ++i)
    {
        std::string bad = data;
        if (i % 3 == 0)
            bad.resize(static_cast<std::size_t>(std::rand()) % bad.size());
        for (int k = 0; k < 4 && bad.size() > 40; ++k)
            bad[30 + static_cast<std::size_t>(std::rand()) % (bad.size() - 30)] = static_cast<char>(std::rand());
        if (const std::unique_ptr<Movie> m = Movie::open(bad, 64))
            for (int k = 0; k < count + 2 && m->next(rgba) > 0; ++k) {}
    }
}

// A name too long for its place goes to its end and back, also with the animations off, and asks for few frames.
static void sweep()
{
    namespace motion = screens::motion;
    namespace tween = hui::tween;
    tween::kMotion = false;
    const motion::Key k = motion::key("test-sweep");
    constexpr float kLong = 120.0f; // 2 s on the way, 2 s of rest at both ends: 8 s for all of it
    float seconds = 0.0f, was = 0.0f, most = 0.0f, step = 0.0f;
    int frames = 0, turns = 0;
    bool right = true, quiet = true;
    for (bool there = false; seconds < 24.0f; ++frames)
    {
        tween::busy = false, tween::wake = 1.0f;
        motion::begin();
        const float at = motion::sweep(k, kLong);
        const float t = std::fmod(seconds, 8.0f), due = t < 2.0f ? 0.0f : t < 4.0f ? (t - 2.0f) * 60.0f : t < 6.0f ? kLong : (8.0f - t) * 60.0f;
        right &= std::fabs(at - due) <= 1.5f && at == std::floor(at) && at >= 0.0f && at <= kLong;
        quiet &= !tween::busy;
        step = std::max(step, std::fabs(at - was)), most = std::max(most, at), was = at;
        if ((at == kLong) != there)
            there = !there, turns += there;
        seconds += tween::wake;
        motion::pass(tween::wake);
    }
    std::printf("     24 s: %d frames, to %.0f of 120 and back %d times, at most %.0f pixels in one\n", frames, most, turns, step);
    check("a long name moves to its end and back, with a rest at both", right && turns == 3 && most == kLong && step <= 3.0f);
    check("at 30 frames a second, and hardly any while it rests", quiet && frames < 12 * 31 + 20);
    motion::begin();
    check("a name that fits stays", motion::sweep(motion::key("test-short"), 0.0f) == 0.0f);
    tween::kMotion = true;
}

int main(int argc, char **argv)
{
    lists();
    sweep();
    const std::string folder = argc > 1 ? argv[1] : "build/movies";
    movies(folder, "small.gif", 160, 90, 12, 100, 0.0);
    movies(folder, "small.webp", 160, 90, 12, 100, 1.0);
    check("a still picture is none", Movie::open(file(folder + "/still.webp"), 512) == nullptr && Movie::open("GIF89a", 512) == nullptr && Movie::open("", 512) == nullptr);
    std::printf("%s lists_test\n", ok ? "OK  " : "FAIL");
    return ok ? 0 : 1;
}
