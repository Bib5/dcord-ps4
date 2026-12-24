// ps5-discord - Discord's markdown, read into blocks and styled runs of text.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "discord/markdown.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>

#include "discord/emoji.hpp"

namespace discord
{

namespace
{

using View = std::string_view;
constexpr int kDeepest = 8;       // styles inside styles
constexpr std::size_t kMost = 16384; // Discord sends at most 4000 characters; more is read as plain

bool word(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || static_cast<unsigned char>(c) >= 0x80;
}
bool space(char c)
{
    return c == ' ' || c == '\t' || c == '\n';
}

class Parser
{
  public:
    Parser(const NameOf &name_of, const std::string &me) : name_of_(name_of), me_(me) {}
    Rich out;

    void message(View s)
    {
        // Code blocks first: nothing inside them means anything.
        for (;;)
        {
            const std::size_t open = s.find("```");
            const std::size_t close = open == View::npos ? open : s.find("```", open + 3);
            if (close == View::npos || close == open + 3)
                break;
            View before = s.substr(0, open), code = s.substr(open + 3, close - open - 3);
            if (!before.empty() && before.back() == '\n')
                before.remove_suffix(1);
            if (!before.empty() || open > 0)
                lines(before);
            // "```cpp\n": the language's name is not shown.
            std::size_t n = 0;
            while (n < code.size() && (std::isalnum(static_cast<unsigned char>(code[n])) != 0 || View("_+-.#").find(code[n]) != View::npos))
                ++n;
            if (n < code.size() && code[n] == '\n')
                code.remove_prefix(n + 1);
            else if (!code.empty() && code.front() == '\n')
                code.remove_prefix(1);
            if (!code.empty() && code.back() == '\n')
                code.remove_suffix(1);
            Block b;
            b.kind = Block::Kind::code;
            b.quote = quote_all_;
            b.spans.push_back({std::string(code), Span::code, {}});
            out.blocks.push_back(std::move(b));
            s.remove_prefix(close + 3);
            if (!s.empty() && s.front() == '\n')
                s.remove_prefix(1);
            if (s.empty())
                return;
        }
        lines(s);
    }

  private:
    void lines(View s)
    {
        for (std::size_t at = 0; at <= s.size();)
        {
            const std::size_t end = std::min(s.find('\n', at), s.size());
            line(s.substr(at, end - at));
            at = end + 1;
        }
    }

    void line(View s)
    {
        Block b;
        if (!quote_all_ && s.substr(0, 4) == ">>> ")
            quote_all_ = true, s.remove_prefix(4);
        else if (!quote_all_ && (s.substr(0, 2) == "> " || s == ">"))
            b.quote = true, s.remove_prefix(std::min<std::size_t>(2, s.size()));
        b.quote |= quote_all_;
        std::size_t hashes = 0, indent = 0;
        while (hashes < s.size() && s[hashes] == '#')
            ++hashes;
        while (indent < s.size() && s[indent] == ' ')
            ++indent;
        const View rest = s.substr(indent);
        std::size_t digits = 0;
        while (digits < rest.size() && std::isdigit(static_cast<unsigned char>(rest[digits])) != 0)
            ++digits;
        if (hashes >= 1 && hashes <= 3 && s.size() > hashes + 1 && s[hashes] == ' ')
        {
            b.kind = Block::Kind::heading, b.level = static_cast<int>(hashes);
            s.remove_prefix(hashes + 1);
        }
        else if (s.substr(0, 3) == "-# " && s.size() > 3)
            b.kind = Block::Kind::small, s.remove_prefix(3);
        else if (rest.size() > 2 && (rest[0] == '-' || rest[0] == '*') && rest[1] == ' ')
        {
            b.kind = Block::Kind::item, b.level = static_cast<int>(std::min<std::size_t>(indent / 2, 5));
            s = rest.substr(2);
        }
        else if (digits > 0 && digits < 10 && rest.size() > digits + 2 && rest[digits] == '.' && rest[digits + 1] == ' ')
        {
            b.kind = Block::Kind::item, b.level = static_cast<int>(std::min<std::size_t>(indent / 2, 5));
            b.marker = std::string(rest.substr(0, digits + 1));
            s = rest.substr(digits + 2);
        }
        inline_text(s, 0, 0, b.spans);
        out.blocks.push_back(std::move(b));
    }

