// SPDX-License-Identifier: GPL-3.0-or-later
// What is kept under the gliding outline must never reach the screen before anything was drawn into
// it. The block is zeros, so it would show as a pure black box around whatever has the focus, in the
// pieces the outline's stroke passes through (seen on the console, 25.12.2026, on a call's page).
//
// It happens when something above the outline covers a whole piece, as a card that closes does for one
// picture (ps4/tests/scroll.cpp, voice): the drawing of that piece starts
// at that thing, past the outline, so the copy that fills the kept block is never made. The frame
// after, when it no longer covers the piece, the block was taken as if it held the picture.
#include "gfx/draw_list.hpp"
#include "gfx/renderer.hpp"

#include "platform/ps5/system.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstdint>
#include <vector>

namespace hui::sys
{
void log(const char *fmt, ...)
{
    std::va_list args;
    va_start(args, fmt);
    std::vprintf(fmt, args);
    va_end(args);
    std::printf("\n");
}
} // namespace hui::sys

using namespace hui;
using namespace hui::gfx;

namespace
{
constexpr int kW = 640, kH = 256; // 5 pieces by 8

// One frame: the ground, an outline, and a bar above it that covers whole pieces, `wide` of them.
void build(DrawList &list, float wide)
{
    list.clear();
    list.rounded_rect({0.0f, 0.0f, kW, kH}, 0.0f, Color::rgb(0x1e1f22));
    list.bordered_rect({40.0f, 40.0f, 200.0f, 120.0f}, 20.0f, Color::rgb(0x000000, 0.0f), 5.0f, Color::rgb(0x5865f2));
    list.rounded_rect({0.0f, 64.0f, wide * 128.0f, 64.0f}, 0.0f, Color::rgb(0x2b2d31));
}
} // namespace

int main()
{
    Renderer renderer;
    renderer.init(1);
    std::vector<std::uint32_t> screen[2] = {std::vector<std::uint32_t>(kW * kH), std::vector<std::uint32_t>(kW * kH)};
    std::vector<std::uint32_t> fresh(static_cast<std::size_t>(kW) * kH);
    int frames = 0, apart = 0, black = 0;
    const auto frame = [&](float wide)
    {
        DrawList list;
        build(list, wide);
        renderer.begin();
        renderer.draw(list);
        // As the console does: two pictures in turn, only what changed drawn into each.
        renderer.present({screen[frames & 1].data(), kW, kH, kW, true}, true, kW, kH);
        renderer.present({fresh.data(), kW, kH, kW, false}, false, kW, kH);
        for (std::size_t i = 0; i < fresh.size(); ++i)
            if ((screen[frames & 1][i] & 0xffffffu) != (fresh[i] & 0xffffffu))
            {
                ++apart;
                black += (screen[frames & 1][i] & 0xffffffu) == 0;
            }
        ++frames;
    };
    // Twice the same: a piece is kept only when what lies under the outline was already there before.
    frame(3.0f);
    frame(3.0f);
    frame(3.0f);
    // Now the bar covers one piece instead of three: the two it leaves have the outline in them again.
    frame(1.0f);
    frame(3.0f);
    frame(1.0f);
    std::printf("kept_test: %d frames, %d pixels away from a fresh drawing, %d of them black, %u pieces kept but not drawn\n", frames, apart, black,
                renderer.unfilled());
    if (apart != 0)
        std::printf("FAIL what was kept under the outline reached the screen before it was drawn\n");
    return apart == 0 ? 0 : 1;
}
