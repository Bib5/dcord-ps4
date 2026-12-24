// SPDX-License-Identifier: GPL-3.0-or-later
#include "ogg_opus.hpp"

#include <opus.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace ps4
{

namespace
{

constexpr int kRate = 48000, kFrame = 960; // 20 ms
constexpr std::size_t kPacketsPerPage = 50;
constexpr std::size_t kMaxPoints = 256;

std::uint32_t crc(const std::string &data)
{
    static const auto table = []
    {
        std::vector<std::uint32_t> t(256);
        for (std::uint32_t i = 0; i < 256; ++i)
        {
            std::uint32_t r = i << 24;
            for (int k = 0; k < 8; ++k)
                r = (r & 0x80000000u) != 0 ? (r << 1) ^ 0x04c11db7u : r << 1;
            t[i] = r;
        }
        return t;
    }();
    std::uint32_t r = 0;
    for (const unsigned char c : data)
        r = (r << 8) ^ table[((r >> 24) ^ c) & 255u];
    return r;
}

void put(std::string &out, std::uint64_t value, int bytes)
{
    for (int i = 0; i < bytes; ++i)
        out += static_cast<char>(value >> (8 * i) & 255u);
}

std::uint64_t get(const std::string &in, std::size_t at, int bytes)
{
    std::uint64_t value = 0;
    for (int i = 0; i < bytes; ++i)
        value |= static_cast<std::uint64_t>(static_cast<unsigned char>(in[at + static_cast<std::size_t>(i)])) << (8 * i);
    return value;
}

} // namespace

OggOpusWriter::OggOpusWriter()
{
    int error = 0;
    encoder_ = opus_encoder_create(kRate, 1, OPUS_APPLICATION_VOIP, &error);
    if (error != OPUS_OK)
    {
        encoder_ = nullptr;
        return;
    }
    opus_encoder_ctl(encoder_, OPUS_SET_BITRATE(32000));
    opus_encoder_ctl(encoder_, OPUS_SET_COMPLEXITY(5));
    opus_encoder_ctl(encoder_, OPUS_GET_LOOKAHEAD(&skip_));
    serial_ = static_cast<std::uint32_t>(std::rand());
    const auto packet = [this](const std::string &data) // each header on its own page
    {
        body_ = data;
        lacing_.assign(1, static_cast<std::uint8_t>(data.size()));
        page(false);
    };
    std::string head = "OpusHead";
    put(head, 1, 1), put(head, 1, 1), put(head, static_cast<std::uint64_t>(skip_), 2), put(head, kRate, 4), put(head, 0, 2), put(head, 0, 1);
    packet(head);
    std::string tags = "OpusTags";
    put(tags, 5, 4), tags += "Dcord", put(tags, 0, 4);
    packet(tags);
}

OggOpusWriter::~OggOpusWriter()
{
    if (encoder_ != nullptr)
        opus_encoder_destroy(encoder_);
}

// The header pages have position 0; the last one says where the sound ends, without padding.
void OggOpusWriter::page(bool last)
{
    const std::uint64_t at = coded_ == 0 ? 0 : last ? std::min(coded_, samples_ + static_cast<std::uint64_t>(skip_)) : coded_;
    std::string p = "OggS";
    put(p, 0, 1), put(p, next_flags_ | (last ? 4u : 0u), 1), put(p, at, 8), put(p, serial_, 4), put(p, sequence_++, 4), put(p, 0, 4);
    put(p, lacing_.size(), 1);
    p.append(reinterpret_cast<const char *>(lacing_.data()), lacing_.size());
    p += body_;
    const std::uint32_t sum = crc(p);
    for (int i = 0; i < 4; ++i)
        p[22 + static_cast<std::size_t>(i)] = static_cast<char>(sum >> (8 * i) & 255u);
    out_ += p;
    next_flags_ = 0;
    lacing_.clear();
    body_.clear();
}

void OggOpusWriter::frame()
{
    unsigned char packet[1275];
    const int n = opus_encode(encoder_, pending_.data(), kFrame, packet, sizeof packet);
    pending_.erase(pending_.begin(), pending_.begin() + kFrame);
    coded_ += kFrame;
    if (n <= 0)
        return;
    body_.append(reinterpret_cast<const char *>(packet), static_cast<std::size_t>(n));
    for (int left = n; left >= 0; left -= 255) // a packet of 255*k ends with a zero
        lacing_.push_back(static_cast<std::uint8_t>(std::min(left, 255)));
}

void OggOpusWriter::add(const std::int16_t *mono, std::size_t n)
{
    if (encoder_ == nullptr || finished_)
        return;
    for (std::size_t i = 0; i < n; ++i)
    {
        const std::size_t point = static_cast<std::size_t>(samples_ + i) / (kRate / 10);
        if (point >= peaks_.size())
            peaks_.push_back(0);
        peaks_[point] = std::max(peaks_[point], std::abs(static_cast<int>(mono[i])));
    }
    samples_ += n;
    pending_.insert(pending_.end(), mono, mono + n);
    while (pending_.size() >= kFrame)
    {
        if (lacing_.size() >= kPacketsPerPage)
            page(false);
        frame();
    }
}

const std::string &OggOpusWriter::finish()
{
    if (encoder_ == nullptr || finished_)
        return out_;
    finished_ = true;
    // The encoder is late by skip_: the last samples come out only after that many more.
    while (coded_ < samples_ + static_cast<std::uint64_t>(skip_))
    {
        if (lacing_.size() >= kPacketsPerPage)
            page(false);
        if (pending_.size() < kFrame)
            pending_.resize(kFrame, 0);
        frame();
    }
    page(true);
    return out_;
}

std::vector<std::uint8_t> OggOpusWriter::waveform() const
{
    const std::size_t points = std::min(peaks_.size(), kMaxPoints);
    std::vector<std::uint8_t> out(points);
    int loudest = 1500; // silence stays small
    for (const int p : peaks_)
        loudest = std::max(loudest, p);
    for (std::size_t i = 0; i < points; ++i)
    {
        int top = 0;
        for (std::size_t k = i * peaks_.size() / points; k < (i + 1) * peaks_.size() / points; ++k)
            top = std::max(top, peaks_[k]);
        out[i] = static_cast<std::uint8_t>(top * 255 / loudest);
    }
    return out;
}

OggOpusReader::~OggOpusReader()
{
    if (decoder_ != nullptr)
        opus_decoder_destroy(decoder_);
}

// It comes from other users: every length is checked.
bool OggOpusReader::open(std::string data)
{
    std::string packet;
    std::uint64_t end = 0;
    for (std::size_t at = 0; at + 27 <= data.size() && data.compare(at, 4, "OggS") == 0;)
    {
        const std::size_t segments = static_cast<unsigned char>(data[at + 26]);
        std::size_t body = at + 27 + segments;
        if (body > data.size())
            break;
        const std::uint64_t position = get(data, at + 6, 8);
        if (position != ~0ull)
            end = std::max(end, position);
        for (std::size_t i = 0; i < segments; ++i)
        {
            const std::size_t n = static_cast<unsigned char>(data[at + 27 + i]);
            if (body + n > data.size())
                return false;
            packet.append(data, body, n);
            body += n;
            if (n < 255)
                packets_.push_back(std::move(packet)), packet.clear();
        }
        at = body;
    }
    if (packets_.size() < 3 || packets_[0].size() < 19 || packets_[0].compare(0, 8, "OpusHead") != 0)
        return false;
    skip_ = static_cast<int>(get(packets_[0], 10, 2));
    total_ = end > static_cast<std::uint64_t>(skip_) ? end - static_cast<std::uint64_t>(skip_) : 0;
    next_ = 2;
    int error = 0;
    decoder_ = opus_decoder_create(kRate, 2, &error);
    return error == OPUS_OK && total_ > 0 && total_ < 48000ull * 3600 * 4;
}

bool OggOpusReader::read(std::vector<float> &stereo)
{
    stereo.clear();
    std::int16_t pcm[5760 * 2]; // the longest Opus packet: 120 ms
    while (stereo.empty() && next_ < packets_.size() && position_ < total_)
    {
        const std::string &p = packets_[next_++];
        const int n = opus_decode(decoder_, reinterpret_cast<const unsigned char *>(p.data()), static_cast<opus_int32>(p.size()), pcm, 5760, 0);
        if (n <= 0)
            continue;
        const int from = std::min(skip_, n);
        skip_ -= from;
        const int to = static_cast<int>(std::min<std::uint64_t>(static_cast<std::uint64_t>(n - from), total_ - position_)) + from;
        for (int i = from * 2; i < to * 2; ++i)
            stereo.push_back(static_cast<float>(pcm[i]) / 32768.0f);
        position_ += static_cast<std::uint64_t>(to - from);
    }
    return !stereo.empty();
}

} // namespace ps4
