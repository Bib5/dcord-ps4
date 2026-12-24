// ps5-homebrew-ui - Real-time stereo mixer (48 kHz, S16 output).
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "audio/mixer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace hui::audio
{

namespace
{

constexpr double kTwoPi = 6.283185307179586;
// Per-sample smoothing toward target gains (about 5 ms), avoiding zipper noise.
constexpr float kGainSmoothing = 0.004f;

void pan_gains(float pan, float *left, float *right)
{
    const float clamped = std::clamp(pan, -1.0f, 1.0f);
    const float angle = (clamped + 1.0f) * 0.25f * 3.14159265f;
    *left = std::cos(angle) * 1.41421356f;
    *right = std::sin(angle) * 1.41421356f;
}

} // namespace

Mixer::Mixer()
{
    bus_gain_.fill(1.0f);
    bus_target_.fill(1.0f);
}

bool Mixer::post(const Command &command)
{
    const std::size_t head = head_.load(std::memory_order_relaxed);
    const std::size_t next = (head + 1) % kQueue;
    if (next == tail_.load(std::memory_order_acquire))
    {
        dropped_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    queue_[head] = command;
    head_.store(next, std::memory_order_release);
    return true;
}

bool Mixer::play_clip(const Clip *clip, const PlayParams &params)
{
    if (clip == nullptr || clip->samples == nullptr || clip->frames == 0)
        return false;
    Command command;
    command.type = CommandType::clip;
    command.clip = clip;
    command.params = params;
    return post(command);
}

bool Mixer::play_tone(const Tone &tone, const PlayParams &params)
{
    Command command;
    command.type = CommandType::tone;
    command.tone = tone;
    command.params = params;
    return post(command);
}

bool Mixer::set_bus_gain(Bus bus, float gain)
{
    Command command;
    command.type = CommandType::bus_gain;
    command.params.bus = bus;
    command.value = gain;
    return post(command);
}

bool Mixer::set_master_gain(float gain)
{
    Command command;
    command.type = CommandType::master_gain;
    command.value = gain;
    return post(command);
}

bool Mixer::set_stream_gain(std::size_t slot, float gain, float seconds)
{
    if (slot >= kStreams)
        return false;
    Command command;
    command.type = CommandType::stream_gain;
    command.slot = slot;
    command.value = gain;
    command.seconds = seconds;
    return post(command);
}

bool Mixer::swap_stream(std::size_t slot, StreamRing *ring)
{
    if (slot >= kStreams)
        return false;
    Command command;
    command.type = CommandType::stream_swap;
    command.slot = slot;
    command.ring = ring;
    return post(command);
}

bool Mixer::stop_all()
{
    Command command;
    command.type = CommandType::stop_all;
    return post(command);
}

Mixer::Voice &Mixer::allocate_voice()
{
    Voice *oldest = &voices_[0];
    for (Voice &voice : voices_)
    {
        if (!voice.active)
            return voice;
        if (voice.age < oldest->age)
            oldest = &voice;
    }
    return *oldest; // steal the oldest voice
}

void Mixer::apply(const Command &command)
{
    switch (command.type)
    {
    case CommandType::clip:
    case CommandType::tone:
    {
        Voice &voice = allocate_voice();
        voice = Voice{};
        voice.active = true;
        voice.is_tone = command.type == CommandType::tone;
        voice.clip = command.clip;
        voice.tone = command.tone;
        voice.params = command.params;
        voice.age = ++voice_clock_;
        pan_gains(command.params.pan, &voice.left, &voice.right);
        break;
    }
    case CommandType::bus_gain:
        bus_target_[static_cast<std::size_t>(command.params.bus)] =
            std::clamp(command.value, 0.0f, 1.0f);
        break;
    case CommandType::master_gain:
        master_target_ = std::clamp(command.value, 0.0f, 1.0f);
        break;
    case CommandType::stop_all:
        for (Voice &voice : voices_)
            voice.active = false;
        break;
    case CommandType::stream_swap:
        streams_[command.slot] = command.ring;
        break;
    case CommandType::stream_gain:
    {
        const float target = std::clamp(command.value, 0.0f, 1.0f);
        stream_target_[command.slot] = target;
        const float distance = std::fabs(target - stream_gain_[command.slot]);
        stream_step_[command.slot] =
            command.seconds > 0.0f ? distance / (command.seconds * kSampleRate) : distance;
        break;
    }
    }
}

float Mixer::tone_sample(Voice &voice)
{
    const Tone &tone = voice.tone;
    const double t = voice.position;
    if (t >= tone.seconds)
    {
        voice.active = false;
        return 0.0f;
    }
    const double progress = t / std::max(1e-6f, tone.seconds);
    const double hz =
        (tone.start_hz + (tone.end_hz - tone.start_hz) * progress) * voice.params.pitch;
    voice.phase += hz / kSampleRate;
    voice.phase -= std::floor(voice.phase);
    const double p = voice.phase;
    double value = 0.0;
    switch (tone.wave)
    {
    case Wave::sine:
        value = std::sin(kTwoPi * p);
        break;
    case Wave::triangle:
        value = 4.0 * std::fabs(p - 0.5) - 1.0;
        break;
    case Wave::soft_square:
        value = std::tanh(3.0 * std::sin(kTwoPi * p)) * 0.8;
        break;
    }
    double envelope = 1.0;
    if (tone.attack > 0.0f && t < tone.attack)
        envelope = t / tone.attack;
    const double remaining = tone.seconds - t;
    if (tone.release > 0.0f && remaining < tone.release)
        envelope = std::min(envelope, remaining / tone.release);
    voice.position += 1.0 / kSampleRate;
    return static_cast<float>(value * envelope);
}

float Mixer::limit(float sample)
{
    const float magnitude = std::fabs(sample);
    if (magnitude <= kKnee)
        return sample;
    const float range = kCeiling - kKnee;
    const float shaped = kKnee + range * std::tanh((magnitude - kKnee) / range);
    return sample < 0.0f ? -shaped : shaped;
}

bool Mixer::render(std::int16_t *out, int frames)
{
    // Drain commands posted since the last grain.
    std::size_t tail = tail_.load(std::memory_order_relaxed);
    const std::size_t head = head_.load(std::memory_order_acquire);
    while (tail != head)
    {
        apply(queue_[tail]);
        tail = (tail + 1) % kQueue;
    }
    tail_.store(tail, std::memory_order_release);

    int active = 0;
    for (const Voice &voice : voices_)
        active += voice.active ? 1 : 0;
    bool heard = active > 0 || voice_primed_ || (voice_ != nullptr && voice_->available() >= kVoicePrime);
    for (const StreamRing *stream : streams_)
        heard = heard || (stream != nullptr && stream->available() > 0);
    if (!heard) // most of the time
    {
        bus_gain_ = bus_target_;
        master_gain_ = master_target_;
        stream_gain_ = stream_target_;
        std::fill(out, out + static_cast<std::ptrdiff_t>(frames) * 2, std::int16_t{0});
        active_.store(0, std::memory_order_relaxed);
        return false;
    }

    // Long requests (host tests) are mixed in stream-buffer-sized chunks.
    while (frames > static_cast<int>(kMaxGrain))
    {
        render_chunk(out, static_cast<int>(kMaxGrain));
        out += kMaxGrain * 2;
        frames -= static_cast<int>(kMaxGrain);
    }
    render_chunk(out, frames);

    active = 0;
    for (const Voice &voice : voices_)
        active += voice.active ? 1 : 0;
    active_.store(active, std::memory_order_relaxed);
    return true;
}

// Fills voice_buffer_ with frames of voice playback (silence while priming).
void Mixer::pull_voice(int frames)
{
    const std::size_t count = static_cast<std::size_t>(frames) * 2;
    std::fill(voice_buffer_.begin(), voice_buffer_.begin() + static_cast<std::ptrdiff_t>(count), 0.0f);
    if (voice_ == nullptr)
        return;
    if (voice_->available() > kVoiceMax)
        voice_->keep_latest(kVoiceKeep); // the link fell behind: the oldest audio goes
    if (!voice_primed_)
    {
        if (voice_->available() < kVoicePrime)
            return;
        voice_primed_ = true;
    }
    const std::size_t got = voice_->read(voice_buffer_.data(), static_cast<std::size_t>(frames));
    if (got < static_cast<std::size_t>(frames))
    {
        voice_primed_ = false; // run dry: silence until the buffer is back to 60 ms
        voice_underruns_.fetch_add(1, std::memory_order_relaxed);
        std::fill(voice_buffer_.begin() + static_cast<std::ptrdiff_t>(got * 2),
                  voice_buffer_.begin() + static_cast<std::ptrdiff_t>(count), 0.0f);
    }
}

void Mixer::render_chunk(std::int16_t *out, int frames)
{
    // Pull this grain from each music stream; a short read plays silence.
    std::array<bool, kStreams> silent{};
    for (std::size_t s = 0; s < kStreams; ++s)
    {
        auto &buffer = stream_buffer_[s];
        silent[s] = streams_[s] == nullptr || streams_[s]->available() == 0;
        std::size_t got = 0;
        if (streams_[s] != nullptr)
            got = streams_[s]->read(buffer.data(), static_cast<std::size_t>(frames));
        if (got < static_cast<std::size_t>(frames))
        {
            std::fill(buffer.begin() + static_cast<std::ptrdiff_t>(got * 2),
                      buffer.begin() + frames * 2, 0.0f);
            if (streams_[s] != nullptr && stream_gain_[s] > 0.0f)
                underruns_.fetch_add(1, std::memory_order_relaxed);
        }
    }

    pull_voice(frames);

    const std::size_t count = static_cast<std::size_t>(frames) * 2;
    std::copy_n(voice_buffer_.begin(), count, mix_.begin());

    // Gains move only for a few milliseconds after a change: sample by sample then, in whole
    // blocks the rest of the time.
    const auto settle = [](float &gain, float target)
    {
        if (std::fabs(gain - target) < 1e-4f)
            gain = target;
        return gain == target;
    };
    bool steady = settle(master_gain_, master_target_);
    for (std::size_t bus = 0; bus < bus_gain_.size(); ++bus)
        steady = settle(bus_gain_[bus], bus_target_[bus]) && steady;
    for (std::size_t s = 0; s < kStreams; ++s)
        steady = steady && stream_gain_[s] == stream_target_[s];

    const auto next_sample = [](Voice &voice, float &l, float &r)
    {
        if (voice.is_tone)
        {
            l = r = tone_sample(voice);
            return true;
        }
        const std::size_t index = static_cast<std::size_t>(voice.position);
        if (index + 1 >= voice.clip->frames)
            return voice.active = false;
        const float fraction = static_cast<float>(voice.position - static_cast<double>(index));
        const int channels = voice.clip->channels, right = channels - 1;
        const std::int16_t *a = voice.clip->samples + index * static_cast<std::size_t>(channels);
        const std::int16_t *b = a + channels;
        constexpr float kUnit = 1.0f / 32768.0f;
        l = (static_cast<float>(a[0]) + static_cast<float>(b[0] - a[0]) * fraction) * kUnit;
        r = (static_cast<float>(a[right]) + static_cast<float>(b[right] - a[right]) * fraction) * kUnit;
        voice.position += voice.params.pitch;
        return true;
    };

    // The same for a whole block of a clip, with its place in whole numbers: 32 bits of it are between two samples.
    const auto add_clip = [&](Voice &voice, float left, float right)
    {
        constexpr double kOne = 4294967296.0;
        const Clip &clip = *voice.clip;
        const auto step = static_cast<std::uint64_t>(static_cast<double>(voice.params.pitch) * kOne);
        auto at = static_cast<std::uint64_t>(voice.position * kOne);
        const std::uint64_t end = static_cast<std::uint64_t>(clip.frames - 1) << 32;
        const std::size_t n = at >= end || step == 0 ? 0 : static_cast<std::size_t>(std::min<std::uint64_t>((end - at + step - 1) / step, count / 2));
        const std::size_t channels = static_cast<std::size_t>(clip.channels);
        left /= 32768.0f, right /= 32768.0f;
        for (std::size_t i = 0; i < n; ++i, at += step)
        {
            const std::int16_t *const a = clip.samples + (at >> 32) * channels, *const b = a + channels;
            const float between = static_cast<float>(static_cast<std::uint32_t>(at)) * static_cast<float>(1.0 / kOne);
            const float l = static_cast<float>(a[0]) + static_cast<float>(b[0] - a[0]) * between;
            const float r = channels == 1 ? l : static_cast<float>(a[1]) + static_cast<float>(b[1] - a[1]) * between;
            mix_[2 * i] += l * left;
            mix_[2 * i + 1] += r * right;
        }
        voice.position = static_cast<double>(at) / kOne;
        voice.active = n == count / 2;
    };

    if (steady)
    {
        for (Voice &voice : voices_)
        {
            const float gain = voice.params.gain * bus_gain_[static_cast<std::size_t>(voice.params.bus)];
            if (voice.active && !voice.is_tone && voice.clip->frames > 0)
            {
                add_clip(voice, gain * voice.left, gain * voice.right);
                continue;
            }
            float l = 0.0f, r = 0.0f;
            for (std::size_t i = 0; voice.active && i < count && next_sample(voice, l, r); i += 2)
            {
                mix_[i] += l * gain * voice.left;
                mix_[i + 1] += r * gain * voice.right;
            }
        }
        for (std::size_t s = 0; s < kStreams; ++s)
            if (const float gain = stream_gain_[s] * bus_gain_[static_cast<std::size_t>(Bus::music)]; gain > 0.0f && !silent[s])
                for (std::size_t i = 0; i < count; ++i)
                    mix_[i] += stream_buffer_[s][i] * gain;
        using eight = float __attribute__((ext_vector_type(8)));
        static_assert(kMaxGrain * 2 % 8 == 0);
        eight highest = 0.0f;
        for (std::size_t i = 0; i < count; i += 8) // past the end only within mix_
        {
            eight v;
            std::memcpy(&v, &mix_[i], sizeof v);
            v *= master_gain_;
            highest = __builtin_elementwise_max(highest, i + 8 <= count ? __builtin_elementwise_abs(v) : eight(0.0f));
            std::memcpy(&mix_[i], &v, sizeof v);
        }
        float peak = __builtin_reduce_max(highest);
        for (std::size_t i = count / 8 * 8; i < count; ++i)
            peak = std::fmax(peak, std::fabs(mix_[i]));
        if (peak > kKnee)
            for (std::size_t i = 0; i < count; ++i)
                mix_[i] = limit(mix_[i]);
        for (std::size_t i = 0; i < count; ++i)
            out[i] = static_cast<std::int16_t>(__builtin_elementwise_rint(mix_[i] * 32767.0f));
        return;
    }

    for (int frame = 0; frame < frames; ++frame)
    {
        for (std::size_t bus = 0; bus < bus_gain_.size(); ++bus)
            bus_gain_[bus] += (bus_target_[bus] - bus_gain_[bus]) * kGainSmoothing;
        master_gain_ += (master_target_ - master_gain_) * kGainSmoothing;

        float left = mix_[static_cast<std::size_t>(frame) * 2];
        float right = mix_[static_cast<std::size_t>(frame) * 2 + 1];
        for (Voice &voice : voices_)
        {
            float l = 0.0f, r = 0.0f;
            if (!voice.active || !next_sample(voice, l, r))
                continue;
            const float gain =
                voice.params.gain * bus_gain_[static_cast<std::size_t>(voice.params.bus)];
            left += l * gain * voice.left;
            right += r * gain * voice.right;
        }
        const float music = bus_gain_[static_cast<std::size_t>(Bus::music)];
        for (std::size_t s = 0; s < kStreams; ++s)
        {
            float &gain = stream_gain_[s];
            const float target = stream_target_[s];
            if (gain != target)
                gain = gain < target ? std::min(target, gain + stream_step_[s])
                                     : std::max(target, gain - stream_step_[s]);
            if (gain <= 0.0f)
                continue;
            left += stream_buffer_[s][static_cast<std::size_t>(frame) * 2] * gain * music;
            right += stream_buffer_[s][static_cast<std::size_t>(frame) * 2 + 1] * gain * music;
        }
        left = limit(left * master_gain_);
        right = limit(right * master_gain_);
        out[frame * 2] = static_cast<std::int16_t>(std::lrint(left * 32767.0f));
        out[frame * 2 + 1] = static_cast<std::int16_t>(std::lrint(right * 32767.0f));
    }
}

} // namespace hui::audio
