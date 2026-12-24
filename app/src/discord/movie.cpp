// SPDX-License-Identifier: AGPL-3.0-or-later
#include "discord/movie.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "discord/gif.hpp"
#include "third_party/stb/gif_player.h"
#include "webp/demux.h"

namespace discord
{

namespace
{
constexpr int kLongestSide = 2048;
constexpr long kMostPixels = 1100L * 1100L; // a canvas; larger ones cost too much for each frame
constexpr std::size_t kLargestFile = 16u << 20;
constexpr int kShortest = 40;               // ms a frame stays: 25 a second are enough

class WebP : public Movie
{
  public:
    explicit WebP(const std::string &file) : file_(file)
    {
        WebPAnimDecoderOptions options;
        WebPAnimDecoderOptionsInit(&options);
        options.color_mode = MODE_RGBA;
        const WebPData data{reinterpret_cast<const std::uint8_t *>(file_.data()), file_.size()};
        WebPAnimInfo info{};
        decoder_ = WebPAnimDecoderNew(&data, &options);
        if (decoder_ == nullptr || !WebPAnimDecoderGetInfo(decoder_, &info) || info.frame_count < 2)
            return;
        canvas_w_ = static_cast<int>(info.canvas_width), canvas_h_ = static_cast<int>(info.canvas_height);
        bytes_ = file_.size() + static_cast<std::size_t>(canvas_w_) * canvas_h_ * 8;
    }
    ~WebP() override { WebPAnimDecoderDelete(decoder_); }

  protected:
    const std::uint8_t *step(int &ms) override
    {
        if (!WebPAnimDecoderHasMoreFrames(decoder_))
            WebPAnimDecoderReset(decoder_), at_ = 0;
        std::uint8_t *canvas = nullptr;
        int until = 0;
        if (!WebPAnimDecoderGetNext(decoder_, &canvas, &until))
            return nullptr;
        ms = until - at_, at_ = until;
        return canvas;
    }

  private:
    std::string file_;
    WebPAnimDecoder *decoder_ = nullptr;
    int at_ = 0;
};

class Gif : public Movie
{
  public:
    explicit Gif(const std::string &file) : file_(file)
    {
        const auto *data = reinterpret_cast<const std::uint8_t *>(file_.data());
        const int size = static_cast<int>(file_.size());
        if (gif_frames(file_) < 2)
            return;
        canvas_w_ = data[6] | data[7] << 8, canvas_h_ = data[8] | data[9] << 8;
        if (static_cast<long>(canvas_w_) * canvas_h_ > kMostPixels)
            return;
        player_ = gif_player_new(data, size);
        bytes_ = file_.size() + static_cast<std::size_t>(canvas_w_) * canvas_h_ * 13;
    }
    ~Gif() override { gif_player_free(player_); }

  protected:
    const std::uint8_t *step(int &ms) override
    {
        const std::uint8_t *canvas = player_ != nullptr ? gif_player_next(player_, &ms) : nullptr;
        ms = ms <= 10 ? 100 : ms; // as browsers do: such a file means "do not care"
        return canvas;
    }

  private:
    std::string file_;
    gif_player *player_ = nullptr;
};
} // namespace

std::unique_ptr<Movie> Movie::open(const std::string &file, int most)
{
    if (file.size() < 16 || file.size() > kLargestFile)
        return nullptr;
    std::unique_ptr<Movie> movie;
    if (file.compare(0, 4, "RIFF") == 0 && file.compare(8, 8, "WEBPVP8X") == 0 && file.size() > 20 && (file[20] & 2) != 0) // the flag that says it moves
        movie = std::make_unique<WebP>(file);
    else if (file.compare(0, 4, "GIF8") == 0)
        movie = std::make_unique<Gif>(file);
    if (movie == nullptr || movie->canvas_w_ <= 0 || movie->canvas_h_ <= 0 || std::max(movie->canvas_w_, movie->canvas_h_) > kLongestSide ||
        static_cast<long>(movie->canvas_w_) * movie->canvas_h_ > kMostPixels)
        return nullptr;
    const float scale = std::min(1.0f, static_cast<float>(most) / static_cast<float>(std::max(movie->canvas_w_, movie->canvas_h_)));
    movie->w_ = std::max(1, static_cast<int>(std::lround(movie->canvas_w_ * scale)));
    movie->h_ = std::max(1, static_cast<int>(std::lround(movie->canvas_h_ * scale)));
    movie->bytes_ += static_cast<std::size_t>(movie->w_) * movie->h_ * 8; // the frame on screen and the one after it
    return movie;
}

int Movie::next(std::vector<std::uint8_t> &rgba)
{
    int stays = 0;
    const std::uint8_t *canvas = nullptr;
    for (int i = 0; i < 16 && stays < kShortest; ++i)
    {
        int ms = 0;
        canvas = step(ms);
        if (canvas == nullptr)
            return 0;
        stays += std::clamp(ms, 0, 10000);
    }
    rgba.resize(static_cast<std::size_t>(w_) * h_ * 4);
    if (w_ == canvas_w_ && h_ == canvas_h_)
        std::copy(canvas, canvas + rgba.size(), rgba.begin());
    else // each pixel is the mean of what falls in it
        for (int y = 0; y < h_; ++y)
        {
            const int top = static_cast<int>(static_cast<long>(y) * canvas_h_ / h_), bottom = std::max(top + 1, static_cast<int>(static_cast<long>(y + 1) * canvas_h_ / h_));
            for (int x = 0; x < w_; ++x)
            {
                const int left = static_cast<int>(static_cast<long>(x) * canvas_w_ / w_), right = std::max(left + 1, static_cast<int>(static_cast<long>(x + 1) * canvas_w_ / w_));
                unsigned sum[4] = {};
                for (int v = top; v < bottom; ++v)
                    for (int u = left; u < right; ++u)
                        for (int c = 0; c < 4; ++c)
                            sum[c] += canvas[(static_cast<std::size_t>(v) * canvas_w_ + u) * 4 + c];
                const unsigned n = static_cast<unsigned>((bottom - top) * (right - left));
                for (int c = 0; c < 4; ++c)
                    rgba[(static_cast<std::size_t>(y) * w_ + x) * 4 + c] = static_cast<std::uint8_t>(sum[c] / n);
            }
        }
    return std::max(stays, kShortest);
}

} // namespace discord
