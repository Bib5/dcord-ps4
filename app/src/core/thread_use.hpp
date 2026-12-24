// ps5-homebrew-ui - What each kind of thread takes of the processor, for the log.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <time.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace hui
{

// This thread's processor time, in us.
inline std::int64_t thread_cpu_us()
{
#ifdef __ORBIS__
    constexpr auto kClock = static_cast<clockid_t>(14); // the headers have the Linux value
#else
    constexpr auto kClock = CLOCK_THREAD_CPUTIME_ID;
#endif
    timespec t{};
    clock_gettime(kClock, &t);
    return static_cast<std::int64_t>(t.tv_sec) * 1000000 + t.tv_nsec / 1000;
}

// One on each thread's stack; note() now and then. Threads with the same name are added together.
class ThreadUse
{
  public:
    explicit ThreadUse(const char *name)
    {
        for (Slot &s : slots)
        {
            const char *none = nullptr;
            if (s.name.compare_exchange_strong(none, name) || std::strcmp(s.name.load(), name) == 0)
            {
                slot_ = &s;
                break;
            }
        }
    }
    void note()
    {
        if (slot_ == nullptr)
            return;
        const std::int64_t now = thread_cpu_us();
        slot_->us.fetch_add(now - before_, std::memory_order_relaxed);
        before_ = now;
    }
    // "draw 4.1, sound 0.3, ..." in percent of a core over the last `us` microseconds; the rest of total is the
    // console's own threads and what was not noted.
    static std::string said(double total, std::int64_t us)
    {
        std::string out;
        char part[64];
        for (Slot &s : slots)
            if (const char *name = s.name.load(); name != nullptr)
            {
                const double percent = 100.0 * static_cast<double>(s.us.exchange(0)) / static_cast<double>(us);
                total -= percent;
                std::snprintf(part, sizeof part, "%s %.2f, ", name, percent);
                out += part;
            }
        std::snprintf(part, sizeof part, "others %.2f", total);
        return out + part;
    }

  private:
    struct Slot
    {
        std::atomic<const char *> name; // static: zero from the start
        std::atomic<std::int64_t> us;
    };
    static inline Slot slots[14];
    Slot *slot_ = nullptr;
    std::int64_t before_ = thread_cpu_us();
};

} // namespace hui
