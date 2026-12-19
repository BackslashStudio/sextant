#include "contour.h"
#include "renderer/plane2d.h"
#include "text_metrics.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace sextant {
namespace {

struct Pt { float x, y; };

// Pixels of clear space either side of a label, inside the gap.
constexpr float kLabelPad = 3.0f;

// A line shorter than this many gaps keeps no label and is drawn whole.
constexpr float kMinLabelledLength = 1.8f;

constexpr float kPi     = 3.14159265358979f;
constexpr float kHalfPi = kPi * 0.5f;

// One level's worth of marching squares, appended to `out`.
void trace_level(const HeatmapPlot& hp, double level, ContourSet& out) {
    const int  nx    = hp.cols, ny = hp.rows;
    const bool lower = (hp.opts.origin == "lower");

    auto val = [&](int i, int j) -> double {
        const int row = lower ? i : (ny - 1 - i);
        return static_cast<double>(hp.data[static_cast<std::size_t>(row) * nx + j]);
    };

    // Edge identity, so shared crossings are the same entry and chaining is exact.
    const int h_count = ny * (nx - 1);
    auto h_id = [&](int i, int j) { return i * (nx - 1) + j; };
    auto v_id = [&](int i, int j) { return h_count + i * nx + j; };

    // Crossing point, interpolated along the edge (bit-identical from either
    // adjoining cell). Found in index space, emitted in data space via the
    // heatmap's extent. A mesh's crossing lies on the straight line between
    // the two centres (x_at() would bend at the edge between them).
    const bool mesh = hp.mesh();
    auto cx = [&](int j) { return 0.5 * (hp.x_edge(j) + hp.x_edge(j + 1)); };
    auto cy = [&](int i) { return 0.5 * (hp.y_edge(i) + hp.y_edge(i + 1)); };
    auto hpt = [&](int i, int j) {
        const double a = val(i, j), b = val(i, j + 1);
        const double t = (b != a) ? std::clamp((level - a) / (b - a), 0.0, 1.0) : 0.5;
        if (mesh)
            return Pt{ static_cast<float>(cx(j) + t * (cx(j + 1) - cx(j))), static_cast<float>(cy(i)) };
        return Pt{ static_cast<float>(hp.x_at(j + 0.5 + t)), static_cast<float>(hp.y_at(i + 0.5)) };
    };
    auto vpt = [&](int i, int j) {
        const double a = val(i, j), b = val(i + 1, j);
        const double t = (b != a) ? std::clamp((level - a) / (b - a), 0.0, 1.0) : 0.5;
        if (mesh)
            return Pt{ static_cast<float>(cx(j)), static_cast<float>(cy(i) + t * (cy(i + 1) - cy(i))) };
        return Pt{ static_cast<float>(hp.x_at(j + 0.5)), static_cast<float>(hp.y_at(i + 0.5 + t)) };
    };

    std::unordered_map<int, Pt>               pts;
    std::vector<std::pair<int, int>>          segs;   // (edge, edge)
    std::unordered_map<int, std::vector<int>> at;     // edge -> segment indices

    auto add_seg = [&](int ea, Pt pa, int eb, Pt pb) {
        pts.emplace(ea, pa);
        pts.emplace(eb, pb);
        const int s = static_cast<int>(segs.size());
        segs.emplace_back(ea, eb);
        at[ea].push_back(s);
        at[eb].push_back(s);
    };

    for (int i = 0; i + 1 < ny; ++i) {
        for (int j = 0; j + 1 < nx; ++j) {
            const double bl = val(i, j),     br = val(i, j + 1);
            const double tl = val(i + 1, j), tr = val(i + 1, j + 1);
            // A NaN corner leaves its square out (matplotlib's masked cells).
            if (std::isnan(bl) || std::isnan(br) || std::isnan(tl) || std::isnan(tr)) continue;

            const int idx = (bl >= level ? 1 : 0) | (br >= level ? 2 : 0)
                          | (tr >= level ? 4 : 0) | (tl >= level ? 8 : 0);
            if (idx == 0 || idx == 15) continue;   // wholly in or wholly out

            const int eB = h_id(i, j),     eT = h_id(i + 1, j);
            const int eL = v_id(i, j),     eR = v_id(i, j + 1);

            auto LB = [&] { add_seg(eL, vpt(i, j),     eB, hpt(i, j)); };
            auto BR = [&] { add_seg(eB, hpt(i, j),     eR, vpt(i, j + 1)); };
            auto LR = [&] { add_seg(eL, vpt(i, j),     eR, vpt(i, j + 1)); };
            auto RT = [&] { add_seg(eR, vpt(i, j + 1), eT, hpt(i + 1, j)); };
            auto BT = [&] { add_seg(eB, hpt(i, j),     eT, hpt(i + 1, j)); };
            auto LT = [&] { add_seg(eL, vpt(i, j),     eT, hpt(i + 1, j)); };

            switch (idx) {
                case 1:  case 14: LB(); break;
                case 2:  case 13: BR(); break;
                case 3:  case 12: LR(); break;
                case 4:  case 11: RT(); break;
                case 6:  case 9:  BT(); break;
                case 7:  case 8:  LT(); break;

                // Saddles: the centre value decides whether the two "inside"
                // corners are joined through the middle or are separate islands.
                case 5: {
                    const double c = (bl + br + tr + tl) * 0.25;
                    if (c >= level) { BR(); LT(); } else { LB(); RT(); }
                    break;
                }
                case 10: {
                    const double c = (bl + br + tr + tl) * 0.25;
                    if (c >= level) { LB(); RT(); } else { BR(); LT(); }
                    break;
                }
                default: break;
            }
        }
    }

    if (segs.empty()) return;

    // Chain segments into polylines, starting open chains at their ends so no
    // half is stranded as a separate line.
    std::vector<bool> used(segs.size(), false);

    auto walk = [&](std::size_t start_seg, int start_edge) {
        ContourLine line;
        line.level = level;
        int         e = start_edge;
        std::size_t s = start_seg;

        const Pt p0 = pts[e];
        line.x.push_back(p0.x);
        line.y.push_back(p0.y);
        for (;;) {
            used[s] = true;
            const int other = (segs[s].first == e) ? segs[s].second : segs[s].first;
            const Pt  p     = pts[other];
            line.x.push_back(p.x);
            line.y.push_back(p.y);
            e = other;

            std::size_t next = segs.size();
            for (int cand : at[e]) {
                if (!used[static_cast<std::size_t>(cand)]) {
                    next = static_cast<std::size_t>(cand);
                    break;
                }
            }
            if (next == segs.size()) break;
            s = next;
        }
        line.closed = (e == start_edge);
        out.push_back(std::move(line));
    };

    // Iterate in cell order (not hash order) so output is deterministic; the
    // SVG tests compare bytes.
    for (std::size_t s = 0; s < segs.size(); ++s) {
        if (used[s]) continue;
        if (at[segs[s].first].size() == 1)       walk(s, segs[s].first);
        else if (at[segs[s].second].size() == 1) walk(s, segs[s].second);
    }
    for (std::size_t s = 0; s < segs.size(); ++s)
        if (!used[s]) walk(s, segs[s].first);   // what is left is closed loops
}

} // namespace

