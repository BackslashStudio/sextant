// Style files: a figure's look (and, at the State level, its content-like
// settings) as YAML, and the way back. The walk reads the live Impls (Figure is
// the friend that may) and writes a YAML tree; reading builds FigureEdits and
// applies them through the same appliers a panel edit uses, so nothing here
// knows how a field is stored. Option structs go through yaml_describe.h; the
// few types describe() does not cover (ticks, limits, scales, aspect, polar
// view and rings) are written by hand below.
#include "axes_rect.h"
#include "axis_scale.h"
#include "figure_edits.h"
#include "figure_impl.h"
#include "figure_image.h"
#include "style_file.h"
#include "sextant/figure.h"
#include "tick.h"
#include "ticker.h"
#include "volume_validation.h"
#include "yaml_describe.h"
#include "yaml_io.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace sextant {
namespace {

namespace dt = yaml::detail;
using yaml::Issues;
using yaml::Node;

constexpr int kFormatVersion = 1;

using FigImpl    = detail::FigureAccess::Impl;
using AxesImpl   = FigImpl::AxesImpl;
using Axes3DImpl = FigImpl::Axes3DImpl;
using PolarImpl  = FigImpl::PolarImpl;

std::string join(const std::string& a, std::string_view b) {
    return a.empty() ? std::string(b) : a + "." + std::string(b);
}

std::string at_index(const std::string& a, std::size_t i) {
    return a + "[" + std::to_string(i) + "]";
}

// --- Option structs -----------------------------------------------------------

template <class T>
Node opts_node(const T& o) { return yaml::to_node(o, T{}); }

// A text's look is two structs.
Node opts_node(const TextStyle& o) {
    Node m = Node::make_map();
    m.add("text", yaml::to_node(o.text, TextOptions{}));
    m.add("arrow", yaml::to_node(o.arrow, ArrowOptions{}));
    return m;
}

template <class T>
void read_opts(const Node& n, T& o, Issues& is, const std::string& at) {
    yaml::from_node(n, o, is, at);
}

void read_opts(const Node& n, TextStyle& o, Issues& is, const std::string& at) {
    if (n.kind == Node::Kind::Null) return;
    if (!n.is_map()) {
        is.add(at + ": expected a mapping, got " + dt::got(n));
        return;
    }
    if (const Node* t = n.find("text")) yaml::from_node(*t, o.text, is, join(at, "text"));
    if (const Node* a = n.find("arrow")) yaml::from_node(*a, o.arrow, is, join(at, "arrow"));
    std::string extra;
    for (const auto& kv : n.map)
        if (kv.first != "text" && kv.first != "arrow") extra += (extra.empty() ? "" : ", ") + kv.first;
    if (!extra.empty()) is.add(at + ": unknown keys skipped: " + extra);
}

// What a file never carries (the per-point arrays) stays as the target has it.
template <class T>
void keep_data(T& fresh, const T& cur) {
    if constexpr (described<T>) {
        std::vector<std::pair<std::string_view, const void*>> src;
        auto collect = [&](std::string_view name, const auto& x) {
            using X = std::remove_cvref_t<decltype(x)>;
            if constexpr (std::is_same_v<X, std::vector<double>> || std::is_same_v<X, std::vector<std::string>>
                          || std::is_same_v<X, std::vector<Color>>)
                if (yaml::is_data_field(name, x, std::is_same_v<T, BarOptions>)) src.emplace_back(name, &x);
        };
        describe(collect, cur);
        auto assign = [&](std::string_view name, auto& x) {
            using X = std::remove_cvref_t<decltype(x)>;
            if constexpr (std::is_same_v<X, std::vector<double>> || std::is_same_v<X, std::vector<std::string>>
                          || std::is_same_v<X, std::vector<Color>>)
                if (yaml::is_data_field(name, x, std::is_same_v<T, BarOptions>))
                    for (const auto& [k, p] : src)
                        if (k == name) x = *static_cast<const X*>(p);
        };
        describe(assign, fresh);
    }
}

// --- Reading one mapping ------------------------------------------------------

struct Obj {
    const Node& n;
    Issues& is;
    std::string path;
    bool ok = true;
    std::vector<std::string> seen;

    Obj(const Node& node, Issues& issues, std::string p) : n(node), is(issues), path(std::move(p)) {
        if (n.kind == Node::Kind::Null) ok = false;   // "key:" with nothing under it
        else if (!n.is_map()) {
            is.add((path.empty() ? std::string("(top level)") : path) + ": expected a mapping, got " + dt::got(n));
            ok = false;
        }
    }

    const Node* at(std::string_view k) {
        seen.emplace_back(k);
        return ok ? n.find(k) : nullptr;
    }

    std::string sub(std::string_view k) const { return join(path, k); }

    template <class X>
    bool leaf(std::string_view k, X& x) {
        const Node* c = at(k);
        if (!c) return false;
        std::string err;
        X v = x;
        if (!dt::decode_leaf(*c, v, err)) { is.add(sub(k) + ": " + err); return false; }
        x = std::move(v);
        return true;
    }

    template <class X>
    void set(std::string_view k, std::optional<X>& dst) {
        X v{};
        if (leaf(k, v)) dst = std::move(v);
    }

    template <class T>
    void section(std::string_view k, const T& cur, std::optional<T>& dst) {
        const Node* c = at(k);
        if (!c) return;
        T fresh{};
        keep_data(fresh, cur);
        if constexpr (std::is_same_v<T, Plane2DOptions>)
            if (c->find("zorder")) fresh.zorder = cur.zorder;
        if constexpr (std::is_same_v<T, AxesStyle>) {
            if (c->find("xtick_rotation")) fresh.xtick_rotation = cur.xtick_rotation;
            if (c->find("ytick_rotation")) fresh.ytick_rotation = cur.ytick_rotation;
        }
        if constexpr (std::is_same_v<T, LegendOptions>) {
            // A malformed value keeps its field; omitted style fields reset.
            auto seed = [&](std::string_view key, auto& value, const auto& current) {
                if (key == "title" || key == "entries" || c->find(key)) value = current;
            };
            describe(seed, fresh, cur);
        }
        read_opts(*c, fresh, is, sub(k));
        if constexpr (std::is_same_v<T, LegendOptions>) {
            for (auto [key, member] : {std::pair{"fontsize", &LegendOptions::fontsize},
                                      std::pair{"margin", &LegendOptions::margin},
                                      std::pair{"offset_x", &LegendOptions::offset_x},
                                      std::pair{"offset_y", &LegendOptions::offset_y}}) {
                if (!std::isfinite(fresh.*member)) {
                    is.add(join(sub(k), key) + ": expected a finite number");
                    fresh.*member = cur.*member;
                }
            }
            if (fresh.title_fontsize && (!std::isfinite(*fresh.title_fontsize) || *fresh.title_fontsize <= 0)) {
                is.add(join(sub(k), "title_fontsize") + ": expected a finite positive size");
                fresh.title_fontsize = cur.title_fontsize;
            }
            if (fresh.ncols < 0) {
                is.add(join(sub(k), "ncols") + ": expected a non-negative count");
                fresh.ncols = cur.ncols;
            }
            for (auto [key, member] : {std::pair{"anchor_x", &LegendOptions::anchor_x},
                                      std::pair{"anchor_y", &LegendOptions::anchor_y}}) {
                if (fresh.*member && !std::isfinite(*(fresh.*member))) {
                    is.add(join(sub(k), key) + ": expected a finite number");
                    fresh.*member = cur.*member;
                }
            }
        }
        if constexpr (std::is_same_v<T, AxesStyle>) {
            for (auto [key, member] : {std::pair{"xtick_rotation", &AxesStyle::xtick_rotation},
                                      std::pair{"ytick_rotation", &AxesStyle::ytick_rotation}}) {
                if (!std::isfinite(fresh.*member)) {
                    is.add(join(sub(k), key) + ": expected a finite number");
                    fresh.*member = cur.*member;
                }
            }
        }
        dst = std::move(fresh);
    }

