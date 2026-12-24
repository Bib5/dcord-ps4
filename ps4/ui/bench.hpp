// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>

namespace ps4
{

// Draws all of dcord's screens with the sample account, without showing them, and writes into the file
// result how long it took. 0 on success.
int bench(const std::string &assets, const std::string &data_root, const char *result);

} // namespace ps4
