// A picture that moves (an animated WebP or GIF), one frame at a time.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Only the file and a frame or two are in memory: a sheet with all the frames takes a hundred times more.

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace discord
{

class Movie
{
  public:
    // Null: not one, a single frame, or too large. most: the longest side it comes out with.
    static std::unique_ptr<Movie> open(const std::string &file, int most);
    virtual ~Movie() = default;
    int width() const { return w_; }
    int height() const { return h_; }
    std::size_t bytes() const { return bytes_; } // what it keeps in memory, about
    // The next frame, from the first again after the last; returns how many ms it stays, 0 when the
    // file is broken. Frames shorter than a TV's are merged.
    int next(std::vector<std::uint8_t> &rgba);

  protected:
    virtual const std::uint8_t *step(int &ms) = 0; // the whole canvas after one more frame; null when broken
    int canvas_w_ = 0, canvas_h_ = 0, w_ = 0, h_ = 0;
    std::size_t bytes_ = 0;
};

} // namespace discord
