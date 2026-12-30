#include "figure_layout.h"
#include "../axis_limits.h"
#include "../axis_placement.h"
#include "../fill_geometry.h"
#include "../rich_text.h"
#include "../tick_style.h"
#include "../ticker.h"
#include "marker_shape.h"
#include "../pie_geometry.h"
#include "../reference_lines.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <span>
#include <unordered_map>

namespace sextant {
    namespace {
        // Widest label in a tick list, at the axes' own label font.
        float widest_label(const std::vector<Tick>& ticks, const std::string& font_path, float fontsize) {
            float w = 0.0f;
            for (const auto& t: ticks)
                w = std::max(w, label_width(font_path, fontsize, t.label));
            return w;
        }

        // The tallest label in a tick list: the font's line height unless a label
        // has math reaching past it.
        float tallest_label(const std::vector<Tick>& ticks, const std::string& font_path, float fontsize) {
            float h = font_vmetrics(font_path, fontsize).line_height;
            for (const auto& t: ticks)
                h = std::max(h, label_vmetrics(font_path, fontsize, t.label).line_height);
            return h;
        }

        // A title's line height (its own extent when it has math).
        float title_height(const std::string& text, const std::string& font_path, float fontsize) {
            return label_vmetrics(font_path, fontsize, text).line_height;
        }

        std::string colorbar_number(float v) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.3g", static_cast<double>(v));
            return buf;
        }

        // An axis' drawn ticks (layout must measure these): set_xticks() ones
        // (relabelled by a tick format), or the scale's.
        std::vector<Tick> ticks_for(const std::optional<std::vector<Tick>>& override_,
                                    double lo, double hi, const AxisScale& s, const std::string& fmt,
                                    int target = kDefaultTickCount) {
            if (override_) return relabel_ticks(*override_, fmt);
            return scale_ticks(lo, hi, s, fmt, mathtext_on(), target);
        }

        // Minor positions, when the axis has them (AxesStyle::minor_xticks).
        std::vector<double> minors_for(const std::optional<bool>& on, const std::optional<std::vector<Tick>>& override_,
                                       double lo, double hi, const AxisScale& s, int target = kDefaultTickCount) {
            if (!on.value_or(!s.linear())) return {};
            return scale_minor_ticks(lo, hi, s, override_.has_value(), override_ ? kDefaultTickCount : target);
        }

        // Plain single lines keep their original anchors. Otherwise measure the
        // whole block once and use its projected box for both fit and placement.
        struct TickBlocks {
            struct Block { TextDraw text; float w, h; };
            std::vector<Block> blocks;
            float width = 0.0f, height = 0.0f;
        };

        // Filter the layout's copy before choosing anchors. Snap accepted roundoff
        // to the edge so marks, grid lines and labels all use the same position.
        void clip_ticks(std::vector<Tick>& ticks, double lo, double hi, const AxisScale& s) {
            if (lo > hi) std::swap(lo, hi);
            const double a = s.fwd(lo), b = s.fwd(hi);
            const double slack = std::isfinite(b - a) ? (b - a) * 1e-7 : 0.0;
            std::erase_if(ticks, [&](const Tick& t) {
                if (t.value >= lo && t.value <= hi) return false;
                if (s.kind == Scale::Symlog) {
                    // A compressed centre can put even opposite signs within
                    // the pixel slack. Only snap near the actual data edge.
                    const double edge = t.value < lo ? lo : hi;
                    if (std::abs(t.value - edge) > std::abs(edge) * 1e-7) return true;
                }
                const double v = s.fwd_strict(t.value);
                return !(std::isfinite(v) && v >= a - slack && v <= b + slack);
            });
            for (auto& t : ticks) t.value = std::clamp(t.value, lo, hi);
        }

        TickBlocks tick_blocks(const std::vector<Tick>& ticks, const std::string& font, const TickLook& k, TickAxis axis) {
            TickBlocks out;
            if (k.rotation == 0.0f && std::none_of(ticks.begin(), ticks.end(), [](const Tick& t) {
                    return t.label.find('\n') != std::string::npos;
                })) {
                if (!ticks.empty()) out.height = tallest_label(ticks, font, k.label_fontsize);
                if (axis == TickAxis::Y) out.width = widest_label(ticks, font, k.label_fontsize);
                return out;
            }
            out.blocks.reserve(ticks.size());
            for (const auto& t : ticks) {
                TextDraw d = plan_tick_label(t.label, font, k.label_fontsize, k.label_color, k.rotation);
                const float cs = std::abs(std::cos(d.angle)), sn = std::abs(std::sin(d.angle));
                const float w = cs * d.box.w + sn * d.box.h, h = sn * d.box.w + cs * d.box.h;
                out.width = std::max(out.width, w);
                out.height = std::max(out.height, h);
                out.blocks.push_back({std::move(d), w, h});
            }
            return out;
        }

        struct CellPrep {
            ResolvedLimits limits;
            std::vector<Tick> xticks, yticks;
            // 2D only: minor tick positions.
            std::vector<double> xminor, yminor;
            TickBlocks xblocks, yblocks;

            // Axis line placement; add_furniture() needs it to know where labels reach.
            AxisPlacement xaxis, yaxis;

            // 2D: whether each axis draws its tick labels (AxesStyle::show_xtick_labels,
            // resolved against the share groups by prepare_all()).
            bool xlabels = true, ylabels = true;

            // 2D, a twinned cell: this layer (0 = the cell's own axes) and where its
            // axis titles go (a twinx's y title on the right, a twiny's x title on top).
            int layer = 0;
            bool ytitle_right = false, xtitle_top = false;
            // The cell's twins, on the cell's own prep only.
            std::vector<CellPrep> twins, secondary;

            float mark_reach(const TickLook& look, bool x) const {
                if (!(x ? xminor : yminor).empty()) {
                    if (decoration) return std::max(look.length, look.minor_length);
                    if ((x ? xaxis : yaxis).high)
                        for (const auto& edge : secondary)
                            if (edge.decoration->xaxis_on == x) return std::max(look.length, look.minor_length);
                }
                return look.length;
            }
            std::shared_ptr<const RenderSnapshot> decoration;

            // 3D only: z ticks, every axis' minors and the data->box transform,
            // resolved once.
            bool is_3d = false;
            std::vector<Tick> zticks;
            MinorTicks3D minors3;
            Transform3D tf3;

            // Polar only: the frame's map; xticks are the spokes (degrees),
            // yticks the rings.
            bool polar = false;
            PolarMap pmap;
        };

        // An axis forced to a frame edge, whatever its AxisPosition and pin say
        // (a twinned pair, see Axes::twinx()). `lo`/`hi`: the other axis' limits.
        AxisPlacement edge_axis(bool high, double lo, double hi) {
            AxisPlacement a;
            a.pos = high ? hi : lo;
            a.high = high;
            return a;
        }

        void measure_tick_labels(CellPrep& p, const RenderSnapshot& snap) {
            const auto& st = snap.axes_style;
            const auto& limits = p.limits;
            const TickLook xk = tick_look(st, TickAxis::X), yk = tick_look(st, TickAxis::Y);
            clip_ticks(p.xticks, limits.xmin, limits.xmax, snap.xscale);
            clip_ticks(p.yticks, limits.ymin, limits.ymax, snap.yscale);
            p.xblocks = tick_blocks(p.xticks, st.font_path, xk, TickAxis::X);
            p.yblocks = tick_blocks(p.yticks, st.font_path, yk, TickAxis::Y);
        }

        // Generate and format in secondary units. Only the positions go back
        // through the inverse: the host's transform does all pixel placement.
        void secondary_ticks(CellPrep& p, const detail::SecondaryData& a, const AxisScale& host) {
            const auto& l = p.limits;
            const double first = a.x ? l.xmin : l.ymin, last = a.x ? l.xmax : l.ymax;
            double lo = std::min(first, last), hi = std::max(first, last);
            if (!a.intersect(lo, hi)) return;
            const auto u = a.transform.forward(lo), v = a.transform.forward(hi);
            if ((!u || !v) && !a.ticks) return;
            const int target = std::min(a.count, 10000);
            // A base arbitrarily close to one can put billions of powers
            // in view. Thin before the ticker enumerates minors or casts
            // exponents to int. The new powers are a subset of the old ones.
            auto spacing = a.scale;
            bool powers = mathtext_on();
            std::string format = a.format;
            if (!spacing.linear() && u && v && spacing.base < 1.02) {
                // The ordinary %g base label can round a near-unit base to
                // one. Show the actual tick values, not misleading powers.
                if (spacing.base < 1.00001 && format.empty()) format = "%.17g";
                const double high = std::max(std::abs(*u), std::abs(*v));
                const double low = spacing.kind == Scale::Log ? std::min(*u, *v) : spacing.linthresh;
                if (high > 0 && low > 0) {
                    const double extent = std::max(std::abs(std::log(low)), std::abs(std::log(high)));
                    const double stride = std::ceil(extent / (40000 * std::log(spacing.base)));
                    if (stride > 1) {
                        spacing.base = std::pow(spacing.base, stride);
                        powers = false; // show values, not powers of a substituted base
                    }
                }
            }
            auto& ticks = a.x ? p.xticks : p.yticks;
            auto& minors = a.x ? p.xminor : p.yminor;
            const auto map = [&](double value, bool generated) -> std::optional<double> {
                if (!std::isfinite(value) || !a.scale.valid(value)) return {};
                const auto primary = a.transform.inverse(value);
                if (primary && *primary >= lo && *primary <= hi) return primary;
                // Only a rounded table boundary can lack an inverse. For a
                // defined position bound the displacement in host scale space.
                if (!primary && !generated) return {};
                if (primary && !host.valid(*primary)) return {};
                const auto close = [&](double edge) {
                    if (!primary) return a.table_endpoint(edge);
                    const double pos = host.fwd(*primary), bound = host.fwd(edge);
                    const double span = host.fwd(hi) * 1e-9 - host.fwd(lo) * 1e-9;
                    return std::isfinite(pos) && std::isfinite(bound) && std::isfinite(span)
                           && std::abs(pos - bound) <= std::max(span, std::abs(bound) * 0x1p-48);
                };
                // The ticker's first + k * step can land just beyond a closed
                // endpoint (e.g. 6 * .05). Never extend an explicit domain.
                if (generated && u && v && *u != *v && (value < std::min(*u, *v) || value > std::max(*u, *v))) {
                    // Never snap zero into a one-sided interval: it may be
                    // an undefined reciprocal, not a rounded table endpoint.
                    if (value == 0) return {};
                    // Bound arithmetic error by the scale of the operands in
                    // first + k * step, not by the ticker's looser view margin.
                    const double tol = (spacing.linear() ? std::max(std::abs(*u), std::abs(*v))
                                                         : std::abs(value)) * 0x1p-50;
                    if (std::isfinite(tol) && std::abs(value - *u) <= tol && close(lo)) return lo;
                    if (std::isfinite(tol) && std::abs(value - *v) <= tol && close(hi)) return hi;
                }
                // A rounded secondary endpoint (e.g. 32.45 F) can lose many
                // primary ulps when the offset is subtracted. Bracket it with
                // the next representable secondary value toward the interior.
                // Never snap a visibly off-screen inverse: a huge offset can
                // make even one secondary ulp span much of the host view.
                if (primary && u && v && *u != *v && (value == *u || value == *v)) {
                    const bool lower = value == *u;
                    const double edge = lower ? lo : hi;
                    const auto inner = a.transform.inverse(std::nextafter(value, lower ? *v : *u));
                    if (inner && (lower ? *inner >= edge : *inner <= edge) && close(edge))
                        return edge;
                }
                return {};
            };
            // Explicit ticks still have a usable inverse if a view endpoint overflows.
            auto candidates = a.ticks ? relabel_ticks(*a.ticks, a.format)
                                      : scale_ticks(*u, *v, spacing, format, powers, target, true);
            for (auto& t : candidates) {
                if (const auto pos = map(t.value, !a.ticks)) {
                    t.value = *pos;
                    ticks.push_back(std::move(t));
                }
            }
            if (u && v)
                for (double m : minors_for(a.style.minor_ticks, a.ticks, *u, *v, spacing, target))
                    if (const auto pos = map(m, true)) minors.push_back(*pos);
            // Keep secondary ticks in visual order.
            if (a.ticks)
                std::stable_sort(ticks.begin(), ticks.end(), [first, last](const Tick& lhs, const Tick& rhs) {
                    return first < last ? lhs.value < rhs.value : lhs.value > rhs.value;
                });
            else if (first > last) std::reverse(ticks.begin(), ticks.end());
        }

        CellPrep prepare_secondary(const RenderSnapshot& host, const ResolvedLimits& l,
                                   const detail::SecondaryData& a) {
            CellPrep p;
            p.limits = l;
            p.xaxis = edge_axis(true, l.ymin, l.ymax);
            p.yaxis = edge_axis(true, l.xmin, l.xmax);
            p.xtitle_top = p.ytitle_right = true;
            p.xlabels = p.ylabels = a.style.show_tick_labels;
            if (a.style.show_ticks) secondary_ticks(p, a, a.x ? host.xscale : host.yscale);

            // Adapt the single edge to the same measurement and drawing paths
            // as an ordinary axis, without adding a navigable layer.
            auto edge = std::make_shared<RenderSnapshot>();
            edge->xscale = host.xscale;
            edge->yscale = host.yscale;
            edge->xaxis_on = a.x;
            edge->yaxis_on = !a.x;
            (a.x ? edge->xtitle : edge->ytitle) = a.title;
            auto& st = edge->axes_style;
            const auto& look = a.style;
            st.show_xticks = !p.xticks.empty() || !p.xminor.empty();
            st.show_yticks = !p.yticks.empty() || !p.yminor.empty();
            st.tick_color = look.tick_color;
            st.tick_length = look.tick_length;
            st.tick_linewidth = look.tick_linewidth;
            st.minor_tick_length = look.minor_tick_length;
            st.label_color = look.label_color;
            st.label_fontsize = look.label_fontsize;
            st.xtick_rotation = st.ytick_rotation = look.tick_rotation;
            st.xtitle_color = st.ytitle_color = look.title_color;
            st.xtitle_fontsize = st.ytitle_fontsize = look.title_fontsize;
            st.font_path = look.font_path;
            measure_tick_labels(p, *edge);
            p.decoration = std::move(edge);
            return p;
        }

        // `limits` from resolve_figure_limits(), which sees share groups whole.
        CellPrep prepare(const RenderSnapshot& snap, const ResolvedLimits& limits) {
            CellPrep p;
            p.limits = limits;
            const auto& st = snap.axes_style;
            // Bound work and the stride arithmetic even for an INT_MAX request.
            constexpr int max_target = 10000;
            const int nx = std::min(snap.xtick_count, max_target), ny = std::min(snap.ytick_count, max_target);
            p.xticks = ticks_for(snap.xticks_override, limits.xmin, limits.xmax, snap.xscale, snap.xtick_format, nx);
            p.yticks = ticks_for(snap.yticks_override, limits.ymin, limits.ymax, snap.yscale, snap.ytick_format, ny);
            p.xminor = minors_for(st.minor_xticks, snap.xticks_override, limits.xmin, limits.xmax, snap.xscale, nx);
            p.yminor = minors_for(st.minor_yticks, snap.yticks_override, limits.ymin, limits.ymax, snap.yscale, ny);
            measure_tick_labels(p, snap);
            if (snap.axis_on)
                for (const auto& a : snap.secondary)
                    if (a.visible) p.secondary.push_back(prepare_secondary(snap, limits, a));
            p.xaxis = place_axis(st.xaxis_y, st.origin_y, p.limits.ymin, p.limits.ymax, snap.yscale);
            p.yaxis = place_axis(st.yaxis_x, st.origin_x, p.limits.xmin, p.limits.xmax, snap.xscale);
            return p;
        }

