// SPDX-License-Identifier: AGPL-3.0-or-later
// The second app (make pkg TEST=1) installs beside the first one and shares its account, its settings and
// its background program. Only the files it writes for itself carry DCORD_TAG, so neither overwrites the
// other's. Nothing else in the code should ask whether it is the test one.
#pragma once
#ifdef DCORD_TEST
#define DCORD_TAG "-test"
#else
#define DCORD_TAG ""
#endif