    void finish() {
        if (!ok) return;
        std::string extra;
        for (const auto& kv : n.map) {
            bool known = false;
            for (const auto& s : seen) known = known || s == kv.first;
            if (!known) extra += (extra.empty() ? "" : ", ") + kv.first;
        }
        if (!extra.empty()) is.add((path.empty() ? std::string("(top level)") : path) + ": unknown keys skipped: " + extra);
    }
};

template <class X>
void put(Node& m, const char* k, const X& x) { m.add(k, dt::encode_leaf(x)); }

template <class T>
void put_section(Node& m, const char* k, const T& v) { m.add(k, opts_node(v)); }

// --- Ticks, limits, scales ----------------------------------------------------

Node ticks_node(const std::optional<std::vector<Tick>>& t) {
    if (!t || t->empty()) return Node::scalar("auto");
    Node s = Node::make_seq();
    for (const Tick& k : *t) {
        if (k.auto_label) {
            s.push(dt::encode_leaf(k.value));
        } else {
            Node m = Node::make_map();
            put(m, "value", k.value);
            put(m, "label", k.label);
            s.push(std::move(m));
        }
    }
    return s;
}

Tick auto_tick(double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%g", v);
    return {v, buf, true};
}

// "auto" gives an empty list (the axes' own ticks); nullopt = bad, already reported.
std::optional<std::vector<Tick>> ticks_read(const Node& n, Issues& is, const std::string& at) {
    if (n.is_scalar() && !n.quoted && n.text == "auto") return std::vector<Tick>{};
    if (!n.is_seq()) {
        is.add(at + ": expected auto or a list of ticks, got " + dt::got(n));
        return std::nullopt;
    }
    std::vector<Tick> out;
    bool bad = false;
    for (std::size_t i = 0; i < n.seq.size(); ++i) {
        const Node& e = n.seq[i];
        const std::string here = at_index(at, i);
        std::string err;
        if (e.is_map()) {
            Obj o(e, is, here);
            double v = 0;
            std::string label;
            if (!o.leaf("value", v)) { if (!e.find("value")) is.add(here + ": a tick needs a value"); bad = true; }
            const bool has_label = o.leaf("label", label);
            o.finish();
            if (!bad) out.push_back(has_label ? Tick{v, label, false} : auto_tick(v));
        } else {
            double v = 0;
            if (dt::decode_leaf(e, v, err)) out.push_back(auto_tick(v));
            else { is.add(here + ": " + err); bad = true; }
        }
    }
    if (bad) return std::nullopt;
    return out;
}

Node lim_node(bool autoscale, double lo, double hi) {
    if (autoscale) return Node::scalar("auto");
    Node s = Node::make_seq();
    s.push(dt::encode_leaf(lo));
    s.push(dt::encode_leaf(hi));
    return s;
}

bool lim_read(const Node& n, std::optional<bool>& autoscale, std::optional<double>& lo,
              std::optional<double>& hi, Issues& is, const std::string& at) {
    if (n.is_scalar() && !n.quoted && n.text == "auto") { autoscale = true; return true; }
    double a = 0, b = 0;
    std::string err;
    if (n.is_seq() && n.seq.size() == 2 && dt::decode_leaf(n.seq[0], a, err) && dt::decode_leaf(n.seq[1], b, err)) {
        autoscale = false; lo = a; hi = b;
        return true;
    }
    is.add(at + ": expected auto or [low, high], got " + dt::got(n));
    return false;
}

Node scale_node(const AxisScale& s) {
    const AxisScale def;
    Node m = Node::make_map();
    put(m, "kind", s.kind);
    if (s.base != def.base) put(m, "base", s.base);
    if (s.linthresh != def.linthresh) put(m, "linthresh", s.linthresh);
    if (s.linscale != def.linscale) put(m, "linscale", s.linscale);
    return m;
}

void scale_read(const Node& n, std::optional<AxisScale>& dst, Issues& is, const std::string& at) {
    Obj o(n, is, at);
    if (!o.ok) return;
    AxisScale s;
    o.leaf("kind", s.kind);
    o.leaf("base", s.base);
    o.leaf("linthresh", s.linthresh);
    o.leaf("linscale", s.linscale);
    o.finish();
    // The setters' rules (base > 1, ...); a scale they would refuse is reported
    // and leaves the current one.
    try {
        dst = checked_axis_scale(s.kind, ScaleOptions{s.base, s.linthresh, s.linscale}, at.c_str());
    } catch (const std::invalid_argument& e) {
        is.add(e.what());
    }
}

// A tick format, checked as the setters check it (tick_format_ok()): one they
// would refuse is reported and leaves the current one.
bool format_read(Obj& o, std::string_view k, std::string& dst) {
    std::string v;
    if (!o.leaf(k, v)) return false;
    if (!v.empty() && !tick_format_ok(v)) {
        o.is.add(o.sub(k) + ": \"" + v + "\" is not one %f/%e/%g conversion and text");
        return false;
    }
    dst = std::move(v);
    return true;
}

void format_read(Obj& o, std::string_view k, std::optional<std::string>& dst) {
    std::string v;
    if (format_read(o, k, v)) dst = std::move(v);
}

Node aspect_node(const AxesAspect& a) {
    Node m = Node::make_map();
    put(m, "ratio", a.ratio);
    put(m, "adjustable", std::string(a.adjustable == Adjustable::Box ? "box" : "datalim"));
    return m;
}

void aspect_read(const Node& n, std::optional<AxesAspect>& dst, Issues& is, const std::string& at) {
    Obj o(n, is, at);
    if (!o.ok) return;
    AxesAspect a;
    o.leaf("ratio", a.ratio);
    std::string adj;
    if (o.leaf("adjustable", adj)) {
        if (adj == "box") a.adjustable = Adjustable::Box;
        else if (adj == "datalim") a.adjustable = Adjustable::Datalim;
        else is.add(o.sub("adjustable") + ": unknown value '" + adj + "', one of: box datalim");
    }
    o.finish();
    dst = a;
}

// --- Plot objects -------------------------------------------------------------

// f(name, objects) for every 2D kind, in PlotStyleEdit's variant order.
template <class D, class F>
void for_each_kind(D& d, F&& f) {
    f("line", d.lines);
    f("scatter", d.scatters);
    f("bar", d.bars);
    f("heatmap", d.heatmaps);
    f("scatter_z", d.scatter_z);
    f("text", d.texts);
    f("axline", d.axlines);
    f("axspan", d.axspans);
    f("fill", d.fills);
    f("quiver", d.quivers);
    f("poly", d.polys);
    f("circle", d.circles);
    f("wedge", d.wedges);
    f("pie", d.pies);
    f("heatmap_tri", d.heatmap_tris);
    f("contour", d.contours);
    f("stack", d.stacks);
    f("bar_stack", d.bar_stacks);
}

// The walk reads either side of the thread boundary: the live Impls (Figure's
// own style_yaml()) or the published snapshots (the window's File menu). They
// share their field names, so the helpers below are templates over the axes
// type; the few names that differ are bridged by polar_sheet().
inline const AxesImpl& polar_sheet(const PolarImpl& p) { return p.sheet; }
inline const RenderSnapshot& polar_sheet(const RenderSnapshotPolar& p) { return p.objects; }

template <class D>
Node plots_node(const D& d) {
    Node m = Node::make_map();
    for_each_kind(d, [&](const char* name, const auto& v) {
        if (v.empty()) return;
        Node s = Node::make_seq();
        for (const auto& p : v) s.push(opts_node(p.opts));
        m.add(name, std::move(s));
    });
    return m;
}

// A heatmap's origin from a file. A heatmap_rec() is always "lower": its
// entry is read without the key (no message, whatever the value). Elsewhere an
// unknown or malformed origin is reported and the current one kept (readers
// test == "lower"); an omitted one resets to the default, like any field.
template <class P>
void heatmap_opts_read(const Node& n, HeatmapOptions& fresh, const P& cur, Issues& is, const std::string& at) {
    if (cur.mesh()) {
        if (n.find("origin")) {
            Node rest = n;
            std::erase_if(rest.map, [](const auto& kv) { return kv.first == "origin"; });
            read_opts(rest, fresh, is, at);
        } else {
            read_opts(n, fresh, is, at);
        }
        fresh.origin = "lower";
        return;
    }
    if (n.find("origin")) fresh.origin = cur.opts.origin;
    read_opts(n, fresh, is, at);
    if (fresh.origin != "lower" && fresh.origin != "upper") {
        is.add(join(at, "origin") + ": unknown value '" + fresh.origin + "', one of: lower upper");
        fresh.origin = cur.opts.origin;
    }
}

// `plane` = -1: the axes itself, else the plane of a 3D axes.
template <class D>
void plots_read(const Node& n, const D& cur, int plane, std::vector<PlotStyleEdit>& out,
                Issues& is, const std::string& at) {
    Obj o(n, is, at);
    if (!o.ok) return;
    for_each_kind(cur, [&](const char* name, const auto& v) {
        const Node* list = o.at(name);
        if (!list) return;
        const std::string here = o.sub(name);
        if (!list->is_seq()) {
            is.add(here + ": expected a list, got " + dt::got(*list));
            return;
        }
        for (std::size_t i = 0; i < list->seq.size(); ++i) {
            if (i >= v.size()) {
                is.add(here + ": the file has " + std::to_string(list->seq.size()) + " but this figure has "
                       + std::to_string(v.size()) + "; the rest skipped");
                break;
            }
            using O = std::remove_cvref_t<decltype(v[i].opts)>;
            O fresh{};
            keep_data(fresh, v[i].opts);
            // An omitted zorder resets to zero; an invalid one leaves the current value alone.
            if constexpr (!std::is_same_v<O, TextStyle>)
                if (list->seq[i].find("zorder")) fresh.zorder = v[i].opts.zorder;
            if constexpr (requires { fresh.errorbar.box_line; }) {
                const Node* eb = list->seq[i].find("errorbar");
                const ErrorBarOptions& now = v[i].opts.errorbar;
                if (eb && eb->find("whisker_from_box")) fresh.errorbar.whisker_from_box = now.whisker_from_box;
                if (eb && eb->find("box_line")) fresh.errorbar.box_line = now.box_line;
                if (eb && eb->find("box_line_color")) fresh.errorbar.box_line_color = now.box_line_color;
            }
            if constexpr (std::is_same_v<O, HeatmapOptions>)
                heatmap_opts_read(list->seq[i], fresh, v[i], is, at_index(here, i));
            else
                read_opts(list->seq[i], fresh, is, at_index(here, i));
            if constexpr (requires { fresh.errorbar.box_line; }) {
                if (!std::isfinite(fresh.errorbar.box_line) || fresh.errorbar.box_line < 0.0f) {
                    is.add(at_index(here, i) + ".errorbar.box_line: expected a finite number >= 0");
                    fresh.errorbar.box_line = v[i].opts.errorbar.box_line;
                }
            }
            PlotStyleEdit pe;
            pe.plot_index = static_cast<int>(i);
            pe.plane_index = plane;
            pe.opts = fresh;
            pe.revision = {next_snapshot_generation(), std::is_same_v<D, RenderSnapshot>};
            out.push_back(std::move(pe));
        }
    });
    o.finish();
}

template <class Vec>
Node objects_node(const Vec& v) {
    Node s = Node::make_seq();
    for (const auto& p : v) s.push(opts_node(p.opts));
    return s;
}

void volume_opts_read(const Node& n, VolumeOptions& fresh, const VolumeOptions& cur, Issues& is,
                      const std::string& at) {
    // A malformed leaf keeps its starting value; an omitted one resets to the default.
    if (n.find("vmin")) fresh.vmin = cur.vmin;
    if (n.find("vmax")) fresh.vmax = cur.vmax;
    if (n.find("opacity")) fresh.opacity = cur.opacity;
    if (n.find("opacity_depth")) fresh.opacity_depth = cur.opacity_depth;
    const auto first_issue = is.list.size();
    read_opts(n, fresh, is, at);
    if (fresh.norm.kind == ColorNorm::Kind::Boundaries && !norm_bounds_ok(fresh.norm.bounds)) {
        // A malformed list already has a more specific diagnostic from the leaf reader.
        const auto path = join(at, "norm.bounds") + ":";
        if (std::none_of(is.list.begin() + static_cast<std::ptrdiff_t>(first_issue), is.list.end(),
                         [&](const auto& msg) { return msg.starts_with(path); }))
            is.add(path + " expected 2 to 16384 finite, strictly increasing boundaries");
        fresh.norm = cur.norm;
    }
    for (auto [key, member] : {std::pair{"vmin", &VolumeOptions::vmin}, std::pair{"vmax", &VolumeOptions::vmax}}) {
        if (!std::isfinite(fresh.*member)) {
            is.add(join(at, key) + ": expected a finite number");
            fresh.*member = cur.*member;
        }
    }
    if (const auto err = volume_opacity_error(fresh.opacity); err.message) {
        is.add(at_index(join(at, "opacity"), err.index) + ": " + err.message);
        fresh.opacity = cur.opacity;
    }
    if (!valid_opacity_depth(fresh.opacity_depth)) {
        is.add(join(at, "opacity_depth") + ": expected a finite number above 0");
        fresh.opacity_depth = cur.opacity_depth;
    }
}

template <class Vec, class Edit>
void objects_read(const Node& n, const Vec& cur, std::vector<Edit>& out, Issues& is, const std::string& at,
                  AppearanceRevision revision) {
    if (!n.is_seq()) {
        is.add(at + ": expected a list, got " + dt::got(n));
        return;
    }
    for (std::size_t i = 0; i < n.seq.size(); ++i) {
        if (i >= cur.size()) {
            is.add(at + ": the file has " + std::to_string(n.seq.size()) + " but this figure has "
                   + std::to_string(cur.size()) + "; the rest skipped");
            break;
        }
        if (dt::is_null(n.seq[i])) continue;
        if (!n.seq[i].is_map()) {
            is.add(at_index(at, i) + ": expected a mapping, got " + dt::got(n.seq[i]));
            continue;
        }
        using O = std::remove_cvref_t<decltype(cur[i].opts)>;
        O fresh{};
        keep_data(fresh, cur[i].opts);
        // As in 2D, an invalid zorder keeps the old value, an omitted one resets it.
        const Node* fields = &n.seq[i];
        if constexpr (std::is_same_v<O, TextStyle>) fields = fields->find("text");
        if (fields && fields->find("zorder")) zorder_field(fresh) = zorder_field(cur[i].opts);
        if constexpr (std::is_same_v<O, FigureImageOptions>) {
            const auto& old = cur[i].opts;
            fresh.xo = old.xo;
            fresh.yo = old.yo;
            if (fields->find("origin")) fresh.origin = old.origin;
            if (fields->find("alpha")) fresh.alpha = old.alpha;
            const auto path = at_index(at, i);
            read_opts(*fields, fresh, is, path);
            if (fresh.origin != "lower" && fresh.origin != "upper") {
                is.add(join(path, "origin") + ": expected lower or upper");
                fresh.origin = old.origin;
            }
            if (!(fresh.alpha >= 0 && fresh.alpha <= 1)) {
                is.add(join(path, "alpha") + ": expected a value in [0, 1]");
                fresh.alpha = old.alpha;
            }
            try {
                figure_image::validate(*cur[i].data, fresh);
            } catch (const std::invalid_argument& error) {
                is.add(path + ": " + error.what());
                fresh.norm = old.norm;
                fresh.vmin = old.vmin;
                fresh.vmax = old.vmax;
            }
        } else if constexpr (std::is_same_v<O, VolumeOptions>)
            volume_opts_read(n.seq[i], fresh, cur[i].opts, is, at_index(at, i));
        else
            read_opts(n.seq[i], fresh, is, at_index(at, i));
        Edit e;
        e.plot_index = static_cast<int>(i);
        e.opts = fresh;
        e.revision = revision;
        if constexpr (std::is_same_v<O, TextOptions> || std::is_same_v<O, FigureImageOptions>) {
            if (const auto* z = fields->find("zorder")) {
                int value = 0;
                std::string error;
                e.revision.rejected_order = !(z->is_scalar() && !z->quoted && dt::parse_zorder(z->text, value))
                                         && !dt::decode_leaf(*z, value, error);
            }
        }
        out.push_back(std::move(e));
    }
}

// --- Axes ---------------------------------------------------------------------

// Like the axes title, the legend title is content, not a style default.
void put_legend(Node& m, LegendOptions opts, bool state) {
    const auto title = std::exchange(opts.title, {});
    Node section = opts_node(opts);
    if (state) put(section, "title", title);
    m.add("legend_options", std::move(section));
}

// The part shared by 2D, twin and polar axes: grid, legend, colorbar, frame style,
// plots. `cell` false = a twin (title, legend and colorbar are the host's).
template <class D>
void look_node(Node& m, const D& d, bool host, bool state) {
    put(m, "grid", d.grid_enabled);
    put_section(m, "grid_options", d.grid_opts);
    if (host) {
        put(m, "legend", d.legend_enabled);
        put_legend(m, d.legend_opts, state);
        put_section(m, "colorbar_options", d.colorbar_opts);
    }
    put_section(m, "axes_style", d.axes_style);
}

template <class D>
void look_read(Obj& o, const D& cur, AxesEdit& e) {
    o.set("grid", e.grid_enabled);
    o.section("grid_options", cur.grid_opts, e.grid_opts);
    o.set("legend", e.legend_enabled);
    o.section("legend_options", cur.legend_opts, e.legend_opts);
    o.section("colorbar_options", cur.colorbar_opts, e.colorbar_opts);
    o.section("axes_style", cur.axes_style, e.axes_style);
    if (const Node* p = o.at("plots")) plots_read(*p, cur, -1, e.plot_styles, o.is, o.sub("plots"));
}

Node secondary_node(const detail::SecondaryData& edge, bool state) {
    Node m = Node::make_map();
    put(m, "visible", edge.visible);
    put_section(m, "style", edge.style);
    if (state) {
        put(m, "title", edge.title);
        put(m, "tick_format", edge.format);
        put(m, "tick_count", edge.count);
        m.add("ticks", ticks_node(edge.ticks));
    }
    return m;
}

void secondary_read(Obj& parent, const char* key, const detail::SecondaryData* edge, AxesEdit& e) {
    const Node* node = parent.at(key);
    if (!node || node->kind == Node::Kind::Null) return;
    Obj o(*node, parent.is, parent.sub(key));
    if (!o.ok) return;
    if (!edge) { o.is.add(o.path + ": this axes has no such secondary axis; skipped"); return; }
    SecondaryEdit edit(*edge);
    o.set("visible", edit.visible);
    o.set("title", edit.title);
    format_read(o, "tick_format", edit.format);
    o.set("tick_count", edit.count);
    if (edit.count && *edit.count < 1) {
        o.is.add(o.sub("tick_count") + ": expected a positive count");
        edit.count.reset();
    }
    if (const Node* n = o.at("ticks")) edit.ticks = ticks_read(*n, o.is, o.sub("ticks"));
    if (const Node* n = o.at("style"); n && n->kind != Node::Kind::Null) {
        SecondaryAxisStyle fresh;
        auto seed = [&](std::string_view name, auto& value, const auto& current) {
            if (const auto* field = n->find(name)) {
                if constexpr (std::is_same_v<std::remove_cvref_t<decltype(value)>, Spine>) {
                    if (!field->is_map() || field->find("color")) value.color = current.color;
                    if (!field->is_map() || field->find("on")) value.on = current.on;
                } else value = current;
            }
        };
        describe(seed, fresh, edge->style);
        read_opts(*n, fresh, o.is, o.sub("style"));
        auto finite = [](Color c) {
            return std::isfinite(c.r) && std::isfinite(c.g) && std::isfinite(c.b) && std::isfinite(c.a);
        };
        auto validate = [&](std::string_view name, auto& v, const auto& current) {
            using T = std::remove_cvref_t<decltype(v)>;
            bool valid = true;
            if constexpr (std::is_same_v<T, float>)
                valid = std::isfinite(v) && (name == "tick_rotation" || (name.ends_with("fontsize") ? v > 0 : v >= 0));
            if constexpr (std::is_same_v<T, std::optional<float>>) valid = !v || (std::isfinite(*v) && *v >= 0);
            if constexpr (std::is_same_v<T, Color>) valid = finite(v);
            if constexpr (std::is_same_v<T, Spine>) {
                if (v.color && !finite(*v.color)) {
                    o.is.add(join(join(o.sub("style"), name), "color") + ": expected a finite colour");
                    v.color = current.color;
                }
            }
            if (!valid) {
                o.is.add(join(o.sub("style"), name) + ": invalid secondary axis appearance");
                v = current;
            }
        };
        describe(validate, fresh, edge->style);
        if (n->is_map()) edit.style = std::move(fresh);
    }
    o.finish();
    if (!edit.empty()) e.secondary.push_back(std::move(edit));
}

// `layer`: 0 an axes, kLayerTwinX / kLayerTwinY a twin (its shared axis is the host's).
template <class D>
Node axes2d_node(const D& d, bool state, int layer) {
    const bool host = layer == 0;
    const bool x = layer != kLayerTwinX, y = layer != kLayerTwinY;
    Node m = Node::make_map();
    if (state) {
        if (host) put(m, "title", d.title);
        if (x) put(m, "xtitle", d.xtitle);
        if (y) put(m, "ytitle", d.ytitle);
        if (x) m.add("xlim", lim_node(d.xlim_auto, d.xmin, d.xmax));
        if (y) m.add("ylim", lim_node(d.ylim_auto, d.ymin, d.ymax));
        if (x) m.add("xticks", ticks_node(d.xticks_override));
        if (y) m.add("yticks", ticks_node(d.yticks_override));
    }
    look_node(m, d, host, state);
    if (x) m.add("xscale", scale_node(d.xscale));
    if (y) m.add("yscale", scale_node(d.yscale));
    if (x) put(m, "xtick_format", d.xtick_format);
    if (y) put(m, "ytick_format", d.ytick_format);
    if (host) {
        m.add("aspect", aspect_node(d.aspect));
        if (const auto* edge = d.secondary_at(true)) m.add("secondary_x", secondary_node(*edge, state));
        if (const auto* edge = d.secondary_at(false)) m.add("secondary_y", secondary_node(*edge, state));
    }
    // A twin's too: whole off keeps the host's spine, its own axis off does not.
    put(m, "axis_on", d.axis_on);
    if (x) put(m, "xaxis_on", d.xaxis_on);
    if (y) put(m, "yaxis_on", d.yaxis_on);
    Node plots = plots_node(d);
    if (!plots.map.empty()) m.add("plots", std::move(plots));
    return m;
}

template <class D>
void axes2d_read(Obj& o, const D& cur, AxesEdit& e) {
    o.set("title", e.title);
    o.set("xtitle", e.xtitle);
    o.set("ytitle", e.ytitle);
    if (const Node* n = o.at("xlim")) lim_read(*n, e.xlim_auto, e.xmin, e.xmax, o.is, o.sub("xlim"));
    if (const Node* n = o.at("ylim")) lim_read(*n, e.ylim_auto, e.ymin, e.ymax, o.is, o.sub("ylim"));
    if (const Node* n = o.at("xticks")) e.xticks_override = ticks_read(*n, o.is, o.sub("xticks"));
    if (const Node* n = o.at("yticks")) e.yticks_override = ticks_read(*n, o.is, o.sub("yticks"));
    look_read(o, cur, e);
    if (const Node* n = o.at("xscale")) scale_read(*n, e.xscale, o.is, o.sub("xscale"));
    if (const Node* n = o.at("yscale")) scale_read(*n, e.yscale, o.is, o.sub("yscale"));
    format_read(o, "xtick_format", e.xtick_format);
    format_read(o, "ytick_format", e.ytick_format);
    if (const Node* n = o.at("aspect")) aspect_read(*n, e.aspect, o.is, o.sub("aspect"));
    secondary_read(o, "secondary_x", cur.secondary_at(true), e);
    secondary_read(o, "secondary_y", cur.secondary_at(false), e);
    o.set("axis_on", e.axis_on);
    o.set("xaxis_on", e.xaxis_on);
    o.set("yaxis_on", e.yaxis_on);
}

template <class P>
Node polar_node(const P& p, bool state) {
    const auto& d = polar_sheet(p);
    Node m = Node::make_map();
    if (state) {
        put(m, "title", d.title);
        m.add("rlim", lim_node(p.view.rauto, p.view.rmin, p.view.rmax));
        m.add("rticks", ticks_node(p.style.rticks_override));
        m.add("thetagrids", ticks_node(p.style.thetagrids_override));
    }
    look_node(m, d, true, state);
    Node v = Node::make_map();
    put(v, "theta_offset", p.view.theta_offset);
    put(v, "direction", p.view.direction);
    put(v, "thetamin", p.view.thetamin);
    put(v, "thetamax", p.view.thetamax);
    m.add("view", std::move(v));
    put(m, "rlabel_position", p.style.rlabel_position);
    put(m, "rtick_format", p.style.rtick_format);
    Node plots = plots_node(d);
    if (!plots.map.empty()) m.add("plots", std::move(plots));
    return m;
}

template <class P>
void polar_read(Obj& o, const P& cur, AxesEdit& e) {
    o.set("title", e.title);
    look_read(o, polar_sheet(cur), e);
    std::optional<PolarView> view;
    std::optional<PolarStyle> style;
    const auto v = [&]() -> PolarView& { if (!view) view = cur.view; return *view; };
    const auto s = [&]() -> PolarStyle& { if (!style) style = cur.style; return *style; };
    if (const Node* n = o.at("view")) {
        Obj vo(*n, o.is, o.sub("view"));
        if (vo.ok) {
            PolarView& pv = v();
            vo.leaf("theta_offset", pv.theta_offset);
            vo.leaf("direction", pv.direction);
            vo.leaf("thetamin", pv.thetamin);
            vo.leaf("thetamax", pv.thetamax);
            vo.finish();
        }
    }
    if (const Node* n = o.at("rlim")) {
        std::optional<bool> a;
        std::optional<double> lo, hi;
        if (lim_read(*n, a, lo, hi, o.is, o.sub("rlim"))) {
            PolarView& pv = v();
            pv.rauto = *a;
            if (lo) pv.rmin = *lo;
            if (hi) pv.rmax = *hi;
        }
    }
    double rl = cur.style.rlabel_position;
    if (o.leaf("rlabel_position", rl)) s().rlabel_position = rl;
    std::string fmt = cur.style.rtick_format;
    if (format_read(o, "rtick_format", fmt)) s().rtick_format = fmt;
    if (const Node* n = o.at("rticks"))
        if (auto t = ticks_read(*n, o.is, o.sub("rticks")))
            s().rticks_override = t->empty() ? std::nullopt : std::optional(std::move(*t));
    if (const Node* n = o.at("thetagrids"))
        if (auto t = ticks_read(*n, o.is, o.sub("thetagrids")))
            s().thetagrids_override = t->empty() ? std::nullopt : std::optional(std::move(*t));
    e.polar_view = view;
    e.polar_style = std::move(style);
}

template <class A3>
Node axes3d_node(const A3& d, bool state) {
    Node m = Node::make_map();
    if (state) {
        put(m, "title", d.title);
        put(m, "xtitle", d.xtitle);
        put(m, "ytitle", d.ytitle);
        put(m, "ztitle", d.ztitle);
        m.add("xlim", lim_node(d.xlim_auto, d.xmin, d.xmax));
        m.add("ylim", lim_node(d.ylim_auto, d.ymin, d.ymax));
        m.add("zlim", lim_node(d.zlim_auto, d.zmin, d.zmax));
        m.add("xticks", ticks_node(d.xticks_override));
        m.add("yticks", ticks_node(d.yticks_override));
        m.add("zticks", ticks_node(d.zticks_override));
    }
    put(m, "grid", d.grid_enabled);
    put_section(m, "grid_options", d.grid_opts);
    put(m, "legend", d.legend_enabled);
    put_legend(m, d.legend_opts, state);
    put_section(m, "colorbar_options", d.colorbar_opts);
    put_section(m, "axes_style", d.axes_style);
    put_section(m, "box_style", d.box_style);
    put_section(m, "aspect", d.aspect);
    put(m, "aspect_mode", d.aspect_mode);
    put(m, "xaxis_on", d.xaxis_on);
    put(m, "yaxis_on", d.yaxis_on);
    put(m, "zaxis_on", d.zaxis_on);
    put_section(m, "camera", d.camera);
    m.add("xscale", scale_node(d.xscale));
    m.add("yscale", scale_node(d.yscale));
    m.add("zscale", scale_node(d.zscale));
    put(m, "xtick_format", d.xtick_format);
    put(m, "ytick_format", d.ytick_format);
    put(m, "ztick_format", d.ztick_format);

    if (d.plane_count() > 0) {
        Node planes = Node::make_seq();
        for (std::size_t i = 0; i < d.plane_count(); ++i) {
            const auto& pl = d.plane_at(i);
            Node pm = Node::make_map();
            put(pm, "orient", pl.orient);
            put(pm, "offset", pl.offset);
            put_section(pm, "options", pl.opts);
            Node plots = plots_node(pl.sheet);
            if (!plots.map.empty()) pm.add("plots", std::move(plots));
            planes.push(std::move(pm));
        }
        m.add("planes", std::move(planes));
    }
    const auto list = [&](const char* name, const auto& v) { if (!v.empty()) m.add(name, objects_node(v)); };
    list("bar3d", d.bars3d);
    list("surface", d.surfaces);
    list("scatter3d", d.scatter3d);
    list("line3d", d.lines3d);
    list("surface_tri", d.surface_tri);
    list("isosurface", d.isosurfaces);
    list("volume", d.volumes);
    list("isosurface_tet", d.isosurface_tets);
    list("quiver3d", d.quivers3d);
    list("text", d.texts);
    return m;
}

// box_style, taking a file from before 1.4.1: its `panes: b` is all three
// panes (pane_xy, pane_yz, pane_zx), each unless the file names it too.
void box_style_read(Obj& o, const Box3DStyle& cur, std::optional<Box3DStyle>& dst) {
    const Node* n = o.at("box_style");
    if (!n) return;
    const Node* legacy = n->is_map() ? n->find("panes") : nullptr;
    if (!legacy) {
        o.section("box_style", cur, dst);
        return;
    }
    Node copy = *n;
    std::erase_if(copy.map, [](const auto& kv) { return kv.first == "panes"; });
    bool on = true;
    std::string err;
    if (!dt::decode_leaf(*legacy, on, err)) {
        o.is.add(join(o.sub("box_style"), "panes") + ": " + err);
    } else {
        for (const char* k : {"pane_xy", "pane_yz", "pane_zx"})
            if (!copy.find(k)) copy.add(k, dt::encode_leaf(on));
    }
    Box3DStyle fresh{};
    keep_data(fresh, cur);
    read_opts(copy, fresh, o.is, o.sub("box_style"));
    dst = fresh;
}

template <class A3>
void axes3d_read(Obj& o, const A3& cur, AxesEdit3D& e) {
    o.set("title", e.title);
    o.set("xtitle", e.xtitle);
    o.set("ytitle", e.ytitle);
    o.set("ztitle", e.ztitle);
    if (const Node* n = o.at("xlim")) lim_read(*n, e.xlim_auto, e.xmin, e.xmax, o.is, o.sub("xlim"));
    if (const Node* n = o.at("ylim")) lim_read(*n, e.ylim_auto, e.ymin, e.ymax, o.is, o.sub("ylim"));
    if (const Node* n = o.at("zlim")) lim_read(*n, e.zlim_auto, e.zmin, e.zmax, o.is, o.sub("zlim"));
    if (const Node* n = o.at("xticks")) e.xticks_override = ticks_read(*n, o.is, o.sub("xticks"));
    if (const Node* n = o.at("yticks")) e.yticks_override = ticks_read(*n, o.is, o.sub("yticks"));
    if (const Node* n = o.at("zticks")) e.zticks_override = ticks_read(*n, o.is, o.sub("zticks"));
    o.set("grid", e.grid_enabled);
    o.section("grid_options", cur.grid_opts, e.grid_opts);
    o.set("legend", e.legend_enabled);
    o.section("legend_options", cur.legend_opts, e.legend_opts);
    o.section("colorbar_options", cur.colorbar_opts, e.colorbar_opts);
    o.section("axes_style", cur.axes_style, e.axes_style);
    box_style_read(o, cur.box_style, e.box_style);
    o.section("aspect", cur.aspect, e.aspect);
    o.set("aspect_mode", e.aspect_mode);
    o.set("xaxis_on", e.xaxis_on);
    o.set("yaxis_on", e.yaxis_on);
    o.set("zaxis_on", e.zaxis_on);
    o.section("camera", cur.camera, e.camera);
    if (const Node* n = o.at("xscale")) scale_read(*n, e.xscale, o.is, o.sub("xscale"));
    if (const Node* n = o.at("yscale")) scale_read(*n, e.yscale, o.is, o.sub("yscale"));
    if (const Node* n = o.at("zscale")) scale_read(*n, e.zscale, o.is, o.sub("zscale"));
    format_read(o, "xtick_format", e.xtick_format);
    format_read(o, "ytick_format", e.ytick_format);
    format_read(o, "ztick_format", e.ztick_format);

    const AppearanceRevision revision{next_snapshot_generation(), std::is_same_v<A3, RenderSnapshot3D>};
    if (const Node* pn = o.at("planes")) {
        const std::string here = o.sub("planes");
        if (!pn->is_seq()) {
            o.is.add(here + ": expected a list, got " + dt::got(*pn));
        } else {
            for (std::size_t i = 0; i < pn->seq.size(); ++i) {
                if (i >= cur.plane_count()) {
                    o.is.add(here + ": the file has " + std::to_string(pn->seq.size()) + " but this figure has "
                             + std::to_string(cur.plane_count()) + "; the rest skipped");
                    break;
                }
                const auto& pl = cur.plane_at(i);
                Obj po(pn->seq[i], o.is, at_index(here, i));
                if (!po.ok) continue;
                AxesEdit3D::PlaneEdit pe;
                pe.plane_index = static_cast<int>(i);
                po.set("orient", pe.orient);
                po.set("offset", pe.offset);
                po.section("options", pl.opts, pe.opts);
                if (const Node* p = po.at("plots")) plots_read(*p, pl.sheet, static_cast<int>(i), e.plot_styles, o.is, po.sub("plots"));
                po.finish();
                if (pe.orient || pe.offset || pe.opts) {
                    pe.revision = revision;
                    e.planes.push_back(pe);
                }
            }
        }
    }
    const auto list = [&](const char* name, const auto& cur_v, auto& out) {
        if (const Node* n = o.at(name)) objects_read(*n, cur_v, out, o.is, o.sub(name), revision);
    };
    list("bar3d", cur.bars3d, e.bars3d);
    list("surface", cur.surfaces, e.surfaces);
    list("scatter3d", cur.scatter3d, e.scatter3d);
    list("line3d", cur.lines3d, e.lines3d);
    list("surface_tri", cur.surface_tri, e.surface_tri);
    list("isosurface", cur.isosurfaces, e.isosurfaces);
    list("volume", cur.volumes, e.volumes);
    list("isosurface_tet", cur.isosurface_tets, e.isosurface_tets);
    list("quiver3d", cur.quivers3d, e.quivers3d);
    list("text", cur.texts, e.texts);
}

// --- The figure ---------------------------------------------------------------

// The figure-level settings, from either side.
struct FigLevel {
    Color background;
    FigureMargins margins;
    float col_gap = 20.0f, row_gap = 20.0f;
    GridSpacing spacing;
    std::vector<float> col_ratios, row_ratios;
    std::string suptitle;
    SuptitleOptions suptitle_opts;
    SharedTitles shared_titles;
    FigureLegend legend;
    const std::vector<FigureTextPlot>* texts = nullptr;
    const std::vector<FigureImagePlot>* images = nullptr;
    bool snapshot = false;
    // Only the live figure knows these (the window's size is the window's).
    std::optional<std::pair<int, int>> size;
    std::optional<float> pick_radius;
};

struct GridShape { int rows = 0, cols = 0; };

// What a file asked of the figure that is not an edit.
struct FigRead {
    std::optional<std::pair<int, int>> size;
    std::optional<float> pick;
};

// One host by pointer, whichever side the axes are on.
template <class A2, class P, class A3>
struct CellRef {
    AxesSlot slot;
    const A2* a2 = nullptr;
    const P* polar = nullptr;
    const A3* a3 = nullptr;
    const A2* twin_x = nullptr;
    const A2* twin_y = nullptr;
    std::string path;

