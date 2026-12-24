// SPDX-License-Identifier: GPL-3.0-or-later
#include "mp4.hpp"

#include <algorithm>
#include <cstring>

namespace ps4
{

namespace
{

constexpr std::uint32_t name(const char (&s)[5])
{
    return static_cast<std::uint32_t>(static_cast<unsigned char>(s[0])) << 24 | static_cast<std::uint32_t>(static_cast<unsigned char>(s[1])) << 16 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(s[2])) << 8 | static_cast<unsigned char>(s[3]);
}
constexpr std::size_t kMostSamples = 1000000; // more than four hours at 60 a second
constexpr std::uint64_t kMostHeader = 64u << 20;

// Bytes in memory. Past the end everything reads as zero and bad is set.
class Bytes
{
  public:
    Bytes() = default;
    Bytes(const std::uint8_t *at, std::size_t size) : at_(at), left_(size) {}
    std::uint64_t get(int bytes)
    {
        std::uint64_t v = 0;
        if (left_ < static_cast<std::size_t>(bytes))
            return bad = true, left_ = 0, 0;
        for (int i = 0; i < bytes; ++i)
            v = v << 8 | at_[i];
        at_ += bytes, left_ -= static_cast<std::size_t>(bytes);
        return v;
    }
    std::uint8_t u8() { return static_cast<std::uint8_t>(get(1)); }
    std::uint32_t u32() { return static_cast<std::uint32_t>(get(4)); }
    std::int32_t i32() { return static_cast<std::int32_t>(get(4)); }
    void skip(std::size_t n)
    {
        if (n > left_)
            bad = true, n = left_;
        at_ += n, left_ -= n;
    }
    Bytes take(std::size_t n)
    {
        const Bytes part(at_, std::min(n, left_));
        skip(n);
        return part;
    }
    const std::uint8_t *data() const { return at_; }
    std::size_t left() const { return left_; }
    bool bad = false;

    // The next box inside, false at the end.
    bool box(std::uint32_t &kind, Bytes &body)
    {
        if (left_ < 8)
            return false;
        std::uint64_t size = get(4);
        kind = u32();
        std::uint64_t head = 8;
        if (size == 1)
            size = get(8), head = 16;
        else if (size == 0)
            size = left_ + head;
        if (bad || size < head || size - head > left_)
            return bad = true, false;
        body = take(static_cast<std::size_t>(size - head));
        return true;
    }
    Bytes find(std::uint32_t wanted) const
    {
        Bytes all = *this, body;
        for (std::uint32_t kind; all.box(kind, body);)
            if (kind == wanted)
                return body;
        return {};
    }

