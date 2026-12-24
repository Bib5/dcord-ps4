// SPDX-License-Identifier: AGPL-3.0-or-later
// 1 once the background program ends for good, to make room for a newer one: every loop that would
// go on for ever looks here. Weak: one variable, whoever includes it.
#pragma once
__attribute__((weak)) _Atomic int core_leaving;