    const char* kind() const { return polar ? "polar" : a3 ? "axes3d" : "axes"; }
};

// Both walks are in surviving creation order, parents before children. Count
// free siblings across projections. Include each ancestor's kind so a wrong
// parent also rules out its entire subtree. IDs never leave this walk.
template<class C>
void address_cells(std::vector<C>& cells) {
    std::map<CellId, int> counts;
    std::map<CellId, std::string> parents{{0, "figure"}};
    for (auto& c : cells) {
        const auto parent = c.slot.parent;
        c.path = c.slot.is_free() ? parents.at(parent) + "/" + std::to_string(++counts[parent])
                                 : "grid/" + std::to_string(c.slot.index);
        parents[c.slot.cell_id] = c.path + ":" + c.kind();
    }
}

// `only`: one cell's entry and nothing else (no grid, no figure section).
template <class C>
Node write_doc(const FigLevel& fl, GridShape g, const std::vector<C>& cells, bool state,
               std::optional<CellId> only) {
    Node root = Node::make_map();
    put(root, "sextant_style", kFormatVersion);
    put(root, "detail", std::string(state ? "state" : "style"));

    if (!only) {
        {
            Node s = Node::make_seq();
            s.push(dt::encode_leaf(g.rows));
            s.push(dt::encode_leaf(g.cols));
            root.add("grid", std::move(s));
        }
        Node f = Node::make_map();
        if (state) {
            if (fl.size) {
                Node size = Node::make_seq();
                size.push(dt::encode_leaf(fl.size->first));
                size.push(dt::encode_leaf(fl.size->second));
                f.add("size", std::move(size));
            }
            put(f, "suptitle", fl.suptitle);
            put(f, "supxtitle", fl.shared_titles.x);
            put(f, "supytitle", fl.shared_titles.y);
        }
        put(f, "background", fl.background);
        put_section(f, "margins", fl.margins);
        put(f, "col_gap", fl.col_gap);
        put(f, "row_gap", fl.row_gap);
        if (fl.spacing.width) put(f, "wspace", *fl.spacing.width);
        if (fl.spacing.height) put(f, "hspace", *fl.spacing.height);
        if (fl.pick_radius) put(f, "pick_radius", *fl.pick_radius);
        put(f, "col_ratios", fl.col_ratios);
        put(f, "row_ratios", fl.row_ratios);
        put_section(f, "suptitle_style", fl.suptitle_opts);
        put_section(f, "supxtitle_style", fl.shared_titles.x_opts);
        put_section(f, "supytitle_style", fl.shared_titles.y_opts);
        put(f, "legend", fl.legend.enabled);
        put_legend(f, fl.legend.opts, state);
        if (!fl.texts->empty()) f.add("text", objects_node(*fl.texts));
        if (!fl.images->empty()) f.add("image", objects_node(*fl.images));
        root.add("figure", std::move(f));
    }

    Node axes = Node::make_seq();
    for (const C& c : cells) {
        if (only && c.slot.cell_id != *only) continue;
        Node a;
        if (c.polar) {
            a = polar_node(*c.polar, state);
        } else if (c.a3) {
            a = axes3d_node(*c.a3, state);
        } else if (c.a2) {
            a = axes2d_node(*c.a2, state, 0);
            if (c.twin_x) a.add("twin_x", axes2d_node(*c.twin_x, state, kLayerTwinX));
            if (c.twin_y) a.add("twin_y", axes2d_node(*c.twin_y, state, kLayerTwinY));
        } else {
            continue;
        }
        a.map.insert(a.map.begin(), {"kind", Node::scalar(c.kind())});
        if (c.slot.is_free()) a.map.insert(a.map.begin(), {"free_path", dt::encode_leaf(c.path)});
        else a.map.insert(a.map.begin(), {"cell", dt::encode_leaf(c.slot.index)});
        if (state) {
            if (c.slot.rect) {
                const auto& r = *c.slot.rect;
                put(a, "rect", std::vector<double>{r.left, r.bottom, r.width, r.height});
            }
            put(a, "cell_zorder", c.slot.cell_zorder);
        }
        axes.push(std::move(a));
    }
    root.add("axes", std::move(axes));
    return root;
}

inline void kind_mismatch(const std::string& at, const std::string& file, const std::string& have, Issues& is) {
    is.add(at + ": the file has " + file + " axes here, this figure has " + have + "; skipped");
}

// One axes entry of the file onto the cell it names, or onto `into` when given.
template <class C>
void read_slot(const Node& entry, const std::string& at, const std::vector<C>& cells,
               std::optional<CellId> into, FigureEdits& fe, Issues& is) {
    Obj o(entry, is, at);
    if (!o.ok) return;
    int cell = 0;
    std::string kind, path;
    const bool free = entry.find("free_path") != nullptr;
    if (free && entry.find("cell")) {
        is.add(at + ": specify only one of cell and free_path; skipped");
        return;
    }
    const bool addressed = free ? o.leaf("free_path", path) : o.leaf("cell", cell);
    if ((!addressed && !into) || !o.leaf("kind", kind)) {
        if ((!free && !entry.find("cell") && !into) || !entry.find("kind")) is.add(at + ": needs cell and kind");
        return;
    }
    const C* c = nullptr;
    for (const C& x : cells) {
        const bool match = x.slot.is_free() ? free && x.path == path : !free && x.slot.index == cell;
        if (into ? x.slot.cell_id == *into : match) { c = &x; break; }
    }
    if (!c) {
        const auto where = free && !into ? path : "cell " + std::to_string(into.value_or(cell));
        is.add(at + ": this figure has no axes at " + where + "; skipped");
        return;
    }
    if (kind != c->kind()) return kind_mismatch(at, kind, c->kind(), is);
    CellEdit layout;
    o.set("cell_zorder", layout.zorder);
    std::vector<double> r;
    if (o.leaf("rect", r)) {
        if (!c->slot.is_free()) is.add(o.sub("rect") + ": grid cells have no rectangle; skipped");
        else if (r.size() != 4 || !valid_axes_rect({r[0], r[1], r[2], r[3]}))
            is.add(o.sub("rect") + ": expected finite [left, bottom, width, height] with positive dimensions");
        else layout.rect = AxesRect{r[0], r[1], r[2], r[3]};
    }
    if (layout.rect || layout.zorder) {
        auto& dst = fe.cell_edit(c->slot.cell_id);
        if (layout.rect) dst.rect = layout.rect;
        if (layout.zorder) dst.zorder = layout.zorder;
    }
    if (c->polar) {
        AxesEdit e;
        polar_read(o, *c->polar, e);
        o.finish();
        fe.per_axes.emplace_back(c->slot.cell_id, std::move(e));
    } else if (c->a3) {
        AxesEdit3D e;
        axes3d_read(o, *c->a3, e);
        o.finish();
        fe.per_axes3d.emplace_back(c->slot.cell_id, std::move(e));
    } else if (c->a2) {
        AxesEdit e;
        axes2d_read(o, *c->a2, e);
        const auto twin = [&](const char* name, const auto* t, int layer) {
            const Node* n = o.at(name);
            if (!n) return;
            if (!t) { is.add(o.sub(name) + ": this axes has no such twin; skipped"); return; }
            Obj to(*n, is, o.sub(name));
            if (!to.ok) return;
            AxesEdit te;
            axes2d_read(to, *t, te);
            to.finish();
            fe.per_axes.emplace_back(c->slot.key(layer), std::move(te));
        };
        twin("twin_x", c->twin_x, kLayerTwinX);
        twin("twin_y", c->twin_y, kLayerTwinY);
        o.finish();
        fe.per_axes.emplace_back(c->slot.cell_id, std::move(e));
    }
}

// The document into edits; what cannot be applied is reported. `target`: only
// the axes entry for that cell (or the file's only entry), applied to that
// cell; the figure section is not read.
template <class C>
void read_doc(const Node& root, const FigLevel& cur, GridShape have, const std::vector<C>& cells,
              std::optional<CellId> target, FigureEdits& fe, Issues& is, FigRead& fr) {
    Obj top(root, is, "");
    top.at("sextant_style");
    top.at("detail");
    const Node* gn = top.at("grid");
    const Node* fn = top.at("figure");

    if (!target && gn) {
        int r = 0, c = 0;
        std::string err;
        if (gn->is_seq() && gn->seq.size() == 2 && dt::decode_leaf(gn->seq[0], r, err) && dt::decode_leaf(gn->seq[1], c, err)) {
            if (r != have.rows || c != have.cols)
                is.add("grid: the file is for " + std::to_string(r) + "x" + std::to_string(c)
                       + " cells, this figure has " + std::to_string(have.rows) + "x" + std::to_string(have.cols));
        }
    }

    if (!target && fn) {
        Obj f(*fn, is, "figure");
        if (f.ok) {
            if (const Node* sz = f.at("size")) {
                int w = 0, h = 0;
                std::string err;
                if (sz->is_seq() && sz->seq.size() == 2 && dt::decode_leaf(sz->seq[0], w, err) && dt::decode_leaf(sz->seq[1], h, err)
                    && w > 0 && h > 0)
                    fr.size = std::pair{w, h};
                else
                    is.add("figure.size: expected [width, height] of positive integers");
            }
            f.set("suptitle", fe.suptitle);
            f.set("supxtitle", fe.supxtitle);
            f.set("supytitle", fe.supytitle);
            f.set("background", fe.background);
            f.section("margins", cur.margins, fe.margins);
            const auto gap = [&](const char* pixels, const char* fraction, float current,
                                 std::optional<float>& px, std::optional<float>& relative) {
                const auto read = [&](const char* key, std::optional<float>& dst) {
                    float value = 0;
                    if (!f.leaf(key, value)) return;
                    if (std::isfinite(value) && value >= 0.0f) dst = value;
                    else is.add(f.sub(key) + ": must be finite and >= 0");
                };
                read(pixels, px);
                read(fraction, relative);
                if (relative && !px) px = current;
            };
            gap("col_gap", "wspace", cur.col_gap, fe.col_gap, fe.spacing.width);
            gap("row_gap", "hspace", cur.row_gap, fe.row_gap, fe.spacing.height);
            float pr = 0;
            if (f.leaf("pick_radius", pr)) {
                if (std::isfinite(pr) && pr >= 0.0f) fr.pick = pr;
                else is.add("figure.pick_radius: must be finite and >= 0");
            }
            const auto ratios = [&](const char* key, int n, std::optional<std::vector<float>>& dst) {
                std::vector<float> r;
                if (!f.leaf(key, r)) return;
                bool good = r.empty() || static_cast<int>(r.size()) == n;
                for (float x : r) good = good && std::isfinite(x) && x > 0.0f;
                if (good) dst = std::move(r);
                else is.add(f.sub(key) + ": needs " + std::to_string(n) + " positive numbers (or none for equal)");
            };
            ratios("col_ratios", have.cols, fe.col_ratios);
            ratios("row_ratios", have.rows, fe.row_ratios);
            f.section("suptitle_style", cur.suptitle_opts, fe.suptitle_opts);
            f.section("supxtitle_style", cur.shared_titles.x_opts, fe.supxtitle_opts);
            f.section("supytitle_style", cur.shared_titles.y_opts, fe.supytitle_opts);
            if (const Node* n = f.at("image")) {
                objects_read(*n, *cur.images, fe.images, is, f.sub("image"),
                             {next_snapshot_generation(), cur.snapshot});
                for (auto& e : fe.images) e.id = (*cur.images)[e.plot_index].id;
            }
            if (const Node* n = f.at("text")) {
                objects_read(*n, *cur.texts, fe.texts, is, f.sub("text"),
                             {next_snapshot_generation(), cur.snapshot});
                for (auto& e : fe.texts) e.id = (*cur.texts)[e.plot_index].id;
            }
            std::optional<bool> enabled;
            std::optional<LegendOptions> legend;
            f.set("legend", enabled);
            f.section("legend_options", cur.legend.opts, legend);
            if (enabled || legend)
                fe.legend = FigureLegend{enabled.value_or(cur.legend.enabled), legend.value_or(cur.legend.opts)};
            f.finish();
        }
    }

    if (const Node* an = top.at("axes")) {
        if (!an->is_seq()) {
            is.add("axes: expected a list, got " + dt::got(*an));
        } else if (!target) {
            for (std::size_t i = 0; i < an->seq.size(); ++i)
                read_slot(an->seq[i], at_index("axes", i), cells, std::nullopt, fe, is);
        } else {
            const auto dst = std::find_if(cells.begin(), cells.end(), [&](const C& x) {
                return x.slot.cell_id == *target;
            });
            const Node* pick = nullptr;
            std::size_t pi = 0;
            std::string have_cells;
            for (std::size_t i = 0; i < an->seq.size(); ++i) {
                const auto& entry = an->seq[i];
                if (!entry.is_map()) continue;
                int cell = -1;
                std::string err, path;
                const Node* cn = entry.find("cell");
                const Node* pn = entry.find("free_path");
                if (cn && dt::decode_leaf(*cn, cell, err)) path = "grid/" + std::to_string(cell);
                else if (!pn || !dt::decode_leaf(*pn, path, err)) continue;
                if (!have_cells.empty()) have_cells += ", ";
                have_cells += cn ? std::to_string(cell) : path;
                if (dst != cells.end() && dst->slot.is_free() == (pn != nullptr) && dst->path == path && !pick) {
                    pick = &entry;
                    pi = i;
                }
            }
            if (!pick && an->seq.size() == 1) { pick = &an->seq[0]; pi = 0; }
            if (!pick) {
                const auto name = dst == cells.end() ? std::to_string(*target) : dst->slot.is_free()
                                  ? dst->path : std::to_string(dst->slot.index);
                is.add("axes: the file has no axes for cell " + name
                       + (have_cells.empty() ? std::string() : " (it has cells " + have_cells + ")"));
            } else {
                read_slot(*pick, at_index("axes", pi), cells, target, fe, is);
            }
        }
    }
    top.finish();
}

// The header of a style file: its version, or why it is not one.
void check_header(const Node& root, const char* who) {
    const std::string w = who;
    if (!root.is_map() || !root.find("sextant_style"))
        throw std::invalid_argument(w + ": not a sextant style file (no sextant_style key)");
    int version = 0;
    std::string err;
    if (!dt::decode_leaf(*root.find("sextant_style"), version, err))
        throw std::invalid_argument(w + ": sextant_style must be an integer format version");
    if (version > kFormatVersion)
        throw std::invalid_argument(w + ": this file is style format " + std::to_string(version)
                                    + ", this library reads up to " + std::to_string(kFormatVersion));
    if (version < 1)
        throw std::invalid_argument(w + ": sextant_style must be 1 or more");
}

// --- The published snapshot (the window's side) ---------------------------------

using SnapCell = CellRef<RenderSnapshot, RenderSnapshotPolar, RenderSnapshot3D>;

std::vector<SnapCell> snap_cells(const FigureSnapshot& s) {
    std::vector<SnapCell> out;
    for (const FigureAxesSnapshot& fa : s.axes) {
        SnapCell c;
        c.slot = fa.slot;
        if (const RenderSnapshotPolar* p = fa.snappolar()) {
            c.polar = p;
        } else if (const RenderSnapshot3D* s3 = fa.snap3d()) {
            c.a3 = s3;
        } else if (const RenderSnapshot* s2 = std::get_if<RenderSnapshot>(&fa.snap)) {
            c.a2 = s2;
            for (const TwinSnapshot& t : fa.twins)
                (t.layer == kLayerTwinX ? c.twin_x : c.twin_y) = &t.snap;
        }
        out.push_back(c);
    }
    address_cells(out);
    return out;
}

FigLevel snap_level(const FigureSnapshot& s) {
    FigLevel f;
    f.background = s.background;
    f.margins = s.margins;
    f.col_gap = s.col_gap;
    f.row_gap = s.row_gap;
    f.spacing = s.spacing;
    f.col_ratios = s.col_ratios;
    f.row_ratios = s.row_ratios;
    f.suptitle = s.suptitle;
    f.suptitle_opts = s.suptitle_opts;
    f.shared_titles = s.shared_titles;
    f.legend = s.legend;
    f.texts = &s.texts;
    f.images = &s.images;
    f.snapshot = true;
    return f;
}

GridShape snap_grid(const FigureSnapshot& s) {
    if (s.grid_rows && s.grid_cols) return {s.grid_rows, s.grid_cols};
    for (const auto& a : s.axes)
        if (!a.slot.is_free()) return {a.slot.rows, a.slot.cols};
    return {};
}

} // namespace

