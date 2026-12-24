// SPDX-License-Identifier: GPL-3.0-or-later
// The app's microphone filter, for the background program (ingame.c).
#include "../ui/upsample.hpp"

extern "C" void mic_upsample(const std::int16_t *in, std::size_t n, std::int16_t *out)
{
    static ps4::Upsample3 up;
    up.process(in, n, out);
}
