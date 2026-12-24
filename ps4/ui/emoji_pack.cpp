// SPDX-License-Identifier: GPL-3.0-or-later
// On the Mac: makes, from app/assets/art/emoji.png (all the emoji in one picture), a file with each
// emoji apart, lossless WebP. The app decodes only those on the screen (emoji_art.hpp).
#include "discord/emoji.hpp"
#include "third_party/stb/stb_image.h"

#include <webp/decode.h>
#include <webp/encode.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

int main(int argc, char **argv)
{
    int w = 0, h = 0, n = 0;
    std::ifstream in(argc == 3 ? argv[1] : "", std::ios::binary);
    const std::string file{std::istreambuf_iterator<char>(in), {}};
    std::uint8_t *const all = stbi_load_from_memory(reinterpret_cast<const std::uint8_t *>(file.data()), static_cast<int>(file.size()), &w, &h, &n, 4);
    constexpr int kCell = discord::kEmojiCell, kCount = discord::kEmojiCount;
    if (all == nullptr || w != discord::kEmojiColumns * kCell || h < (kCount + discord::kEmojiColumns - 1) / discord::kEmojiColumns * kCell)
        return std::fprintf(stderr, "emoji_pack PICTURE.png OUTPUT\n"), 1;
    std::vector<std::uint32_t> at{0}; // where each one ends
    std::vector<std::uint8_t> out;
    for (int i = 0; i < kCount; ++i)
    {
        std::uint8_t cell[kCell * kCell * 4], back[sizeof cell];
        for (int y = 0; y < kCell; ++y)
            std::memcpy(cell + y * kCell * 4, all + ((i / discord::kEmojiColumns * kCell + y) * w + i % discord::kEmojiColumns * kCell) * 4, kCell * 4);
        WebPConfig config;
        WebPPicture picture;
        WebPMemoryWriter writer;
        WebPMemoryWriterInit(&writer);
        if (!WebPConfigInit(&config) || !WebPConfigLosslessPreset(&config, 9) || !WebPPictureInit(&picture))
            return 1;
        config.exact = 1; // the colour of transparent pixels too: it shows at the edges when scaled down
        picture.use_argb = 1, picture.width = picture.height = kCell;
        picture.writer = WebPMemoryWrite, picture.custom_ptr = &writer;
        if (!WebPPictureImportRGBA(&picture, cell, kCell * 4) || !WebPEncode(&config, &picture))
            return 1;
        WebPPictureFree(&picture);
        if (WebPDecodeRGBAInto(writer.mem, writer.size, back, sizeof back, kCell * 4) == nullptr || std::memcmp(cell, back, sizeof cell) != 0)
            return std::fprintf(stderr, "emoji %d does not come out the same\n", i), 1;
        out.insert(out.end(), writer.mem, writer.mem + writer.size);
        at.push_back(static_cast<std::uint32_t>(out.size()));
        WebPMemoryWriterClear(&writer);
    }
    std::FILE *const f = std::fopen(argv[2], "wb");
    if (f == nullptr || std::fwrite(at.data(), 4, at.size(), f) != at.size() || std::fwrite(out.data(), 1, out.size(), f) != out.size() || std::fclose(f) != 0)
        return 1;
    std::printf("%d emoji, %zu bytes, each identical when decoded\n", kCount, at.size() * 4 + out.size());
}
