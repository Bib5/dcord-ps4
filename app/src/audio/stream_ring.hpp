// ps5-homebrew-ui - Lock-free ring of stereo float frames (one producer, one consumer).
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <vector>

namespace hui::audio
{

// The game thread writes decoded music; the audio thread reads it. Neither
// side blocks: a short read means the producer fell behind (silence fills in).
class StreamRing
{
  public:
    explicit StreamRing(std::size_t frames = 1u << 16) : samples_(frames * 2), capacity_(frames)
    {
    }

    std::size_t capacity() const
    {
        return capacity_;
    }
    // Frames buffered and not yet read.
    std::size_t available() const
    {
        return head_.load(std::memory_order_acquire) - tail_.load(std::memory_order_acquire);
    }
    std::size_t space() const
    {
        return capacity_ - available();
    }

    // Producer: copies up to frames stereo frames; returns how many fit.
    std::size_t write(const float *stereo, std::size_t frames)
    {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        const std::size_t count = std::min(frames, capacity_ - (head - tail));
        const std::size_t at = head % capacity_, first = std::min(count, capacity_ - at); // up to its end, then from its start
        std::copy_n(stereo, first * 2, samples_.data() + at * 2);
        std::copy_n(stereo + first * 2, (count - first) * 2, samples_.data());
        head_.store(head + count, std::memory_order_release);
        return count;
    }

    // Consumer: copies up to frames stereo frames; returns how many were there.
    std::size_t read(float *stereo, std::size_t frames)
    {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        const std::size_t floor = discard_before_.load(std::memory_order_acquire);
        const std::size_t head = head_.load(std::memory_order_acquire);
        const std::size_t start = std::max(tail, floor);
        const std::size_t count = std::min(frames, head - start);
        const std::size_t at = start % capacity_, first = std::min(count, capacity_ - at);
        std::copy_n(samples_.data() + at * 2, first * 2, stereo);
        std::copy_n(samples_.data(), (count - first) * 2, stereo + first * 2);
        tail_.store(start + count, std::memory_order_release);
        return count;
    }

    // Producer requests a discard without writing the consumer's tail. New samples
    // after this boundary remain readable; only the consumer reclaims capacity.
    void discard_buffered()
    {
        discard_before_.store(head_.load(std::memory_order_relaxed), std::memory_order_release);
    }

    // Consumer side only: drops everything buffered.
    void drain()
    {
        tail_.store(head_.load(std::memory_order_acquire), std::memory_order_release);
    }

    // Consumer side only: drops the oldest frames so that at most frames remain.
    void keep_latest(std::size_t frames)
    {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        const std::size_t head = head_.load(std::memory_order_acquire);
        if (head - tail > frames)
            tail_.store(head - frames, std::memory_order_release);
    }

  private:
    std::vector<float> samples_;
    std::size_t capacity_;
    std::atomic<std::size_t> head_{0}; // frames written, ever
    std::atomic<std::size_t> discard_before_{0};
    std::atomic<std::size_t> tail_{0}; // frames read, ever
};

} // namespace hui::audio