  private:
    const std::uint8_t *at_ = nullptr;
    std::size_t left_ = 0;
};

std::int64_t us(std::int64_t t, std::uint32_t scale)
{
    if (scale == 0)
        return 0;
    const std::int64_t s = scale;
    return std::clamp<std::int64_t>(t / s, -10000000000, 10000000000) * 1000000 + t % s * 1000000 / s;
}

struct Reading // one track
{
    std::uint32_t id = 0, scale = 0;
    std::int64_t shift = 0; // us, from the time in the track to that of the film
    Mp4::Track *to = nullptr;
    // of the parts of a fragmented file
    std::uint32_t duration = 0, size = 0, flags = 0;
    std::int64_t next = 0;
};

// The sequence and picture headers of avcC, with start codes.
bool avc_config(Bytes b, Mp4::Track &t)
{
    b.skip(4);
    t.prefix = (b.u8() & 3) + 1;
    for (int part = 0; part < 2; ++part)
        for (int n = b.u8() & (part == 0 ? 31 : 255); n > 0 && !b.bad; --n)
        {
            const Bytes unit = b.take(static_cast<std::size_t>(b.get(2)));
            const std::uint8_t start[4] = {0, 0, 0, 1};
            t.config.insert(t.config.end(), start, start + 4);
            t.config.insert(t.config.end(), unit.data(), unit.data() + unit.left());
        }
    return !b.bad && t.prefix != 3;
}

// AudioSpecificConfig out of esds: descriptors inside descriptors. False if it is not AAC.
bool aac_config(Bytes b, Mp4::Track &t)
{
    b.skip(4);
    while (b.left() > 2)
    {
        const std::uint8_t tag = b.u8();
        std::size_t size = 0;
        for (int i = 0; i < 4; ++i)
        {
            const std::uint8_t v = b.u8();
            size = size << 7 | (v & 127);
            if ((v & 128) == 0)
                break;
        }
        if (tag == 3) // the stream
        {
            b.skip(2);
            const std::uint8_t with = b.u8();
            b.skip(((with & 128) != 0 ? 2u : 0u) + ((with & 32) != 0 ? 2u : 0u));
            if ((with & 64) != 0)
                b.skip(b.u8());
        }
        else if (tag == 4) // the decoder: which format
        {
            const std::uint8_t format = b.u8();
            if (format != 0x40 && (format < 0x66 || format > 0x68))
                return false;
            b.skip(12);
        }
        else if (tag == 5)
        {
            const Bytes config = b.take(size);
            t.config.assign(config.data(), config.data() + config.left());
            return !b.bad && !t.config.empty();
        }
        else
            b.skip(size);
    }
    return false;
}

void describe(Bytes stsd, bool video, Mp4::Track &t)
{
    stsd.skip(8);
    std::uint32_t kind = 0;
    Bytes entry;
    if (!stsd.box(kind, entry))
        return;
    t.codec.assign({static_cast<char>(kind >> 24), static_cast<char>(kind >> 16), static_cast<char>(kind >> 8), static_cast<char>(kind)});
    if (video)
    {
        entry.skip(78);
        if ((kind == name("avc1") || kind == name("avc3")) && !avc_config(entry.find(name("avcC")), t))
            t.config.clear();
        return;
    }
    entry.skip(8);
    const std::uint64_t version = entry.get(2); // QuickTime's have more in them
    entry.skip(18 + (version == 1 ? 16 : version == 2 ? 36 : 0));
    if (kind != name("mp4a"))
        return;
    Bytes esds = entry.find(name("esds"));
    if (esds.left() == 0)
        esds = entry.find(name("wave")).find(name("esds"));
    if (!aac_config(esds, t))
        t.codec = "mp4a?", t.config.clear();
}

// stbl: every sample's size, place and time.
bool samples(const Bytes &stbl, const Reading &r)
{
    std::vector<Mp4::Sample> &out = r.to->samples;
    Bytes sizes = stbl.find(name("stsz"));
    sizes.skip(4);
    const std::uint32_t same = sizes.u32(), count = sizes.u32();
    if (sizes.bad || count > kMostSamples || (same == 0 && sizes.left() / 4 < count))
        return false;
    out.resize(count);
    for (Mp4::Sample &s : out)
        s.size = same != 0 ? same : sizes.u32();

    // Places: chunks of samples that follow each other.
    Bytes places = stbl.find(name("stco"));
    const int width = places.left() > 0 ? 4 : 8;
    if (width == 8)
        places = stbl.find(name("co64"));
    places.skip(4);
    const std::uint32_t chunks = places.u32();
    Bytes runs = stbl.find(name("stsc"));
    runs.skip(4);
    std::uint32_t left = runs.u32(), per = 0;
    if (places.left() / static_cast<std::size_t>(width) < chunks || runs.left() / 12 < left)
        return false;
    std::uint32_t next_first = left > 0 ? runs.u32() : 0;
    std::size_t at = 0;
    for (std::uint32_t chunk = 1; chunk <= chunks && at < out.size(); ++chunk)
    {
        while (left > 0 && chunk >= next_first)
        {
            per = runs.u32(), runs.skip(4);
            next_first = --left > 0 ? runs.u32() : 0;
        }
        std::uint64_t place = places.get(width);
        for (std::uint32_t i = 0; i < per && at < out.size(); ++i, ++at)
            out[at].at = place, place += out[at].size;
    }
    out.resize(at);

    // Times: how long each lasts, and for pictures shown in another order how much later.
    Bytes lasts = stbl.find(name("stts")), later = stbl.find(name("ctts"));
    lasts.skip(4), later.skip(4);
    std::uint32_t n = 0, step = 0, m = 0;
    std::int32_t off = 0;
    lasts.u32();
    if (later.left() > 0)
        later.u32();
    std::int64_t t = 0;
    for (Mp4::Sample &s : out)
    {
        while (n == 0 && lasts.left() >= 8)
            n = lasts.u32(), step = lasts.u32();
        while (m == 0 && later.left() >= 8)
            m = later.u32(), off = later.i32();
        s.time = us(t + (m > 0 ? off : 0), r.scale) + r.shift;
        t += step;
        n -= n > 0, m -= m > 0;
    }

    Bytes keys = stbl.find(name("stss"));
    if (keys.left() >= 8)
    {
        for (Mp4::Sample &s : out)
            s.key = false;
        keys.skip(8);
        while (keys.left() >= 4)
            if (const std::uint32_t k = keys.u32(); k > 0 && k <= out.size())
                out[k - 1].key = true;
    }
    return true;
}

// moof: the samples of one part of a fragmented file, which begins at start.
void fragment(Bytes moof, std::uint64_t start, std::vector<Reading> &tracks)
{
    std::uint32_t kind = 0;
    for (Bytes traf; moof.box(kind, traf);)
    {
        if (kind != name("traf"))
            continue;
        Bytes head = traf.find(name("tfhd"));
        const std::uint32_t has = head.u32() & 0xffffff, id = head.u32();
        const auto r = std::find_if(tracks.begin(), tracks.end(), [&](const Reading &t) { return t.id == id; });
        if (head.bad || r == tracks.end() || r->to == nullptr)
            continue;
        std::uint64_t base = (has & 1) != 0 ? head.get(8) : start;
        if ((has & 2) != 0)
            head.skip(4);
        const std::uint32_t duration = (has & 8) != 0 ? head.u32() : r->duration, size = (has & 0x10) != 0 ? head.u32() : r->size;
        const std::uint32_t flags = (has & 0x20) != 0 ? head.u32() : r->flags;
        if (Bytes from = traf.find(name("tfdt")); from.left() >= 8)
        {
            const bool wide = from.u32() >> 24 == 1;
            r->next = static_cast<std::int64_t>(from.get(wide ? 8 : 4) & 0x7fffffffffffffull);
        }
        std::uint64_t place = base;
        for (Bytes run; traf.box(kind, run);)
        {
            if (kind != name("trun"))
                continue;
            const std::uint32_t with = run.u32(), count = run.u32();
            if ((with & 1) != 0)
                place = base + static_cast<std::uint64_t>(static_cast<std::int64_t>(run.i32()));
            const bool first_other = (with & 4) != 0;
            const std::uint32_t first = first_other ? run.u32() : 0;
            for (std::uint32_t i = 0; i < count && !run.bad && r->to->samples.size() < kMostSamples; ++i)
            {
                Mp4::Sample s;
                const std::uint32_t lasts = (with & 0x100) != 0 ? run.u32() : duration;
                s.size = (with & 0x200) != 0 ? run.u32() : size;
                std::uint32_t f = (with & 0x400) != 0 ? run.u32() : flags;
                if (i == 0 && first_other)
                    f = first;
                s.key = (f & 0x10000) == 0;
                s.time = us(r->next + ((with & 0x800) != 0 ? run.i32() : 0), r->scale) + r->shift;
                s.at = place;
                if (run.bad)
                    break;
                place += s.size, r->next += lasts;
                r->to->samples.push_back(s);
            }
        }
    }
}

} // namespace