        // A layer of a twinned cell: as prepare(), with the twinned axes on fixed
        // edges -- the cell's own y on the left and its twinx's on the right, its
        // own x at the bottom and its twiny's on top.
        CellPrep prepare_layer(const RenderSnapshot& snap, const ResolvedLimits& limits, int layer,
                               bool has_twinx, bool has_twiny) {
            CellPrep p = prepare(snap, limits);
            p.layer = layer;
            const ResolvedLimits& l = p.limits;
            if (layer == kLayerTwinX || (layer == 0 && has_twinx))
                p.yaxis = edge_axis(layer == kLayerTwinX, l.xmin, l.xmax);
            if (layer == kLayerTwinY || (layer == 0 && has_twiny))
                p.xaxis = edge_axis(layer == kLayerTwinY, l.ymin, l.ymax);
            p.ytitle_right = layer == kLayerTwinX;
            p.xtitle_top = layer == kLayerTwinY;
            return p;
        }

        // The cell's own axes prepared again over other limits (Datalim's
        // widened ones), keeping what prepare_all() resolved across the grid.
        CellPrep reprepare(const FigureAxesSnapshot& fa, const RenderSnapshot& snap, const CellPrep& was,
                           const ResolvedLimits& limits) {
            bool tx = false, ty = false;
            for (const TwinSnapshot& t: fa.twins) {
                tx = tx || t.layer == kLayerTwinX;
                ty = ty || t.layer == kLayerTwinY;
            }
            CellPrep p = fa.twins.empty() ? prepare(snap, limits) : prepare_layer(snap, limits, 0, tx, ty);
            p.xlabels = was.xlabels;
            p.ylabels = was.ylabels;
            return p;
        }

        CellPrep prepare(const RenderSnapshotPolar& snap, const ResolvedLimits& limits) {
            CellPrep p;
            p.limits = limits;
            const Range rl{limits.ymin, limits.ymax};
            p.polar = true;
            p.pmap = polar_map(snap.view, rl);
            p.xticks = polar_theta_ticks(snap);
            p.yticks = polar_r_ticks(snap, rl);
            return p;
        }

        // Once per frame (auto_scale3d() is O(N)).
        CellPrep prepare(const RenderSnapshot3D& snap, const ResolvedLimits&) {
            CellPrep p;
            p.is_3d = true;
            const ResolvedLimits3D l = resolve_limits(snap);
            const double xmin = l.xmin, xmax = l.xmax, ymin = l.ymin, ymax = l.ymax;
            const double zmin = l.zmin, zmax = l.zmax;
            p.limits = {xmin, xmax, ymin, ymax};
            p.xticks = ticks_for(snap.xticks_override, xmin, xmax, snap.xscale, snap.xtick_format);
            p.yticks = ticks_for(snap.yticks_override, ymin, ymax, snap.yscale, snap.ytick_format);
            p.zticks = ticks_for(snap.zticks_override, zmin, zmax, snap.zscale, snap.ztick_format);
            const auto& sty = snap.axes_style;
            p.minors3.x = minors_for(sty.minor_xticks, snap.xticks_override, xmin, xmax, snap.xscale);
            p.minors3.y = minors_for(sty.minor_yticks, snap.yticks_override, ymin, ymax, snap.yscale);
            p.minors3.z = minors_for(sty.minor_zticks, snap.zticks_override, zmin, zmax, snap.zscale);
            // Axes3D::set_aspect(): Equal sizes the box from the spans.
            const BoxAspect box = box_sides(snap.aspect_mode, snap.aspect,
                                            snap.xscale.fwd(xmax) - snap.xscale.fwd(xmin),
                                            snap.yscale.fwd(ymax) - snap.yscale.fwd(ymin),
                                            snap.zscale.fwd(zmax) - snap.zscale.fwd(zmin));
            p.tf3 = {xmin, xmax, ymin, ymax, zmin, zmax, box, snap.xscale, snap.yscale, snap.zscale};
            return p;
        }

        // Where an interior axis line sits across the frame, as a fraction from
        // the low edge (bottom for an x axis, left for a y one).
        float line_fraction(double pos, double lo, double hi, const AxisScale& s) {
            const double a = s.fwd(lo), b = s.fwd(hi);
            const double f = axis_fraction(s.fwd(pos), a, b);
            return std::isfinite(f) ? static_cast<float>(std::clamp(f, 0.0, 1.0)) : 0.0f;
        }

        // One layer's furniture, added into its cell's measure: ticks and tick
        // labels as reach past the frame (cell_a), the x/y titles beyond them
        // (cell_o). The axes title is a separate band (title_band()). A 3D cell
        // has neither: its labels sit inside the frame, in the Box3DStyle::margin
        // fraction (their position depends on the camera fit).
        // A polar cell's: the θ labels all round the frame (the r labels
        // sit inside it).
        void add_polar_furniture(const RenderSnapshot& snap, const CellPrep& prep, CellMeasure& m) {
            const auto& st = snap.axes_style;
            if (!snap.axis_on || !st.show_xticks || prep.xticks.empty()) return;
            const TickLook k = tick_look(st, TickAxis::X);
            const float w = widest_label(prep.xticks, st.font_path, k.label_fontsize);
            const float h = tallest_label(prep.xticks, st.font_path, k.label_fontsize);
            const auto grow = [](float& to, float v) { to = std::max(to, v); };
            grow(m.reach_l.fixed, kPolarLabelGap + w);
            grow(m.reach_r.fixed, kPolarLabelGap + w);
            grow(m.reach_t.fixed, kPolarLabelGap + h);
            grow(m.reach_b.fixed, kPolarLabelGap + h);
        }

        void add_furniture(const RenderSnapshot& snap, const CellPrep& prep, CellMeasure& m) {
            if (prep.polar) {
                add_polar_furniture(snap, prep, m);
                return;
            }
            const auto& st = snap.axes_style;
            // Axes::set_axis_visible(false): no ticks, labels or x/y titles.
            // set_xaxis_visible(false): the same, for that axis.
            const bool ax = snap.axis_on && snap.xaxis_on, ay = snap.axis_on && snap.yaxis_on;
            const bool sx = ax && st.show_xticks, sy = ay && st.show_yticks;
            const bool xl = sx && prep.xlabels, yl = sy && prep.ylabels;
            const TickLook xk = tick_look(st, TickAxis::X), yk = tick_look(st, TickAxis::Y);
            const auto grow = [](float& to, float v) { to = std::max(to, v); };

            // The tick band goes on the side its labels fall. A hidden axis
            // (AxesStyle::show_xticks/show_yticks) has none, and hidden labels
            // (show_xtick_labels) leave the marks only.
            const float x_clear = prep.decoration ? m.secondary_top : 0.0f;
            const float y_clear = prep.decoration ? m.secondary_right : 0.0f;
            const float x_mark = prep.mark_reach(xk, true), y_mark = prep.mark_reach(yk, false);
            const float x_band = !sx ? 0.0f
                                 : xl ? x_clear + x_mark + kTickLabelGap + prep.xblocks.height
                                      : x_clear + x_mark;
            const float y_band = !sy ? 0.0f
                                 : yl ? y_clear + y_mark + kTickLabelGap + prep.yblocks.width
                                      : y_clear + y_mark;

            // On a frame edge the band lies outside it; an interior axis (always
            // labelled on its low side) reaches out only past what lies between
            // its line and that edge.
            const ResolvedLimits& l = prep.limits;
            if (x_band > 0.0f) {
                if (!prep.xaxis.interior) grow((prep.xaxis.high ? m.reach_t : m.reach_b).fixed, x_band);
                else m.reach_b.pokes.push_back({x_band, line_fraction(prep.xaxis.pos, l.ymin, l.ymax, snap.yscale)});
            }
            if (y_band > 0.0f) {
                if (!prep.yaxis.interior) grow((prep.yaxis.high ? m.reach_r : m.reach_l).fixed, y_band);
                else m.reach_l.pokes.push_back({y_band, line_fraction(prep.yaxis.pos, l.xmin, l.xmax, snap.xscale)});
            }

            // End x labels are centred on the frame corners and hang half outside
            // (wherever the axis line is); likewise the outermost y labels at the
            // top and bottom edges.
            if (xl && !prep.xblocks.blocks.empty()) {
                // Overrides need not be ordered. Allow for the widest block at either end.
                grow(m.reach_l.fixed, prep.xblocks.width * 0.5f);
                grow(m.reach_r.fixed, prep.xblocks.width * 0.5f);
            } else if (xl && !prep.xticks.empty()) {
                const auto half = [&](const Tick& t) { return label_width(st.font_path, xk.label_fontsize, t.label) * 0.5f; };
                if (snap.xticks_override || prep.decoration) {
                    // A wide label just inside an edge can overhang a shorter
                    // end label. Subtract its distance as the frame is fitted.
                    for (const auto& t : prep.xticks) {
                        const float w = half(t);
                        const float f = line_fraction(t.value, l.xmin, l.xmax, snap.xscale);
                        if (m.secondary_stamps.second) grow(m.secondary_right, w);
                        if (f == 0) grow(m.reach_l.fixed, w);
                        else if (w > m.reach_l.fixed) m.reach_l.pokes.push_back({w, f});
                        if (f == 1) grow(m.reach_r.fixed, w);
                        else if (w > m.reach_r.fixed) m.reach_r.pokes.push_back({w, 1 - f});
                    }
                } else {
                    grow(m.reach_l.fixed, half(prep.xticks.front()));
                    grow(m.reach_r.fixed, half(prep.xticks.back()));
                }
            }
            if (yl) {
                const float ylabel_lh = prep.yblocks.height;
                grow(m.reach_t.fixed, ylabel_lh * 0.5f);
                grow(m.reach_b.fixed, ylabel_lh * 0.5f);
            }

            // Titles don't move with an interior axis: they stay outside cell_a.
            if (ay && !snap.ytitle.empty())
                grow(prep.ytitle_right ? m.titles.right : m.titles.left,
                     kTitleGap + title_height(snap.ytitle, st.font_path, st.ytitle_fontsize));
            if (ax && !snap.xtitle.empty())
                grow(prep.xtitle_top ? m.titles.top : m.titles.bottom,
                     kTitleGap + title_height(snap.xtitle, st.font_path, st.xtitle_fontsize));
        }

        float title_band(const std::string& title, const AxesStyle& st) {
            return title.empty()
                       ? 0.0f
                       : title_height(title, st.font_path, st.title_fontsize) + kTitleGap;
        }

        // A 2D cell's share group id on one axis for layer k (0 = its own axes,
        // 1 + n its twin n); 0 = none or no such layer.
        unsigned long long layer_share(const FigureAxesSnapshot& fa, std::size_t k, bool x) {
            const RenderSnapshot* s = fa.snap2d();
            if (!s) return 0;
            if (k > 0) {
                if (k > fa.twins.size()) return 0;
                s = &fa.twins[k - 1].snap;
            }
            return x ? s->xshare : s->yshare;
        }

        bool holds_share(const FigureAxesSnapshot& fa, unsigned long long id, bool x) {
            if (!id) return false;
            for (std::size_t k = 0; k <= fa.twins.size(); ++k)
                if (layer_share(fa, k, x) == id) return true;
            return false;
        }

        // Whether cells i and j hold one share group on that axis.
        bool cells_share(const FigureSnapshot& fsnap, std::size_t i, std::size_t j, bool x) {
            const FigureAxesSnapshot& a = fsnap.axes[i];
            for (std::size_t k = 0; k <= a.twins.size(); ++k)
                if (holds_share(fsnap.axes[j], layer_share(a, k, x), x)) return true;
            return false;
        }

        // The grid line a cell's edge lies on: its first (`low`) or last column
        // (`x`), or row.
        int edge_line(const AxesSlot& s, bool x, bool low) {
            return x ? (low ? s.col0() : s.col1()) : (low ? s.row0() : s.row1());
        }

        // Whether a cell may align with others: 2D without set_aspect() (never
        // set on a twin).
        bool may_align(const FigureAxesSnapshot& fa) {
            const RenderSnapshot* s = fa.snap2d();
            return !fa.slot.is_free() && s && !(s->aspect.ratio > 0.0) && !fa.snappolar();
        }

        // Frames that keep one edge together, as a group id per cell (a cell
        // alone is its own group). Two cells join when all of these hold, and
        // groups join through a common member:
        //   - they hold one share group on that axis (twins included);
        //   - that edge lies on the same grid line (left: the first column;
        //     right: the last; top/bottom likewise by row);
        //   - neither has set_aspect() (may_align(); 3D never aligns).
        // Tick-label hiding (resolve_tick_labels()) follows the same groups.
        std::vector<std::size_t> edge_groups(const FigureSnapshot& fsnap, bool x, bool low) {
            const auto& cells = fsnap.axes;
            std::vector<std::size_t> up(cells.size());
            for (std::size_t i = 0; i < up.size(); ++i) up[i] = i;
            const auto find = [&](std::size_t i) {
                while (up[i] != i) i = up[i] = up[up[i]];
                return i;
            };
            for (std::size_t i = 0; i < cells.size(); ++i) {
                if (!may_align(cells[i])) continue;
                for (std::size_t j = i + 1; j < cells.size(); ++j) {
                    if (!may_align(cells[j]) || edge_line(cells[i].slot, x, low) != edge_line(cells[j].slot, x, low)
                        || !cells_share(fsnap, i, j, x))
                        continue;
                    up[find(j)] = find(i);
                }
            }
            for (std::size_t i = 0; i < up.size(); ++i) up[i] = find(i);
            return up;
        }

        // AxesStyle::show_xtick_labels/show_ytick_labels: unset hides an axis'
        // labels when they face another member of its share group across the
        // grid whose frame is aligned with this one (edge_groups(): an edge on
        // the same grid line, no set_aspect() on either) -- x labels at the
        // bottom (top) with a member in a lower (higher) row, y labels at the
        // left (right) with one in a column to the left (right). An interior
        // axis keeps its labels; axes in the same cell don't count.
        void resolve_tick_labels(const FigureSnapshot& fsnap, std::vector<CellPrep>& prep) {
            const auto& cells = fsnap.axes;
            const std::vector<std::size_t> xl = edge_groups(fsnap, true, true), xr = edge_groups(fsnap, true, false);
            const std::vector<std::size_t> yt = edge_groups(fsnap, false, true), yb = edge_groups(fsnap, false, false);
            for (std::size_t i = 0; i < cells.size(); ++i) {
                const RenderSnapshot* host = cells[i].snap2d();
                if (!host) continue;
                const AxesSlot& a = cells[i].slot;
                // Each layer on its own: a twin's axis faces the members of its own
                // groups in other cells.
                const auto resolve = [&](const RenderSnapshot& s, CellPrep& p) {
                    const auto faces_member = [&](bool x) {
                        const unsigned long long id = x ? s.xshare : s.yshare;
                        const AxisPlacement& pl = x ? p.xaxis : p.yaxis;
                        if (a.is_free() || !id || pl.interior) return false;
                        for (std::size_t j = 0; j < cells.size(); ++j) {
                            if (j == i || !holds_share(cells[j], id, x)) continue;
                            const bool aligned = x ? (xl[i] == xl[j] && xr[i] == xr[j])
                                                   : (yt[i] == yt[j] && yb[i] == yb[j]);
                            if (!aligned) continue;
                            const AxesSlot& b = cells[j].slot;
                            if (x ? (pl.high ? b.row1() < a.row0() : b.row0() > a.row1())
                                  : (pl.high ? b.col0() > a.col1() : b.col1() < a.col0()))
                                return true;
                        }
                        return false;
                    };
                    const AxesStyle& st = s.axes_style;
                    p.xlabels = st.show_xtick_labels.value_or(!faces_member(true));
                    p.ylabels = st.show_ytick_labels.value_or(!faces_member(false));
                };
                resolve(*host, prep[i]);
                for (std::size_t k = 0; k < cells[i].twins.size(); ++k)
                    resolve(cells[i].twins[k].snap, prep[i].twins[k]);
            }
        }