    static void add(std::vector<Span> &to, View s, std::uint16_t style)
    {
        if (s.empty())
            return;
        if (!to.empty() && to.back().style == style && to.back().id.empty())
            to.back().text.append(s);
        else
            to.push_back({std::string(s), style, {}});
    }

    // Where the closing marker after from is, past escapes and code; npos when there is none.
    static std::size_t closing(View s, std::size_t from, View marker)
    {
        for (std::size_t i = from; i < s.size(); ++i)
        {
            if (s[i] == '\\')
                ++i;
            else if (s[i] == '`' && marker[0] != '`')
            {
                const std::size_t end = s.find('`', i + 1);
                if (end != View::npos)
                    i = end;
            }
            else if (s.compare(i, marker.size(), marker) == 0 && i > from)
            {
                // "***" closes the inner "*" first: the last ones of a run are the outer marker's.
                while (marker.size() == 2 && i + 2 < s.size() && s[i + 2] == marker[0])
                    ++i;
                return i;
            }
        }
        return View::npos;
    }

    // The single * or _ of italics: hugging its words, and not half of a double.
    static std::size_t closing_italic(View s, std::size_t from, char mark)
    {
        for (std::size_t i = from; i < s.size(); ++i)
        {
            if (s[i] == '\\')
            {
                ++i;
                continue;
            }
            if (s[i] != mark)
                continue;
            if (i + 1 < s.size() && s[i + 1] == mark) // a double inside: skipped whole
            {
                const std::size_t end = s.find(View(mark == '*' ? "**" : "__"), i + 2);
                if (end == View::npos)
                    return View::npos;
                i = end + 1;
                continue;
            }
            if (i > from && !space(s[i - 1]) && (mark == '*' || i + 1 >= s.size() || !word(s[i + 1])))
                return i;
        }
        return View::npos;
    }

    // <@id>, <#id>, <:name:id>, <t:…>, </command:id>, <https://…>. The bytes it takes, or 0.
    std::size_t tag(View s, std::uint16_t style, std::vector<Span> &to)
    {
        const std::size_t close = s.find('>');
        if (close == View::npos || close > 512)
            return 0;
        const View in = s.substr(1, close - 1);
        const auto digits = [](View v) { return !v.empty() && v.size() < 24 && v.find_first_not_of("0123456789") == View::npos; };
        if (in.substr(0, 1) == ":" || in.substr(0, 2) == "a:")
        {
            const std::size_t start = in.find(':') + 1, end = in.find(':', start);
            if (end == View::npos || end == start || !digits(in.substr(end + 1)))
                return 0;
            to.push_back({std::string(in.substr(start, end - start)), static_cast<std::uint16_t>(style | Span::emoji | (in[0] == 'a' ? Span::moves : 0)), std::string(in.substr(end + 1))});
        }
        else if (in.substr(0, 2) == "@&" && digits(in.substr(2)))
            named(to, "@", '&', in.substr(2), "role", style);
        else if (in.substr(0, 1) == "@" && digits(in.substr(in.substr(0, 2) == "@!" ? 2 : 1)))
            named(to, "@", '@', in.substr(in.substr(0, 2) == "@!" ? 2 : 1), "user", style);
        else if (in.substr(0, 1) == "#" && digits(in.substr(1)))
            named(to, "#", '#', in.substr(1), "channel", style);
        else if (in.substr(0, 2) == "t:")
        {
            const View rest = in.substr(2);
            const std::size_t end = std::min(rest.find(':'), rest.size());
            const View number = rest.substr(0, end);
            if (number.empty() || number.size() > 14 || number.find_first_not_of("-0123456789") != View::npos || number.rfind('-') + 1 > 1)
                return 0;
            const char letter = end + 1 < rest.size() ? rest[end + 1] : 'f';
            to.push_back({std::string(1, letter), static_cast<std::uint16_t>(style | Span::time), std::string(number)});
            out.timed |= letter == 'R';
        }
        else if (in.substr(0, 1) == "/" && in.rfind(':') != View::npos && digits(in.substr(in.rfind(':') + 1)))
            to.push_back({std::string(in.substr(0, in.rfind(':'))), static_cast<std::uint16_t>(style | Span::mention), {}});
        else if (in.substr(0, 7) == "http://" || in.substr(0, 8) == "https://")
            to.push_back({std::string(in), static_cast<std::uint16_t>(style | Span::link), std::string(in)});
        else
            return 0;
        return close + 1;
    }