ContourSet trace_contours(const HeatmapPlot& hp) {
    ContourSet out;
    // An image has colours, not values to trace.
    if (!hp.colormapped() || hp.rows < 2 || hp.cols < 2 || hp.opts.contours.empty())
        return out;
    if (hp.data.size() < static_cast<std::size_t>(hp.rows) * hp.cols) return out;
    for (double level : hp.opts.contours) trace_level(hp, level, out);
    return out;
}

std::string format_contour_level(double level) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%g", level);
    return buf;
}

ContourDraw plan_contours(const ContourSet& set, const ContourProjector& proj,
                          const HeatmapOptions& opts,
                          const std::string& font_path)
{
    return plan_contours(set, proj, opts.contour_labels, opts.contour_fontsize, font_path);
}

ContourDraw plan_contours(const ContourSet& set, const ContourProjector& proj,
                          bool labels, float fontsize, const std::string& font_path)
{
    ContourDraw out;
    std::vector<float> px, py, arc;
    const PlotRect& frame = proj.frame();

    for (std::size_t li = 0; li < set.size(); ++li) {
        const ContourLine& line = set[li];
        const std::size_t n = line.x.size();
        if (n < 2) continue;

        px.resize(n);
        py.resize(n);
        bool all_in_front = true;
        for (std::size_t i = 0; i < n; ++i) {
            const ContourProjector::Pt p = proj.at(static_cast<double>(line.x[i]),
                                                   static_cast<double>(line.y[i]));
            px[i] = p.x;
            py[i] = p.y;
            all_in_front = all_in_front && p.in_front;
        }
        // Drop a line with any vertex behind the eye (never on 2D/orthographic).
        if (!all_in_front) continue;

        // Cheap whole-line reject for fully offscreen lines.
        const auto [xlo, xhi] = std::minmax_element(px.begin(), px.end());
        const auto [ylo, yhi] = std::minmax_element(py.begin(), py.end());
        if (*xhi < frame.x || *xlo > frame.x + frame.w ||
            *yhi < frame.y || *ylo > frame.y + frame.h) continue;

        auto push_whole = [&] {
            ContourRun r;
            r.px.assign(px.begin(), px.begin() + static_cast<std::ptrdiff_t>(n));
            r.py.assign(py.begin(), py.begin() + static_cast<std::ptrdiff_t>(n));
            r.line = li;
            out.runs.push_back(std::move(r));
        };

        if (!labels) { push_whole(); continue; }

        // Arc length in pixels, since the gap must fit the text on screen.
        arc.resize(n);
        arc[0] = 0.0f;
        for (std::size_t i = 1; i < n; ++i)
            arc[i] = arc[i - 1] + std::hypot(px[i] - px[i - 1], py[i] - py[i - 1]);
        const float total = arc[n - 1];

        const std::string text = format_contour_level(line.level);
        const float gap = text_width(font_path, fontsize, text)
                        + 2.0f * kLabelPad;
        if (total < gap * kMinLabelledLength) { push_whole(); continue; }

        auto at_arc = [&](float s) -> Pt {
            if (s <= 0.0f)    return { px[0], py[0] };
            if (s >= total)   return { px[n - 1], py[n - 1] };
            const std::size_t k = static_cast<std::size_t>(
                std::lower_bound(arc.begin(), arc.begin() + static_cast<std::ptrdiff_t>(n), s)
                - arc.begin());
            const float seg = arc[k] - arc[k - 1];
            const float t   = seg > 0.0f ? (s - arc[k - 1]) / seg : 0.0f;
            return { px[k - 1] + (px[k] - px[k - 1]) * t,
                     py[k - 1] + (py[k] - py[k - 1]) * t };
        };

        auto push_range = [&](float s0, float s1) {
            ContourRun r;
            r.line = li;
            const Pt a = at_arc(s0);
            r.px.push_back(a.x);
            r.py.push_back(a.y);
            for (std::size_t i = 0; i < n; ++i)
                if (arc[i] > s0 && arc[i] < s1) { r.px.push_back(px[i]); r.py.push_back(py[i]); }
            const Pt b = at_arc(s1);
            r.px.push_back(b.x);
            r.py.push_back(b.y);
            if (r.px.size() >= 2) out.runs.push_back(std::move(r));
        };

        const float mid = total * 0.5f;
        const float s0  = mid - gap * 0.5f;
        const float s1  = mid + gap * 0.5f;
        push_range(0.0f, s0);
        push_range(s1, total);

        const Pt anchor = at_arc(mid);
        const Pt a = at_arc(s0), b = at_arc(s1);
        // Label angle: the chord across the gap, folded into [-pi/2, pi/2) so
        // text stays upright (both verticals read bottom to top).
        float angle = std::atan2(b.y - a.y, b.x - a.x);
        angle = std::fmod(angle + kHalfPi, kPi);
        if (angle < 0.0f) angle += kPi;
        angle -= kHalfPi;

        out.labels.push_back({ anchor.x, anchor.y, angle, text, li });
    }

    return out;
}

