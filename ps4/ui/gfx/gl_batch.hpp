// SPDX-License-Identifier: GPL-3.0-or-later
// Replaces app/src/gfx/gl_batch.hpp: the same textures, but the shapes are drawn on the CPU.
#pragma once

#include "gfx/draw_list.hpp"
#include "gfx/font.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace hui::gfx
{

// RGBA8 pixels (R in the lowest byte), the first row on top.
struct Surface
{
    std::uint32_t *pixels = nullptr;
    int width = 0;
    int height = 0;
    int stride = 0; // in pixels
    // The screen's own memory: quick to write in order, very slow to read. Each piece is drawn elsewhere
    // and copied here whole.
    bool only_written = false;
};
struct Box;
// A picture that draws itself, straight into the pixels of b: all of them. It knows its place. From several threads.
class LivePicture
{
  public:
    virtual ~LivePicture() = default;
    virtual void paint(const Surface &out, const Box &b) const = 0;
    // Another number when what it paints in b is something else.
    virtual std::uint64_t version(const Box &b) const = 0;
};

struct Texture
{
    int width = 0;
    int height = 0;
    bool opaque = false;
    unsigned version = 0;            // goes up when the atlas is emptied and filled again
    const std::uint8_t *r8 = nullptr; // a font atlas: the font's own memory, not a copy
    std::vector<std::uint32_t> rgba; // a picture, plus one pixel: two neighbours are read at once
    const LivePicture *live = nullptr; // in place of rgba; version goes up when it shows something else
};

// The pixels [x0, x1) x [y0, y1).
struct Box
{
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool empty() const { return x0 >= x1 || y0 >= y1; }
};
inline Box intersect(const Box &a, const Box &b)
{
    return {a.x0 > b.x0 ? a.x0 : b.x0, a.y0 > b.y0 ? a.y0 : b.y0, a.x1 < b.x1 ? a.x1 : b.x1, a.y1 < b.y1 ? a.y1 : b.y1};
}

// We draw piece by piece: as much as fits in the processor's fast memory.
inline constexpr int kTileWidth = 128, kTileHeight = 32;

// A letter at a size and a sub-pixel position: how much of each pixel it covers, 0..256.
struct Mask
{
    int width = 0, height = 0;
    std::vector<std::uint16_t> alpha;
};

// How much of each pixel a corner covers, of a filled shape, an outline or a shadow, 0..256: computed once for all the
// shapes with that radius which lie the same way on the pixels, as the letters are. Rows and columns are counted
// outwards from where the corner begins; one row more is that of the straight sides.
struct Corner
{
    struct Row
    {
        std::uint16_t any, same, middle; // how many pixels are touched, how many are like the middle of the row, and that
    };
    int size = 0;
    std::vector<Row> rows; // size + 1
    std::vector<std::uint16_t> alpha; // of each row first a left corner's, from the outside in, then a right one's
    const std::uint16_t *left(int row) const { return alpha.data() + static_cast<std::ptrdiff_t>(2 * row) * size; }
    const std::uint16_t *right(int row) const { return left(row) + size; }
};
struct Corners
{
    Corner own[4];
    const Corner *at[4] = {}; // above left, above right, below left, below right; none: they are computed each time
    unsigned seen = 0;        // the first frame that had such a shape
};

// A shape prepared for the current frame.
struct Item
{
    const Instance *shape = nullptr;
    const MeshVertex *triangle = nullptr; // instead of shape: a triangle of a polygon
    const Texture *texture = nullptr;
    const Mask *mask = nullptr;     // letters; see mask()
    const Corners *corners = nullptr; // see corners()
    int mask_x = 0, mask_y = 0;     // where the mask falls on the screen
    Box box;                        // the pixels it can touch
};

class GlBatch
{
  public:
    std::uint32_t create_font_texture(const Font &font);
    std::uint32_t create_font_texture(int width, int height, const std::uint8_t *r8);
    void update_font_texture(std::uint32_t handle, int y, int rows, int width, const std::uint8_t *r8);
    std::uint32_t create_texture(int width, int height, const std::uint8_t *rgba);
    // Without copying: rgba has width * height pixels, plus one of padding.
    std::uint32_t adopt_texture(int width, int height, std::vector<std::uint32_t> &&rgba);
    // Other pixels in the same place; false when the size is not the same.
    bool replace_texture(std::uint32_t texture, int width, int height, const std::uint8_t *rgba);
    void destroy_texture(std::uint32_t texture);
    Texture *find(std::uint32_t texture);

    // The pixels that a group of shapes draws into.
    static Box clip(const Run &run, const Viewport &viewport, const Surface &out);
    Item prepare(const Run &run, const Instance &shape, const Viewport &viewport, const Box &clip) const;
    static Item prepare(const MeshVertex *triangle, const Viewport &viewport, const Box &clip);
    static bool is_picture(const Instance &shape) { return shape.params[3] > 2.5f && shape.params[3] < 3.5f; }
    // Finds a letter's mask. A new one returns true and is drawn with rasterise(), from any thread.
    bool mask(Item &item, const Viewport &viewport);
    static void rasterise(const Item &item, const Viewport &viewport);
    // Finds the tables of a shape's corners.
    void corners(Item &item, const Viewport &viewport);
    void trim_masks(); // between frames: the masks and the tables do not grow forever

    // What a shape does in a piece of the screen: nothing (the empty inside of an outline), draws
    // something, or covers everything that was underneath.
    enum class Effect { none, some, hides };
    static Effect effect(const Item &item, const Viewport &viewport, const Box &tile);
    // tile has at most kTileWidth columns. next: what comes right after it: a shadow leaves out what its card will hide.
    static void paint(const Item &item, const Viewport &viewport, const Surface &out, const Box &tile, const Item *next = nullptr);

  private:
    const Texture *lookup(std::uint32_t texture) const;

    std::unordered_map<std::uint32_t, std::unique_ptr<Texture>> textures_;
    Texture fonts_[kFontSlots];
    std::uint32_t font_count_ = 0;
    std::uint32_t next_ = 1;
    std::unordered_map<std::uint64_t, Mask> masks_;
    std::size_t mask_pixels_ = 0, corner_pixels_ = 0;
    unsigned frame_ = 0;
    std::unordered_map<std::uint64_t, Corners> corners_;
};

std::uint64_t mix_hash(std::uint64_t h, const void *data, std::size_t size);

} // namespace hui::gfx