        std::vector<CellPrep> prepare_all(const FigureSnapshot& fsnap) {
            std::vector<CellPrep> prep;
            prep.reserve(fsnap.axes.size());
            const std::vector<ResolvedLimits> limits = resolve_figure_limits(fsnap);
            std::size_t at = 0;   // cell i's own axes in `limits`; its twins follow
            for (std::size_t i = 0; i < fsnap.axes.size(); ++i) {
                const FigureAxesSnapshot& fa = fsnap.axes[i];
                const std::size_t first = at;
                at += 1 + fa.twins.size();
                if (fa.twins.empty()) {
                    prep.push_back(std::visit([&](const auto& s) { return prepare(s, limits[first]); },
                                              fa.snap));
                    continue;
                }
                bool tx = false, ty = false;
                for (const TwinSnapshot& t: fa.twins) {
                    tx = tx || t.layer == kLayerTwinX;
                    ty = ty || t.layer == kLayerTwinY;
                }
                CellPrep p = prepare_layer(*fa.snap2d(), limits[first], 0, tx, ty);
                for (std::size_t k = 0; k < fa.twins.size(); ++k)
                    p.twins.push_back(prepare_layer(fa.twins[k].snap, limits[first + 1 + k], fa.twins[k].layer,
                                                    tx, ty));
                prep.push_back(std::move(p));
            }
            resolve_tick_labels(fsnap, prep);
            return prep;
        }

        // Every colorbar request measured, for 2D and 3D alike (forward and inverse
        // layout must agree). Blocks are summed per bar since number widths differ;
        // beside a horizontal bar the numbers cost a line height.
        void fill_colorbars(CellDecorations& d, const std::vector<ColorbarRequest>& reqs,
                            const ColorbarOptions& cb) {
            const bool horizontal = cb.anchor == ColorbarAnchor::Top
                                    || cb.anchor == ColorbarAnchor::Bottom;
            const float lh = font_vmetrics(cb.font_path, cb.fontsize).line_height;
            d.colorbars.reserve(reqs.size());
            for (const ColorbarRequest& r: reqs) {
                float num = horizontal
                                ? lh
                                : std::max(text_width(cb.font_path, cb.fontsize, colorbar_number(r.vmax)),
                                           text_width(cb.font_path, cb.fontsize, colorbar_number(r.vmin)));
                // A stepped bar's labels are its boundaries: the widest of them.
                if (!horizontal)
                    for (double b: r.bounds)
                        num = std::max(num, text_width(cb.font_path, cb.fontsize,
                                                       colorbar_number(static_cast<float>(b))));
                // The name costs a line height beside a vertical bar too (drawn
                // rotated along it), outboard of the numbers.
                const float name = r.name.empty()
                                       ? 0.0f
                                       : kColorbarLabelGap + title_height(r.name, cb.font_path, cb.fontsize);
                const float block = std::max(0.0f, cb.margin) + std::max(0.0f, cb.width)
                                    + kColorbarLabelGap + num + name;
                d.colorbars.push_back({r.cmap, r.vmin, r.vmax, r.name, block, r.bounds, r.band_t});
                d.colorbar_block += block;
            }
        }

        void fill_legend(CellDecorations& d, std::vector<LegendKey> entries, const LegendOptions& lo) {
            d.legend_entries = std::move(entries);
            if (d.legend_entries.empty()) return;
            float row_h = legend_row_height(lo.fontsize);
            d.legend_entry_w.reserve(d.legend_entries.size());
            for (const auto& e: d.legend_entries) {
                if (e.kind == LegendKind::Line) row_h = std::max(row_h, e.linewidth + 4.0f);
                const float w = label_width(lo.font_path, lo.fontsize, e.name);
                d.legend_entry_w.push_back(kLegendSwatchW + kLegendGap + w);
                // A name with a fraction or root: its ink plus 2 px each way.
                if (is_rich(e.name))
                    if (const RichLine l = layout_rich(lo.font_path, lo.fontsize, e.name); l.placed)
                        row_h = std::max(row_h, l.ink_top - l.ink_bottom + 4.0f);
            }
            d.legend_row_h = row_h;
            if (!lo.title.empty()) {
                const float size = lo.title_fontsize.value_or(lo.fontsize);
                d.legend_title_w = label_width(lo.font_path, size, lo.title);
                d.legend_title_h = title_height(lo.title, lo.font_path, size) + kTitleGap;
            }

            // Split in call order, giving one extra entry to each leading column.
            const auto n = d.legend_entries.size();
            const auto cols = std::min(n, static_cast<std::size_t>(std::max(1, lo.ncols)));
            d.legend_columns.reserve(n);
            float width = 0.0f;
            for (std::size_t col = 0; col < cols; ++col) {
                const auto count = n / cols + (col < n % cols);
                if (col) width += kLegendColGap;
                float widest = 0.0f;
                for (std::size_t row = 0; row < count; ++row) {
                    widest = std::max(widest, d.legend_entry_w[d.legend_columns.size()]);
                    d.legend_columns.push_back({kLegendPad + width, kLegendPad + d.legend_title_h
                                                + row_h * static_cast<float>(row) + row_h * 0.5f});
                }
                width += widest;
            }
            d.legend_box_w = kLegendPad * 2.0f + std::max(width, d.legend_title_w);
            d.legend_box_h = kLegendPad * 2.0f + d.legend_title_h + row_h * static_cast<float>(1 + (n - 1) / cols);
            d.legend_block = std::max(0.0f, lo.margin) + d.legend_box_w;
        }

        // ---------------------------------------------------------------------------
        // The grid solve
        // ---------------------------------------------------------------------------
        DecorSide legend_side(LegendAnchor a) {
            switch (a) {
                case LegendAnchor::OutsideTC:
                case LegendAnchor::OutsideTL:
                case LegendAnchor::OutsideTR: return DecorSide::Top;
                case LegendAnchor::OutsideBC:
                case LegendAnchor::OutsideBL:
                case LegendAnchor::OutsideBR: return DecorSide::Bottom;
                case LegendAnchor::OutsideLC:
                case LegendAnchor::OutsideLT:
                case LegendAnchor::OutsideLB: return DecorSide::Left;
                case LegendAnchor::OutsideRC:
                case LegendAnchor::OutsideRT:
                case LegendAnchor::OutsideRB: return DecorSide::Right;
                default: return DecorSide::None;
            }
        }

        DecorSide colorbar_side(ColorbarAnchor a) {
            switch (a) {
                case ColorbarAnchor::Left: return DecorSide::Left;
                case ColorbarAnchor::Top: return DecorSide::Top;
                case ColorbarAnchor::Bottom: return DecorSide::Bottom;
                default: return DecorSide::Right;
            }
        }

        void measure_legend(CellMeasure& m, const LegendOptions& opts) {
            m.legend_margin = std::max(0.0f, opts.margin);
            m.legend_fontsize = opts.fontsize;
            const auto side = legend_side(opts.anchor);
            m.wrap_legend = opts.ncols == 0 && (side == DecorSide::Top || side == DecorSide::Bottom);
            if (!m.dec.legend_entries.empty() && !opts.anchor_x && !opts.anchor_y) m.legend = side;
        }

        CellMeasure figure_legend_measure(const FigureSnapshot& fs) {
            CellMeasure m;
            if (fs.legend.enabled) {
                fill_legend(m.dec, collect_legend_entries(fs), fs.legend.opts);
                measure_legend(m, fs.legend.opts);
            }
            return m;
        }

        std::pair<unsigned long long, unsigned long long> secondary_stamps(const FigureAxesSnapshot& fa) {
            std::pair<unsigned long long, unsigned long long> stamps{};
            if (const auto* s = fa.snap2d(); s && s->axis_on)
                for (const auto& a : s->secondary)
                    if (a.visible) (a.x ? stamps.first : stamps.second) = a.layout_stamp;
            return stamps;
        }

        CellMeasure measure(const FigureAxesSnapshot& fa, const CellPrep& prep) {
            CellMeasure m;
            m.slot = fa.slot;
            m.secondary_stamps = secondary_stamps(fa);
            m.is3d = fa.snap3d() != nullptr;
            visit_cell(fa, [&](const auto& s) {
                m.title = title_band(s.title, s.axes_style);
                m.frame_margin = std::max(0.0f, s.axes_style.frame_margin);
                m.dec = compute_cell_decorations(fa);
                measure_legend(m, s.legend_opts);
                m.bars = colorbar_side(s.colorbar_opts.anchor);
            });
            if (const RenderSnapshot* s2 = fa.snap2d()) {
                // A twinned cell: every layer's furniture, the largest per side.
                add_furniture(*s2, prep, m);
                for (std::size_t k = 0; k < fa.twins.size(); ++k)
                    add_furniture(fa.twins[k].snap, prep.twins[k], m);
                for (const auto& edge : prep.secondary) {
                    // A long end label on the perpendicular twin (or the other
                    // secondary edge) may already occupy this corner.
                    if (edge.decoration->xaxis_on) m.secondary_top = m.reach_t.fixed;
                    else m.secondary_right = std::max(m.secondary_right, m.reach_r.fixed);
                    add_furniture(*edge.decoration, edge, m);
                }
            }
            return m;
        }

        FigureMeasure measure_decorations(const FigureSnapshot& fsnap) {
            FigureMeasure out;
            out.suptitle_band = suptitle_band_height(fsnap.suptitle, fsnap.suptitle_opts);
            const auto& t = fsnap.shared_titles;
            out.supxtitle = plan_shared_title(t.x, t.x_opts, false);
            out.supytitle = plan_shared_title(t.y, t.y_opts, true);
            out.figure_legend = figure_legend_measure(fsnap);
            return out;
        }

        FigureMeasure measure_with(const FigureSnapshot& fsnap, const std::vector<CellPrep>& prep,
                                   const FigureMeasure* frozen) {
            FigureMeasure out = measure_decorations(fsnap);
            out.cells.reserve(fsnap.axes.size());
            for (std::size_t i = 0; i < fsnap.axes.size(); ++i) {
                CellMeasure m = measure(fsnap.axes[i], prep[i]);
                if (frozen && !m.is3d)
                    for (const CellMeasure& f: frozen->cells)
                        if (f.slot.cell_id == m.slot.cell_id && !f.is3d
                            && f.slot.twin_x == m.slot.twin_x && f.slot.twin_y == m.slot.twin_y
                            && f.secondary_stamps == m.secondary_stamps) {
                            m.reach_l = f.reach_l;
                            m.reach_r = f.reach_r;
                            m.reach_t = f.reach_t;
                            m.reach_b = f.reach_b;
                            m.titles = f.titles;
                            m.secondary_top = f.secondary_top;
                            m.secondary_right = f.secondary_right;
                            break;
                        }
                out.cells.push_back(std::move(m));
            }
            return out;
        }

        // One grid axis: each track's position and length, sharing the space left
        // after margins and gaps by weight.
        void tracks_1d(float extent, float lead, float trail, float gap, const std::vector<float>& w,
                       std::vector<float>& pos, std::vector<float>& len) {
            const int n = static_cast<int>(w.size());
            float total = 0.0f;
            for (float x: w) total += x;
            const float unit = (extent - lead - trail - static_cast<float>(n - 1) * gap) / total;
            pos.assign(n, 0.0f);
            len.assign(n, 0.0f);
            float before = 0.0f;
            for (int k = 0; k < n; ++k) {
                pos[k] = lead + before * unit + static_cast<float>(k) * gap;
                len[k] = w[k] * unit;
                before += w[k];
            }
        }

        LegendRows legend_rows_for(const CellMeasure& m, float extended_w) {
            if (m.dec.legend_entries.empty()) return {};
            if (m.wrap_legend)
                return layout_legend_rows(m.dec, m.legend_fontsize, extended_w - 2.0f * m.legend_margin);
            return {m.dec.legend_box_w, m.dec.legend_box_h, m.dec.legend_columns};
        }

        // ---------------------------------------------------------------------------
        // The reservation solve
        // ---------------------------------------------------------------------------
        // What lies outside cell_a on each side that doesn't depend on the frame:
        // the axis title, frame_margin, an outside legend and colorbars (and on
        // top, the title band). Top and bottom take the legend's rows, which wrap
        // to the frame's width.
        float outer_left(const CellMeasure& m) {
            return m.titles.left + m.frame_margin + (m.legend == DecorSide::Left ? m.dec.legend_block : 0.0f)
                   + (m.bars == DecorSide::Left ? m.dec.colorbar_block : 0.0f);
        }

        float outer_right(const CellMeasure& m) {
            return m.titles.right + m.frame_margin + (m.legend == DecorSide::Right ? m.dec.legend_block : 0.0f)
                   + (m.bars == DecorSide::Right ? m.dec.colorbar_block : 0.0f);
        }

        float top_decor(const CellMeasure& m, const LegendRows& rows) {
            return (m.legend == DecorSide::Top ? m.legend_margin + rows.h : 0.0f)
                   + (m.bars == DecorSide::Top ? m.dec.colorbar_block : 0.0f);
        }

        float bottom_decor(const CellMeasure& m, const LegendRows& rows) {
            return (m.legend == DecorSide::Bottom ? m.legend_margin + rows.h : 0.0f)
                   + (m.bars == DecorSide::Bottom ? m.dec.colorbar_block : 0.0f);
        }

        float outer_top(const CellMeasure& m, const LegendRows& rows) {
            return m.title + top_decor(m, rows) + m.frame_margin + m.titles.top;
        }

        float outer_bottom(const CellMeasure& m, const LegendRows& rows) {
            return bottom_decor(m, rows) + m.frame_margin + m.titles.bottom;
        }

        // The longest frame that fits `avail` with the reaches `a` and `b` beside
        // it. Each reach is a maximum of affine functions, so the total space
        // needed is convex, but opposing labels can make it decrease at first.
        float fit_len(float avail, const AxisReach& a, const AxisReach& b) {
            if (a.pokes.empty() && b.pokes.empty()) return std::max(kMinFrameSize, avail - a.fixed - b.fixed);
            const auto need = [&](float len) { return len + a.at(len) + b.at(len); };
            const auto fits = [&](float len) { return need(len) <= avail; };
            float lo = kMinFrameSize, hi = std::max(kMinFrameSize, avail);
            if (fits(hi)) return hi;
            if (!fits(lo)) {
                if (a.pokes.empty() || b.pokes.empty()) return kMinFrameSize;
                // Find a feasible lower bound before bisecting the upper end.
                float end = hi;
                for (int k = 0; k < 48 && !fits(lo); ++k) {
                    const float d = (end - lo) / 3;
                    if (need(lo + d) <= need(end - d)) end -= d;
                    else lo += d;
                }
                if (!fits(lo)) return kMinFrameSize;
            }
            for (int k = 0; k < 48 && hi - lo > 1e-4f; ++k) {
                const float mid = 0.5f * (lo + hi);
                (fits(mid) ? lo : hi) = mid;
            }
            return lo;
        }