std::string snapshot_style_text(const FigureSnapshot& snap, bool state, std::optional<CellId> cell) {
    return yaml::emit(write_doc(snap_level(snap), snap_grid(snap), snap_cells(snap), state, cell));
}

StyleRead snapshot_style_edits(std::string_view text, const FigureSnapshot& snap, std::optional<CellId> target) {
    const Node root = yaml::parse(text);
    check_header(root, "style file");
    Issues is;
    StyleRead out;
    out.edits.grid_epoch = snap.grid_epoch;
    FigRead fr;
    read_doc(root, snap_level(snap), snap_grid(snap), snap_cells(snap), target, out.edits, is, fr);
    if (fr.size) is.add("figure.size: not applied from the window; use Resize to plot frame");
    if (fr.pick) is.add("figure.pick_radius: not applied from the window");
    out.issues = std::move(is.list);
    return out;
}

std::vector<StyleCell> snapshot_style_cells(const FigureSnapshot& snap) {
    std::vector<StyleCell> out;
    for (const SnapCell& c : snap_cells(snap))
        out.push_back({ c.slot.cell_id, c.slot.index, c.polar ? "polar" : c.a3 ? "3D" : "2D" });
    return out;
}

// --- The live figure ------------------------------------------------------------

struct Figure::Impl::StyleFile {
    using ImplCell = CellRef<AxesImpl, PolarImpl, Axes3DImpl>;

