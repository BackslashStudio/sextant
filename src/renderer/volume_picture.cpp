#include "data_renderer.h"
#include "volume_inputs.h"
#include <glad/glad.h>
#include <algorithm>
#include <cmath>
#include <utility>

namespace sextant {
namespace {
    // A published generation includes panel edits, even navigation-only ones.
    // Refit and display changes can move a frame without a new publication.
    struct Key {
        unsigned long long generation;
        int w, h, layers, override_stride;
        float ratio, x, y, width, height;
        std::array<float, 4> background;
        bool warnings;
        bool operator==(const Key&) const = default;
    };

    struct Pixels {
        GLuint fbo = 0, color = 0;
        int w = 0, h = 0;

        Pixels() = default;
        Pixels(const Pixels&) = delete;
        Pixels& operator=(const Pixels&) = delete;
        ~Pixels() { clear(); }

        void clear() {
            if (fbo) glDeleteFramebuffers(1, &fbo);
            if (color) glDeleteRenderbuffers(1, &color);
            fbo = color = 0;
        }

        bool allocate(int width, int height) {
            if (fbo && w == width && h == height) return true;
            clear();
            GLint draw = 0, buffer = 0;
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
            glGetIntegerv(GL_RENDERBUFFER_BINDING, &buffer);
            glGenFramebuffers(1, &fbo);
            glGenRenderbuffers(1, &color);
            if (!fbo || !color) return false;
            w = width;
            h = height;
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
            glBindRenderbuffer(GL_RENDERBUFFER, color);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h);
            glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
            const bool ok = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
            glBindRenderbuffer(GL_RENDERBUFFER, static_cast<GLuint>(buffer));
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(draw));
            return ok;
        }

        // Copy after the data pass: replacing colour also restores panes and
        // background, with exactly the original blend rounding.
        void take(int x, int y, int lo, int hi) const {
            GLint draw = 0, read = 0;
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
            glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(draw));
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
            glBlitFramebuffer(x, y + lo, x + w, y + hi, 0, lo, w, hi, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(draw));
            glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(read));
        }

        void put(int x, int y) const {
            GLint read = 0;
            glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
            glBlitFramebuffer(0, 0, w, h, x, y, x + w, y + h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(read));
        }
    };

    // One outstanding sample per cell. Never wait, or nest a host's timer.
    struct Timer {
        // Odd intervals march rays. Geometry and resolves do not scale with n.
        std::vector<GLuint> ids{0};
        std::size_t count = 0;
        double rays = 1;
        bool active = false, reduced = false, strip = false;

        ~Timer() { for (auto id : ids) if (id) glDeleteQueries(1, &id); }

        void poll(double& per_ray, double& fixed_ms, double& full_ray, double& strip_fixed) {
            if (!count) return;
            GLuint ready = 0;
            glGetQueryObjectuiv(ids[count - 1], GL_QUERY_RESULT_AVAILABLE, &ready);
            if (!ready) return; // earlier queries of the same type are ready with the last
            double ms[2]{};
            for (std::size_t i = 0; i < count; ++i) {
                GLuint64 ns = 0;
                glGetQueryObjectui64v(ids[i], GL_QUERY_RESULT, &ns);
                ms[i % 2] += static_cast<double>(ns) * 1e-6;
            }
            count = 0;
            if (!strip) {
                const double weight = per_ray > 0 ? 0.35 : 1.0;
                per_ray = std::lerp(per_ray, ms[1] / rays, weight);
                fixed_ms = std::lerp(fixed_ms, ms[0], weight);
            }
            if (!reduced) {
                const double weight = full_ray > 0 ? 0.35 : 1.0;
                full_ray = std::lerp(full_ray, ms[1] / rays, weight);
                strip_fixed = std::lerp(strip_fixed, ms[0], weight);
            }
        }

        bool supported() {
            if (!glGetQueryObjectui64v) return false;
            if (!ids[0]) {
                GLint bits = 0;
                glGetQueryiv(GL_TIME_ELAPSED, GL_QUERY_COUNTER_BITS, &bits);
                if (!bits) return false;
                glGenQueries(1, &ids[0]);
                if (!ids[0]) return false;
            }
            return true;
        }

        bool available() {
            if (count || !supported()) return false;
            GLint current = 0;
            glGetQueryiv(GL_TIME_ELAPSED, GL_CURRENT_QUERY, &current);
            return !current;
        }

        bool next() {
            if (active) glEndQuery(GL_TIME_ELAPSED);
            active = false;
            if (count == ids.size()) {
                try { ids.push_back(0); }
                catch (const std::bad_alloc&) { return false; }
            }
            auto& id = ids[count];
            if (!id) glGenQueries(1, &id);
            if (!id) return false;
            glBeginQuery(GL_TIME_ELAPSED, id);
            active = true;
            ++count;
            return true;
        }
    };
}

