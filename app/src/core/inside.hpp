// SPDX-License-Identifier: GPL-3.0-or-later
// Dcord can live inside another app (ps4/ui/inside.hpp). Then leaving it means going back to that app.
#pragma once

namespace hui
{
inline void (*g_leave)() = nullptr;      // set: Circle on Home leaves at once, and there is no Quit
inline const char *g_leave_to = nullptr; // the name of the other app
inline int g_owner = -1;                 // whose the files we write become; the other app may run as root
} // namespace hui
