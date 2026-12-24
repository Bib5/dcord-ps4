// SPDX-License-Identifier: AGPL-3.0-or-later
// Fonts read when their first letter shows up: every letter still finds its font, as when all of them
// were read at the start, and a line of text looks the same.
#include "app/text_engine.hpp"
#include "core/save_file.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>

namespace hui::sys
{
static int failed;
void log(const char *, ...) { ++failed; } // a font that cannot be read
} // namespace hui::sys

static int wrong;
static void check(const char *what, bool good)
{
    std::printf("%s %s\n", good ? "OK  " : "FAIL", what);
    wrong += !good;
}

int main()
{
    using namespace hui;
    const std::string fonts = "app/assets/fonts";
    const char *shipped[] = {"NunitoSans-Regular.ttf", "NunitoSans-Bold.ttf", "NunitoSans-ExtraBold.ttf", "NotoSans-Regular.ttf", "NotoEmoji-Regular.ttf",
                             "NotoSansMath-Regular.ttf", "NotoSansSymbols-Regular.ttf", "NotoSansSymbols2-Regular.ttf", "NotoSansYi-Regular.ttf", "NotoSansMono-Regular.ttf", "NotoSansThai-Regular.ttf",
                             "NotoSansMalayalam-Regular.ttf", "NotoSansDevanagari-VF.ttf", "NotoSansTamil-VF.ttf", "NotoSansKannada-VF.ttf",
                             "NotoSansTelugu-VF.ttf", "NotoSansBengali-VF.ttf"};
    gfx::Shaper all; // everything read at the start
    for (const char *name : shipped)
    {
        std::string data;
        if (!save::read_file(fonts + "/" + name, &data, 16u << 20) || !all.add_face(std::move(data)))
            return std::puts("FAIL a font is missing"), 1;
    }
    gfx::Renderer renderer;
    renderer.init(1);
    gfx::Shaper later;
    app::attach_text_engine(later, renderer, fonts, {});
    check("nothing is read at the start", later.faces_read() == 0);
    int missing = 0, other = 0;
    // Letters that Indian fonts share may come from another of them, better the one of their script.
    const auto shared = [](std::uint32_t c) { return (c >= 0x951 && c <= 0x965) || (c >= 0x1cd0 && c <= 0x1cf9) || (c >= 0x200b && c <= 0x2212) || c == 0x25cc || (c >= 0xa830 && c <= 0xa8ff); };
    for (std::uint32_t c = 0x80; c < 0x20000; ++c)
    {
        const int a = all.face_for(c), b = later.face_for(c);
        if ((a >= 0) != (b >= 0) && !(a > 4 && c < 0x900)) // ASCII-like extras of the Indian fonts
            ++missing, std::printf("     U+%04X: %d before, %d now\n", c, a, b);
        other += a >= 0 && b >= 0 && a != b && !shared(c);
        for (int weight = 1; weight < 3; ++weight)
            other += all.face_for(c, weight) == weight && later.face_for(c, weight) != weight;
    }
    check("no letter lost its font", missing == 0);
    check("each letter has the same font", other == 0);
    std::printf("     %d missing, %d from another font, %d read, %d not on this computer\n", missing, other, later.faces_read(), sys::failed);
    gfx::Shaper two;
    app::attach_text_engine(two, renderer, fonts, {});
    two.face_for(0x11b), two.face_for(0xe9, 1); // ě and a bold é
    check("a Czech account reads two fonts", two.faces_read() == 2);
    check("the same width", all.shape(0, "příliš", 0, 0, 30, nullptr) == two.shape(0, "příliš", 0, 0, 30, nullptr));
    // Channel names as people decorate them.
    gfx::Shaper names;
    app::attach_text_engine(names, renderer, fonts, {});
    bool all_there = true;
    for (const std::uint32_t c : U"𝗴𝐠𝒈𝓰𝖌𝕘𝚐𝖦ᴀʙɢᵃ₊˚『』「」【】〈〉《》・┃│╭╰━═░▒▓█①Ⓐ🅰✦✧⋆♡★⛧➤➜❖ʚɞ⠀ก")
        if (c != 0 && names.face_for(c) < 0)
            all_there = false, std::printf("     U+%04X has no font\n", c);
    check("decorated names have their letters", all_there);

    // The console's fonts: asked for once each, the next one only if the first lacks the letter.
    gfx::Shaper far;
    app::attach_text_engine(far, renderer, fonts, {});
    std::string path, none, data;
    far.face_for(0x3042), far.face_for(0x4e2d); // あ, 中
    const bool asked = far.missing(&path) && path == "/preinst/common/font/SSTJpPro-Regular.otf" && !far.missing(&none) && far.face_for(0x3042) < 0;
    far.bring(path, "");
    check("a font that the app cannot read is asked for", asked && far.brought() == 1 && far.face_for(0x3042) < 0 && far.missing(&path) && path == "/preinst/common/font/DFHEI5-SONY.ttf");
    save::read_file(fonts + "/NotoSansYi-Regular.ttf", &data, 16u << 20); // stands for it
    far.bring(path, data);
    check("and used once it came", far.brought() == 2 && far.face_for(0xff0c) >= 0 && far.face_for(0x4e2d) < 0 && !far.missing(&none));
    return wrong;
}