std::vector<PlaneContourDraw> plan_plane_contours(
    const Projector3D& proj, const std::vector<PlaneSnapshot>& planes,
    const std::string& font_path, ContourCache* cache,
    unsigned long long data_generation, int axes_index)
{
    std::vector<PlaneContourDraw> out;
    for (std::size_t pi = 0; pi < planes.size(); ++pi) {
        const PlaneSnapshot& pl = planes[pi];
        // Hidden planes have no contours.
        if (!plane_drawn(pl)) continue;
        // Contours can extend beyond the bounded sheet, even past the eye.
        if (proj.is_perspective() && !pl.sheet.heatmaps.empty() &&
            !plane_front_corners(proj, plane_raster(proj, pl.orient, pl.offset).p)) continue;
        for (std::size_t hi = 0; hi < pl.sheet.heatmaps.size(); ++hi) {
            const HeatmapPlot& hp = pl.sheet.heatmaps[hi];
            if (!object_shown(hp) || hp.opts.contours.empty() || hp.rows <= 0 || hp.cols <= 0) continue;

            // Cached in data space, so an orbit only re-projects.
            ContourSet traced;
            const ContourSet& set =
                cache ? cache->get(axes_index, static_cast<int>(pi),
                                   static_cast<int>(hi), data_generation, hp)
                      : (traced = trace_contours(hp));

            PlaneContourDraw d;
            d.draw = plan_contours(set, ContourProjector(proj, pl.orient, plane_offset(proj.transform(), pl.orient, pl.offset)),
                                   hp.opts, font_path);
            if (d.draw.runs.empty()) continue;
            d.color     = hp.opts.contour_color;
            d.linewidth = hp.opts.contour_linewidth;
            d.fontsize  = hp.opts.contour_fontsize;
            d.plane     = pi;
            d.plot      = hi;
            out.push_back(std::move(d));
        }
    }
    // Screen-space strokes and labels stay over the scene. Preserve the
    // original plane order within a group and its indices in the cache.
    std::stable_sort(out.begin(), out.end(), [&](const PlaneContourDraw& a, const PlaneContourDraw& b) {
        return planes[a.plane].opts.zorder < planes[b.plane].opts.zorder;
    });
    return out;
}

const ContourSet& ContourCache::get(int axes_index, int plane_index, int plot_index,
                                    unsigned long long data_generation,
                                    const HeatmapPlot& hp)
{
    const long long key = (static_cast<long long>(axes_index) << 40)
                        ^ (static_cast<long long>(static_cast<unsigned>(plane_index)) << 20)
                        ^ static_cast<long long>(static_cast<unsigned>(plot_index));
    Entry& e = entries_[key];

    const bool usable = data_generation != 0
                     && e.generation == data_generation
                     && e.levels == hp.opts.contours
                     && e.origin == hp.opts.origin
                     && e.rows == hp.rows && e.cols == hp.cols
                     && e.xrange.lo == hp.xrange.lo && e.xrange.hi == hp.xrange.hi
                     && e.yrange.lo == hp.yrange.lo && e.yrange.hi == hp.yrange.hi;
    if (!usable) {
        e.set        = trace_contours(hp);
        e.generation = data_generation;
        e.levels     = hp.opts.contours;
        e.origin     = hp.opts.origin;
        e.rows       = hp.rows;
        e.cols       = hp.cols;
        e.xrange     = hp.xrange;
        e.yrange     = hp.yrange;
    }
    return e.set;
}

} // namespace sextant
