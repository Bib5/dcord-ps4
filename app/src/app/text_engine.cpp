// ps5-discord - Text beyond the baked fonts: HarfBuzz-shaped fallback faces.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "app/text_engine.hpp"

#include <utility>
#include <vector>


namespace hui::app
{

static void add_text_faces(gfx::Shaper &shaper, const std::string &fonts_dir)
{
    // Shipped faces first (Latin extras, emoji, the letters and signs that people decorate names with,
    // Indian scripts the console lacks), then the console's own fonts for Japanese, Chinese, Korean and
    // Arabic, named as on a PS4 with 14.02. A game cannot read those: see Shaper::missing.
    // The first kWeights are the app's own typeface, for the letters its baked fonts leave out
    // (é, ñ, ü): each baked font asks for its weight first.
    // Each is read when the first letter of its script shows up: most accounts need one or two.
    const std::vector<std::uint32_t> latin = {0xa0, 0x52f, 0x1e00, 0x20bf, 0x2100, 0x2265, 0x25ca, 0x25ca, 0x27e8, 0x27e9, 0xf8ff, 0xf8ff, 0xfb01, 0xfb02};
    const std::vector<std::uint32_t> han = {0x2e80, 0x30ff, 0x31f0, 0x9fff, 0xf900, 0xfaff, 0xff00, 0xffef, 0x20000, 0x2ffff};
    const auto shipped = [&](const char *name, std::vector<std::uint32_t> ranges, bool only_first = false)
    { shaper.add_face_later(fonts_dir + "/" + name, std::move(ranges), only_first); };
    const auto system = [&](const char *name, std::vector<std::uint32_t> ranges)
    { shaper.add_face_later(std::string("/preinst/common/font/") + name, std::move(ranges)); };
    shipped("NunitoSans-Regular.ttf", latin);
    shipped("NunitoSans-Bold.ttf", latin, true);
    shipped("NunitoSans-ExtraBold.ttf", latin, true);
    shipped("NotoSans-Regular.ttf", {0x100, 0x52f, 0x10fb, 0x10fb, 0x1ab0, 0x1ace, 0x1c80, 0x1c88, 0x1d00, 0x2189, 0x25cc, 0x25cc, 0x2c60, 0x2c7f, 0x2de0, 0x2e5d,
                                     0xa640, 0xa69f, 0xa700, 0xa7ff, 0xa92e, 0xa92e, 0xab30, 0xab6b, 0xfb00, 0xfb06, 0xfe00, 0xfe2f, 0xfeff, 0xfeff, 0xfffc, 0xfffd,
                                     0x10780, 0x107ba, 0x1df00, 0x1df1e});
    shipped("NotoEmoji-Regular.ttf", {0xa9, 0xae, 0x200d, 0x3299, 0xfe0e, 0xfe0f, 0x1f000, 0x1faff, 0xe0020, 0xe007f, 0xfe4e5, 0xfe837});
    // Not Math's Arabic: its letters do not join.
    shipped("NotoSansMath-Regular.ttf", {0x20d0, 0x20ef, 0x2190, 0x2475, 0x2500, 0x26b2, 0x2713, 0x27ff, 0x2900, 0x2b54, 0x2bfe, 0x2bfe, 0x3012, 0x3012, 0xff5b, 0xff5d,
                                         0x1d400, 0x1d7ff, 0x1ee00, 0x1eef1, 0x1f780, 0x1f7d8});
    shipped("NotoSansSymbols-Regular.ttf", {0x20e0, 0x20e2, 0x2160, 0x218b, 0x2301, 0x23e8, 0x2460, 0x24ff, 0x260a, 0x2793, 0x1f100, 0x1f1ac, 0x1f546, 0x1f54f, 0x1f700, 0x1f773});
    shipped("NotoSansSymbols2-Regular.ttf", {0x2316, 0x237f, 0x23f4, 0x244a, 0x2607, 0x28ff, 0x2b08, 0x2bff, 0x4dc0, 0x4dff, 0xfff9, 0xfffb, 0x10140, 0x101fd, 0x102e0, 0x102fb,
                                             0x10e60, 0x10e7e, 0x1d2c0, 0x1d378, 0x1f000, 0x1f1ad, 0x1f322, 0x1f323, 0x1f394, 0x1f3f6, 0x1f4fe, 0x1f6f2, 0x1f774, 0x1f946,
                                             0x1fa00, 0x1fa6d, 0x1fb00, 0x1fbf9});
    shipped("NotoSansYi-Regular.ttf", {0x3001, 0x301b, 0x30fb, 0x30fb, 0xa000, 0xa4c6, 0xff01, 0xff65}); // the brackets of names
    shipped("NotoSansMono-Regular.ttf", {0x23ba, 0x23bd, 0x2501, 0x259f, 0xa7d2, 0xa7d4});               // their lines and boxes
    shipped("NotoSansThai-Regular.ttf", {0xe00, 0xe7f});
    shipped("NotoSansMalayalam-Regular.ttf", {0xd00, 0xd7f});
    shipped("NotoSansDevanagari-VF.ttf", {0x900, 0x97f, 0x1cd0, 0x1cf9, 0x200b, 0x2212, 0x25cc, 0x25cc, 0xa830, 0xa8ff, 0x11b00, 0x11b09});
    shipped("NotoSansTamil-VF.ttf", {0xb80, 0xbff, 0x11301, 0x1133c});
    shipped("NotoSansKannada-VF.ttf", {0xc80, 0xcff});
    shipped("NotoSansTelugu-VF.ttf", {0xc00, 0xc7f});
    shipped("NotoSansBengali-VF.ttf", {0x980, 0x9ff, 0x1cd0, 0x1cf9});
    system("SSTJpPro-Regular.otf", han);
    system("DFHEI5-SONY.ttf", han);
    system("SCEPS4Yoongd-Medium.otf", {0x1100, 0x11ff, 0x3130, 0x318f, 0xac00, 0xd7a3});
    system("SSTArabic-Roman.otf", {0x600, 0x6ff, 0x750, 0x77f, 0x8a0, 0x8ff, 0xfb50, 0xfdff, 0xfe70, 0xfeff});
}

void attach_text_engine(gfx::Shaper &shaper, gfx::Renderer &renderer, const std::string &fonts_dir,
                        std::initializer_list<gfx::Font *> fonts)
{
    add_text_faces(shaper, fonts_dir);
    shaper.attach(renderer.batch());
    constexpr int kWeights = 3; // regular, bold, extra bold: the order of fonts too
    int weight = 0;
    for (gfx::Font *font : fonts)
    {
        font->set_shaper(&shaper, weight < kWeights ? weight : 0);
        ++weight;
    }
}

} // namespace hui::app