    static std::vector<ImplCell> cells(Figure::Impl& d) {
        std::vector<ImplCell> out;
        for (auto& s : d.slots) {
            ImplCell c;
            c.slot = s.address();
            if (PolarImpl* p = polar_impl(s)) {
                c.polar = p;
            } else if (s.as3d()) {
                c.a3 = s.as3d()->d.get();
            } else if (s.as2d()) {
                c.a2 = s.as2d()->d.get();
                if (c.a2->twin_x) c.twin_x = c.a2->twin_x->d.get();
                if (c.a2->twin_y) c.twin_y = c.a2->twin_y->d.get();
            }
            out.push_back(c);
        }
        address_cells(out);
        return out;
    }

    static FigLevel level(const Figure::Impl& d) {
        FigLevel f;
        f.background = d.opts.background;
        f.margins = d.opts.margins;
        f.col_gap = d.opts.subplot_col_gap;
        f.row_gap = d.opts.subplot_row_gap;
        f.spacing = d.spacing;
        f.col_ratios = d.col_ratios;
        f.row_ratios = d.row_ratios;
        f.suptitle = d.suptitle_text;
        f.suptitle_opts = d.suptitle_opts;
        f.shared_titles = d.shared_titles;
        f.legend = d.legend;
        f.texts = &d.texts;
        f.images = &d.images;
        f.size = std::pair{d.opts.width, d.opts.height};
        f.pick_radius = d.opts.pick_radius;
        return f;
    }

