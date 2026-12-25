// SPDX-License-Identifier: AGPL-3.0-or-later
// Only in the test package, towards sharing the screen: what reading a picture of the graphics chip costs,
// and where libSceVideoOut keeps the addresses of an app's pictures, for the plugin in the game.
#pragma once
#include <cstdint>

namespace ps4
{
// pictures: the two of 1920 x 1080 that this app has on `handle`. Writes what it finds to `log` and, for the
// plugin (ps4/prx/shot.h, shot_place), to `place`. `once`: a file that says the unknown function was tried.
void screen_lab(int handle, std::uint32_t *const pictures[2], const char *log, const char *place, const char *once);
} // namespace ps4
