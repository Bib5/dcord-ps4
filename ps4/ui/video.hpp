// SPDX-License-Identifier: GPL-3.0-or-later
// The PS4's video output: two 1080p pictures that are swapped at the vertical sync. And two of 1280 x 720 for a
// film alone on the screen: the console enlarges those to the television by itself, as it does for games that
// have such pictures (Journey, CUSA02172), and the processor has less than half of the pixels to fill.
#pragma once

#include "gfx/renderer.hpp"

#include <cstddef>
#include <cstdint>

namespace ps4
{

class Video
{
  public:
    static constexpr int kWidth = 1920, kHeight = 1080;
    static constexpr int kSmallWidth = 1280, kSmallHeight = 720;

    bool open();
    // The screen is another one's: its handle, and the first of four picture numbers that are free there.
    bool borrow(int handle, int first);
    void again() { front_ = ~0ull; } // someone else had the screen: the next picture goes out in any case
    // The screen has not moved to the last picture sent yet: a new one would wait.
    bool busy() const;
    // When it moved to the last one, on the clock of monotonic_us. 0: the console does not say.
    std::int64_t moved() const;
    // The two of 1280 x 720 are there. False if the console refuses them.
    bool small();
    // Draws what the renderer has, straight into the picture that is not on the screen, and shows it. Only the
    // pieces that differ from what that picture had are drawn. Nothing happens (shown: false) when it is what
    // is on the screen already. as_small: into one of 1280 x 720.
    bool show(hui::gfx::Renderer &renderer, bool &shown, bool as_small = false);
    int handle() const { return handle_; }
    std::uint32_t *picture(int i) const { return large_.at[i]; } // for the second app's measurements
    std::int64_t waited() const { return waited_; } // us, for the picture before, in the last show()
    bool shows_small() const { return small_front_; }

  private:
    struct Pair
    {
        std::uint32_t *at[2] = {};
        int width = 0, height = 0, first = 0; // first: its number for the console
    };
    // share: in the memory of these, instead of its own.
    bool add(Pair &pair, int width, int height, int first, const Pair *share = nullptr);

    int handle_ = -1, numbers_ = 0;
    int back_ = 0;
    std::int64_t flips_ = 0, waited_ = 0;
    std::uint64_t front_ = 0; // Renderer::picture of what is on the screen
    Pair large_, small_;
    bool small_front_ = false, refused_ = false;
};

} // namespace ps4