    static GridShape grid(const Figure::Impl& d) {
        const Shape g = d.grid_shape();
        return { g.rows, g.cols };
    }

    static Node write(Figure::Impl& d, Figure::StyleDetail detail) {
        return write_doc(level(d), grid(d), cells(d), detail == Figure::StyleDetail::State, std::nullopt);
    }

    static void read(Figure::Impl& d, const Node& root, FigureEdits& fe, Issues& is, FigRead& fr) {
        read_doc(root, level(d), grid(d), cells(d), std::nullopt, fe, is, fr);
    }

    static void apply(Figure::Impl& d, const FigureEdits& fe) {
        for (const auto& [key, e] : fe.per_axes) {
            if (AxesImpl* a = d.find_slot_impl(key)) a->apply_shared_edit(e);
            if (PolarImpl* p = d.find_slot_polar(key)) apply_polar_edit(*p, e);
        }
        // Stamp only after applying all entries. Repeated cells in one import
        // share the same source stamps; the last write to each field wins.
        for (const auto& [key, e] : fe.per_axes) {
            if (e.secondary.empty()) continue;
            if (AxesImpl* a = d.find_slot_impl(key)) {
                for (const auto& s : e.secondary) {
                    auto* edge = a->secondary_at(s.x);
                    if (!edge || edge->id != s.id) continue;
                    auto& stamps = edge->stamps;
                    if (s.title) stamps.title = edge->layout_stamp;
                    if (s.format) stamps.format = edge->layout_stamp;
                    if (s.visible) stamps.visible = edge->layout_stamp;
                    if (s.count) stamps.count = edge->layout_stamp;
                    if (s.ticks) stamps.ticks = edge->layout_stamp;
                    if (s.style) stamps.style = edge->layout_stamp;
                }
            }
        }
        for (const auto& [idx, e] : fe.per_axes3d)
            if (Axes3DImpl* a = d.find_slot_impl3d(idx)) apply_axes3d_edit(*a, e);
        // A caller import is an explicit change, not journal replay: stamp
        // the fields so older panel edits cannot overwrite them.
        for (auto& slot : d.slots) {
            const auto* edit = fe.find_cell_edit(slot.address().cell_id);
            if (!edit) continue;
            const auto& e = *edit;
            std::visit([&](const auto& a) {
                if (e.rect) a->set_position(*e.rect);
                if (e.zorder) a->set_cell_zorder(*e.zorder);
            }, slot.axes);
        }
        d.apply_figure_level(fe);
        if (fe.supxtitle) d.stamps.supxtitle = next_snapshot_generation();
        if (fe.supytitle) d.stamps.supytitle = next_snapshot_generation();
        if (fe.supxtitle_opts) d.stamps.supxtitle_style = next_snapshot_generation();
        if (fe.supytitle_opts) d.stamps.supytitle_style = next_snapshot_generation();
        if (fe.legend) d.stamps.legend = next_snapshot_generation();
        d.fold_ratios(fe.col_ratios, fe.row_ratios);
    }
};

