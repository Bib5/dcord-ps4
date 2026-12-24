// SPDX-License-Identifier: AGPL-3.0-or-later
// app/src/discord/markdown.cpp: Discord's rules, one line each, and texts made to confuse it.
// The tests' shorthand: {b:bold}, {iu:several}, blocks separated by " / ".
#include "discord/markdown.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

static std::string show(const discord::Rich &r)
{
    using discord::Block;
    using discord::Span;
    std::string out;
    for (const Block &b : r.blocks)
    {
        if (&b != r.blocks.data())
            out += " / ";
        out += b.quote ? ">" : "";
        out += b.kind == Block::Kind::heading ? "H" + std::to_string(b.level) + " "
               : b.kind == Block::Kind::small ? "S "
               : b.kind == Block::Kind::item  ? std::string(static_cast<std::size_t>(b.level), '.') + "*" + b.marker + " "
               : b.kind == Block::Kind::code  ? "CODE "
                                              : "";
        for (const Span &s : b.spans)
        {
            std::string tag;
            const char letters[] = "biusc|l@!et";
            for (int k = 0; k < 11; ++k)
                if ((s.style >> k & 1) != 0)
                    tag += letters[k];
            const bool linked = (s.style & Span::link) != 0 && s.id != s.text;
            out += tag.empty() ? s.text : "{" + tag + ":" + s.text + ((s.style & (Span::emoji | Span::time)) != 0 && !s.id.empty() ? "=" + s.id : linked ? "=" + s.id : "") + "}";
        }
    }
    return out;
}

static int failures;
static void check(const char *raw, const char *want)
{
    const discord::NameOf names = [](char kind, const std::string &id) -> std::string
    { return id == "1" ? "me" : id == "2" && kind == '@' ? "ana" : id == "3" && kind == '&' ? "Moderators" : id == "4" && kind == '#' ? "general" : ""; };
    const std::string got = show(discord::parse_markdown(raw, names, "1"));
    if (got != want)
        ++failures, std::printf("FAIL %s\n  got       %s\n  expected  %s\n", raw, got.c_str(), want);
}

int main()
{
    check("hello", "hello");
    check("**bold** and *italic* and _italic_", "{b:bold} and {i:italic} and {i:italic}");
    check("***both*** __under__ ~~struck~~ ||hidden||", "{bi:both} {u:under} {s:struck} {|:hidden}");
    check("__**both**__ **a *b* c**", "{bu:both} {b:a }{bi:b}{b: c}");
    check("2*3*4 snake_case_name a * b * c", "2{i:3}4 snake_case_name a * b * c");
    check("\\*no\\* \\_nor\\_ C:\\\\dir", "*no* _nor_ C:\\dir");
    check("`code **no**` ``a ` b``", "{c:code **no**} {c:a ` b}");
    check("**unfinished", "**unfinished");
    check("[text](https://a.com/x) https://b.com/y. <https://c.com>", "{l:text=https://a.com/x} {l:https://b.com/y}. {l:https://c.com}");
    check("[**bold**](https://a.com \"title\") [no](javascript:x)", "{bl:bold=https://a.com} [no](javascript:x)");
    check("<@2> <@!1> <@&3> <#4> <@99> @everyone", "{@:@ana} {@!:@me} {@:@Moderators} {@:#general} {@:@user} {@!:@everyone}");
    check("<:pepe:123> <a:dance:456> <:bad:x> 😀", "{e:pepe=123} {e:dance=456} <:bad:x> {e:😀}");
    check("<t:1700000000:R> <t:1700000000> <t:abc> </game start:77>", "{t:R=1700000000} {t:f=1700000000} <t:abc> {@:/game start}");
    check("# Title\n## Two\n-# small\n#none\n#### four", "H1 Title / H2 Two / S small / #none / #### four");
    check("- one\n  - two\n1. three\n* **four**\n-no", "* one / .* two / *1. three / * {b:four} / -no");
    check("> quote\nno\n>>> all\nthe rest", ">quote / no / >all / >the rest");
    check("above\n```cpp\nint a = **b**;\n```\nbelow", "above / CODE {c:int a = **b**;} / below");
    check("```only code```", "CODE {c:only code}");
    check("a\n\nb", "a /  / b");
    check("x ``` y", "x ``` y");
    check("a**b**c **", "a{b:b}c **");

    const auto rich = [](const char *raw) { return discord::parse_markdown(raw, {}); };
    const bool flags = rich("😀 <:a:1>").jumbo && !rich("😀 da").jumbo && !rich("- 😀").jumbo && rich("||x||").spoiler && !rich("|x|").spoiler &&
                       rich("<t:5:R>").timed && !rich("<t:5:t>").timed && rich("a").key != rich("b").key && rich("**a**").key != rich("a").key && rich("").empty();
    const auto codes = discord::invite_codes("join: https://discord.gg/abC-1 or discord.com/invite/abC-1, discord.gg/x2 discord.gg/");
    const bool invites = codes.size() == 2 && codes[0] == "abC-1" && codes[1] == "x2";
    const std::int64_t now = 1792400000000;
    const auto time = [&](std::int64_t s, char style, int offset = 0) { return discord::time_text(s, style, now, offset); };
    const bool times = time(1792400000 + 300, 'R') == "in 5 minutes" && time(1792400000 - 3600, 'R') == "an hour ago" && time(1792400000 - 86400 * 40, 'R') == "a month ago" &&
                       time(1700000000, 'f') == "14 November 2023 22:13" && time(1700000000, 't', 120) == "00:13" && time(1700000000, 'F', 120) == "Wednesday, 15 November 2023 00:13" &&
                       time(1700000000, 'd') == "14/11/2023" && time(-1, 'T') == "23:59:59";
    if (!flags || !invites || !times)
        ++failures, std::printf("FAIL flags %d, invites %d, times %d\n", flags, invites, times);

    // Texts chosen to take long or to run out of memory bounds.
    const auto start = std::chrono::steady_clock::now();
    for (const char *piece : {"*", "**", "_", "__a", "||", "`", "[", "](", "<", "<@", "> ", "\\", "~~", "```", "- ", "[a](https://", "*a **b "})
    {
        std::string s;
        while (s.size() < 4000)
            s += piece;
        discord::parse_markdown(s, {});
    }
    std::srand(3);
    for (int i = 0; i < 20000; ++i)
    {
        std::string s;
        static const char kSet[] = "*_~|`[]()<>@#:\\ \n-ab1h\xF0\x9F\x98\x80\xC4\x83";
        for (int k = std::rand() % 60; k > 0; --k)
            s += kSet[static_cast<std::size_t>(std::rand()) % (sizeof kSet - 1)];
        discord::parse_markdown(s, {});
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::printf("%s markdown_test (the confusing texts: %.0f ms)\n", failures == 0 ? "ok:" : "FAIL", ms);
    return failures != 0;
}