        // One direction's frames. `len[i]` comes in as each cell's own fit in
        // `span[i]` (the cell's extent); every cell then reserves its group's
        // largest need before (`lo`) and after (`hi`) its frame. A poking label
        // needs more as its frame shrinks, so this repeats until no frame moves
        // (at once when nothing pokes). A cell alone keeps its own fit.
        template <class NeedLo, class NeedHi>
        void align_1d(const std::vector<std::size_t>& lo, const std::vector<std::size_t>& hi,
                      const std::vector<float>& span, NeedLo need_lo, NeedHi need_hi,
                      std::vector<float>& len, std::vector<float>& res_lo, std::vector<float>& res_hi) {
            const std::size_t n = len.size();
            std::vector<float> glo(n), ghi(n);
            for (int pass = 0; pass < 16; ++pass) {
                std::fill(glo.begin(), glo.end(), 0.0f);
                std::fill(ghi.begin(), ghi.end(), 0.0f);
                for (std::size_t i = 0; i < n; ++i) {
                    glo[lo[i]] = std::max(glo[lo[i]], need_lo(i, len[i]));
                    ghi[hi[i]] = std::max(ghi[hi[i]], need_hi(i, len[i]));
                }
                bool moved = false;
                for (std::size_t i = 0; i < n; ++i) {
                    res_lo[i] = glo[lo[i]];
                    res_hi[i] = ghi[hi[i]];
                    const float l = std::max(kMinFrameSize, span[i] - res_lo[i] - res_hi[i]);
                    moved = moved || std::fabs(l - len[i]) > 1e-3f;
                    len[i] = l;
                }
                if (!moved) break;
            }
        }

        // Every cell's reservation and frame size at the given tracks.
        struct CellFit {
            PlotInsets res;   // cell edge to frame (CellLayout::reserved)
            float frame_w = 0.0f, frame_h = 0.0f;
            LegendRows rows;  // the legend's, wrapped to the extended frame
        };

        // Keep the requested fractions in the snapshot. At extreme distances,
        // saturate pixel edges before narrowing to the float renderer's space.
        // This is not the figure clip: ordinary off-figure cells still fit to
        // their full rectangle, and a distant edge stays well off the figure.
        PlotRect cell_rect(const AxesSlot& s, const GridTracks& t, PlotRect ref) {
            if (s.rect) {
                const auto& r = *s.rect;
                const auto span = [](double origin, double extent, double end, float offset, float size) {
                    // Fallback only beyond the useful float drawing range.
                    // Pixel buffers are bounded by the visible figure, not this span.
                    constexpr double bound = 0x1p40;
                    const double start = std::clamp(offset + origin * size, -bound, bound);
                    const double far = std::clamp(offset + end * size, -bound, bound);
                    const double length = std::abs(start) < bound && std::abs(far) < bound
                                        ? extent * size : std::max(0.0, far - start);
                    return std::pair{static_cast<float>(start), static_cast<float>(length)};
                };
                const auto [x, cw] = span(r.left, r.width, r.left + r.width, ref.x, ref.w);
                const auto [y, ch] = span(1.0 + (-r.bottom - r.height), r.height, 1.0 - r.bottom, ref.y, ref.h);
                return {x, y, cw, ch};
            }
            const float x = t.col_x[s.col0()], y = t.row_y[s.row0()];
            return {x, y, t.col_x[s.col1()] + t.col_w[s.col1()] - x,
                          t.row_y[s.row1()] + t.row_h[s.row1()] - y};
        }