// --- Public ---------------------------------------------------------------------

std::string Figure::style_yaml(StyleDetail detail) const {
    if (d->open.load()) d->apply_edits_and_publish();   // the window's pending edits first
    return yaml::emit(Impl::StyleFile::write(*d, detail));
}

std::vector<std::string> Figure::apply_style_yaml(std::string_view text) {
    const Node root = yaml::parse(text);
    check_header(root, "Figure::apply_style_yaml");

    const bool open = d->open.load();
    if (open) d->apply_edits_and_publish();   // so what is read is what is shown

    Issues is;
    FigureEdits fe;
    FigRead fr;
    Impl::StyleFile::read(*d, root, fe, is, fr);
    Impl::StyleFile::apply(*d, fe);
    if (fr.pick) set_pick_radius(*fr.pick);
    if (fr.size) resize(fr.size->first, fr.size->second);
    if (open) d->apply_edits_and_publish();
    return std::move(is.list);
}

namespace {
    // The errno of the failed open/write, as every file error in the library
    // (generic_category: the code is an errno on every platform).
    std::system_error io_error(const std::string& what) {
        const int err = errno;
        return std::system_error(err ? err : EIO, std::generic_category(), what);
    }
} // namespace

void Figure::save_style(std::string_view path, StyleDetail detail) const {
    const std::string text = style_yaml(detail);
    std::ofstream out{std::string(path), std::ios::binary};
    if (!out) throw io_error("Figure::save_style: cannot open '" + std::string(path) + "' for writing");
    out << text;
    out.flush();
    if (!out) throw io_error("Figure::save_style: writing '" + std::string(path) + "' failed");
}

std::vector<std::string> Figure::load_style(std::string_view path) {
    std::ifstream in{std::string(path), std::ios::binary};
    if (!in) throw io_error("Figure::load_style: cannot open '" + std::string(path) + "'");
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    return apply_style_yaml(text);
}

} // namespace sextant