struct DataRenderer::Picture {
    Key key{};
    Timer timer;
    std::unique_ptr<VolumeInputs> inputs;
    Pixels buffers[2];
    int front = 0, row = 0, strips = 0;
    bool used = false, pending = false, failed = false;
    double ms_per_ray = 0, fixed_ms = 0, full_ray = 0, strip_fixed = 0;
    int previous = 0;
};

void DataRenderer::next_volume_phase() {
    if (measuring_ && !measuring_->timer.next()) {
        measuring_->timer.count = 0;
        measuring_ = nullptr;
    }
}

int DataRenderer::volume_stride_for(double march_ms, int previous, int ss, int cells, bool timer, double fixed_ms) {
    constexpr int cap = 8;
    const int limit = std::min(cap, 2 * ss);
    if (!timer) return limit;
    if (march_ms <= 0) return std::min(cap, 3 * ss);
    // Reserve time for UI and presentation. Cross a lower threshold to sharpen.
    for (int n = 1; n < cap; ++n) {
        const double budget = n < limit ? 14.0 : 28.0;
        const double cost = (fixed_ms + march_ms / (n * n)) * cells;
        if (cost <= budget * (n < previous ? 0.85 : 1.0)) return n;
    }
    return cap;
}

bool DataRenderer::volume_pending() const {
    return std::ranges::any_of(pictures_, [](const auto& e) { return e.second->pending; });
}

void DataRenderer::discard_pictures() {
    // A resize invalidates pixels, not the cost per ray.
    for (auto& [_, p] : pictures_) {
        p->key = {};
        p->inputs.reset();
        p->pending = p->failed = false;
        for (auto& buffer : p->buffers) buffer.clear();
    }
    rays_.clear();
}

void DataRenderer::retire_pictures() {
    std::erase_if(pictures_, [](auto& e) { return !std::exchange(e.second->used, false); });
    if (rays_.tex && !volume_pending()) rays_.clear();
    strip_drawn_ = false;
}

