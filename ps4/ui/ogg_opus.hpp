// SPDX-License-Identifier: GPL-3.0-or-later
// Discord's voice messages: mono Opus, 48 kHz, 32 kbps, in Ogg (RFC 7845).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct OpusEncoder;
struct OpusDecoder;

namespace ps4
{

class OggOpusWriter
{
  public:
    OggOpusWriter();
    ~OggOpusWriter();
    OggOpusWriter(const OggOpusWriter &) = delete;
    OggOpusWriter &operator=(const OggOpusWriter &) = delete;
    bool ok() const { return encoder_ != nullptr; }
    void add(const std::int16_t *mono, std::size_t n);
    // Closes the file; nothing can be added after this.
    const std::string &finish();
    double seconds() const { return static_cast<double>(samples_) / 48000.0; }
    // One point every 100 ms, at most 256, with the loudest at 255.
    std::vector<std::uint8_t> waveform() const;

  private:
    void frame();
    void page(bool last);

    OpusEncoder *encoder_ = nullptr;
    int skip_ = 0; // the samples by which the encoder is late
    std::string out_, body_;
    std::vector<std::uint8_t> lacing_;
    std::vector<std::int16_t> pending_;
    std::vector<int> peaks_;
    std::uint64_t samples_ = 0, coded_ = 0;
    std::uint32_t serial_ = 0, sequence_ = 0;
    std::uint8_t next_flags_ = 2; // the first page
    bool finished_ = false;
};

class OggOpusReader
{
  public:
    OggOpusReader() = default;
    ~OggOpusReader();
    OggOpusReader(const OggOpusReader &) = delete;
    OggOpusReader &operator=(const OggOpusReader &) = delete;
    bool open(std::string data); // false: not Ogg Opus
    double seconds() const { return static_cast<double>(total_) / 48000.0; }
    // The next stereo pairs, -1..1; empty at the end.
    bool read(std::vector<float> &stereo);
    std::uint64_t position() const { return position_; } // pairs given so far
    std::uint64_t total() const { return total_; }

  private:
    std::vector<std::string> packets_;
    std::size_t next_ = 0;
    OpusDecoder *decoder_ = nullptr;
    std::uint64_t total_ = 0, position_ = 0;
    int skip_ = 0;
};

} // namespace ps4
