#include "render_device.h"
#include <glad/glad.h>
// NANOVG_GL3_IMPLEMENTATION must be defined in exactly one TU — here.
#define NANOVG_GL3_IMPLEMENTATION
#include "nanovg_gl.h"
#include <algorithm>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace sextant {
    bool load_gl(GLLoadProc loader) {
        static std::mutex m;
        std::lock_guard<std::mutex> lock(m);
        // Loaded already, by the library or by a host: keep that table.
        if (glad_glGetString) return true;
        return gladLoadGLLoader(reinterpret_cast<GLADloadproc>(loader)) != 0;
    }

    RenderDevice::RenderDevice() {
        if (!glad_glGetString)
            throw std::runtime_error("RenderDevice: GL functions are not loaded "
                                     "(call load_gl() with the context current)");
        if (!GLAD_GL_VERSION_4_1)
            throw std::runtime_error("RenderDevice: needs OpenGL 4.1 or later");
        vg_ = nvgCreateGL3(NVG_ANTIALIAS | NVG_STENCIL_STROKES);
        if (!vg_) throw std::runtime_error("nvgCreateGL3 failed");
        renderer_ = std::make_unique<NvgRenderer>(vg_);
    }

    RenderDevice::~RenderDevice() {
        renderer_.reset();
        if (vg_) nvgDeleteGL3(vg_);
    }

    bool RenderDevice::release_export_data() {
        if (!used_) return false; // e.g. a batch of SVG groups uses only DataRenderer
        used_ = false;
        // The GL backend retains tessellation storage. The core can also
        // submit a large contour that flattens to very little geometry.
        const auto* gl = static_cast<const GLNVGcontext*>(nvgInternalParams(vg_)->userPtr);
        const std::size_t bytes = gl->cverts * sizeof(NVGvertex) + gl->cpaths * sizeof(GLNVGpath)
                                + gl->ccalls * sizeof(GLNVGcall)
                                + static_cast<std::size_t>(gl->cuniforms) * gl->fragSize
                                + renderer_->contour_command_bytes();
        if (bytes > 8 * 1024 * 1024) {
            RenderDevice fresh;
            std::swap(vg_, fresh.vg_);
            renderer_.swap(fresh.renderer_);
            return true;
        }

        // Glyph packing depends on earlier text. Different atlas coordinates
        // can round differently when filtering a rotated label on llvmpipe.
        // Give each export a fresh core (including FontStash), reusing the GL
        // backend. Transfer ownership only once both replacements exist.
        auto params = *nvgInternalParams(vg_);
        params.renderCreate = [](void*) { return 1; };
        params.renderDelete = nullptr;
        std::unique_ptr<NVGcontext, decltype(&nvgDeleteInternal)> core(nvgCreateInternal(&params), nvgDeleteInternal);
        if (!core) throw std::runtime_error("could not reset NanoVG after export");
        auto renderer = std::make_unique<NvgRenderer>(core.get());
        nvgInternalParams(core.get())->renderDelete = std::exchange(nvgInternalParams(vg_)->renderDelete, nullptr);
        renderer_ = std::move(renderer);
        nvgDeleteInternal(vg_);
        vg_ = core.release();
        return false;
    }

    void RenderDevice::begin_nvg_frame(int w, int h, float pixel_ratio) const {
        used_ = true;
        nvgBeginFrame(vg_, static_cast<float>(w), static_cast<float>(h),
                      pixel_ratio > 0.0f ? pixel_ratio : 1.0f);
    }

    PixelRect RenderDevice::pending_bounds(PlotRect frame, int w, int h, float ratio) const {
        const auto* gl = static_cast<const GLNVGcontext*>(nvgInternalParams(vg_)->userPtr);
        float right = frame.x + frame.w, bottom = frame.y + frame.h;
        // The backend queues tessellated vertices in logical pixels. Ignore
        // clipping here: overestimating only costs a cache miss.
        for (int i = 0; i < gl->nverts; ++i) {
            const auto& v = gl->verts[i];
            frame.x = std::min(frame.x, v.x);
            frame.y = std::min(frame.y, v.y);
            right = std::max(right, v.x);
            bottom = std::max(bottom, v.y);
        }
        // One physical pixel for antialiasing and viewport rounding.
        return pixel_clip(frame.x * ratio - 1, frame.y * ratio - 1,
                          right * ratio + 1, bottom * ratio + 1, w, h);
    }

    void RenderDevice::end_nvg_frame() const {
        nvgEndFrame(vg_);
    }
} // namespace sextant
