// SPDX-License-Identifier: GPL-3.0-or-later
// Replaces app/src/gfx/renderer.hpp: composes the frame on the CPU, in pieces, on several threads.
#pragma once

#include "gfx/backdrop_spec.hpp"
#include "gfx/draw_list.hpp"
#include "gfx/gl_batch.hpp"

#include <pthread.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hui::gfx
{

class Renderer
{
  public:
    Renderer() = default;
    Renderer(const Renderer &) = delete;
    Renderer &operator=(const Renderer &) = delete;
    ~Renderer();

    bool init(int threads = 1);
    void set_threads(int threads); // not during present()
    void release();

    GlBatch &batch() { return batch_; }
    std::uint32_t glass_texture() const { return glass_; }

    void begin() { layers_.clear(), picture_ = 0; }
    void backdrop(const BackdropSpec &spec, float opacity = 1.0f);
    void draw(const DrawList &list);
    void glass();

    // Returns how many pieces it drew. With keep, the surface still has the picture from the last call and
    // only the pieces whose content changed are drawn again.
    int present(const Surface &out, bool keep = false, float virtual_width = kVirtualWidth, float virtual_height = kVirtualHeight);
    // Nothing moves any more: gives back what was kept under the outlines, and most of what was kept for the next picture.
    void rest();
    // Nothing has scrolled for a while: gives back the pages that did (up to 7 MB each).
    void rest_pages();
    unsigned page_moves() const { return page_moves_; } // goes up with each frame in which one scrolls
    // How often a piece kept under an outline would have been shown before anything was drawn into it.
    // Black boxes around what has the focus, if it is not zero. Only the tests ask.
    unsigned unfilled() const { return unfilled_; }
    // What there is to draw, as one number: the same number, the same picture. Asked when everything is there.
    std::uint64_t picture();
    // There is a film, and next to nothing over it: no text.
    bool only_film();
    // The pieces drawn by the last present(), and where they are.
    const std::vector<int> &changed() const { return plan_.tiles; }
    static Box tile(int index, const Surface &out);
    // work(0 .. count-1), on all of the renderer's threads.
    void each(int count, const std::function<void(int)> &work);

    std::size_t last_draw_calls() const { return draw_calls_; }
    std::size_t last_instances() const { return instances_; }

  private:
    struct Layer
    {
        enum class Kind : std::uint8_t { backdrop, list, glass } kind = Kind::list;
        BackdropSpec spec;
        float opacity = 1.0f;
        const DrawList *list = nullptr;
    };
    struct ShownPage;
    struct Step
    {
        Item item;
        const Layer *backdrop = nullptr;   // instead of item: a background over the whole screen
        const ShownPage *page = nullptr;   // instead of item, but for its box: a page that scrolls, already drawn
    };
    // A frame, divided into pieces. Reused, so that it does not ask for memory every frame.
    struct Plan
    {
        int columns = 0;
        std::vector<Step> steps;
        std::vector<std::pair<std::uint32_t, std::size_t>> glass; // before which step, of which layer
        std::vector<std::uint64_t> hashes;                        // the signature of each piece
        std::vector<std::uint64_t> under;                         // of what lies under the first outline in it; 0: no outline
        std::vector<std::uint32_t> over;                          // that outline's step
        std::vector<const std::uint32_t *> have;                  // what lies under it, drawn before
        std::vector<std::uint32_t *> keep;                        // where to keep it
        std::vector<std::uint32_t> keeping;                       // which kept_ it is, and one: 0 none
        std::vector<std::uint8_t> filled;                         // it was really written in this frame
        std::vector<int> tiles;                                   // the pieces to draw
        std::vector<std::pair<int, int>> strips;                  // the same, those with only a film or a page together
        std::vector<std::uint8_t> wanted;                         // the same, by index
        std::vector<std::uint32_t> first, fill, refs;             // the steps of piece i: refs[first[i] .. first[i + 1]]

        template <typename Visit>
        void visit(const Step &step, const Viewport &viewport, const Surface &out, const Visit &visitor) const;
    };

    // A page that scrolls (gfx::Page), kept in pieces of its own: they move with it, so each is drawn only when it
    // comes into sight or changes. They are numbered from the page's corner; there is room for as many as can be seen
    // at once, and a new one takes the place of the one that left.
    struct ShownPage
    {
        struct Piece
        {
            int row = 1 << 30, column = 0;
            std::uint64_t hash = 0;
        };
        std::uint64_t name = 0; // the same in the next frame
        float x = 0.0f, y = 0.0f;
        bool scrolls = false; // it has moved: from then on it is kept
        unsigned used = 0;    // the last frame that had it
        // In this frame: where it is seen, which piece is the first one in sight, and where on the screen that begins.
        Box view{};
        int left = 0, top = 0, x0 = 0, y0 = 0;
        std::uint32_t ground = 0;
        int columns = 0, rows = 0; // the room there is
        std::vector<Piece> pieces;
        std::unique_ptr<std::uint32_t[]> pixels;
        Plan plan;

        std::size_t place(int row, int column) const { return static_cast<std::size_t>(((row % rows + rows) % rows) * columns + (column % columns + columns) % columns); }
        std::uint32_t *at(int row, int column) const // one picture, its pieces side by side in it
        {
            return pixels.get() + static_cast<std::ptrdiff_t>((row % rows + rows) % rows) * (kTileHeight * kTileWidth) * columns + static_cast<std::ptrdiff_t>((column % columns + columns) % columns) * kTileWidth;
        }
        void copy(const Surface &out, const Box &b) const;
    };
    ShownPage *page_of(const Page &page, std::size_t number, const Surface &out, const Viewport &viewport);
    void draw_page(ShownPage &page, const DrawList &list, std::size_t &run, const Surface &out, const Viewport &viewport);
    std::vector<std::unique_ptr<ShownPage>> pages_;

    // An outline glides over things that do not change: what lies under it is drawn once and kept, for as
    // long as it moves.
    struct Kept
    {
        std::uint64_t what = 0;
        unsigned used = 0;
        bool ready = false; // the pixels are really there: a piece that something covered has none
        std::vector<std::uint32_t> pixels;
    };
    void look_under(Plan &plan);
    void keeps_ready(Plan &plan);
    std::vector<Kept> kept_;
    unsigned unfilled_ = 0; // how often a piece would have been taken before it was drawn

    // The screen has two pictures in turn. A piece that was put together for one is, more often than not, wanted in the
    // other one next, just the same: then it is only copied.
    struct Made
    {
        std::uint64_t hash = 0; // 0: nothing yet
        std::unique_ptr<std::uint32_t[]> pixels;
    };
    static constexpr std::size_t kMostMade = 128; // of 16 KB
    void show_made(const Surface &screen);
    void give_back(Made &made);
    std::vector<Made> made_; // by piece
    std::vector<std::unique_ptr<std::uint32_t[]>> spare_;
    std::vector<int> shown_again_;
    std::size_t blocks_ = 0; // in made_ and spare_
    std::vector<std::uint64_t> under_before_;
    unsigned frame_ = 0, presented_ = 0, page_moves_ = 0;

    static void *worker(void *self);
    void help();
    std::uint64_t signature(const Viewport &viewport); // everything there is to draw
    std::uint64_t picture_ = 0;                        // the last answer to picture()
    void gather(Plan &plan, std::size_t layers, const Surface &out, const Viewport &viewport);
    void clear(Plan &plan, const Surface &out);
    void add(Plan &plan, const DrawList &list, const Run &run, const Surface &out, const Viewport &viewport, const Page *page = nullptr);
    static bool covers(const Step &step, const Viewport &viewport, const Box &box);
    void sort(Plan &plan, const Surface &out, const Viewport &viewport);
    void paint(Plan &plan, const Surface &out, const Viewport &viewport, std::uint32_t from, std::uint32_t to);
    void capture_glass(std::size_t layers, float virtual_width, float virtual_height);

    GlBatch batch_;
    std::uint32_t glass_ = 0;
    std::vector<Layer> layers_;
    Plan plan_;
    std::unordered_map<const std::uint32_t *, std::vector<std::uint64_t>> shown_; // the signatures of each surface
    std::unordered_map<const std::uint32_t *, std::uint64_t> whole_;              // and of the whole frame
    std::size_t draw_calls_ = 0, instances_ = 0;

    std::vector<pthread_t> threads_;
    pthread_mutex_t lock_ = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t wake_ = PTHREAD_COND_INITIALIZER, done_ = PTHREAD_COND_INITIALIZER;
    const std::function<void(int)> *work_ = nullptr; // sub lock_
    int count_ = 0, step_ = 1, busy_ = 0;
    std::atomic<int> next_{0};
    unsigned generation_ = 0;
    bool stop_ = false;
};

} // namespace hui::gfx