    void named(std::vector<Span> &to, const char *sign, char kind, View id, const char *unknown, std::uint16_t style)
    {
        std::string name = name_of_ ? name_of_(kind, std::string(id)) : std::string();
        const bool mine = kind == '@' && id == me_ && !me_.empty();
        to.push_back({sign + (name.empty() ? std::string(unknown) : name), static_cast<std::uint16_t>(style | Span::mention | (mine ? Span::me : 0)), {}});
    }

    void inline_text(View s, std::uint16_t style, int depth, std::vector<Span> &to)
    {
        std::size_t plain = 0; // where the text not yet added starts
        std::size_t i = 0;
        const auto flush = [&] { add(to, s.substr(plain, i - plain), style); };
        while (i < s.size())
        {
            const char c = s[i];
            if (c == '\\' && i + 1 < s.size() && std::ispunct(static_cast<unsigned char>(s[i + 1])) != 0)
            {
                flush();
                add(to, s.substr(i + 1, 1), style);
                plain = i += 2;
                continue;
            }
            if (c == '`')
            {
                const std::size_t ticks = s.substr(i, 2) == "``" ? 2 : 1;
                const std::size_t end = s.find(s.substr(i, ticks), i + ticks);
                if (end != View::npos && end > i + ticks)
                {
                    flush();
                    View code = s.substr(i + ticks, end - i - ticks);
                    if (ticks == 2 && code.size() > 2 && code.front() == ' ' && code.back() == ' ')
                        code = code.substr(1, code.size() - 2);
                    to.push_back({std::string(code), static_cast<std::uint16_t>(style | Span::code), {}});
                    plain = i = end + ticks;
                    continue;
                }
            }
            if (depth < kDeepest)
            {
                static constexpr struct
                {
                    View marker;
                    std::uint16_t style;
                } kPairs[] = {{"**", Span::bold}, {"__", Span::underline}, {"~~", Span::strike}, {"||", Span::spoiler}};
                bool done = false;
                for (const auto &p : kPairs)
                {
                    if (s.compare(i, 2, p.marker) != 0)
                        continue;
                    const std::size_t end = closing(s, i + 2, p.marker);
                    if (end == View::npos)
                        break;
                    flush();
                    inline_text(s.substr(i + 2, end - i - 2), style | p.style, depth + 1, to);
                    out.spoiler |= p.style == Span::spoiler;
                    plain = i = end + 2;
                    done = true;
                    break;
                }
                if (done)
                    continue;
                if ((c == '*' || c == '_') && i + 1 < s.size() && s[i + 1] != c && !space(s[i + 1]) && (c == '*' || i == 0 || !word(s[i - 1])))
                {
                    const std::size_t end = closing_italic(s, i + 1, c);
                    if (end != View::npos)
                    {
                        flush();
                        inline_text(s.substr(i + 1, end - i - 1), style | Span::italic, depth + 1, to);
                        plain = i = end + 1;
                        continue;
                    }
                }
                if (c == '[') // [text](https://…)
                {
                    const std::size_t mid = s.find("](", i);
                    std::size_t end = mid == View::npos ? mid : s.find(')', mid);
                    View url = end == View::npos ? View() : s.substr(mid + 2, end - mid - 2);
                    url = url.substr(0, url.find(' ')); // a title after it is not shown
                    if (url.size() > 2 && url.front() == '<' && url.back() == '>')
                        url = url.substr(1, url.size() - 2);
                    if (mid != View::npos && mid > i + 1 && s.substr(i, mid - i).find('\n') == View::npos && (url.substr(0, 7) == "http://" || url.substr(0, 8) == "https://"))
                    {
                        flush();
                        const std::size_t first = to.size();
                        inline_text(s.substr(i + 1, mid - i - 1), style | Span::link, depth + 1, to);
                        for (std::size_t k = first; k < to.size(); ++k)
                            if ((to[k].style & (Span::emoji | Span::time)) == 0)
                                to[k].id = std::string(url);
                        plain = i = end + 1;
                        continue;
                    }
                }
            }
            if (c == '<')
            {
                std::vector<Span> one;
                if (const std::size_t n = tag(s.substr(i), style, one); n > 0)
                {
                    flush();
                    to.insert(to.end(), one.begin(), one.end());
                    plain = i += n;
                    continue;
                }
            }
            if (c == 'h' && (s.compare(i, 7, "http://") == 0 || s.compare(i, 8, "https://") == 0) && (i == 0 || !word(s[i - 1])) && (style & Span::link) == 0)
            {
                std::size_t end = i;
                while (end < s.size() && !space(s[end]) && s[end] != '<')
                    ++end;
                while (end > i && View(".,:;\"')]*_|~").find(s[end - 1]) != View::npos)
                    --end;
                if (end > i + 8)
                {
                    flush();
                    to.push_back({std::string(s.substr(i, end - i)), static_cast<std::uint16_t>(style | Span::link), std::string(s.substr(i, end - i))});
                    plain = i = end;
                    continue;
                }
            }
            if (c == '@' && (s.compare(i, 9, "@everyone") == 0 || s.compare(i, 5, "@here") == 0))
            {
                flush();
                const std::size_t n = s[i + 1] == 'e' ? 9 : 5;
                to.push_back({std::string(s.substr(i, n)), static_cast<std::uint16_t>(style | Span::mention | Span::me), {}});
                plain = i += n;
                continue;
            }
            if (const std::size_t n = static_cast<unsigned char>(c) >= 0x80 || std::isdigit(static_cast<unsigned char>(c)) != 0 || c == '#' || c == '*' ? emoji_length(s, i) : 0; n > 0)
            {
                flush();
                to.push_back({std::string(s.substr(i, n)), static_cast<std::uint16_t>(style | Span::emoji), {}});
                plain = i += n;
                continue;
            }
            ++i;
        }
        flush();
    }

