// SPDX-License-Identifier: GPL-3.0-or-later
#include "gfx/renderer.hpp"

#include "core/thread_use.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace hui::gfx
{

namespace
{

constexpr int kGlassWidth = 480;
constexpr int kGlassHeight = 270;
constexpr int kShare = 24; // pieces for each thread that is woken up
constexpr int kAlone = 12; // below so many pieces, waking the other threads would take longer than drawing

float smooth(float a, float b, float x)
{
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// The backgrounds that do not move. The animated ones (aurora, waves, ...) stay for when we add
// the animations; until then they show as a gradient between their first two colours.
void draw_backdrop(const BackdropSpec &spec, float opacity, const Surface &out, const Box &box)
{
    const int mode = static_cast<int>(spec.mode);
    const float aspect = static_cast<float>(out.width) / static_cast<float>(out.height);
    const Color *c = spec.colors;
    const float *p = spec.params;
    const bool glow = mode == 1 && p[2] > 0.0f;
    for (int y = box.y0; y < box.y1; ++y)
    {
        std::uint32_t *row = out.pixels + static_cast<std::ptrdiff_t>(y) * out.stride;
        const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(out.height);
        const Color base = mode >= 20 ? (mode == 21 ? c[0] : Color{0, 0, 0, 1}) : mix(c[0], c[1], mode == 1 ? smooth(0, 1, v) : v);
        const float line = p[0] * (0.5f + 0.5f * std::cos(v * 1080.0f * 3.14159265f / 1.5f));
        for (int x = box.x0; x < box.x1; ++x)
        {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(out.width);
            Color col = base;
            float alpha = opacity;
            if (glow)
            {
                const float dx = (u - p[0]) * aspect, dy = v - p[1];
                const float k = p[2] * std::exp(-(dx * dx + dy * dy) * 3.0f);
                col.r += c[2].r * k, col.g += c[2].g * k, col.b += c[2].b * k;
            }
            else if (mode >= 20)
            {
                const float far = std::sqrt((u - 0.5f) * (u - 0.5f) * aspect * aspect + (v - 0.5f) * (v - 0.5f));
                alpha *= mode == 21 ? p[0] * smooth(0.45f, 1.1f, far) : std::max(line, p[1] * smooth(0.45f, 1.05f, far));
            }
            const auto a = static_cast<std::uint32_t>(std::clamp(alpha, 0.0f, 1.0f) * 256.0f + 0.5f);
            const auto mix8 = [&](float s, int shift)
            {
                const auto from = row[x] >> shift & 0xffu;
                const auto to = static_cast<std::uint32_t>(std::clamp(s, 0.0f, 1.0f) * 255.0f + 0.5f);
                return ((from * (256 - a) + to * a + 128) >> 8) << shift;
            };
            row[x] = 0xff000000u | mix8(col.r, 0) | mix8(col.g, 8) | mix8(col.b, 16);
        }
    }
}

// A Gaussian from five bilinear reads, like dcord's shader, along one axis.
void blur(const std::uint32_t *in, std::uint32_t *out, int width, int height, float step, bool across)
{
    const float offsets[5] = {0.0f, 1.384615f * step, -1.384615f * step, 3.230769f * step, -3.230769f * step};
    const float weights[5] = {0.227027f, 0.316216f, 0.316216f, 0.070270f, 0.070270f};
    const int size = across ? width : height;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
        {
            float sum[3] = {};
            for (int i = 0; i < 5; ++i)
            {
                const float at = std::clamp(static_cast<float>(across ? x : y) + offsets[i], 0.0f, static_cast<float>(size - 1));
                const int a = static_cast<int>(at), b = std::min(a + 1, size - 1);
                const float f = at - static_cast<float>(a);
                const std::uint32_t pa = across ? in[y * width + a] : in[a * width + x];
                const std::uint32_t pb = across ? in[y * width + b] : in[b * width + x];
                for (int c = 0; c < 3; ++c)
                    sum[c] += weights[i] * (static_cast<float>(pa >> (8 * c) & 0xffu) * (1.0f - f) +
                                            static_cast<float>(pb >> (8 * c) & 0xffu) * f);
            }
            std::uint32_t p = 0xff000000u;
            for (int c = 0; c < 3; ++c)
                p |= static_cast<std::uint32_t>(std::min(255.0f, sum[c] + 0.5f)) << (8 * c);
            out[y * width + x] = p;
        }
}

} // namespace

Renderer::~Renderer() { release(); }

bool Renderer::init(int threads)
{
    glass_ = batch_.create_texture(kGlassWidth, kGlassHeight, nullptr);
    set_threads(threads);
    return true;
}

void Renderer::set_threads(int threads)
{
    release();
    stop_ = false;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    for (int i = 1; i < threads; ++i) // the thread that calls present() works too
    {
        pthread_t t;
        if (pthread_create(&t, &attr, worker, this) == 0)
            threads_.push_back(t);
    }
    pthread_attr_destroy(&attr);
}

void Renderer::release()
{
    pthread_mutex_lock(&lock_);
    stop_ = true;
    pthread_cond_broadcast(&wake_);
    pthread_mutex_unlock(&lock_);
    for (pthread_t t : threads_)
        pthread_join(t, nullptr);
    threads_.clear();
}

void Renderer::backdrop(const BackdropSpec &spec, float opacity)
{
    if (spec.mode == BackdropMode::none || opacity <= 0.0f)
        return;
    Layer layer;
    layer.kind = Layer::Kind::backdrop;
    layer.spec = spec;
    layer.opacity = opacity;
    layers_.push_back(layer);
}

void Renderer::draw(const DrawList &list)
{
    if (list.empty())
        return;
    Layer layer;
    layer.list = &list;
    layers_.push_back(layer);
}

void Renderer::glass()
{
    Layer layer;
    layer.kind = Layer::Kind::glass;
    layers_.push_back(layer);
}

// ---- the threads

void *Renderer::worker(void *arg)
{
    auto *self = static_cast<Renderer *>(arg);
    pthread_mutex_lock(&self->lock_);
    unsigned seen = self->generation_;
    ThreadUse use("draw");
    while (!self->stop_)
    {
        if (seen == self->generation_)
        {
            pthread_cond_wait(&self->wake_, &self->lock_);
            continue;
        }
        seen = self->generation_;
        if (self->work_ == nullptr) // woken too late: it is done already
            continue;
        ++self->busy_;
        pthread_mutex_unlock(&self->lock_);
        self->help();
        use.note();
        pthread_mutex_lock(&self->lock_);
        if (--self->busy_ == 0)
            pthread_cond_signal(&self->done_);
    }
    pthread_mutex_unlock(&self->lock_);
    return nullptr;
}

void Renderer::help()
{
    for (int first; (first = next_.fetch_add(step_, std::memory_order_relaxed)) < count_;)
        for (int i = first; i < std::min(first + step_, count_); ++i)
            (*work_)(i);
}

void Renderer::each(int count, const std::function<void(int)> &work)
{
    if (count <= kAlone || threads_.empty())
    {
        for (int i = 0; i < count; ++i)
            work(i);
        return;
    }
    pthread_mutex_lock(&lock_);
    work_ = &work;
    count_ = count;
    step_ = std::max(1, count / (16 * static_cast<int>(threads_.size() + 1)));
    next_.store(0, std::memory_order_relaxed);
    ++generation_;
    // As many as the work is worth: each one that wakes up costs about as much as a few pieces.
    for (int n = std::min(static_cast<int>(threads_.size()), count / kShare); n > 0; --n)
        pthread_cond_signal(&wake_);
    pthread_mutex_unlock(&lock_);
    help();
    pthread_mutex_lock(&lock_);
    while (busy_ > 0)
        pthread_cond_wait(&done_, &lock_);
    work_ = nullptr;
    pthread_mutex_unlock(&lock_);
}

// ---- the frame

Box Renderer::tile(int index, const Surface &out)
{
    const int columns = (out.width + kTileWidth - 1) / kTileWidth, x = index % columns * kTileWidth, y = index / columns * kTileHeight;
    return {x, y, std::min(x + kTileWidth, out.width), std::min(y + kTileHeight, out.height)};
}

constexpr std::uint64_t kNothing = 1469598103934665603u; // the signature of a piece with no shapes in it

void Renderer::clear(Plan &plan, const Surface &out)
{
    plan.columns = (out.width + kTileWidth - 1) / kTileWidth;
    const auto tiles = static_cast<std::size_t>(plan.columns * ((out.height + kTileHeight - 1) / kTileHeight));
    plan.steps.clear();
    plan.glass.clear();
    plan.tiles.clear();
    plan.hashes.assign(tiles, kNothing);
    plan.under.assign(tiles, 0);
    plan.over.assign(tiles, 0);
    plan.have.assign(tiles, nullptr);
    plan.keep.assign(tiles, nullptr);
    plan.keeping.assign(tiles, 0);
    plan.filled.assign(tiles, 0);
}

static void mark(std::uint64_t &all, std::uint64_t h)
{
    all = (all ^ h) * 0x9e3779b97f4a7c15u;
    all ^= all >> 29;
}

// page: the shapes' signatures say where they are on it, not on the screen (in 1/64 of a pixel: the scroll comes off
// a place and is put back, which can change its last digit).
void Renderer::add(Plan &plan, const DrawList &list, const Run &run, const Surface &out, const Viewport &viewport, const Page *page)
{
    const Box clip = GlBatch::clip(run, viewport, out);
    if (clip.empty())
        return;
    const auto across = [&](float &x) { x = std::round((x - page->x) * 64.0f); };
    const auto down = [&](float &y) { y = std::round((y - page->y) * 64.0f); };
    std::uint64_t base = mix_hash(run.texture + 7u, &clip, sizeof clip);
    if (page != nullptr)
    {
        float place[4] = {};
        if (run.clip.w < 1e5f) // cut by something on the page itself
            place[0] = run.clip.x, place[1] = run.clip.y, place[2] = std::round(run.clip.w * 64.0f), place[3] = std::round(run.clip.h * 64.0f), across(place[0]), down(place[1]);
        base = mix_hash(run.texture + 7u, place, sizeof place);
    }
    const auto one = [&](const Item &item, std::uint64_t h)
    {
        if (item.box.empty())
            return;
        plan.steps.push_back({item, nullptr});
        const bool outline = item.shape != nullptr && item.shape->params[1] > 0.0f && item.shape->color_top[3] <= 0.0f && static_cast<int>(item.shape->params[3] + 0.5f) == 0;
        plan.visit(plan.steps.back(), viewport, out, [&](int n)
        {
            const auto tile = static_cast<std::size_t>(n);
            if (outline && plan.under[tile] == 0)
                plan.under[tile] = plan.hashes[tile], plan.over[tile] = static_cast<std::uint32_t>(plan.steps.size() - 1);
            const LivePicture *const live = item.texture != nullptr ? item.texture->live : nullptr;
            mark(plan.hashes[tile], live == nullptr ? h : h ^ live->version(Renderer::tile(n, out)) * 0x9e3779b97f4a7c15u);
        });
    };
    for (std::uint32_t i = 0; i < run.count; i += run.mesh ? 3 : 1)
        if (run.mesh)
        {
            const MeshVertex *m = list.mesh_vertices().data() + run.first + i;
            MeshVertex own[3] = {m[0], m[1], m[2]};
            for (int k = 0; k < 3 && page != nullptr; ++k)
                across(own[k].x), down(own[k].y);
            one(GlBatch::prepare(m, viewport, clip), mix_hash(base, own, sizeof own));
        }
        else
        {
            const Instance &shape = list.instances()[run.first + i];
            const Item item = batch_.prepare(run, shape, viewport, clip);
            const std::uint64_t from = base + (item.texture != nullptr && item.texture->live == nullptr ? item.texture->version : 0u);
            if (page == nullptr)
            {
                one(item, mix_hash(from, &shape, sizeof shape));
                continue;
            }
            Instance own = shape;
            across(own.rect[0]), down(own.rect[1]);
            if (static_cast<int>(shape.params[3] + 0.5f) == static_cast<int>(Shape::capsule)) // its ends are places too
                across(own.extra[0]), down(own.extra[1]), across(own.extra[2]), down(own.extra[3]);
            one(item, mix_hash(from, &own, sizeof own));
        }
}

// The shapes of the first layers, with the pieces they touch. A piece's signature depends on all the
// shapes in it, in order: the same signature, the same pixels. Textures do not change in place (each
// picture has another name, and the font atlas only gains new letters or another version), except
// for glass, which depends on everything under it.
void Renderer::gather(Plan &plan, std::size_t layers, const Surface &out, const Viewport &viewport)
{
    clear(plan, out);
    const std::size_t tiles = plan.hashes.size();
    for (std::size_t l = 0; l < layers; ++l)
    {
        const Layer &layer = layers_[l];
        if (layer.kind != Layer::Kind::list)
        {
            std::uint64_t h = mix_hash(static_cast<std::uint64_t>(layer.kind) + 1, &layer.opacity, sizeof layer.opacity);
            if (layer.kind == Layer::Kind::glass)
            {
                h = mix_hash(h, plan.hashes.data(), plan.hashes.size() * sizeof plan.hashes[0]);
                plan.glass.push_back({static_cast<std::uint32_t>(plan.steps.size()), l});
            }
            else
            {
                h = mix_hash(h, layer.spec.colors, sizeof layer.spec.colors);
                h = mix_hash(h, layer.spec.params, sizeof layer.spec.params) + static_cast<std::uint64_t>(layer.spec.mode);
                Step step;
                step.item.box = {0, 0, out.width, out.height};
                step.backdrop = &layer;
                plan.steps.push_back(step);
            }
            for (std::size_t tile = 0; tile < tiles; ++tile)
                mark(plan.hashes[tile], h);
            continue;
        }
        const std::vector<Run> &runs = layer.list->runs();
        for (std::size_t r = 0; r < runs.size(); ++r)
        {
            if (runs[r].page == 0)
            {
                add(plan, *layer.list, runs[r], out, viewport);
                continue;
            }
            const Page &page = layer.list->pages()[runs[r].page - 1u];
            ShownPage *const shown = page_of(page, l * 256 + runs[r].page, out, viewport);
            if (shown == nullptr) // it does not move: like anything else, but cut to where it is seen
            {
                Run run = runs[r];
                const Rect &a = run.clip, &b = page.view;
                const float x0 = std::max(a.x, b.x), y0 = std::max(a.y, b.y);
                run.clip = {x0, y0, std::min(a.x + a.w, b.x + b.w) - x0, std::min(a.y + a.h, b.y + b.h) - y0};
                add(plan, *layer.list, run, out, viewport);
                continue;
            }
            draw_page(*shown, *layer.list, r, out, viewport);
            if (shown->view.empty())
                continue;
            Step step;
            step.item.box = shown->view;
            step.page = shown;
            plan.steps.push_back(step);
            plan.visit(step, viewport, out, [&](int n)
            {
                const Box b = intersect(tile(n, out), shown->view);
                // Which part of the page it shows, not only what shapes are there: a picture's pieces all have the same one.
                const int part[2] = {b.x0 - shown->x0 + shown->left * kTileWidth, b.y0 - shown->y0 + shown->top * kTileHeight};
                std::uint64_t h = mix_hash(shown->ground, &b, sizeof b), own = mix_hash(h, part, sizeof part);
                bool any = false;
                for (int row = (b.y0 - shown->y0) / kTileHeight; row <= (b.y1 - 1 - shown->y0) / kTileHeight; ++row)
                    for (int column = (b.x0 - shown->x0) / kTileWidth; column <= (b.x1 - 1 - shown->x0) / kTileWidth; ++column)
                    {
                        const std::uint64_t piece = shown->pieces[shown->place(shown->top + row, shown->left + column)].hash;
                        any |= piece != kNothing, mark(own, piece);
                    }
                if (any) // where there is nothing on the page, it may scroll as much as it likes
                    h = own;
                mark(plan.hashes[static_cast<std::size_t>(n)], h);
            });
        }
    }
}

void Renderer::rest_pages()
{
    for (const auto &p : pages_)
        p->scrolls = false, p->pixels.reset(), p->pieces = {}, p->plan = {};
}

// The page as it is kept, or nothing while it stays where it is.
Renderer::ShownPage *Renderer::page_of(const Page &page, std::size_t number, const Surface &out, const Viewport &viewport)
{
    const auto whole = [](float v) { return std::fabs(v - std::round(v)) < 1e-3f; };
    if (!out.only_written || !whole(page.x * viewport.scale) || !whole(page.y * viewport.scale) || !whole(viewport.offset_x) || !whole(viewport.offset_y))
        return nullptr;
    const std::uint64_t name = mix_hash(number * 4096 + static_cast<std::uint64_t>(out.width), &page.view, sizeof page.view);
    auto at = std::find_if(pages_.begin(), pages_.end(), [&](const auto &p) { return p->name == name; });
    if (at == pages_.end())
    {
        pages_.push_back(std::make_unique<ShownPage>());
        at = pages_.end() - 1;
        (*at)->name = name, (*at)->x = page.x, (*at)->y = page.y;
    }
    ShownPage &p = **at;
    if (p.x != page.x || p.y != page.y)
        p.scrolls = true, ++page_moves_;
    p.x = page.x, p.y = page.y, p.used = presented_;
    return p.scrolls ? &p : nullptr;
}

// Brings the pieces of the page that are in sight up to date. run: its first one, and at the end its last one.
void Renderer::draw_page(ShownPage &p, const DrawList &list, std::size_t &run, const Surface &out, const Viewport &viewport)
{
    const std::uint8_t number = list.runs()[run].page;
    const Page &page = list.pages()[number - 1u];
    const auto below = [](int a, int b) { return a >= 0 ? a / b : -((b - 1 - a) / b); }; // rounded down
    Run whole;
    whole.clipped = true, whole.clip = page.view;
    p.view = GlBatch::clip(whole, viewport, out);
    std::size_t end = run;
    while (end < list.runs().size() && list.runs()[end].page == number)
        ++end;
    if (!p.view.empty())
    {
        const int right = static_cast<int>(std::lround(page.x * viewport.scale + viewport.offset_x)), down = static_cast<int>(std::lround(page.y * viewport.scale + viewport.offset_y));
        p.left = below(p.view.x0 - right, kTileWidth), p.top = below(p.view.y0 - down, kTileHeight);
        p.x0 = right + p.left * kTileWidth, p.y0 = down + p.top * kTileHeight;
        const int wide = below(p.view.x1 - 1 - right, kTileWidth) - p.left + 1, high = below(p.view.y1 - 1 - down, kTileHeight) - p.top + 1;
        // One that only goes up and down has no use for a column more.
        const int columns = std::max(wide, (p.view.x1 - p.view.x0) / kTileWidth + (page.x != 0.0f ? 2 : 0)), rows = (p.view.y1 - p.view.y0) / kTileHeight + 2;
        if (p.pixels == nullptr || p.rows != rows || p.columns < columns)
        {
            p.rows = rows, p.columns = columns;
            p.pieces.assign(static_cast<std::size_t>(rows * columns), {});
            p.pixels.reset(new std::uint32_t[p.pieces.size() * kTileWidth * kTileHeight]); // the system gives what is written to
        }
        const Color g = page.ground;
        const auto byte = [](float v) { return static_cast<std::uint32_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
        const std::uint32_t ground = 0xff000000u | byte(g.b) << 16 | byte(g.g) << 8 | byte(g.r);
        if (ground != p.ground)
            p.ground = ground, std::fill(p.pieces.begin(), p.pieces.end(), ShownPage::Piece{});
        // Its pieces as a screen of their own, that begins where the first one does.
        const Surface window{nullptr, wide * kTileWidth, high * kTileHeight, wide * kTileWidth};
        Viewport own = viewport;
        own.offset_x -= static_cast<float>(p.x0), own.offset_y -= static_cast<float>(p.y0);
        clear(p.plan, window);
        for (std::size_t r = run; r < end; ++r)
            add(p.plan, list, list.runs()[r], window, own, &page);
        for (int n = 0; n < wide * high; ++n)
        {
            const int row = p.top + n / wide, column = p.left + n % wide;
            ShownPage::Piece &piece = p.pieces[p.place(row, column)];
            if (const std::uint64_t h = p.plan.hashes[static_cast<std::size_t>(n)]; piece.row != row || piece.column != column || piece.hash != h)
                piece = {row, column, h}, p.plan.tiles.push_back(n);
        }
        if (!p.plan.tiles.empty())
        {
            sort(p.plan, window, own);
            each(static_cast<int>(p.plan.tiles.size()), [&](int i)
            {
                const auto n = static_cast<std::size_t>(p.plan.tiles[static_cast<std::size_t>(i)]);
                const Box box = tile(static_cast<int>(n), window);
                std::uint32_t *const piece = p.at(p.top + box.y0 / kTileHeight, p.left + box.x0 / kTileWidth);
                const int stride = p.columns * kTileWidth;
                const Surface to{piece - static_cast<std::ptrdiff_t>(box.y0) * stride - box.x0, window.width, window.height, stride};
                const std::uint32_t *const a = p.plan.refs.data() + p.plan.first[n], *const b = p.plan.refs.data() + p.plan.first[n + 1], *start = b;
                bool hidden = false;
                while (start > a && !hidden)
                    hidden = covers(p.plan.steps[*--start], own, box);
                if (!hidden)
                    for (int y = 0; y < kTileHeight; ++y)
                        std::fill_n(piece + static_cast<std::ptrdiff_t>(y) * stride, kTileWidth, p.ground);
                for (; start < b; ++start)
                    GlBatch::paint(p.plan.steps[*start].item, own, to, box, start + 1 < b ? &p.plan.steps[start[1]].item : nullptr);
            });
        }
    }
    run = end - 1;
}

void Renderer::ShownPage::copy(const Surface &out, const Box &b) const
{
    const Box in = intersect(b, view);
    const int stride = columns * kTileWidth, begins = ((left % columns + columns) % columns) * kTileWidth - x0; // where its row starts in pixels, for the screen's x = 0
    for (int y = in.y0; y < in.y1; ++y)
    {
        const std::uint32_t *const from = at(top + (y - y0) / kTileHeight, 0) + static_cast<std::ptrdiff_t>((y - y0) % kTileHeight) * stride;
        std::uint32_t *const to = out.pixels + static_cast<std::ptrdiff_t>(y) * out.stride;
        for (int x = in.x0; x < in.x1;)
        {
            const int place = (x + begins) % stride, end = std::min(in.x1, x + stride - place); // it goes round
            std::memcpy(to + x, from + place, static_cast<std::size_t>(end - x) * 4);
            x = end;
        }
    }
}

std::uint64_t Renderer::signature(const Viewport &viewport)
{
    std::uint64_t h = mix_hash(layers_.size() + 1, &viewport, sizeof viewport);
    for (const Layer &layer : layers_)
    {
        h = mix_hash(h + static_cast<std::uint64_t>(layer.kind), &layer.opacity, sizeof layer.opacity);
        if (layer.kind == Layer::Kind::backdrop)
        {
            h = mix_hash(h, layer.spec.colors, sizeof layer.spec.colors);
            h = mix_hash(h, layer.spec.params, sizeof layer.spec.params) + static_cast<std::uint64_t>(layer.spec.mode);
        }
        if (layer.kind != Layer::Kind::list)
            continue;
        for (const Run &run : layer.list->runs())
        {
            const Texture *const t = batch_.find(run.texture);
            const std::uint32_t about[4] = {run.texture, run.first, run.count, (t != nullptr ? t->version : 0u) * 4 + (run.mesh ? 2u : 0u) + (run.clipped ? 1u : 0u)};
            h = mix_hash(h, about, sizeof about);
            h = mix_hash(h + run.page, &run.clip, sizeof run.clip);
        }
        if (!layer.list->pages().empty())
            h = mix_hash(h, layer.list->pages().data(), layer.list->pages().size() * sizeof(Page));
        const auto &shapes = layer.list->instances();
        const auto &meshes = layer.list->mesh_vertices();
        h = mix_hash(h, shapes.data(), shapes.size() * sizeof shapes[0]);
        h = mix_hash(h, meshes.data(), meshes.size() * sizeof meshes[0]);
    }
    return h;
}

void Renderer::rest()
{
    kept_ = {};
    if (blocks_ - spare_.size() > 32) // a few are worth their place: small things change now and then
        for (Made &m : made_)
            give_back(m);
    blocks_ -= spare_.size();
    spare_.clear();
}

void Renderer::give_back(Made &made)
{
    made.hash = 0;
    if (made.pixels != nullptr)
        spare_.push_back(std::move(made.pixels));
}

// The pieces of the plan that were put together for the picture before this one: into the screen, and out of the plan.
void Renderer::show_made(const Surface &screen)
{
    if (made_.size() != plan_.hashes.size())
        made_.clear(), made_.resize(plan_.hashes.size()), blocks_ = spare_.size();
    shown_again_.clear();
    std::erase_if(plan_.tiles, [&](int n)
    {
        const auto tile = static_cast<std::size_t>(n);
        const bool same = made_[tile].hash != 0 && made_[tile].hash == plan_.hashes[tile];
        if (same)
            shown_again_.push_back(n);
        return same;
    });
    each(static_cast<int>(shown_again_.size()), [&](int i)
    {
        const int n = shown_again_[static_cast<std::size_t>(i)];
        const Box box = tile(n, screen);
        for (int y = box.y0; y < box.y1; ++y)
            std::memcpy(screen.pixels + static_cast<std::ptrdiff_t>(y) * screen.stride + box.x0, made_[static_cast<std::size_t>(n)].pixels.get() + (y - box.y0) * kTileWidth,
                        static_cast<std::size_t>(box.x1 - box.x0) * 4);
    });
    for (const int n : shown_again_) // both have it now
        give_back(made_[static_cast<std::size_t>(n)]);
}

// It leaves nothing to be seen of what is under it in box.
bool Renderer::covers(const Step &step, const Viewport &viewport, const Box &box)
{
    const Box &s = step.item.box;
    return s.x0 <= box.x0 && s.y0 <= box.y0 && s.x1 >= box.x1 && s.y1 >= box.y1 && step.backdrop == nullptr &&
           (step.page != nullptr || GlBatch::effect(step.item, viewport, box) == GlBatch::Effect::hides);
}

template <typename Visit>
void Renderer::Plan::visit(const Step &step, const Viewport &viewport, const Surface &out, const Visit &visitor) const
{
    const Box &b = step.item.box; // on the screen, so nothing below zero
    const auto piece = [](int v, int size) { return static_cast<int>(static_cast<unsigned>(v) / static_cast<unsigned>(size)); };
    const int left = piece(b.x0, kTileWidth), right = piece(b.x1 - 1, kTileWidth), bottom = piece(b.y1 - 1, kTileHeight);
    const bool hollow = step.item.shape != nullptr && step.item.shape->params[1] > 0.0f && step.item.shape->color_top[3] <= 0.0f;
    for (int row = piece(b.y0, kTileHeight); row <= bottom; ++row)
        for (int tile = row * columns + left; tile <= row * columns + right; ++tile)
            if (!hollow || GlBatch::effect(step.item, viewport, Renderer::tile(tile, out)) != GlBatch::Effect::none)
                visitor(tile);
}

// For the pieces in plan.tiles: which shapes they have, in order, and the masks of their letters.
void Renderer::sort(Plan &plan, const Surface &out, const Viewport &viewport)
{
    plan.wanted.assign(plan.hashes.size(), 0);
    for (const int tile : plan.tiles)
        plan.wanted[static_cast<std::size_t>(tile)] = 1;
    plan.first.assign(plan.hashes.size() + 1, 0);
    for (const Step &step : plan.steps)
        plan.visit(step, viewport, out, [&](int tile) { plan.first[static_cast<std::size_t>(tile) + 1] += plan.wanted[static_cast<std::size_t>(tile)]; });
    for (std::size_t i = 1; i < plan.first.size(); ++i)
        plan.first[i] += plan.first[i - 1];
    plan.refs.resize(plan.first.back());
    plan.fill.assign(plan.first.begin(), plan.first.end() - 1);
    std::vector<const Item *> fresh;
    for (std::size_t i = 0; i < plan.steps.size(); ++i)
    {
        Item &item = plan.steps[i].item;
        plan.visit(plan.steps[i], viewport, out,
                   [&](int tile)
                   {
                       if (plan.wanted[static_cast<std::size_t>(tile)] == 0)
                           return;
                       plan.refs[plan.fill[static_cast<std::size_t>(tile)]++] = static_cast<std::uint32_t>(i);
                       if (item.mask != nullptr || item.corners != nullptr || item.shape == nullptr)
                           return;
                       const int kind = static_cast<int>(item.shape->params[3] + 0.5f);
                       if (kind == 0 || kind == 2 || kind == 3)
                           batch_.corners(item, viewport);
                       else if (kind == 1 && batch_.mask(item, viewport))
                           fresh.push_back(&item);
                   });
    }
    each(static_cast<int>(fresh.size()), [&](int i) { GlBatch::rasterise(*fresh[static_cast<std::size_t>(i)], viewport); });
}

// Which of the pieces to draw have an outline over something that was there the last time too.
void Renderer::look_under(Plan &plan)
{
    constexpr std::size_t kMost = 160; // of 16 KB
    ++frame_;
    std::erase_if(kept_, [&](const Kept &k) { return frame_ - k.used > 60; });
    under_before_.resize(plan.under.size(), 0);
    for (const int n : plan.tiles)
    {
        const auto tile = static_cast<std::size_t>(n);
        if (plan.under[tile] == 0)
            continue;
        // Its place too: two pieces of one picture have the same shapes in them, not the same pixels.
        std::uint64_t what = plan.under[tile];
        mark(what, tile);
        const auto at = std::find_if(kept_.begin(), kept_.end(), [&](const Kept &k) { return k.what == what; });
        if (at != kept_.end() && at->ready)
            at->used = frame_, plan.have[tile] = at->pixels.data();
        // A place was made for it, but nothing was ever drawn into it: something covered the whole piece from
        // above the outline, and the drawing began past it. Taking it now would show a black box around what
        // has the focus, so it is only asked for again.
        else if (at != kept_.end())
        {
            ++unfilled_;
            at->used = frame_, plan.keep[tile] = at->pixels.data();
            plan.keeping[tile] = static_cast<std::uint32_t>(at - kept_.begin()) + 1;
        }
        else if (under_before_[tile] == plan.under[tile] && kept_.size() < kMost)
        {
            kept_.push_back({what, frame_, false, std::vector<std::uint32_t>(static_cast<std::size_t>(kTileWidth * kTileHeight))});
            plan.keep[tile] = kept_.back().pixels.data();
            plan.keeping[tile] = static_cast<std::uint32_t>(kept_.size());
        }
    }
    under_before_ = plan.under;
}

// After the drawing: the pieces that were really written are the ones that may be taken next time.
void Renderer::keeps_ready(Plan &plan)
{
    for (const int n : plan.tiles)
        if (const auto tile = static_cast<std::size_t>(n); plan.keeping[tile] != 0 && plan.filled[tile] != 0)
            kept_[plan.keeping[tile] - 1].ready = true;
}

bool Renderer::only_film()
{
    bool film = false;
    std::uint32_t over = 0; // what is under it does not show: films have a black ground
    for (const Layer &layer : layers_)
    {
        if (layer.kind == Layer::Kind::glass)
            return false;
        if (layer.kind != Layer::Kind::list)
            continue;
        for (const Run &run : layer.list->runs())
        {
            if (run.mesh)
                continue;
            over += run.count;
            if (const Texture *const t = batch_.find(run.texture); t != nullptr && t->live != nullptr)
                for (std::uint32_t i = 0; i < run.count; ++i) // shapes without a picture may share its run
                    if (GlBatch::is_picture(layer.list->instances()[run.first + i]))
                        film = true, over = run.count - i - 1;
        }
    }
    return film && over <= 12;
}

std::uint64_t Renderer::picture() { return picture_ = signature(fit_viewport(1920, 1080, kVirtualWidth, kVirtualHeight)); }

void Renderer::paint(Plan &plan, const Surface &screen, const Viewport &viewport, std::uint32_t from, std::uint32_t to)
{
    // A film or a page with nothing over it goes in strips as wide as it is: each piece would begin its rows anew.
    std::vector<std::pair<int, int>> &strips = plan.strips; // the first of plan.tiles, and how many
    strips.clear();
    const Step *before = nullptr;
    for (int n = 0; n < static_cast<int>(plan.tiles.size()); ++n)
    {
        const int index = plan.tiles[static_cast<std::size_t>(n)];
        const auto first = plan.first[static_cast<std::size_t>(index)], last = plan.first[static_cast<std::size_t>(index) + 1];
        const Step *const top = last > first && plan.refs[last - 1] < to ? &plan.steps[plan.refs[last - 1]] : nullptr;
        const Box all = tile(index, screen);
        const bool film = top != nullptr && (top->page != nullptr || (top->item.texture != nullptr && top->item.texture->live != nullptr)) && covers(*top, viewport, all);
        if (film && !strips.empty() && strips.back().second > 0 && before == top && plan.tiles[static_cast<std::size_t>(n) - 1] == index - 1 && index % plan.columns != 0)
            ++strips.back().second;
        else
            strips.emplace_back(n, film ? 1 : 0);
        before = top;
    }
    // What is put together for the whole picture is kept for the next one.
    const bool keeps = screen.only_written && from == 0 && to == plan.steps.size() && made_.size() == plan.hashes.size();
    for (std::size_t s = 0; keeps && s < strips.size(); ++s)
        for (int k = 0; k < std::max(strips[s].second, 1); ++k)
        {
            Made &m = made_[static_cast<std::size_t>(plan.tiles[static_cast<std::size_t>(strips[s].first + k)])];
            m.hash = 0;
            if (strips[s].second > 0 || m.pixels != nullptr)
                continue;
            if (!spare_.empty())
                m.pixels = std::move(spare_.back()), spare_.pop_back();
            else if (blocks_ < kMostMade)
                m.pixels.reset(new std::uint32_t[kTileWidth * kTileHeight]), ++blocks_;
        }
    each(static_cast<int>(strips.size()),
         [&](int s)
         {
             const auto [n, wide] = strips[static_cast<std::size_t>(s)];
             if (wide > 0)
             {
                 const int index = plan.tiles[static_cast<std::size_t>(n)];
                 const Box a = tile(index, screen), z = tile(index + wide - 1, screen);
                 const Step &step = plan.steps[plan.refs[plan.first[static_cast<std::size_t>(index) + 1] - 1]];
                 const Box strip{a.x0, a.y0, z.x1, a.y1};
                 return step.page != nullptr ? step.page->copy(screen, strip) : GlBatch::paint(step.item, viewport, screen, strip);
             }
             Surface out = screen;
             const int index = plan.tiles[static_cast<std::size_t>(n)];
             const Box box = tile(index, out);
             const std::uint32_t *refs = plan.refs.data();
             const std::uint32_t *a = std::lower_bound(refs + plan.first[static_cast<std::size_t>(index)],
                                                       refs + plan.first[static_cast<std::size_t>(index) + 1], from);
             const std::uint32_t *b = std::lower_bound(a, refs + plan.first[static_cast<std::size_t>(index) + 1], to);
             // What lies under a shape that covers the whole piece is no longer drawn.
             const std::uint32_t *start = b;
             bool blank = false;
             const auto t = static_cast<std::size_t>(index);
             const bool known = screen.only_written && from == 0 && plan.have[t] != nullptr;
             std::uint32_t *const keep = screen.only_written && from == 0 ? plan.keep[t] : nullptr;
             const std::uint32_t *const over = known || keep != nullptr ? std::lower_bound(a, b, plan.over[t]) : b;
             while (start > a && !known)
             {
                 if (covers(plan.steps[*--start], viewport, box))
                     break;
                 if (start == a)
                 {
                     start = nullptr;
                     break;
                 }
             }
             if (known)
                 start = over;
             else if (start == nullptr || a == b)
             {
                 start = a;
                 blank = from == 0;
             }
             // Into memory that is quick to read, then copied. One shape that covers the piece only writes: straight there.
             constexpr std::size_t kPiece = static_cast<std::size_t>(kTileWidth * kTileHeight) * sizeof(std::uint32_t);
             alignas(64) std::uint32_t own[kTileWidth * kTileHeight];
             Made *const made = keeps && made_[t].pixels != nullptr ? &made_[t] : nullptr;
             std::uint32_t *const piece = made != nullptr ? made->pixels.get() : own;
             const bool apart = screen.only_written && !(b - start == 1 && !blank && covers(plan.steps[*start], viewport, box));
             const auto rows = [&](auto &&row)
             {
                 for (int y = box.y0; y < box.y1; ++y)
                     row(screen.pixels + static_cast<std::ptrdiff_t>(y) * screen.stride + box.x0, piece + (y - box.y0) * kTileWidth);
             };
             const std::size_t size = static_cast<std::size_t>(box.x1 - box.x0) * 4;
             if (apart)
             {
                 out.pixels = piece - box.y0 * kTileWidth - box.x0, out.stride = kTileWidth;
                 if (known)
                     std::memcpy(piece, plan.have[t], kPiece);
                 else if (blank)
                     std::fill_n(piece, kTileWidth * kTileHeight, 0xff000000u);
                 else if (from > 0) // over what an earlier pass left
                     rows([&](std::uint32_t *there, std::uint32_t *here) { std::memcpy(here, there, size); });
             }
             else if (blank)
                 for (int y = box.y0; y < box.y1; ++y)
                     std::fill_n(out.pixels + static_cast<std::ptrdiff_t>(y) * out.stride + box.x0, box.x1 - box.x0, 0xff000000u);
             for (; start < b; ++start)
             {
                 if (start == over && keep != nullptr && apart)
                     std::memcpy(keep, piece, kPiece), plan.filled[t] = 1;
                 if (const Step &step = plan.steps[*start]; step.backdrop != nullptr)
                     draw_backdrop(step.backdrop->spec, step.backdrop->opacity, out, box);
                 else if (step.page != nullptr)
                     step.page->copy(out, box);
                 else
                     GlBatch::paint(step.item, viewport, out, box, start + 1 < b ? &plan.steps[start[1]].item : nullptr);
             }
             if (apart)
                 rows([&](std::uint32_t *there, std::uint32_t *here) { std::memcpy(there, here, size); });
             if (apart && made != nullptr)
                 made->hash = plan.hashes[t];
         });
    for (std::size_t n = 0; keeps && n < plan.tiles.size(); ++n)
        if (Made &m = made_[static_cast<std::size_t>(plan.tiles[n])]; m.hash == 0)
            give_back(m);
}

void Renderer::capture_glass(std::size_t layers, float virtual_width, float virtual_height)
{
    std::vector<std::uint32_t> small(static_cast<std::size_t>(kGlassWidth * kGlassHeight)), other(small.size());
    const Surface out{small.data(), kGlassWidth, kGlassHeight, kGlassWidth};
    const Viewport viewport = fit_viewport(kGlassWidth, kGlassHeight, virtual_width, virtual_height);
    Plan plan;
    gather(plan, layers, out, viewport);
    for (std::size_t i = 0; i < plan.hashes.size(); ++i)
        plan.tiles.push_back(static_cast<int>(i));
    sort(plan, out, viewport);
    paint(plan, out, viewport, 0, static_cast<std::uint32_t>(plan.steps.size()));
    for (const float step : {1.0f, 2.2f})
    {
        blur(small.data(), other.data(), kGlassWidth, kGlassHeight, step, true);
        blur(other.data(), small.data(), kGlassWidth, kGlassHeight, step, false);
    }
    // DrawList::glass() reads the canvas textures from bottom to top, like OpenGL.
    Texture *t = batch_.find(glass_);
    for (int y = 0; y < kGlassHeight; ++y)
        std::memcpy(t->rgba.data() + (kGlassHeight - 1 - y) * kGlassWidth, small.data() + y * kGlassWidth, kGlassWidth * 4);
}

int Renderer::present(const Surface &out, bool keep, float virtual_width, float virtual_height)
{
    draw_calls_ = instances_ = 0;
    for (const Layer &layer : layers_)
        if (layer.kind == Layer::Kind::list)
        {
            instances_ += layer.list->instances().size();
            draw_calls_ += layer.list->runs().size();
        }
    batch_.trim_masks();
    const Viewport viewport = fit_viewport(out.width, out.height, virtual_width, virtual_height);
    // Exactly what was drawn last time here: no need to look for changes piece by piece.
    std::uint64_t &last = whole_[out.pixels];
    const std::uint64_t whole = picture_ != 0 && out.width == 1920 && out.height == 1080 ? picture_ : signature(viewport);
    if (keep && whole == last)
    {
        plan_.tiles.clear();
        return 0;
    }
    last = whole;
    ++presented_;
    gather(plan_, layers_.size(), out, viewport);
    if (out.only_written) // a page that is not on the screen any more
        std::erase_if(pages_, [&](const auto &p) { return p->used != presented_; });
    std::vector<std::uint64_t> &before = shown_[out.pixels];
    keep = keep && before.size() == plan_.hashes.size();
    for (std::size_t i = 0; i < plan_.hashes.size(); ++i)
        if (!keep || before[i] != plan_.hashes[i])
            plan_.tiles.push_back(static_cast<int>(i));
    before = plan_.hashes;
    if (plan_.tiles.empty())
        return 0;
    const std::size_t pieces = plan_.tiles.size();
    shown_again_.clear();
    if (out.only_written && plan_.glass.empty())
        show_made(out);
    if (out.only_written)
        look_under(plan_);
    sort(plan_, out, viewport);
    std::uint32_t from = 0;
    for (const auto &[step, layer] : plan_.glass)
    {
        paint(plan_, out, viewport, from, step);
        capture_glass(layer, virtual_width, virtual_height);
        from = step;
    }
    paint(plan_, out, viewport, from, static_cast<std::uint32_t>(plan_.steps.size()));
    if (out.only_written)
        keeps_ready(plan_);
    plan_.tiles.insert(plan_.tiles.end(), shown_again_.begin(), shown_again_.end());
    return static_cast<int>(pieces);
}

} // namespace hui::gfx
