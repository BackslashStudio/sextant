#pragma once
#include "plot_objects.h"
#include "coord_transform.h"
#include "coord_transform3d.h"
#include "renderer/plot_rect.h"
#include <optional>
#include <vector>

namespace sextant {
class RenderDevice;
class DataRenderer;
class EventChannel;
struct FigureLayout;

// One axes' resolved layout for the frame just rendered, reused by pan/zoom and
// hit-testing so they match what was drawn.
struct AxesLayout {
    AxesSlot       slot;
    CoordTransform tr;

    // 3D cells only (`tr` is unused there): the projector the frame was drawn with.
    std::optional<Projector3D> proj3d;

    // The whole subplot including decorations; used for click selection and
    // the selection outline.
    PlotRect cell{};

    // 2D, a twinned cell (Axes::twinx()): each twin's layer (kLayerTwinX/Y) and
    // the transform it was drawn with, over the same frame.
    struct Twin {
        int layer = 0;
        CoordTransform tr;
    };
    std::vector<Twin> twins;
};

// The AxesLayout list for `layout`, one per cell in its order: what render_frame()
// hands back through `out_layout`, with no GL.
std::vector<AxesLayout> axes_layouts(const FigureLayout& layout);

// Renders fsnap into the currently bound framebuffer, laid out at target_w x
// target_h logical pixels (each at least 1), with `dev` on the current context.
// Only rasterization is scaled, by `pixel_ratio` -- the display scale times the
// supersample factor, so not necessarily whole -- and the caller must allocate
// the target at that scale (and filter any supersampling down). `out_layout`
// receives one entry per axes. `layout`, if given, is a precomputed layout at
// this size; null lays out afresh. Only interactive frames may report a
// shader failure through live_events and continue without the affected data.
void render_frame(RenderDevice& dev, DataRenderer& data,
                  const FigureSnapshot& fsnap, int target_w, int target_h,
                  float pixel_ratio = 1.0f,
                  std::vector<AxesLayout>* out_layout = nullptr,
                  const FigureLayout* layout = nullptr, EventChannel* live_events = nullptr,
                  int framebuffer_w = 0, int framebuffer_h = 0);
} // namespace sextant