    const NameOf &name_of_;
    const std::string &me_;
    bool quote_all_ = false;
};

} // namespace

Rich parse_markdown(View raw, const NameOf &name_of, const std::string &my_id)
{
    Parser p(name_of, my_id);
    if (raw.empty())
        return {};
    if (raw.size() > kMost)
    {
        p.out.blocks.push_back({});
        p.out.blocks[0].spans.push_back({std::string(raw.substr(0, kMost)), 0, {}});
    }
    else
        p.message(raw);
    Rich &r = p.out;
    // Emoji alone, up to 30 of them.
    int emoji = 0;
    bool only = true;
    for (const Block &b : r.blocks)
    {
        only &= b.kind == Block::Kind::text && !b.quote;
        for (const Span &s : b.spans)
            if ((s.style & Span::emoji) != 0)
                ++emoji;
            else
                only &= s.text.find_first_not_of(" ") == std::string::npos;
    }
    r.jumbo = only && emoji > 0 && emoji <= 30;
    // FNV-1a over all that is drawn: names resolved later than the first time change it too.
    std::uint64_t h = 1469598103934665603ull;
    const auto mix = [&h](View v)
    {
        for (const unsigned char c : v)
            h = (h ^ c) * 1099511628211ull;
        h = (h ^ 0xff) * 1099511628211ull;
    };
    for (const Block &b : r.blocks)
    {
        h = (h ^ (static_cast<std::uint64_t>(b.kind) << 8 | static_cast<std::uint64_t>(b.level) << 1 | (b.quote ? 1u : 0u))) * 1099511628211ull;
        mix(b.marker);
        for (const Span &s : b.spans)
            mix(s.text), mix(s.id), h = (h ^ s.style) * 1099511628211ull;
    }
    r.key = h;
    return std::move(r);
}

std::vector<std::string> invite_codes(View raw)
{
    std::vector<std::string> out;
    for (const View at : {View("discord.gg/"), View("discord.com/invite/"), View("discordapp.com/invite/")})
        for (std::size_t i = raw.find(at); i != View::npos && out.size() < 5; i = raw.find(at, i + 1))
        {
            const std::size_t from = i + at.size();
            std::size_t end = from;
            while (end < raw.size() && end - from < 64 && (std::isalnum(static_cast<unsigned char>(raw[end])) != 0 || raw[end] == '-' || raw[end] == '_'))
                ++end;
            const std::string code(raw.substr(from, end - from));
            if (code.size() >= 2 && std::find(out.begin(), out.end(), code) == out.end())
                out.push_back(code);
        }
    return out;
}

std::string time_text(std::int64_t unix_s, char style, std::int64_t now_ms, int utc_offset_minutes)
{
    char out[64];
    if (style == 'R')
    {
        const std::int64_t away = unix_s - now_ms / 1000, s = away < 0 ? -away : away;
        static constexpr struct
        {
            std::int64_t from, unit;
            const char *one, *many;
        } kSteps[] = {{320 * 86400, 31536000, "a year", "years"}, {26 * 86400, 2629800, "a month", "months"},
                      {22 * 3600, 86400, "a day", "days"},        {45 * 60, 3600, "an hour", "hours"},
                      {45, 60, "a minute", "minutes"},            {0, 1, "a second", "seconds"}};
        for (const auto &u : kSteps)
        {
            if (s < u.from)
                continue;
            const long long n = (s + u.unit / 2) / u.unit;
            std::string text = n <= 1 ? u.one : std::to_string(n) + " " + u.many;
            return away >= 0 ? "in " + text : text + " ago";
        }
    }
    const std::int64_t local = unix_s + utc_offset_minutes * 60;
    std::int64_t days = local / 86400, rest = local % 86400;
    if (rest < 0)
        rest += 86400, --days;
    // Civil date from days since 1970 (Howard Hinnant's algorithm).
    const std::int64_t z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
    const std::int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    const int d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1), m = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
    const long long y = yoe + era * 400 + (m <= 2 ? 1 : 0);
    const int hour = static_cast<int>(rest / 3600), minute = static_cast<int>(rest / 60 % 60), second = static_cast<int>(rest % 60);
    static const char *const months[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
    static const char *const week[] = {"Thursday", "Friday", "Saturday", "Sunday", "Monday", "Tuesday", "Wednesday"};
    switch (style)
    {
    case 't':
        std::snprintf(out, sizeof out, "%02d:%02d", hour, minute);
        break;
    case 'T':
        std::snprintf(out, sizeof out, "%02d:%02d:%02d", hour, minute, second);
        break;
    case 'd':
        std::snprintf(out, sizeof out, "%02d/%02d/%04lld", d, m, y);
        break;
    case 'D':
        std::snprintf(out, sizeof out, "%d %s %lld", d, months[m - 1], y);
        break;
    case 'F':
        std::snprintf(out, sizeof out, "%s, %d %s %lld %02d:%02d", week[(days % 7 + 7) % 7], d, months[m - 1], y, hour, minute);
        break;
    default:
        std::snprintf(out, sizeof out, "%d %s %lld %02d:%02d", d, months[m - 1], y, hour, minute);
    }
    return out;
}

} // namespace discord