void DataRenderer::draw_live_scene(const RenderSnapshot3D& snap, const Projector3D& proj, const PlotRect& frame,
                                   int w, int h, EventChannel& events, unsigned long long generation, int cells,
                                   Color background, const Box3DPlan& box) {
    last_stride_ = 1;
    const float fw = static_cast<float>(w), fh = static_cast<float>(h);
    const auto draw = [&] { return draw_scene3d(snap, proj, frame, fw, fh, &events); };
    const float s = pixel_ratio_;
    const int x = static_cast<int>(std::floor(frame.x * s));
    const int y = static_cast<int>(std::floor((fh - frame.y - frame.h) * s));
    const int width = static_cast<int>(std::ceil((frame.x + frame.w) * s)) - x;
    const int height = static_cast<int>(std::ceil((fh - frame.y) * s)) - y;
    if (width <= 0 || height <= 0 || live_volume_failed_) {
        draw();
        return;
    }
    Picture* entry = nullptr;
    try {
        auto& slot = pictures_[axes_index_];
        if (!slot) slot = std::make_shared<Picture>();
        entry = slot.get();
    } catch (const std::bad_alloc&) {
        pictures_.erase(axes_index_);
        draw();
        return;
    }
    auto& p = *entry;
    p.timer.poll(p.ms_per_ray, p.fixed_ms, p.full_ray, p.strip_fixed);
    const double pixels = static_cast<double>(width) * height;
    const double full_ms = p.ms_per_ray * pixels;
    const Key key{generation, w, h, peel_layer_count(), stride_override_, s, frame.x, frame.y, frame.w, frame.h,
                  {background.r, background.g, background.b, background.a}, window_events_ || export_warnings_};
    auto published = p.key;
    published.generation = generation;
    if (p.key.generation != generation && published == key && !redraw_on_publish_ && p.inputs &&
        p.inputs->same(snap, proj, box)) p.key = key;
    const auto measured = [&](double rays) {
        if (p.timer.available()) {
            p.timer.rays = rays;
            p.timer.reduced = last_stride_ > 1;
            p.timer.strip = strip_.h != 0;
            measuring_ = &p;
        }
        struct Finish {
            Picture*& picture;
            ~Finish() {
                if (picture && picture->timer.active) {
                    glEndQuery(GL_TIME_ELAPSED);
                    picture->timer.active = false;
                }
                picture = nullptr;
            }
        } finish{measuring_};
        return draw();
    };
    auto& front = p.buffers[p.front];
    auto& back = p.buffers[1 - p.front];
    if (p.key != key || p.failed) {
        // Failed peel or plane draws cannot be kept or refined. Retry sharp.
        const bool retry = p.failed && p.key == key;
        p.row = p.strips = 0;
        p.pending = p.failed = false;
        if (!retry) {
            try { p.inputs = std::make_unique<VolumeInputs>(snap, proj, box); }
            catch (const std::bad_alloc&) { p.inputs.reset(); }
        }
        p.key = {};
        back.clear();
        if (!front.allocate(width, height)) {
            pictures_.erase(axes_index_);
            draw();
            return;
        }
        const int n = stride_override_ ? stride_override_ :
            volume_stride_for(full_ms, p.previous, volume_ss_, cells, p.timer.supported(), p.fixed_ms);
        struct Reset {
            RayGrid& grid;
            ~Reset() { grid.stride = 1; }
        } reset{rays_};
        if (!retry && n > 1 && rays_.prepare(width, height, n)) rays_.stride = n;
        last_stride_ = rays_.stride;
        if (!stride_override_) p.previous = last_stride_;
        const bool ok = measured(last_stride_ == 1 ? pixels : static_cast<double>(rays_.w) * rays_.h);
        if (!ok && last_stride_ == 1 && !retry) {
            pictures_.erase(axes_index_);
            return;
        }
        p.key = key;
        p.used = true;
        p.failed = !ok;
        if (!ok) return;
        front.take(x, y, 0, height);
        p.pending = last_stride_ > 1;
        return;
    }

    p.used = true;
    if (p.pending && !p.row && !strip_drawn_ && !back.allocate(width, height)) {
        back.clear();
        p.pending = false;
        if (draw()) front.take(x, y, 0, height);
        else p.failed = true;
        return;
    }
    if (!p.pending || strip_drawn_) {
        // A hit skips the normal marks for end_frame's resource sweep.
        for (auto& [_, c] : volume_cache_) if (c.slot == axes_index_) c.used = true;
        for (auto& [_, c] : isosurface_cache_) if (c.slot == axes_index_) c.used = true;
        front.put(x, y);
        return;
    }

    strip_drawn_ = true; // one strip per frame across all subplots
    // A reduced ray can cost much more than a full-grid ray. Switch to
    // full-resolution samples as soon as the first strip finishes.
    const double cost = p.full_ray > 0 ? p.full_ray : p.ms_per_ray;
    const double budget = std::max(2.0, 12.0 - p.strip_fixed);
    const int remaining = height - p.row, slots = 128 - p.strips;
    const int minimum = (remaining + slots - 1) / slots;
    const double rows = cost > 0 ? budget / (cost * width) : height / 32.0;
    const int lo = p.row, hi = lo + static_cast<int>(std::clamp<double>(std::round(rows), minimum, remaining));
    strip_ = {lo, width, hi - lo};
    struct Reset {
        Strip& strip;
        ~Reset() { strip = {}; }
    } reset{strip_};
    if (!measured(static_cast<double>(width) * (hi - lo))) {
        front.put(x, y);
        p.pending = false;
        p.failed = true;
        return;
    }
    back.take(x, y, lo, hi);
    ++p.strips;
    p.row = hi;
    if (hi == height) {
        p.front = 1 - p.front;
        p.pending = false;
        front.clear();
    }
    p.buffers[p.front].put(x, y);
}
} // namespace sextant
