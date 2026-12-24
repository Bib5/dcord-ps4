// SPDX-License-Identifier: AGPL-3.0-or-later
// Replaces app/src/platform/ps5/sce_module.hpp. The local API's key does not go through any file
// here. A PS4 game cannot look up functions with sceKernelDlsym, so those that voice_audio.cpp
// needs are linked directly.
#pragma once
#include <string>
#include <string_view>

extern "C" const char *core_key_text(void);

namespace hui::ps5
{
inline std::string core_key() { return core_key_text(); }

void *linked_function(std::string_view name); // system.cpp; nullptr when it is not known

template <typename F> void resolve(int, const char *, const char *name, F &out)
{
    out = reinterpret_cast<F>(linked_function(name));
}
} // namespace hui::ps5