        // A single inset uses the same fit, but has no grid edges to align.
        std::vector<CellFit> fit_cells(const FigureSnapshot* grid, std::span<const CellMeasure> ms,
                                       std::span<const PlotRect> cells) {
            const auto groups = [&](bool x, bool low) {
                return grid ? edge_groups(*grid, x, low) : std::vector<std::size_t>{0};
            };
            const std::size_t n = ms.size();
            std::vector<CellFit> out(n);
            std::vector<float> cw(n), ch(n), fw(n), fh(n);
            std::vector<float> rl(n), rr(n), rt(n), rb(n);
            for (std::size_t i = 0; i < n; ++i) {
                cw[i] = cells[i].w;
                ch[i] = cells[i].h;
            }

            // Widths first. Cells sharing both edges have the same width.
            // Fit their combined reaches directly: iterating a label close to
            // the opposite edge can otherwise converge arbitrarily slowly.
            const auto left = groups(true, true), right = groups(true, false);
            const auto include = [](AxisReach& dst, const AxisReach& src, float margin) {
                dst.fixed = std::max(dst.fixed, margin + src.fixed);
                for (const auto& p : src.pokes) dst.pokes.push_back({margin + p.e, p.f});
            };
            for (std::size_t i = 0; i < n; ++i) {
                if (fw[i] > 0) continue; // already fitted with a previous cell
                const auto same = [&](std::size_t j) { return left[i] == left[j] && right[i] == right[j]; };
                std::size_t next = i + 1;
                while (next < n && !same(next)) ++next;
                if (next == n) {
                    fw[i] = fit_len(cw[i] - outer_left(ms[i]) - outer_right(ms[i]), ms[i].reach_l, ms[i].reach_r);
                    continue;
                }
                AxisReach a, b;
                for (std::size_t j = i; j < n; ++j) {
                    if (!same(j)) continue;
                    include(a, ms[j].reach_l, outer_left(ms[j]));
                    include(b, ms[j].reach_r, outer_right(ms[j]));
                }
                fw[i] = fit_len(cw[i], a, b);
                for (std::size_t j = next; j < n; ++j)
                    if (same(j)) fw[j] = fw[i];
            }
            align_1d(left, right, cw,
                     [&](std::size_t i, float len) { return outer_left(ms[i]) + ms[i].reach_l.at(len); },
                     [&](std::size_t i, float len) { return outer_right(ms[i]) + ms[i].reach_r.at(len); },
                     fw, rl, rr);

            // Then heights: an Outside top/bottom legend wraps its rows to the
            // extended frame, known now that the width is.
            for (std::size_t i = 0; i < n; ++i) {
                const CellMeasure& m = ms[i];
                const float ext_w = fw[i] + m.reach_l.at(fw[i]) + m.reach_r.at(fw[i]) + m.titles.left
                                    + m.titles.right + 2.0f * m.frame_margin;
                out[i].rows = legend_rows_for(m, ext_w);
                fh[i] = fit_len(ch[i] - outer_top(m, out[i].rows) - outer_bottom(m, out[i].rows),
                                m.reach_t, m.reach_b);
            }
            align_1d(groups(false, true), groups(false, false), ch,
                     [&](std::size_t i, float len) { return outer_top(ms[i], out[i].rows) + ms[i].reach_t.at(len); },
                     [&](std::size_t i, float len) {
                         return outer_bottom(ms[i], out[i].rows) + ms[i].reach_b.at(len);
                     },
                     fh, rt, rb);

            for (std::size_t i = 0; i < n; ++i) {
                out[i].res = {rl[i], rr[i], rt[i], rb[i]};
                out[i].frame_w = fw[i];
                out[i].frame_h = fh[i];
            }
            return out;
        }
    } // namespace

    LegendRows layout_legend_rows(const CellDecorations& dec, float fontsize, float max_w) {
        LegendRows out;
        if (dec.legend_entries.empty()) return out;
        const float row_h = dec.legend_row_h > 0.0f ? dec.legend_row_h : legend_row_height(fontsize);
        float cur = 0.0f, content_w = 0.0f;
        int row = 0;
        out.slots.reserve(dec.legend_entries.size());
        for (std::size_t k = 0; k < dec.legend_entries.size(); ++k) {
            const float ew = k < dec.legend_entry_w.size() ? dec.legend_entry_w[k] : 0.0f;
            if (cur > 0.0f && cur + kLegendColGap + ew + 2.0f * kLegendPad > max_w) {
                ++row;
                cur = 0.0f;
            }
            const float x = cur > 0.0f ? cur + kLegendColGap : 0.0f;
            out.slots.push_back({
                kLegendPad + x,
                kLegendPad + dec.legend_title_h + row_h * static_cast<float>(row) + row_h * 0.5f
            });
            cur = x + ew;
            content_w = std::max(content_w, cur);
        }
        out.w = kLegendPad * 2.0f + std::max(content_w, dec.legend_title_w);
        out.h = kLegendPad * 2.0f + dec.legend_title_h + row_h * static_cast<float>(row + 1);
        return out;
    }

    // A scatter key keeps the series' color whatever its alpha (as always), except
    // a hollow series (alpha 0), whose key is hollow too.
    static Color marker_key_fill(Color color, float alpha) {
        if (alpha <= 0.0f) color.a = 0.0f;
        return color;
    }

    // A scatter key's outline (alpha 0 = none): the series' `edgecolor`, or its
    // color, at that color's own alpha (`alpha` 0 hides it, as the fill's key);
    // drawn 1 px wide whatever `edge_linewidth` is.
    static Color marker_key_edge(const Color& color, const std::optional<Color>& edgecolor,
                                 float alpha, float edge_linewidth) {
        if (!(edge_linewidth > 0.0f) || alpha <= 0.0f) return {0.0f, 0.0f, 0.0f, 0.0f};
        return edgecolor ? *edgecolor : color;
    }

    // A line marker's key is its stroke alone, in `ink` (the fill's color, or
    // black for a colormapped series, whose fill key is white), with no outline.
    static void line_marker_key(LegendKey& e, Color ink) {
        if (!is_line_marker(e.marker)) return;
        e.color = ink;
        e.edge = {0.0f, 0.0f, 0.0f, 0.0f};
    }

    // A markerless scatter can carry a box plot. Key the box with the same
    // outlined patch as a fill, using the error bar's own color and opacity.
    static bool box_key(std::vector<LegendKey>& entries, const auto& plot, Color fallback, bool selected) {
        if (plot.opts.marker != MarkerStyle::None || (!plot.err.has_x_box() && !plot.err.has_y_box()))
            return false;
        const auto& eb = plot.opts.errorbar;
        const bool boxed = eb.linewidth > 0.0f && eb.color.value_or(fallback).a > 0.0f;
        if (selected && !boxed && eb.box_line <= 0.0f) return false;
        Color edge = eb.color.value_or(fallback);
        if (!boxed && eb.box_line > 0.0f) edge = eb.box_line_color.value_or(edge); // only the lines show
        edge.a *= std::clamp(plot.opts.alpha, 0.0f, 1.0f);
        Color face = edge;
        face.a *= boxed ? eb.box_alpha : 0.0f;
        entries.push_back({face, plot.opts.name, LegendKind::Bar, LineStyle::Solid, MarkerStyle::None, edge});
        return true;
    }

    // Retain the legacy stroke for automatic zero-width lines and keep
    // nonfinite plot widths out of both measurement and drawing.
    static float key_width(float width) {
        return width > 0 && std::isfinite(width) ? width : 2.0f;
    }

    static bool whisker_key(std::vector<LegendKey>& entries, const auto& plot, Color fallback) {
        const auto& o = plot.opts;
        if (o.marker != MarkerStyle::None || !(o.errorbar.linewidth > 0) ||
            (!plot.err.has_x_cap() && !plot.err.has_y_cap())) return false;
        Color ink = o.errorbar.color.value_or(fallback);
        ink.a *= std::clamp(o.alpha, 0.0f, 1.0f);
        entries.push_back({ink, o.name, LegendKind::Line});
        entries.back().linewidth = key_width(o.errorbar.linewidth);
        return true;
    }

    struct LegendFilter {
        const LegendEntry* entry = nullptr;

        auto components(auto layers) const {
            if (!entry || !entry->component) return layers;
            const auto i = *entry->component;
            return i < layers.size() ? layers.subspan(i, 1) : layers.first(0);
        }
        bool named(const std::string& name) const {
            return !name.empty() || (entry && entry->label && !entry->label->empty());
        }
        bool operator()(const auto& opts) const {
            return (entry || opts.show_legend) && named(opts.name);
        }
    };

    // One 2D object's key, if it has one.
    static void add_legend_entry(std::vector<LegendKey>& entries, const RenderSnapshot& snap,
                                 const ObjectRef& r, LegendFilter keyed = {}) {
        {
            switch (r.kind) {
                case PlotKind::Line: {
                    // A LineStyle::None line isn't drawn, so it gets no key, unless it
                    // has markers: then its key is the marker alone.
                    const auto& lp = snap.lines[r.index];
                    if (!keyed(lp.opts)) break;
                    const bool markers = has_line_markers(lp);
                    if (lp.opts.linestyle != LineStyle::None && (!keyed.entry || lp.opts.linewidth > 0)) {
                        entries.push_back({*lp.opts.color, lp.opts.name, LegendKind::Line,
                                           lp.opts.linestyle});
                        entries.back().linewidth = key_width(lp.opts.linewidth);
                        if (markers) {
                            entries.back().marker = lp.opts.marker;
                            entries.back().line_marker = true;
                        }
                    } else if (markers) {
                        entries.push_back({marker_key_fill(*lp.opts.color, std::clamp(lp.opts.alpha, 0.0f, 1.0f)),
                                           lp.opts.name, LegendKind::Marker, LineStyle::Solid, lp.opts.marker});
                        line_marker_key(entries.back(), entries.back().color);
                    }
                    break;
                }
                case PlotKind::Scatter: {
                    const auto& sp = snap.scatters[r.index];
                    if (keyed(sp.opts)) {
                        if (box_key(entries, sp, *sp.opts.color, keyed.entry != nullptr)) break;
                        // With only a range (e.g. a violin without a body or
                        // median dot), key the whisker instead of a missing marker.
                        if (whisker_key(entries, sp, *sp.opts.color)) break;
                        if (keyed.entry && sp.opts.marker == MarkerStyle::None) break;
                        entries.push_back({
                            marker_key_fill(*sp.opts.color, marker_face_alpha(sp.opts)), sp.opts.name,
                            LegendKind::Marker, LineStyle::Solid, sp.opts.marker,
                            marker_key_edge(*sp.opts.color, sp.opts.edgecolor, sp.opts.alpha,
                                            sp.opts.edge_linewidth)
                        });
                        line_marker_key(entries.back(), entries.back().color);
                    }
                    break;
                }
                case PlotKind::ScatterZ: {
                    // Keyed white with a black edge: the key names the shape, the
                    // colorbar explains the colors.
                    const auto& zp = snap.scatter_z[r.index];
                    if (keyed(zp.opts)) {
                        if (box_key(entries, zp, Color::Black, keyed.entry != nullptr)) break;
                        if (keyed.entry && zp.opts.marker == MarkerStyle::None) {
                            whisker_key(entries, zp, Color::Black);
                            break;
                        }
                        entries.push_back({
                            marker_key_fill(Color::White, marker_face_alpha(zp.opts)), zp.opts.name,
                            LegendKind::Marker,
                            LineStyle::Solid, zp.opts.marker, Color::Black
                        });
                        line_marker_key(entries.back(), Color::Black);
                    }
                    break;
                }
                case PlotKind::Bar: {
                    const auto& bp = snap.bars[r.index];
                    if (keyed(bp.opts)) {
                        entries.push_back({bp.color_at(0), bp.opts.name, LegendKind::Bar, LineStyle::Solid});
                        if (keyed.entry && bp.opts.linewidth > 0) entries.back().edge = bar_edge(bp);
                    }
                    break;
                }
                case PlotKind::AxLine: {
                    // As a line's key; LineStyle::None draws nothing, so no key.
                    const auto& ap = snap.axlines[r.index];
                    if (keyed(ap.opts) && ap.opts.linestyle != LineStyle::None && (!keyed.entry || ap.opts.linewidth > 0)) {
                        entries.push_back({*ap.opts.color, ap.opts.name, LegendKind::Line,
                                           ap.opts.linestyle});
                        entries.back().linewidth = key_width(ap.opts.linewidth);
                    }
                    break;
                }
                case PlotKind::AxSpan: {
                    // A patch as a bar's, at the span's own opacity (a band drawn
                    // at 0.25 is keyed at 0.25, as matplotlib's patch keys are).
                    const auto& sp = snap.axspans[r.index];
                    if (keyed(sp.opts)) {
                        Color c = *sp.opts.color;
                        c.a *= sp.opts.alpha;
                        entries.push_back({c, sp.opts.name, LegendKind::Bar, LineStyle::Solid});
                        if (keyed.entry && sp.opts.linewidth > 0) entries.back().edge = axspan_edge(sp);
                    }
                    break;
                }
                case PlotKind::Fill: {
                    // A patch at the fill's opacity, as a span's; outlined when
                    // the fill is.
                    const auto& fp = snap.fills[r.index];
                    if (keyed(fp.opts)) {
                        Color c = *fp.opts.color;
                        c.a *= fp.opts.alpha;
                        LegendKey e{c, fp.opts.name, LegendKind::Bar, LineStyle::Solid};
                        if (fp.opts.linewidth > 0.0f && fp.opts.linestyle != LineStyle::None)
                            e.edge = fill_edge(fp);
                        entries.push_back(std::move(e));
                    }
                    break;
                }
                case PlotKind::Stack: {
                    // One patch per named layer, bottom first, as a fill's.
                    const StackPlot& sp = snap.stacks[r.index];
                    if (!keyed.entry && !sp.opts.show_legend) break;
                    for (const FillPlot& fp : keyed.components(stack_layers(sp))) {
                        if (!keyed.named(fp.opts.name)) continue;
                        Color c = *fp.opts.color;
                        c.a *= fp.opts.alpha;
                        LegendKey e{c, fp.opts.name, LegendKind::Bar, LineStyle::Solid};
                        if (fp.opts.linewidth > 0.0f && fp.opts.linestyle != LineStyle::None)
                            e.edge = fill_edge(fp);
                        entries.push_back(std::move(e));
                    }
                    break;
                }
                case PlotKind::BarStack: {
                    // One patch per named layer, bottom first, as a bar's.
                    const BarStackPlot& sp = snap.bar_stacks[r.index];
                    if (!keyed.entry && !sp.opts.show_legend) break;
                    for (const BarPlot& bp : keyed.components(bar_stack_layers(sp))) {
                        if (!keyed.named(bp.opts.name)) continue;
                        entries.push_back({*bp.opts.color, bp.opts.name, LegendKind::Bar, LineStyle::Solid});
                        if (keyed.entry && bp.opts.linewidth > 0) entries.back().edge = bar_edge(bp);
                    }
                    break;
                }
                case PlotKind::Poly: case PlotKind::Circle: case PlotKind::Wedge: {
                    // A patch at the shape's opacity, as a fill's; outlined when
                    // the shape is.
                    const auto key = [&](const auto& o) {
                        if (!keyed(o)) return;
                        Color c = *o.color;
                        c.a *= o.alpha;
                        LegendKey e{c, o.name, LegendKind::Bar, LineStyle::Solid};
                        if (o.linewidth > 0.0f && o.linestyle != LineStyle::None) {
                            e.edge = o.edgecolor.value_or(*o.color);
                            e.edge.a *= o.alpha;
                        }
                        entries.push_back(std::move(e));
                    };
                    if (r.kind == PlotKind::Poly) key(snap.polys[r.index].opts);
                    else if (r.kind == PlotKind::Circle) key(snap.circles[r.index].opts);
                    else key(snap.wedges[r.index].opts);
                    break;
                }
                case PlotKind::Pie: {
                    // One patch per labelled slice, named by its label.
                    const PiePlot& p = snap.pies[r.index];
                    if (!keyed.entry && !p.opts.show_legend) break;
                    const auto component = keyed.entry ? keyed.entry->component : std::nullopt;
                    const auto first = component.value_or(0);
                    if (first >= p.values.size()) break;
                    const auto end = component ? first + 1 : p.values.size();
                    for (auto k = first; k < end; ++k) {
                        const std::string name = k < p.labels.size() ? p.labels[k] : "";
                        if (!keyed.named(name)) continue;
                        Color c = pie_color(p.opts, k);
                        c.a *= p.opts.alpha;
                        LegendKey e{c, name, LegendKind::Bar, LineStyle::Solid};
                        if (p.opts.linewidth > 0.0f) e.edge = pie_edge(p.opts, k);
                        entries.push_back(std::move(e));
                    }
                    break;
                }
                case PlotKind::Quiver: {
                    // An arrow at the quiver's color and opacity; colormapped,
                    // white with a black edge (the colorbar explains the colors),
                    // as scatter_z's key.
                    const auto& qp = snap.quivers[r.index];
                    if (keyed(qp.opts) && qp.colormapped()) {
                        entries.push_back({Color::White, qp.opts.name, LegendKind::Arrow, LineStyle::Solid,
                                           MarkerStyle::Circle, Color::Black});
                    } else if (keyed(qp.opts)) {
                        Color c = *qp.opts.color;
                        c.a *= qp.opts.alpha;
                        entries.push_back({c, qp.opts.name, LegendKind::Arrow, LineStyle::Solid});
                    }
                    break;
                }
                default: break; // heatmaps and heatmap_tri: explained by their colorbar
            }
        }
    }

    static void add_legend_entry(std::vector<LegendKey>& entries, const RenderSnapshot3D& snap,
                                 const ObjectRef& r, LegendFilter keyed = {});

    // Resolve against this snapshot only. A removed id or component contributes
    // nothing; a hidden one can reappear on the next publication.
    struct LegendSources {
        struct Source {
            ObjectRef ref;
            const RenderSnapshot* sheet;
            const RenderSnapshot3D* scene;
        };
        std::unordered_map<ObjectId, Source> sources;

        static bool eligible(const auto& plot) {
            if (!object_shown(plot)) return false;
            const auto& o = plot.opts;
            if constexpr (requires { o.alpha; })
                if (o.alpha <= 0) return false;
            // A synthetic black outline on a mapped key cannot make a
            // hollow, unstroked marker visible. Markerless boxes are separate.
            if constexpr (requires { o.filled; o.marker; o.edge_linewidth; })
                if (o.marker != MarkerStyle::None && marker_face_alpha(o) <= 0)
                    return o.edge_linewidth > 0 && (!o.edgecolor || o.edgecolor->a > 0);
            return true;
        }
        void index(const auto& snap, const auto& kinds, const RenderSnapshot* sheet, const RenderSnapshot3D* scene) {
            for (const auto kind : kinds)
                with_kind(snap, kind, [&](const auto& plots) {
                    for (std::size_t i = 0; i < plots.size(); ++i)
                        if (eligible(plots[i])) sources.emplace(plots[i].id, Source{{kind, i}, sheet, scene});
                    return true;
                }, false);
        }
        void add(const RenderSnapshot& sheet) { index(sheet, kPlotKinds2D, &sheet, nullptr); }
        void add(const RenderSnapshot3D& scene) {
            index(scene, kPlotKinds3D, nullptr, &scene);
            for (const auto& plane : scene.planes) add(plane.sheet);
        }
        std::vector<LegendKey> select(const std::vector<LegendEntry>& entries) const {
            std::vector<LegendKey> keys;
            for (const auto& entry : entries) {
                const auto it = sources.find(entry.id);
                if (it == sources.end()) continue;
                const auto& [ref, sheet, scene] = it->second;
                const auto start = keys.size();
                if (sheet) add_legend_entry(keys, *sheet, ref, {&entry});
                else add_legend_entry(keys, *scene, ref, {&entry});
                keys.erase(std::remove_if(keys.begin() + static_cast<std::ptrdiff_t>(start), keys.end(), [](const LegendKey& key) {
                    return !key.swept && key.color.a <= 0 && key.edge.a <= 0;
                }), keys.end());
                if (entry.label && !entry.label->empty())
                    for (auto i = start; i < keys.size(); ++i) keys[i].name = *entry.label;
            }
            return keys;
        }
    };

    // In call order (call_order(), not draw_order(): zorder does not reorder it).
    std::vector<LegendKey> collect_legend_entries(const RenderSnapshot& snap) {
        std::vector<LegendKey> entries;
        if (snap.legend_opts.entries) {
            LegendSources sources;
            sources.add(snap);
            return sources.select(*snap.legend_opts.entries);
        } else {
            for (const ObjectRef& r: call_order(snap)) add_legend_entry(entries, snap, r);
            if (snap.legend_reverse) std::ranges::reverse(entries);
        }
        return entries;
    }

    // The layers of a 2D cell: its own axes, then its twins.
    static std::vector<const RenderSnapshot*> cell_layers(const FigureAxesSnapshot& fa) {
        std::vector<const RenderSnapshot*> out;
        if (const RenderSnapshot* s = fa.snap2d()) out.push_back(s);
        for (const TwinSnapshot& t: fa.twins) out.push_back(&t.snap);
        return out;
    }

    std::vector<LegendKey> collect_legend_entries(const FigureAxesSnapshot& fa) {
        if (const RenderSnapshot3D* s3 = fa.snap3d())
            return s3->legend_enabled ? collect_legend_entries(*s3) : std::vector<LegendKey>{};
        const RenderSnapshot& s = *fa.snap2d();
        if (!s.legend_enabled) return {};
        if (fa.twins.empty()) return collect_legend_entries(s);
        const std::vector<const RenderSnapshot*> layers = cell_layers(fa);
        std::vector<LegendKey> entries;
        if (s.legend_opts.entries) {
            LegendSources sources;
            for (const auto* layer : layers) sources.add(*layer);
            return sources.select(*s.legend_opts.entries);
        } else {
            for (const LayerRef& r: layered_call_order<RenderSnapshot>(layers))
                add_legend_entry(entries, *layers[r.layer], r.ref);
            if (s.legend_reverse) std::ranges::reverse(entries);
        }
        return entries;
    }

    std::vector<LegendKey> collect_legend_entries(const FigureSnapshot& fs) {
        if (!fs.legend.enabled) return {};
        if (fs.legend.opts.entries) {
            LegendSources sources;
            for (const auto& fa : fs.axes) {
                if (const auto* scene = fa.snap3d()) sources.add(*scene);
                else for (const auto* layer : cell_layers(fa)) sources.add(*layer);
            }
            return sources.select(*fs.legend.opts.entries);
        }
        // Snapshot order is creation order, independent of cell paint order.
        // Neither the switch nor a cell's selection applies.
        std::vector<LegendKey> entries;
        for (const auto& fa : fs.axes) {
            if (const auto* scene = fa.snap3d()) {
                for (const auto& r : call_order(*scene)) add_legend_entry(entries, *scene, r);
                for (const auto& plane : scene->planes)
                    for (const auto& r : call_order(plane.sheet)) add_legend_entry(entries, plane.sheet, r);
            } else {
                const auto layers = cell_layers(fa);
                for (const auto& r : layered_call_order<RenderSnapshot>(layers))
                    add_legend_entry(entries, *layers[r.layer], r.ref);
            }
        }
        if (fs.legend.reverse) std::ranges::reverse(entries);
        return entries;
    }

    std::vector<ColorbarRequest> cell_colorbar_requests(const FigureAxesSnapshot& fa) {
        if (const RenderSnapshot3D* s3 = fa.snap3d()) return find_colorbar_requests(*s3);
        std::vector<ColorbarRequest> reqs = find_colorbar_requests(*fa.snap2d());
        for (const TwinSnapshot& t: fa.twins) {
            auto one = find_colorbar_requests(t.snap);
            reqs.insert(reqs.end(), one.begin(), one.end());
        }
        return reqs;
    }

    // 3D: the axes' own kinds first, in call order, then each plane's (same
    // function per sheet). A surface is keyed only when flat; a colormapped one
    // is explained by its colorbar.
    static void add_legend_entry(std::vector<LegendKey>& entries, const RenderSnapshot3D& snap,
                                 const ObjectRef& r, LegendFilter keyed) {
        {
            const auto patch = [&](const auto& opts) {
                if (!keyed(opts)) return;
                LegendKey key{*opts.color, opts.name, LegendKind::Bar, LineStyle::Solid};
                if (keyed.entry && opts.edges && opts.edge_linewidth > 0) {
                    key.edge = opts.edgecolor;
                    key.edge.a *= std::clamp(opts.alpha, 0.0f, 1.0f);
                }
                entries.push_back(std::move(key));
            };
            switch (r.kind) {
                case PlotKind::Bar3D: {
                    patch(snap.bars3d[r.index].opts);
                    break;
                }
                case PlotKind::Surface: {
                    const auto& sp = snap.surfaces[r.index];
                    if (!sp.opts.colormap) patch(sp.opts);
                    break;
                }
                case PlotKind::Scatter3D: {
                    // A cloud: its color when flat, white with a black edge when
                    // colormapped. Kept in the legend either way (it has no other
                    // shape to recognize).
                    const auto& sc = snap.scatter3d[r.index];
                    if (keyed(sc.opts) && sc.opts.marker != MarkerStyle::None) {
                        entries.push_back({
                            marker_key_fill(sc.colormapped() ? Color::White : *sc.opts.color,
                                            marker_face_alpha(sc.opts)),
                            sc.opts.name, LegendKind::Marker, LineStyle::Solid,
                            sc.opts.marker,
                            sc.colormapped()
                                ? Color::Black
                                : marker_key_edge(*sc.opts.color, sc.opts.edgecolor,
                                                  sc.opts.alpha, sc.opts.edge_linewidth)
                        });
                        line_marker_key(entries.back(),
                                        sc.colormapped() ? Color::Black : entries.back().color);
                    }
                    break;
                }
                case PlotKind::Line3D: {
                    // A path: its color when flat, the colormap swept along the stroke
                    // when not (see LegendKey::swept). No linestyle gate (paths have
                    // no LineStyle).
                    const auto& lp = snap.lines3d[r.index];
                    if (keyed(lp.opts) && lp.opts.linewidth > 0.0f) {
                        entries.push_back({
                            lp.colormapped() ? Color::White : *lp.opts.color, lp.opts.name, LegendKind::Line,
                            LineStyle::Solid, MarkerStyle::Circle,
                            Color{0.0f, 0.0f, 0.0f, 0.0f},
                            lp.colormapped(), lp.opts.cmap
                        });
                        entries.back().linewidth = key_width(lp.opts.linewidth);
                    }
                    break;
                }
                case PlotKind::Isosurface:
                case PlotKind::IsosurfaceTet: {
                    const auto& opts = snap.isosurface_at(r.kind, r.index).opts;
                    if (keyed(opts) && !opts.colormap)
                        entries.push_back({*opts.color, opts.name, LegendKind::Bar, LineStyle::Solid});
                    break;
                }
                case PlotKind::SurfaceTri: {
                    // A mesh follows the surface rule: keyed only when flat.
                    const auto& sm = snap.surface_tri[r.index];
                    if (!sm.colormapped()) patch(sm.opts);
                    break;
                }
                case PlotKind::Quiver3D: {
                    // As the 2D quiver's: an arrow at the field's colour and
                    // opacity; colormapped, white with a black edge.
                    const auto& qp = snap.quivers3d[r.index];
                    if (keyed(qp.opts) && qp.colormapped()) {
                        entries.push_back({Color::White, qp.opts.name, LegendKind::Arrow, LineStyle::Solid,
                                           MarkerStyle::Circle, Color::Black});
                    } else if (keyed(qp.opts)) {
                        Color c = *qp.opts.color;
                        c.a *= qp.opts.alpha;
                        entries.push_back({c, qp.opts.name, LegendKind::Arrow, LineStyle::Solid});
                    }
                    break;
                }
                default: break;
            }
        }
    }

    std::vector<LegendKey> collect_legend_entries(const RenderSnapshot3D& snap) {
        std::vector<LegendKey> entries;
        if (snap.legend_opts.entries) {
            LegendSources sources;
            sources.add(snap);
            return sources.select(*snap.legend_opts.entries);
        }
        for (const ObjectRef& r : call_order(snap)) add_legend_entry(entries, snap, r);
        for (const auto& pl: snap.planes) {
            auto one = collect_legend_entries(pl.sheet);
            entries.insert(entries.end(), one.begin(), one.end());
        }
        if (snap.legend_reverse) std::ranges::reverse(entries);
        return entries;
    }

    CellDecorations compute_cell_decorations(const RenderSnapshot& snap) {
        CellDecorations d;
        fill_colorbars(d, find_colorbar_requests(snap), snap.colorbar_opts);
        if (snap.legend_enabled)
            fill_legend(d, collect_legend_entries(snap), snap.legend_opts);
        return d;
    }

    // Plane colorbars and the legend belong to the cell: carved beside the frame
    // (the box shrinks to fit) with the same arithmetic as 2D, so the inverse
    // matches. The legend switch and all styling are the axes'.
    CellDecorations compute_cell_decorations(const RenderSnapshot3D& snap) {
        CellDecorations d;
        fill_colorbars(d, find_colorbar_requests(snap), snap.colorbar_opts);
        if (snap.legend_enabled)
            fill_legend(d, collect_legend_entries(snap), snap.legend_opts);
        return d;
    }

    CellDecorations compute_cell_decorations(const FigureAxesSnapshot& fa) {
        if (fa.twins.empty())
            return visit_cell(fa, [](const auto& s) { return compute_cell_decorations(s); });
        const RenderSnapshot& s = *fa.snap2d();
        CellDecorations d;
        fill_colorbars(d, cell_colorbar_requests(fa), s.colorbar_opts);
        if (s.legend_enabled)
            fill_legend(d, collect_legend_entries(fa), s.legend_opts);
        return d;
    }

    FigureMeasure measure_figure(const FigureSnapshot& fsnap, const FigureMeasure* frozen) {
        // FigureOptions::mathtext for every label measured below.
        const MathTextScope math(fsnap.mathtext, fsnap.math_font);
        return measure_with(fsnap, prepare_all(fsnap), frozen);
    }

    bool measure_fits(const FigureMeasure& m, const FigureSnapshot& fsnap) {
        if (m.cells.size() != fsnap.axes.size()) return false;
        if (collect_legend_entries(fsnap).size() != m.figure_legend.dec.legend_entries.size()) return false;
        for (std::size_t i = 0; i < m.cells.size(); ++i) {
            const CellMeasure& c = m.cells[i];
            const FigureAxesSnapshot& fa = fsnap.axes[i];
            if (c.slot.cell_id != fa.slot.cell_id || c.slot.twin_x != fa.slot.twin_x
                || c.slot.twin_y != fa.slot.twin_y || c.slot.index != fa.slot.index || c.slot.last != fa.slot.last
                || c.slot.rows != fa.slot.rows || c.slot.cols != fa.slot.cols
                || c.secondary_stamps != secondary_stamps(fa) || c.is3d != fa.is_3d())
                return false;
            // Counts only; changed names or scales keep the stored sizes until the
            // next refit.
            const bool counts_match = collect_legend_entries(fa).size() == c.dec.legend_entries.size()
                                      && cell_colorbar_requests(fa).size() == c.dec.colorbars.size();
            if (!counts_match) return false;
        }
        return true;
    }

    // grid_tracks() at a fractional figure size (the inverse solves between pixels).
    static GridTracks tracks_at(const FigureSnapshot& fsnap, const FigureMeasure& measure, float fig_w, float fig_h,
                                LegendRows* placed = nullptr) {
        const float suptitle_band = measure.suptitle_band;
        const auto& legend = measure.figure_legend;
        int rows = std::max(1, fsnap.grid_rows), cols = std::max(1, fsnap.grid_cols);
        if (!fsnap.grid_rows || !fsnap.grid_cols) {
            // Synthetic snapshots need not carry an explicit grid shape.
            for (const auto& a : fsnap.axes) {
                if (a.slot.is_free()) continue;
                rows = std::max(1, a.slot.rows);
                cols = std::max(1, a.slot.cols);
                break;
            }
        }
        auto m = fsnap.margins;
        const auto keys = legend_rows_for(legend, fig_w - m.left - m.right);
        if (placed) *placed = keys;
        switch (legend.legend) {
            case DecorSide::Left: m.left += legend.dec.legend_block; break;
            case DecorSide::Right: m.right += legend.dec.legend_block; break;
            case DecorSide::Top: m.top += legend.legend_margin + keys.h; break;
            case DecorSide::Bottom: m.bottom += legend.legend_margin + keys.h; break;
            default: break;
        }
        m.left += measure.supytitle.box.h;
        m.bottom += measure.supxtitle.box.h;
        GridTracks t;
        // available = n * mean + (n - 1) * fraction * mean. Resolve here so
        // window resize, exports, drag boundaries and the inverse all agree.
        auto gap = [](float px, std::optional<float> fraction, float available, int n) {
            if (!fraction || n == 1) return px;
            const double f = *fraction;
            return static_cast<float>(std::max(0.0f, available) * f / (n + (n - 1) * f));
        };
        const float xgap = gap(fsnap.col_gap, fsnap.spacing.width, fig_w - m.left - m.right, cols);
        const float ygap = gap(fsnap.row_gap, fsnap.spacing.height, fig_h - suptitle_band - m.top - m.bottom, rows);
        tracks_1d(fig_w, m.left, m.right, xgap, grid_weights(fsnap.col_ratios, cols), t.col_x, t.col_w);
        tracks_1d(fig_h, suptitle_band + m.top, m.bottom, ygap, grid_weights(fsnap.row_ratios, rows),
                  t.row_y, t.row_h);
        return t;
    }

    // The smallest `x` at which `len(x)` reaches `want`, `len` non-decreasing.
    template <class Len>
    static float solve_size(float want, Len len) {
        float lo = 0.0f, hi = 256.0f;
        for (int k = 0; k < 40 && len(hi) < want; ++k) hi *= 2.0f;
        for (int k = 0; k < 64 && hi - lo > 1e-4f; ++k) {
            const float mid = 0.5f * (lo + hi);
            (len(mid) < want ? lo : hi) = mid;
        }
        return hi;
    }

    LayoutSize figure_size_for_frame(const FigureSnapshot& fsnap, int slot_index,
                                     float frame_w, float frame_h) {
        if (fsnap.axes.empty()) return {};
        return figure_size_for_frame(fsnap, measure_figure(fsnap), slot_index, frame_w, frame_h);
    }

    LayoutSize figure_size_for_frame(const FigureSnapshot& fsnap, const FigureMeasure& measure,
                                     int slot_index, float frame_w, float frame_h) {
        if (fsnap.axes.empty()) return {};
        if (!measure_fits(measure, fsnap))
            return figure_size_for_frame(fsnap, slot_index, frame_w, frame_h);

        if (slot_index < 0) return {};
        std::size_t si = measure.cells.size();
        for (std::size_t i = 0; i < measure.cells.size(); ++i) {
            const auto& slot = measure.cells[i].slot;
            if (slot.is_free()) continue;
            if (si == measure.cells.size()) si = i;
            if (slot.index == slot_index) {
                si = i;
                break;
            }
        }
        if (si == measure.cells.size()) return {};

        // Every frame grows with the figure (a group member's too), so each
        // side is a monotonic search: the width first, since the heights depend
        // on it (a wrapped legend) and not the other way round.
        const auto fit_at = [&](float w, float h) {
            const GridTracks t = tracks_at(fsnap, measure, w, h);
            std::vector<PlotRect> cells;
            cells.reserve(fsnap.axes.size());
            for (const auto& a : fsnap.axes) cells.push_back(cell_rect(a.slot, t, {0, 0, w, h}));
            return fit_cells(&fsnap, measure.cells, cells)[si];
        };
        const float w = solve_size(std::max(kMinFrameSize, frame_w),
                                   [&](float x) { return fit_at(x, 1.0f).frame_w; });
        const float h = solve_size(std::max(kMinFrameSize, frame_h),
                                   [&](float y) { return fit_at(w, y).frame_h; });
        return {w, h};
    }

    std::vector<float> grid_weights(const std::vector<float>& ratios, int n) {
        n = std::max(1, n);
        if (static_cast<int>(ratios.size()) == n) {
            bool ok = true;
            for (float r: ratios) ok = ok && std::isfinite(r) && r > 0.0f;
            if (ok) return ratios;
        }
        return std::vector<float>(static_cast<std::size_t>(n), 1.0f);
    }

    GridTracks grid_tracks(const FigureSnapshot& fsnap, float suptitle_band, int fig_w, int fig_h) {
        const MathTextScope math(fsnap.mathtext, fsnap.math_font);
        auto measure = measure_decorations(fsnap);
        measure.suptitle_band = suptitle_band;
        return tracks_at(fsnap, measure, static_cast<float>(fig_w), static_cast<float>(fig_h));
    }

    float middle_baseline_offset(const std::string& font_path, float fontsize) {
        // FONS_ALIGN_MIDDLE shifts the baseline by (ascender + descender) / 2;
        // this is the distance from a centred anchor to SVG's baseline.
        const auto vm = font_vmetrics(font_path, fontsize);
        return (vm.ascent + vm.descent) * 0.5f;
    }

    float top_baseline_offset(const std::string& font_path, float fontsize) {
        return font_vmetrics(font_path, fontsize).ascent;
    }

    float middle_baseline_offset(const std::string& font_path, float fontsize, std::string_view text) {
        const auto vm = label_vmetrics(font_path, fontsize, text);
        return (vm.ascent + vm.descent) * 0.5f;
    }

    float top_baseline_offset(const std::string& font_path, float fontsize, std::string_view text) {
        return label_vmetrics(font_path, fontsize, text).ascent;
    }

    namespace {
        // The legend box and swatches in figure pixels for the requested anchor. `mg`
        // is the distance from the anchor corner; the offset moves the box only.
        void place_legend(CellLayout& c, const LegendOptions& lo, const LegendRows& rows, float title_h) {
            PlotRect f = c.frame, e = c.extended;
            // Collapse the reference rectangle at a frame-relative point, keeping
            // the same edge alignment, margins and final pixel offsets.
            if (lo.anchor_x) {
                e.x = f.x = f.x + *lo.anchor_x * f.w;
                e.w = f.w = 0.0f;
            }
            if (lo.anchor_y) {
                e.y = f.y = f.y + (1.0f - *lo.anchor_y) * f.h;
                e.h = f.h = 0.0f;
            }
            const float mg = std::max(0.0f, lo.margin);
            const float w = rows.w, h = rows.h;
            float x = 0.0f, y = 0.0f;
            switch (lo.anchor) {
                case LegendAnchor::InsideTC: x = f.x + (f.w - w) * 0.5f; y = f.y + mg; break;
                case LegendAnchor::InsideBC: x = f.x + (f.w - w) * 0.5f; y = f.y + f.h - mg - h; break;
                case LegendAnchor::InsideCL: x = f.x + mg; y = f.y + (f.h - h) * 0.5f; break;
                case LegendAnchor::InsideCR: x = f.x + f.w - mg - w; y = f.y + (f.h - h) * 0.5f; break;
                case LegendAnchor::InsideC: x = f.x + (f.w - w) * 0.5f; y = f.y + (f.h - h) * 0.5f; break;
                case LegendAnchor::OutsideTC: x = e.x + (e.w - w) * 0.5f; y = e.y - mg - h; break;
                case LegendAnchor::OutsideBC: x = e.x + (e.w - w) * 0.5f; y = e.y + e.h + mg; break;
                case LegendAnchor::OutsideLC: x = e.x - mg - w; y = e.y + (e.h - h) * 0.5f; break;
                case LegendAnchor::OutsideRC: x = e.x + e.w + mg; y = e.y + (e.h - h) * 0.5f; break;
                case LegendAnchor::InsideTL: x = f.x + mg;
                    y = f.y + mg;
                    break;
                case LegendAnchor::InsideTR: x = f.x + f.w - mg - w;
                    y = f.y + mg;
                    break;
                case LegendAnchor::InsideBL: x = f.x + mg;
                    y = f.y + f.h - mg - h;
                    break;
                case LegendAnchor::InsideBR: x = f.x + f.w - mg - w;
                    y = f.y + f.h - mg - h;
                    break;
                case LegendAnchor::OutsideTL: x = e.x + mg;
                    y = e.y - mg - h;
                    break;
                case LegendAnchor::OutsideTR: x = e.x + e.w - mg - w;
                    y = e.y - mg - h;
                    break;
                case LegendAnchor::OutsideBL: x = e.x + mg;
                    y = e.y + e.h + mg;
                    break;
                case LegendAnchor::OutsideBR: x = e.x + e.w - mg - w;
                    y = e.y + e.h + mg;
                    break;
                case LegendAnchor::OutsideLT: x = e.x - mg - w;
                    y = e.y + mg;
                    break;
                case LegendAnchor::OutsideLB: x = e.x - mg - w;
                    y = e.y + e.h - mg - h;
                    break;
                case LegendAnchor::OutsideRT: x = e.x + e.w + mg;
                    y = e.y + mg;
                    break;
                case LegendAnchor::OutsideRB: x = e.x + e.w + mg;
                    y = e.y + e.h - mg - h;
                    break;
            }
            x += lo.offset_x;
            y += lo.offset_y;
            c.legend = {x, y, w, h};
            c.legend_title_x = x + w * 0.5f;
            c.legend_title_y = y + kLegendPad + (title_h - kTitleGap) * 0.5f;
            c.legend_slots.reserve(rows.slots.size());
            for (const LegendSlot& s: rows.slots) c.legend_slots.push_back({x + s.x, y + s.cy});
        }

        // A stepped bar's boundary labels: boundary k of n bands sits k/n along
        // the bar from vmin's end, at the numbers' anchor line. Every k-th is
        // kept, the smallest stride whose neighbours don't overlap (a line
        // height apart beside a vertical bar, their half widths plus a gap
        // along a horizontal one); the last boundary always shows, replacing
        // the one before it when they would overlap.
        std::vector<ColorbarBox::Label> colorbar_bound_labels(const ColorbarBox& b, const std::vector<double>& bounds,
                                                              const ColorbarOptions& cbo, float lh) {
            const std::size_t n = bounds.size() - 1;
            std::vector<ColorbarBox::Label> all(bounds.size());
            std::vector<float> w(bounds.size(), 0.0f);
            for (std::size_t k = 0; k < bounds.size(); ++k) {
                const float f = static_cast<float>(k) / static_cast<float>(n);
                all[k].text = colorbar_number(static_cast<float>(bounds[k]));
                if (b.horizontal) {
                    all[k].x = b.rect.x + f * b.rect.w;
                    all[k].y = b.vmin_y;
                    w[k] = text_width(cbo.font_path, cbo.fontsize, all[k].text);
                } else {
                    all[k].x = b.vmin_x;
                    all[k].y = b.rect.y + b.rect.h - f * b.rect.h;
                }
            }
            auto apart = [&](std::size_t i, std::size_t j) {
                if (b.horizontal) return std::fabs(all[j].x - all[i].x) >= 0.5f * (w[i] + w[j]) + kColorbarLabelGap;
                return std::fabs(all[j].y - all[i].y) >= lh;
            };
            std::vector<std::size_t> keep;
            for (std::size_t stride = 1; stride <= n; ++stride) {
                keep.clear();
                for (std::size_t k = 0; k <= n; k += stride) keep.push_back(k);
                if (keep.back() != n) {
                    if (keep.size() > 1 && !apart(keep.back(), n)) keep.back() = n;
                    else keep.push_back(n);
                }
                bool ok = true;
                for (std::size_t i = 1; ok && i < keep.size(); ++i) ok = apart(keep[i - 1], keep[i]);
                if (ok) break;
            }
            std::vector<ColorbarBox::Label> out;
            out.reserve(keep.size());
            for (std::size_t k: keep) out.push_back(std::move(all[k]));
            return out;
        }

        // Each bar in its block, outward from `start` (extended frame edge, or beyond a
        // legend on that side). Blocks come from compute_cell_decorations().
        void place_colorbars(CellLayout& c, const CellDecorations& dec, const ColorbarOptions& cbo,
                             DecorSide side, float start) {
            const PlotRect& f = c.frame;
            const float mg = std::max(0.0f, cbo.margin);
            const float bw = std::max(0.0f, cbo.width);
            const float lh = font_vmetrics(cbo.font_path, cbo.fontsize).line_height;
            const float ox = cbo.offset_x, oy = cbo.offset_y;

            float s = start;
            c.colorbars.reserve(dec.colorbars.size());
            for (const ColorbarSpec& spec: dec.colorbars) {
                // The name's own height: math in it may reach past the font's.
                const float name_lh = title_height(spec.name, cbo.font_path, cbo.fontsize);
                ColorbarBox b;
                b.cmap = spec.cmap;
                b.vmin = spec.vmin;
                b.vmax = spec.vmax;
                b.name = spec.name;
                switch (side) {
                    case DecorSide::Left:
                        b.rect = {s - mg - bw, f.y, bw, f.h};
                        b.num_align = HAlign::Right;
                        b.vmin_x = b.vmax_x = b.rect.x - kColorbarLabelGap;
                        b.vmax_y = f.y;
                        b.vmin_y = f.y + f.h;
                        // Half a line inside the block's outer edge, centred down the
                        // frame: outboard of the numbers.
                        b.name_x = s - spec.block + name_lh * 0.5f;
                        b.name_y = f.y + f.h * 0.5f;
                        s -= spec.block;
                        break;
                    case DecorSide::Top:
                        b.rect = {f.x, s - mg - bw, f.w, bw};
                        b.horizontal = true;
                        b.num_align = HAlign::Center;
                        b.vmin_x = f.x;
                        b.vmax_x = f.x + f.w;
                        b.vmin_y = b.vmax_y = b.rect.y - kColorbarLabelGap - lh * 0.5f;
                        b.name_x = f.x + f.w * 0.5f;
                        b.name_y = s - spec.block + name_lh * 0.5f;
                        s -= spec.block;
                        break;
                    case DecorSide::Bottom:
                        b.rect = {f.x, s + mg, f.w, bw};
                        b.horizontal = true;
                        b.num_align = HAlign::Center;
                        b.vmin_x = f.x;
                        b.vmax_x = f.x + f.w;
                        b.vmin_y = b.vmax_y = b.rect.y + bw + kColorbarLabelGap + lh * 0.5f;
                        b.name_x = f.x + f.w * 0.5f;
                        b.name_y = s + spec.block - name_lh * 0.5f;
                        s += spec.block;
                        break;
                    default: // Right
                        b.rect = {s + mg, f.y, bw, f.h};
                        b.num_align = HAlign::Left;
                        b.vmin_x = b.vmax_x = b.rect.x + bw + kColorbarLabelGap;
                        b.vmax_y = f.y;
                        b.vmin_y = f.y + f.h;
                        b.name_x = s + spec.block - name_lh * 0.5f;
                        b.name_y = f.y + f.h * 0.5f;
                        s += spec.block;
                        break;
                }
                // Placed from the block (where the space was reserved); an unnamed bar
                // gets no anchor.
                b.rect.x += ox;
                b.rect.y += oy;
                b.vmin_x += ox;
                b.vmin_y += oy;
                b.vmax_x += ox;
                b.vmax_y += oy;
                if (b.name.empty()) {
                    b.name_x = 0.0f;
                    b.name_y = 0.0f;
                } else {
                    b.name_x += ox;
                    b.name_y += oy;
                }
                if (spec.band_t.size() + 1 == spec.bounds.size() && !spec.band_t.empty()) {
                    b.band_t = spec.band_t;
                    b.labels = colorbar_bound_labels(b, spec.bounds, cbo, lh);
                }
                c.colorbars.push_back(std::move(b));
            }
        }

        // Aspect only needs ratios and distances from the centre. Half spans
        // remain representable even when opposite ends overflow a subtraction.
        double half_span(const AxisScale& s, double lo, double hi) {
            const double a = s.fwd(lo), b = s.fwd(hi);
            return std::fabs(b * 0.5 - a * 0.5);
        }

        // Axes::set_aspect() with Adjustable::Box: the frame shrunk, centred, to
        // the height-to-width ratio that draws a y unit `ratio` x units long.
        PlotRect aspect_frame(const PlotRect& f, const RenderSnapshot& s, const ResolvedLimits& l) {
            const double sx = half_span(s.xscale, l.xmin, l.xmax);
            const double sy = half_span(s.yscale, l.ymin, l.ymax);
            if (!(sx > 0.0) || !(sy > 0.0)) return f;
            const double want = s.aspect.ratio * (sy / sx);   // frame h / w
            PlotRect r = f;
            if (static_cast<double>(f.h) > static_cast<double>(f.w) * want) {
                r.h = std::max(1.0f, static_cast<float>(static_cast<double>(f.w) * want));
                r.y += (f.h - r.h) * 0.5f;
            } else {
                r.w = std::max(1.0f, static_cast<float>(static_cast<double>(f.h) / want));
                r.x += (f.w - r.w) * 0.5f;
            }
            return r;
        }

        // Adjustable::Datalim: the cell's own axes' limits with one axis widened
        // about its centre (in scale space) so the frame `f` draws the ratio --
        // the unshared axis when the other is shared, else whichever must grow.
        // Both shared is refused by the setters; drawn unwidened.
        std::optional<ResolvedLimits> aspect_limits(const RenderSnapshot& s, const ResolvedLimits& l,
                                                    const PlotRect& f) {
            const bool xs = s.xshare != 0, ys = s.yshare != 0;
            if (xs && ys) return std::nullopt;
            const double sx = half_span(s.xscale, l.xmin, l.xmax);
            const double sy = half_span(s.yscale, l.ymin, l.ymax);
            if (!(sx > 0.0) || !(sy > 0.0) || !(f.w > 0.0f) || !(f.h > 0.0f)) return std::nullopt;
            const double r = s.aspect.ratio;
            const double need_y = sx * (static_cast<double>(f.h) / f.w / r);
            const double need_x = sy * (static_cast<double>(f.w) / f.h * r);
            const bool widen_y = xs || (!ys && need_y > sy);
            // About the centre, keeping the limits' direction.
            const auto about = [](const AxisScale& sc, double& lo, double& hi, double radius) {
                const double a = sc.fwd(lo), b = sc.fwd(hi);
                const double c = a * 0.5 + b * 0.5;
                const double half = b < a ? -radius : radius;
                lo = sc.inv(c - half);
                hi = sc.inv(c + half);
            };
            ResolvedLimits out = l;
            if (widen_y) about(s.yscale, out.ymin, out.ymax, need_y);
            else about(s.xscale, out.xmin, out.xmax, need_x);
            if (!std::isfinite(out.xmin) || !std::isfinite(out.xmax) || !std::isfinite(out.ymin)
                || !std::isfinite(out.ymax)) return std::nullopt;
            return out;
        }

        // One 2D axes' part of a cell's layout, its frame already placed: transform,
        // ticks, axis lines and label and title anchors. `al`: the cell's own
        // furniture (reach + axis titles, cell_o); fw/fh the figure size.
        void layout_axes(CellLayout& c, const RenderSnapshot& s2, const CellPrep& p, const PlotInsets& al,
                         float fw, float fh, const CellMeasure& measure) {
            const AxesStyle& st = s2.axes_style;
            c.xticks = p.xticks;
            c.yticks = p.yticks;
            c.xminor = p.xminor;
            c.yminor = p.yminor;
            c.xlabels = p.xlabels;
            c.ylabels = p.ylabels;

            c.tr = {
                p.limits.xmin, p.limits.xmax,
                p.limits.ymin, p.limits.ymax,
                c.frame.x, c.frame.y, c.frame.w, c.frame.h, fw, fh,
                s2.xscale, s2.yscale
            };

            // Axis lines through the transform, so Mid and pins need no special
            // case and Low/High land exactly on the edges.
            const AxisPlacement& xa = p.xaxis;
            const AxisPlacement& ya = p.yaxis;
            c.xaxis_y = c.tr.to_py(xa.pos);
            c.yaxis_x = c.tr.to_px(ya.pos);
            c.xaxis_interior = xa.interior;
            c.yaxis_interior = ya.interior;
            c.axis_on = s2.axis_on;
            c.xaxis_on = s2.axis_on && s2.xaxis_on;
            c.yaxis_on = s2.axis_on && s2.yaxis_on;
            c.xgrid = c.xgrid && c.xaxis_on;
            c.ygrid = c.ygrid && c.yaxis_on;
            c.xtick_dir = xa.high ? -1.0f : 1.0f;
            c.ytick_dir = ya.high ? 1.0f : -1.0f;

            // x labels keep one top-aligned anchor; y labels flip alignment to
            // face their axis.
            const TickLook xk = tick_look(st, TickAxis::X), yk = tick_look(st, TickAxis::Y);
            const float xoff = p.mark_reach(xk, true) + kTickLabelGap + (p.decoration ? measure.secondary_top : 0.0f);
            const float yoff = p.mark_reach(yk, false) + kTickLabelGap + (p.decoration ? measure.secondary_right : 0.0f);
            c.xlabel_top = c.xtick_dir > 0.0f
                               ? c.xaxis_y + xoff
                               : c.xaxis_y - xoff - p.xblocks.height;
            c.ylabel_x = c.yaxis_x + c.ytick_dir * yoff;
            c.ylabel_align = c.ytick_dir > 0.0f ? HAlign::Left : HAlign::Right;

            // Each block's near edge faces the marks; its centre follows its tick.
            if (c.xaxis_on && st.show_xticks && c.xlabels && !p.xblocks.blocks.empty()) {
                auto& labels = c.xblocks.emplace();
                for (std::size_t i = 0; i < c.xticks.size(); ++i) {
                    const float px = c.tr.to_px(c.xticks[i].value);
                    if (!c.xtick_in_frame(px)) continue;
                    const auto& block = p.xblocks.blocks[i];
                    auto& d = labels.emplace_back(block.text);
                    d.ax = px;
                    d.ay = c.xaxis_y + c.xtick_dir * (xoff + block.h * 0.5f);
                }
            }
            if (c.yaxis_on && st.show_yticks && c.ylabels && !p.yblocks.blocks.empty()) {
                auto& labels = c.yblocks.emplace();
                for (std::size_t i = 0; i < c.yticks.size(); ++i) {
                    const float py = c.tr.to_py(c.yticks[i].value);
                    if (!c.ytick_in_frame(py)) continue;
                    const auto& block = p.yblocks.blocks[i];
                    auto& d = labels.emplace_back(block.text);
                    d.ax = c.ylabel_x + c.ytick_dir * block.w * 0.5f;
                    d.ay = py;
                }
            }

            // Just outside the cell's furniture (cell_a), hugging the frame (a
            // twin's on its own axis' side).
            const float frame_cx = c.frame.x + c.frame.w * 0.5f;
            const float xtitle_lh = title_height(s2.xtitle, st.font_path, st.xtitle_fontsize);
            c.xtitle_x = frame_cx;
            c.xtitle_y = p.xtitle_top ? c.frame.y - al.top + xtitle_lh * 0.5f
                                      : c.frame.y + c.frame.h + al.bottom - xtitle_lh * 0.5f;

            const float ytitle_lh = title_height(s2.ytitle, st.font_path, st.ytitle_fontsize);
            c.ytitle_x = p.ytitle_right ? c.frame.x + c.frame.w + al.right - ytitle_lh * 0.5f
                                        : c.frame.x - al.left + ytitle_lh * 0.5f;
            c.ytitle_y = c.frame.y + c.frame.h * 0.5f;

            for (const auto& edge : p.secondary) {
                auto& child = c.secondary.emplace_back();
                child.slot = c.slot;
                child.cell = c.cell;
                child.frame = c.frame;
                child.extended = c.extended;
                child.reserved = c.reserved;
                child.xgrid = child.ygrid = false;
                child.decoration = edge.decoration;
                layout_axes(child, *edge.decoration, edge, al, fw, fh, measure);
                // Label anchors already include clearance. Start marks beyond
                // the host's tick band even when its labels are hidden.
                if (child.xaxis_on && c.xaxis_on && xa.high && st.show_xticks)
                    child.xaxis_y -= measure.secondary_top;
                if (child.yaxis_on && c.yaxis_on && ya.high && st.show_yticks)
                    child.yaxis_x += measure.secondary_right;
            }
        }

        // A polar cell's part, its frame already placed: the transform for its
        // unit-space lines and the plan both drawers draw the frame from.
        void layout_polar(CellLayout& c, const RenderSnapshotPolar& sp, const CellPrep& p, float fw, float fh) {
            const RenderSnapshot& s2 = sp.objects;
            const AxesStyle& st = s2.axes_style;
            const PolarMap& m = p.pmap;
            c.tr = polar_transform(c.frame, m, fw, fh);
            PolarPlan pl;
            pl.map = m;
            pl.cx = static_cast<float>(c.tr.to_px(0.0));
            pl.cy = static_cast<float>(c.tr.to_py(0.0));
            const PolarBox b = polar_box(m);
            pl.radius = c.frame.w / static_cast<float>(b.xmax - b.xmin);
            pl.tlabels = s2.axis_on && st.show_xticks;
            pl.rlabels = s2.axis_on && st.show_yticks;

            const TickLook xk = tick_look(st, TickAxis::X);
            for (const Tick& t: p.xticks) {
                const double a = m.angle(t.value * kPolarDeg);
                const float w = label_width(st.font_path, xk.label_fontsize, t.label);
                const float h = label_vmetrics(st.font_path, xk.label_fontsize, t.label).line_height;
                const float d = pl.radius + kPolarLabelGap + polar_box_reach(w, h, a);
                pl.spokes.push_back({t.value, t.label, pl.cx + d * static_cast<float>(std::cos(a)),
                                     pl.cy - d * static_cast<float>(std::sin(a))});
            }
            // Along rlabel_position, kept inside a sector's span.
            double at = sp.style.rlabel_position;
            if (!m.full()) at = std::clamp(at, sp.view.thetamin, sp.view.thetamax);
            const double ra = m.angle(at * kPolarDeg);
            for (const Tick& t: p.yticks) {
                const float rr = pl.radius * static_cast<float>(m.rho(t.value));
                pl.rings.push_back({t.value, t.label, pl.cx + rr * static_cast<float>(std::cos(ra)),
                                    pl.cy - rr * static_cast<float>(std::sin(ra))});
            }
            c.polar = std::move(pl);
        }

        // Connect corresponding screen corners along the two outer tangents.
        // For overlapping boxes without two tangents, use opposite corners.
        void plan_indicator(CellLayout& parent, const InsetIndicator& p, const CellLayout& child) {
            auto stroke = p.opts;
            if (!stroke.visible || stroke.linestyle == LineStyle::None || !(stroke.linewidth > 0)) return;
            stroke.color.a *= stroke.alpha;
            const auto& tr = parent.tr;
            const auto& b = p.bounds;
            float l = tr.to_px(b ? b->left : child.tr.xmin);
            float r = tr.to_px(b ? b->left + b->width : child.tr.xmax);
            float t = tr.to_py(b ? b->bottom + b->height : child.tr.ymax);
            float bot = tr.to_py(b ? b->bottom : child.tr.ymin);
            // A pan can put the zoom box outside the parent's log domain.
            if (!std::isfinite(l) || !std::isfinite(r) || !std::isfinite(t) || !std::isfinite(bot)) return;
            if (l > r) std::swap(l, r);
            if (t > bot) std::swap(t, bot);
            auto& paths = parent.indicator_paths;
            paths.push_back({{l, r, r, l, l}, {t, t, bot, bot, t}, stroke});
            const auto& f = child.frame;
            const float right = f.x + f.w, bottom = f.y + f.h;
            const bool tl = (l < f.x) != (t < f.y), br = (r < right) != (bot < bottom);
            const bool tright = (r < right) == (t < f.y), bl = (l < f.x) == (bot < bottom);
            if (tl + br + tright + bl != 2) {
                paths.push_back({{l, f.x}, {t, f.y}, stroke});
                paths.push_back({{r, right}, {bot, bottom}, stroke});
                return;
            }
            if (tl) paths.push_back({{l, f.x}, {t, f.y}, stroke});
            if (br) paths.push_back({{r, right}, {bot, bottom}, stroke});
            if (tright) paths.push_back({{r, right}, {t, f.y}, stroke});
            if (bl) paths.push_back({{l, f.x}, {bot, bottom}, stroke});
        }

        // Layout from stored measurements plus this frame's limits and ticks.
        FigureLayout layout_with(const FigureSnapshot& fsnap, const std::vector<CellPrep>& prep,
                                 const FigureMeasure& measure, int fig_w, int fig_h) {
            FigureLayout out;
            out.suptitle_band = measure.suptitle_band;

            const float fw = static_cast<float>(fig_w), fh = static_cast<float>(fig_h);

            const std::vector<CellMeasure>& ms = measure.cells;
            LegendRows keys;
            const auto& legend = measure.figure_legend;
            out.tracks = tracks_at(fsnap, measure, fw, fh, &keys);
            const auto& t = out.tracks;
            const float left = t.col_x.front(), right = t.col_x.back() + t.col_w.back();
            const float top = t.row_y.front(), bottom = t.row_y.back() + t.row_h.back();
            const float xb = measure.supxtitle.box.h, yb = measure.supytitle.box.h;
            auto anchor = [](HAlign align, float start, float end) {
                if (align == HAlign::Left) return start;
                if (align == HAlign::Right) return end;
                return (start + end) * 0.5f;
            };
            if (xb > 0) {
                auto& x = out.shared_titles.emplace_back(measure.supxtitle);
                x.ax += anchor(x.ha, left, right);
                x.ay += bottom + xb * 0.5f;
            }
            if (yb > 0) {
                auto& y = out.shared_titles.emplace_back(measure.supytitle);
                y.ax += left - yb * 0.5f;
                y.ay += anchor(y.ha, bottom, top);
            }
            if (!keys.slots.empty()) {
                auto& c = out.figure_legend;
                c.frame = {0, 0, fw, fh};
                // Outside keys surround the grid and both axis title bands.
                c.extended = {left - yb, top, right - left + yb, bottom - top + xb};
                c.legend_entries = legend.dec.legend_entries;
                place_legend(c, fsnap.legend.opts, keys, legend.dec.legend_title_h);
            }

            // A cell is the whole subplot, so gaps are between subplots. A span
            // runs from its first cell to its last, including inner gaps. Track
            // sizes are weighted shares. Every frame is sized at once (aligned
            // ones depend on each other).
            std::vector<PlotRect> cells;
            cells.reserve(fsnap.axes.size());
            for (const auto& a : fsnap.axes)
                cells.push_back(a.slot.parent ? PlotRect{} : cell_rect(a.slot, t, {0, 0, fw, fh}));
            auto fits = fit_cells(&fsnap, ms, cells);
            std::unordered_map<CellId, std::size_t> placed;

            out.cells.reserve(fsnap.axes.size());
            for (std::size_t i = 0; i < fsnap.axes.size(); ++i) {
                const auto& fa = fsnap.axes[i];
                const CellMeasure& me = ms[i];
                const AxesSlot& s = fa.slot;
                CellLayout c;
                c.slot = s;
                // Creation order puts every parent first. Use its final frame,
                // not the nominal cell or a data transform, even on frozen fits.
                if (s.parent) {
                    const auto& parent = out.cells[placed.at(s.parent)];
                    cells[i] = cell_rect(s, t, parent.frame);
                    fits[i] = fit_cells(nullptr, {&me, 1}, {&cells[i], 1})[0];
                    // Stable ties put the later child above its parent. Keep the
                    // requested order on the live handle for subsequent frames.
                    c.slot.cell_zorder = std::max(s.cell_zorder, parent.slot.cell_zorder);
                }
                placed.emplace(s.cell_id, i);
                const CellFit& fit = fits[i];
                const LegendRows& rows = fit.rows;
                c.cell = cells[i];
                c.reserved = fit.res;
                c.frame = {c.cell.x + c.reserved.left, c.cell.y + c.reserved.top, fit.frame_w, fit.frame_h};
                // Axes::set_aspect(): Box shrinks the frame before anything is
                // placed around it, so all of it follows; Datalim widens the
                // limits below instead.
                const RenderSnapshot* own2d = fa.snap2d();
                if (own2d && own2d->aspect.ratio > 0.0 && own2d->aspect.adjustable == Adjustable::Box) {
                    c.frame = aspect_frame(c.frame, *own2d, prep[i].limits);
                    // A shorter frame can expose more of a label. Stay centred
                    // where possible, but keep both reaches inside the cell.
                    if (c.frame.w < fit.frame_w && (!me.reach_l.pokes.empty() || !me.reach_r.pokes.empty())) {
                        const float xmin = c.cell.x + outer_left(me) + me.reach_l.at(c.frame.w);
                        const float xmax = c.cell.x + c.cell.w - outer_right(me) - me.reach_r.at(c.frame.w) - c.frame.w;
                        if (xmin <= xmax) c.frame.x = std::clamp(c.frame.x, xmin, xmax);
                    }
                }
                // A polar frame is as round as its box.
                if (prep[i].polar) c.frame = polar_frame(c.frame, prep[i].pmap);

                // cell_o around the frame, the cell's own: everything else hugs
                // it, so an aligned group's slack lies at the cell edge.
                const PlotInsets al = {
                    me.reach_l.at(c.frame.w) + me.titles.left, me.reach_r.at(c.frame.w) + me.titles.right,
                    me.reach_t.at(c.frame.h) + me.titles.top, me.reach_b.at(c.frame.h) + me.titles.bottom
                };
                const float fm = me.frame_margin;
                c.extended = {
                    c.frame.x - al.left - fm, c.frame.y - al.top - fm,
                    c.frame.w + al.left + al.right + 2.0f * fm, c.frame.h + al.top + al.bottom + 2.0f * fm
                };

                const AxesStyle& st = visit_cell(
                    fa, [](const auto& sn) -> const AxesStyle& { return sn.axes_style; });
                const LegendOptions& lo = visit_cell(
                    fa, [](const auto& sn) -> const LegendOptions& { return sn.legend_opts; });
                const ColorbarOptions& cbo = visit_cell(
                    fa, [](const auto& sn) -> const ColorbarOptions& { return sn.colorbar_opts; });

                // The axes title: atop cell_d (beyond a top legend and colorbars),
                // centred on the frame (as in 2D).
                const float frame_cx = c.frame.x + c.frame.w * 0.5f;
                c.title_x = frame_cx;
                const std::string& title = visit_cell(
                    fa, [](const auto& sn) -> const std::string& { return sn.title; });
                c.title_y = c.extended.y - top_decor(me, rows) - me.title
                            + title_height(title, st.font_path, st.title_fontsize) * 0.5f;

                // Legend first, then the bars outboard of it.
                if (!me.dec.legend_entries.empty()) {
                    c.legend_entries = me.dec.legend_entries;
                    place_legend(c, lo, rows, me.dec.legend_title_h);
                }
                if (!me.dec.colorbars.empty()) {
                    const PlotRect& e = c.extended;
                    float start = 0.0f;
                    const float legend_w = me.dec.legend_block;
                    const float legend_h = me.legend_margin + rows.h;
                    switch (me.bars) {
                        case DecorSide::Left: start = e.x - (me.legend == DecorSide::Left ? legend_w : 0.0f);
                            break;
                        case DecorSide::Top: start = e.y - (me.legend == DecorSide::Top ? legend_h : 0.0f);
                            break;
                        case DecorSide::Bottom: start = e.y + e.h + (me.legend == DecorSide::Bottom ? legend_h : 0.0f);
                            break;
                        default: start = e.x + e.w + (me.legend == DecorSide::Right ? legend_w : 0.0f);
                            break;
                    }
                    // A cell too narrow for its decorations lets the bars run past its
                    // edge rather than dropping them.
                    place_colorbars(c, me.dec, cbo, me.bars, start);
                }

                if (const RenderSnapshot3D* s3 = fa.snap3d()) {
                    // The projector last: it fits the box to the final frame.
                    c.box3d = Box3DLayout{
                        Projector3D(prep[i].tf3, s3->camera, c.frame, s3->box_style.margin),
                        prep[i].xticks, prep[i].yticks, prep[i].zticks, prep[i].minors3
                    };
                } else if (const RenderSnapshotPolar* sp = fa.snappolar()) {
                    layout_polar(c, *sp, prep[i], fw, fh);
                } else {
                    // Empty for 3D: its ticks are in `box3d`. The transform
                    // carries Datalim's widened limits, so a pan keeps them.
                    std::optional<ResolvedLimits> wide;
                    if (own2d->aspect.datalim()) wide = aspect_limits(*own2d, prep[i].limits, c.frame);
                    if (wide) layout_axes(c, *own2d, reprepare(fa, *own2d, prep[i], *wide), al, fw, fh, me);
                    else layout_axes(c, *own2d, prep[i], al, fw, fh, me);
                    // Twins over the same frame; a twin's grid draws its own axis only.
                    for (std::size_t k = 0; k < fa.twins.size(); ++k) {
                        CellLayout tc;
                        tc.slot = c.slot;
                        tc.cell = c.cell;
                        tc.frame = c.frame;
                        tc.extended = c.extended;
                        tc.reserved = c.reserved;
                        tc.layer = fa.twins[k].layer;
                        layout_axes(tc, fa.twins[k].snap, prep[i].twins[k], al, fw, fh, me);
                        (tc.layer == kLayerTwinX ? tc.xgrid : tc.ygrid) = false;
                        c.twins.push_back(std::move(tc));
                    }
                }

                out.cells.push_back(std::move(c));
            }

            // Both transforms must be final, including aspect and navigation.
            const auto indicators = [&](CellLayout& layer, const RenderSnapshot& snap) {
                for (const auto& p : snap.indicators) {
                    const auto it = placed.find(p.inset);
                    if (it != placed.end()) plan_indicator(layer, p, out.cells[it->second]);
                }
            };
            for (std::size_t i = 0; i < fsnap.axes.size(); ++i) {
                const auto& a = fsnap.axes[i];
                if (const auto* s = a.snap2d()) indicators(out.cells[i], *s);
                for (std::size_t k = 0; k < a.twins.size(); ++k)
                    indicators(out.cells[i].twins[k], a.twins[k].snap);
            }
            return out;
        }
    } // namespace

    namespace {
        // The edge a hidden axis lies on, off; an interior one has none.
        void hide_axis_edges(Spines& spines, const CellLayout& c, bool x, bool y) {
            if (x && !c.xaxis_on && !c.xaxis_interior) (c.xtick_dir < 0.0f ? spines.top : spines.bottom).on = false;
            if (y && !c.yaxis_on && !c.yaxis_interior) (c.ytick_dir > 0.0f ? spines.right : spines.left).on = false;
        }
    } // namespace

    AxesStyle drawn_style(const AxesStyle& st, const CellLayout& c) {
        AxesStyle out = st;
        out.show_xticks = out.show_xticks && c.xaxis_on;
        out.show_yticks = out.show_yticks && c.yaxis_on;
        return out;
    }

    ResolvedFrame drawn_frame_style(const FigureAxesSnapshot& axes, const CellLayout& c) {
        const AxesStyle* tx = nullptr;
        const AxesStyle* ty = nullptr;
        for (const TwinSnapshot& t : axes.twins) (t.layer == kLayerTwinX ? tx : ty) = &t.snap.axes_style;
        ResolvedFrame frame = resolve_frame(axes.snap2d()->axes_style, tx, ty);
        hide_axis_edges(frame.edges, c, true, true);
        for (const auto& a : axes.snap2d()->secondary) {
            if (!a.visible) continue;
            auto& edge = a.x ? frame.edges.top : frame.edges.right;
            edge.on = edge.on && a.style.spine.on;
            if (a.style.spine.color) edge.color = a.style.spine.color;
            (a.x ? frame.top_width : frame.right_width) = a.style.spine_linewidth;
        }
        // A twin's own axis only: its shared one is the host's. A twin with
        // its whole axis off keeps the edge (set_axis_visible() is the layer's).
        for (const CellLayout& t : c.twins)
            if (t.axis_on) hide_axis_edges(frame.edges, t, t.layer != kLayerTwinX, t.layer != kLayerTwinY);
        return frame;
    }

    FigureLayout compute_figure_layout(const FigureSnapshot& fsnap, int fig_w, int fig_h,
                                       FigureMeasure* out_measure) {
        // FigureOptions::mathtext for every label measured below.
        const MathTextScope math(fsnap.mathtext, fsnap.math_font);
        // One prepare() per axes, shared by measure and cell pass (limits and
        // ticks once per frame).
        const std::vector<CellPrep> prep = prepare_all(fsnap);
        FigureMeasure measure = measure_with(fsnap, prep, nullptr);
        FigureLayout out = layout_with(fsnap, prep, measure, fig_w, fig_h);
        if (out_measure) *out_measure = std::move(measure);
        return out;
    }

    FigureLayout compute_figure_layout(const FigureSnapshot& fsnap, const FigureMeasure& measure,
                                       int fig_w, int fig_h) {
        // FigureOptions::mathtext for every label measured below.
        const MathTextScope math(fsnap.mathtext, fsnap.math_font);
        if (!measure_fits(measure, fsnap)) return compute_figure_layout(fsnap, fig_w, fig_h);
        return layout_with(fsnap, prepare_all(fsnap), measure, fig_w, fig_h);
    }

    FigureLayout LayoutStore::fit(const FigureSnapshot& fsnap, int fig_w, int fig_h) {
        // Generation 0 is "never stamped", never unchanged.
        const bool due = refit_ || !measure_ || fsnap.layout_generation == 0
                         || fsnap.layout_generation != generation_ || fig_w != w_ || fig_h != h_
                         || !measure_fits(*measure_, fsnap);
        if (!due) {
            const MathTextScope math(fsnap.mathtext, fsnap.math_font);
            return layout_with(fsnap, prepare_all(fsnap), *measure_, fig_w, fig_h);
        }

        auto fresh = std::make_shared<FigureMeasure>();
        FigureLayout out = compute_figure_layout(fsnap, fig_w, fig_h, fresh.get()); {
            std::scoped_lock lk(mutex_);
            measure_ = std::move(fresh);
        }
        generation_ = fsnap.layout_generation;
        w_ = fig_w;
        h_ = fig_h;
        refit_ = false;
        return out;
    }

    std::shared_ptr<const FigureMeasure> LayoutStore::load() const {
        std::scoped_lock lk(mutex_);
        return measure_;
    }
} // namespace sextant
