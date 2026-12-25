// SPDX-License-Identifier: GPL-3.0-or-later
// Dcord can live inside another app (ps4/ui/inside.hpp). Then leaving it means going back to that app.
#pragma once

#include <mutex>
#include <unistd.h>

namespace hui
{
inline void (*g_leave)() = nullptr;      // set: Circle on Home leaves at once, and there is no Quit
inline const char *g_leave_to = nullptr; // the name of the other app

// The other app may run as root, and on the PS4 not even root can open the account's folder: only the user
// that apps run as can (g_owner). While one of these is alive the whole process is that user, so what is
// opened can be opened, and what is made belongs to it. For a moment only: the other app goes on meanwhile.
inline int g_owner = -1, g_owner_error = 0;
class AsOwner
{
  public:
    AsOwner()
    {
        if (g_owner < 0)
            return;
        lock().lock();
        if (depth()++ == 0 && seteuid(static_cast<uid_t>(g_owner)) != 0)
            g_owner_error = 1;
    }
    ~AsOwner()
    {
        if (g_owner < 0)
            return;
        if (--depth() == 0 && seteuid(0) != 0)
            g_owner_error = 2;
        lock().unlock();
    }
    AsOwner(const AsOwner &) = delete;
    AsOwner &operator=(const AsOwner &) = delete;

  private:
    static std::recursive_mutex &lock()
    {
        static std::recursive_mutex one;
        return one;
    }
    static int &depth()
    {
        static int n = 0;
        return n;
    }
};
} // namespace hui
