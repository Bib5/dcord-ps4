// ps5-discord - Wakes a thread at once; otherwise it looks again after a while.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <pthread.h>

#include <algorithm>
#include <cstdint>
#include <ctime>

namespace hui
{

class Signal
{
  public:
    void set()
    {
        pthread_mutex_lock(&lock_);
        set_ = true;
        pthread_cond_broadcast(&cond_);
        pthread_mutex_unlock(&lock_);
    }
    void wait(std::int64_t ms)
    {
        timespec until{};
        clock_gettime(CLOCK_REALTIME, &until);
        const std::int64_t ns = until.tv_nsec + std::max<std::int64_t>(ms, 0) * 1000000;
        until.tv_sec += static_cast<decltype(until.tv_sec)>(ns / 1000000000);
        until.tv_nsec = static_cast<decltype(until.tv_nsec)>(ns % 1000000000);
        pthread_mutex_lock(&lock_);
        if (!set_ && ms > 0)
            pthread_cond_timedwait(&cond_, &lock_, &until); // woken early for nothing: the worker just looks
        set_ = false;
        pthread_mutex_unlock(&lock_);
    }

  private:
    pthread_mutex_t lock_ = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t cond_ = PTHREAD_COND_INITIALIZER;
    bool set_ = false;
};

} // namespace hui
