// SPDX-License-Identifier: AGPL-3.0-or-later
// Only in the test package: what the console offers for capturing and encoding a picture.
#pragma once

namespace ps4
{
// Writes to `path` which libraries load and which of their functions are there. Calls none of them.
void capture_probe(const char *path);
} // namespace ps4
