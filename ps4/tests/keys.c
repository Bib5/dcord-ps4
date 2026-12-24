// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../prx/keys.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    const uint32_t touch = 0x100000, r3 = 4, l3 = 2, r2 = 0x200;
    keys_shared k = {.combo = {touch | r3, touch | l3}, .hold_ms = 300};
    keys_state s = {{0, 0}};
    unsigned got = 0;
    for (int i = 0; i < 18; i++) got |= keys_step(&s, &k, touch | r3, 16); // 288 ms: too short
    assert(!got);
    assert(keys_step(&s, &k, touch | r3 | r2, 16) == 1); // 304 ms, with another button pressed too
    for (int i = 0; i < 500; i++) assert(!keys_step(&s, &k, touch | r3, 16)); // held: only once
    assert(!keys_step(&s, &k, r3, 16)); // half released, then again
    for (int i = 0; i < 18; i++) assert(!keys_step(&s, &k, touch | r3, 16));
    assert(keys_step(&s, &k, touch | r3, 16) == 1);
    keys_step(&s, &k, 0, 16);
    for (int i = 0; i < 18; i++) assert(!keys_step(&s, &k, touch | r3 | l3, 16));
    assert(keys_step(&s, &k, touch | r3 | l3, 16) == 3); // both at once
    k.combo[0] = 0, k.hold_ms = 0; // off; without waiting
    s = (keys_state){{0, 0}};
    assert(keys_step(&s, &k, 0, 16) == 0 && keys_step(&s, &k, touch | l3, 16) == 2);
    puts("keys_test: ok");
    return 0;
}