Mp4::Result Mp4::open(const Read &read, std::uint64_t have, bool whole)
{
    // The header is at the start or, more often from a recorder, at the end.
    std::vector<std::pair<std::uint64_t, std::uint64_t>> parts; // of a fragmented file
    std::vector<std::uint8_t> data;
    std::uint64_t at = 0;
    for (int n = 0; n < 200000; ++n)
    {
        std::uint8_t head[16] = {};
        if (at + 8 > have)
            break;
        const std::size_t here = static_cast<std::size_t>(std::min<std::uint64_t>(16, have - at));
        if (!read(at, head, here))
            return Result::bad;
        Bytes b(head, here);
        std::uint64_t size = b.get(4);
        const std::uint32_t kind = b.u32();
        if (size == 1)
            size = b.get(8);
        else if (size == 0)
            size = whole ? have - at : ~0ull;
        if (n == 0 && kind != name("ftyp") && kind != name("moov") && kind != name("mdat") && kind != name("wide") && kind != name("free") && kind != name("skip"))
            return Result::bad;
        if (b.bad)
            return whole ? Result::bad : Result::more;
        if (size < 8 || size > (1ull << 50) - at)
            return Result::bad;
        if ((kind == name("moov") || kind == name("moof")) && at + size > have)
            return whole || size > kMostHeader ? Result::bad : Result::more;
        if (kind == name("moov") && data.empty())
        {
            data.resize(static_cast<std::size_t>(size));
            if (!read(at, data.data(), data.size()))
                return Result::bad;
            if (Bytes(data.data(), data.size()).left() >= 8 && Bytes(data.data() + 8, data.size() - 8).find(name("mvex")).left() == 0)
                break;
            if (!whole) // its samples are described along the whole file
                return Result::more;
        }
        else if (kind == name("moof"))
            parts.emplace_back(at, size);
        at += size;
    }
    if (data.empty())
        return whole ? Result::bad : Result::more;

    *this = {};
    const Bytes moov(data.data() + 8, data.size() - 8);
    Bytes film = moov.find(name("mvhd"));
    const bool wide = film.u32() >> 24 == 1;
    film.skip(wide ? 16 : 8);
    const std::uint32_t scale = film.u32();
    length = us(static_cast<std::int64_t>(film.get(wide ? 8 : 4) & 0x7fffffffffffull), scale);

    std::vector<Reading> tracks;
    Bytes all = moov, trak;
    for (std::uint32_t kind = 0; all.box(kind, trak);)
    {
        if (kind != name("trak"))
            continue;
        Reading r;
        const Bytes mdia = trak.find(name("mdia")), stbl = mdia.find(name("minf")).find(name("stbl"));
        Bytes about = mdia.find(name("hdlr")), clock = mdia.find(name("mdhd")), place = trak.find(name("tkhd"));
        about.skip(8);
        const std::uint32_t what = about.u32();
        const bool picture = what == name("vide");
        Track &to = picture ? video : sound;
        const bool wide_clock = clock.u32() >> 24 == 1;
        clock.skip(wide_clock ? 16 : 8);
        r.scale = clock.u32();
        const bool wide_place = place.u32() >> 24 == 1;
        place.skip(wide_place ? 16 : 8);
        r.id = place.u32();
        if ((!picture && what != name("soun")) || !to.codec.empty() || r.scale == 0) // the first of each kind
            continue;
        describe(stbl.find(name("stsd")), picture, to);
        if (picture)
        {
            place.skip(wide_place ? 28 : 24);
            const std::int32_t a = place.i32(), b = place.i32();
            place.skip(4);
            const std::int32_t c = place.i32(), d = place.i32();
            to.turn = a == 0 && b > 0 && c < 0 ? 90 : a < 0 && d < 0 ? 180 : a == 0 && b < 0 && c > 0 ? 270 : 0;
        }
        // An edit list: what to leave out at the start (the decoder's first silence), or how long to wait.
        Bytes edits = trak.find(name("edts")).find(name("elst"));
        if (edits.left() >= 8)
        {
            const int w = edits.u32() >> 24 == 1 ? 8 : 4;
            for (std::uint32_t n = std::min(edits.u32(), 8u); n > 0 && edits.left() >= static_cast<std::size_t>(2 * w + 4); --n)
            {
                const std::uint64_t lasts = edits.get(w), raw = edits.get(w);
                const std::int64_t from = w == 8 ? static_cast<std::int64_t>(raw) : static_cast<std::int32_t>(raw);
                edits.skip(4);
                if (from >= 0)
                {
                    r.shift -= us(from & 0x7fffffffffffll, r.scale);
                    break;
                }
                r.shift += us(static_cast<std::int64_t>(lasts & 0x7fffffffffffull), scale);
            }
        }
        r.to = &to;
        if (!picture && to.codec != "mp4a" && to.codec != "Opus") // each wave of raw sound would be a sample
            continue;
        if (!samples(stbl, r))
            return Result::bad;
        Bytes more = moov.find(name("mvex")), trex;
        for (std::uint32_t k = 0; more.box(k, trex);)
            if (k == name("trex") && (trex.skip(4), trex.u32() == r.id))
            {
                trex.skip(4);
                r.duration = trex.u32(), r.size = trex.u32(), r.flags = trex.u32();
                break;
            }
        tracks.push_back(r);
    }
    std::vector<std::uint8_t> part;
    for (const auto &[start, size] : parts)
    {
        part.resize(static_cast<std::size_t>(size));
        if (!read(start, part.data(), part.size()))
            return Result::bad;
        fragment(Bytes(part.data() + 8, part.size() - 8), start, tracks);
    }
    for (const Track *t : {&video, &sound})
        for (const Sample &s : t->samples)
        {
            if (s.at > (1ull << 50))
                return Result::bad;
            length = std::max(length, s.time);
        }
    return video.samples.empty() && sound.samples.empty() ? Result::bad : Result::ready;
}

} // namespace ps4
