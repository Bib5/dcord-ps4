// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace ps4
{

// The same signatures as sceAudioInOpen, Input and Close; the requested format is ignored (see mic.cpp).
int mic_open(int user, int type, int index, unsigned grain, unsigned frequency, unsigned format);
int mic_input(int handle, void *out);
int mic_close(int handle);

} // namespace ps4
