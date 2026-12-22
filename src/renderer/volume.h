#pragma once
#include "axis_scale.h"
#include "plot_objects.h"
#include <array>
#include <cstdint>
#include <span>
#include <vector>

// What a volume's ray march reads besides the field: the axes as pieces in box
// space, how the values are stored, and the norm and opacity curve in stored units.
namespace sextant {
    // The opacity the default ramp reaches at vmax (VolumeOptions::opacity empty).
    inline constexpr float kVolumeRampPeak = 0.3f;

    // A stretch of one box axis inside one grid cell. The data coordinate runs
    // from fraction f0 to f1 of the cell; with w = 0..1 along the piece it is at
    // (exp(k w) - 1) / (exp(k) - 1) of the way, or at w when k is 0.
    struct VolumePiece {
        float p0, p1;
        int cell;
        float k, f0, f1;
    };

    // The part of `axis` inside the limits, ascending in box space (which is
    // `side` long and centred on 0). Empty when none of it is in view.
    std::vector<VolumePiece> volume_pieces(std::span<const double> axis, double lo, double hi,
                                           double side, const AxisScale& scale);

    // The drawn length of the whole axis, limits not applied (a log axis: from
    // its smallest sample above 0).
    double volume_extent(std::span<const double> axis, double lo, double hi, double side,
                         const AxisScale& scale);

    // Only changed axes need storage. Stream the samples twice on upload
    // (range, then encoding) rather than keeping a second field of doubles.
    struct VolumeGrid {
        std::array<std::size_t, 3> size{};
        std::array<std::vector<double>, 3> axes;
        bool reduced() const { return !axes[0].empty() || !axes[1].empty() || !axes[2].empty(); }
        void for_each_sample(const VolumePlot& v, auto emit) const {
            if (!reduced()) {
                for (double value : v.values) emit(value);
                return;
            }
            for (std::size_t i = 0; i < size[0]; ++i)
                for (std::size_t j = 0; j < size[1]; ++j)
                    for (std::size_t k = 0; k < size[2]; ++k) emit(mean(v, i, j, k));
        }
    private:
        double mean(const VolumePlot& v, std::size_t i, std::size_t j, std::size_t k) const;
    };
    VolumeGrid volume_grid(const VolumePlot& v, std::size_t side_limit, std::uint64_t bytes);

    // value = offset + stored * scale. `half`: a half float, for a log norm,
    // which needs relative precision; else 16-bit fixed point over the range.
    struct VolumeStore {
        bool half = false, gaps = false; // gaps: some value is not finite
        double offset = 0.0, scale = 1.0;
    };
    VolumeStore volume_store(const VolumePlot& v, const VolumeGrid& grid, bool half);

    // The norm and the curve over a coordinate q that is linear along the
    // colorbar: the stored value (linear), its log, the colormap position
    // (two-slope), or band index + fraction (boundaries).
    struct VolumeTransfer {
        int norm = 0;                             // 0 linear, 1 log, 2 two-slope, 3 boundaries
        std::array<float, 3> n{};                 // see k_volume_frag
        std::vector<std::array<float, 2>> curve;  // (q, alpha), ascending
        std::vector<std::array<float, 2>> bands;  // (stored boundary, colormap position)
        float step = 1.0f;                        // the largest q step that sees every bend
    };
    VolumeTransfer volume_transfer(const VolumeOptions& o, const ValueColoring& vc, const VolumeStore& store);
}
