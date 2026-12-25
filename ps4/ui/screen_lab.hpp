// SPDX-License-Identifier: AGPL-3.0-or-later
// Only in the test package, towards sharing the screen: where libSceVideoOut keeps the addresses of an app's
// pictures, for the plugin in the game, and what it costs to read one, with and without the graphics chip.
#pragma once
#include <cstdint>

namespace ps4
{
// pictures: the two of 1920 x 1080 that this app has on `handle`. Writes what it finds to `log` and, for the
// plugin (ps4/prx/shot.h, shot_place), to `place`.
void screen_lab(int handle, std::uint32_t *const pictures[2], const char *log, const char *place);
} // namespace ps4
