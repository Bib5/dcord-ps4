// SPDX-License-Identifier: GPL-3.0-or-later
// An NV12 picture, as the decoder writes it: the brightness, then the colours at half size.
#pragma once

#include <cstdint>

namespace ps4
{

// y and uv are the top left corner of the visible part (even pixels).
struct Picture
{
    const std::uint8_t *y = nullptr, *uv = nullptr;
    int pitch = 0;
    int width = 0, height = 0;
    std::int64_t time = -1; // as given with its data, when the decoder says it
};

} // namespace ps4
