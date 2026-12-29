#include "axes3d_impl.h"
#include "axes_rect.h"
#include "object_remove.h"
#include "axis_limits.h"
#include "read_back.h"
#include "rich_text.h"
#include "plane2d_impl.h"
#include "coord_transform3d.h"   // clamp_camera
#include "delaunay.h"
#include "ticker.h"              // tick_format_ok
#include "volume_validation.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace sextant {
    Axes3D::Axes3D() : d(std::make_unique<Impl>()) {
    }

    CellId Axes3D::cell_id() const { return d->cell_id; }
    int Axes3D::cell_zorder() const { return d->cell_zorder; }
    Axes3D& Axes3D::set_cell_zorder(int zorder) {
        d->cell_zorder = zorder;
        d->cell_stamps.zorder = next_snapshot_generation();
        return *this;
    }
    AxesRect Axes3D::position() const { return free_position(d->rect); }
    Axes3D& Axes3D::set_position(AxesRect rect) {
        set_free_position(d->rect, rect);
        d->cell_stamps.rect = next_snapshot_generation();
        return *this;
    }
    Axes3D::~Axes3D() = default;

    namespace {
        // A colormapped 3D call's norm check, over the range it resolves to
        // (value_range_3d() over its `n` values).
        template <class O>
        Range check_value_norm(const O& o, std::span<const double> v, const char* who) {
            Range range;
            value_range_3d(o, v, v.size(), range.lo, range.hi);
            check_norm(o.norm, range.lo, range.hi, who);
            return range;
        }

        // Rejects a limit pair that can't be divided by.
        void check_limits(const char* who, double lo, double hi) {
            if (!std::isfinite(lo) || !std::isfinite(hi))
                throw std::invalid_argument(std::string(who) + ": limits must be finite");
            if (lo == hi)
                throw std::invalid_argument(std::string(who) + ": limits must span a non-zero interval");
        }

        using read_back::take_error_bars3d;

        // Bar footprint from the smallest gap in a grid vector (so bars never
        // overlap); 1 for a single entry.
        double grid_spacing(std::span<const double> c) {
            double best = 0.0;
            for (std::size_t i = 1; i < c.size(); ++i) {
                const double d = std::fabs(c[i] - c[i - 1]);
                if (d > 0.0 && (best == 0.0 || d < best)) best = d;
            }
            return best > 0.0 ? best : 1.0;
        }

        void check_grid(const char* who, std::span<const double> u, std::span<const double> v,
                        std::span<const double> heights) {
            if (u.empty() || v.empty())
                throw std::invalid_argument(std::string(who) + ": u and v must be non-empty");
            if (heights.size() != u.size() * v.size())
                throw std::invalid_argument(std::string(who) +
                                            ": heights must be |u| * |v| values, row-major with u as the major index");
            for (std::span<const double> s: {u, v, heights})
                for (double d: s)
                    if (!std::isfinite(d))
                        throw std::invalid_argument(std::string(who) + ": values must be finite");
        }

        void check_bar3d(const char* who, std::span<const double> u, std::span<const double> v,
                         std::span<const double> heights, std::span<const double> bottoms) {
            check_grid(who, u, v, heights);
            if (!bottoms.empty() && bottoms.size() != heights.size())
                throw std::invalid_argument(
                    std::string(who) + ": bottoms must be empty or the same length as heights");
        }

        void check_surface(const char* who, std::span<const double> u, std::span<const double> v,
                           std::span<const double> heights) {
            check_grid(who, u, v, heights);
            // A surface needs cells, so at least 2 x 2 samples.
            if (u.size() < 2 || v.size() < 2)
                throw std::invalid_argument(
                    std::string(who) + ": u and v must each have at least 2 values -- a surface is "
                    "made of cells between neighbouring samples");
        }

        // scatter3d() and line3d(): at least `min_points`, x/y/z alike, `colors`
        // empty or one per point, all finite. The messages differ per kind.
        struct PointsRule {
            std::size_t min_points;
            const char* too_few;
            const char* colors_why;   // appended to the colors message
        };

        void check_points3d(const char* who, std::span<const double> x, std::span<const double> y,
                            std::span<const double> z, std::span<const double> colors,
                            const PointsRule& rule) {
            const std::string w = who;
            if (x.size() < rule.min_points)
                throw std::invalid_argument(w + ": " + rule.too_few);
            if (y.size() != x.size() || z.size() != x.size())
                throw std::invalid_argument(w + ": x, y and z must be the same length");
            if (!colors.empty() && colors.size() != x.size())
                throw std::invalid_argument(
                    w + ": colors must be empty or the same length as x" + rule.colors_why);
            for (std::span<const double> s: {x, y, z, colors})
                for (double d: s)
                    if (!std::isfinite(d))
                        throw std::invalid_argument(w + ": values must be finite");
        }

        constexpr PointsRule kScatter3DRule{1, "x, y and z must be non-empty", ""};
        constexpr PointsRule kLine3DRule{
            2, "a path needs at least two points",
            " -- a value belongs to a point, and a segment ramps between the two it joins"};

        // Empty colors stay empty (a flat series).
        CowVec<double> copy_colors(std::span<const double> colors) {
            return colors.empty() ? CowVec<double>{}
                                  : CowVec<double>(std::vector<double>(colors.begin(), colors.end()));
        }

        // quiver3d(): the six columns one value each per arrow (NaN allowed: that
        // arrow is not drawn).
        void check_quiver3d(const char* who, std::span<const double> x, std::span<const double> y,
                            std::span<const double> z, std::span<const double> u,
                            std::span<const double> v, std::span<const double> w) {
            const std::size_t n = x.size();
            if (y.size() != n || z.size() != n || u.size() != n || v.size() != n || w.size() != n)
                throw std::invalid_argument(std::string(who) + ": x, y, z, u, v and w must have the same length");
        }

        // A quiver3d's new arrows, validated as quiver3d(). `c`: the new values
        // (empty = flat), or null to keep them while the count holds. The amp stays.
        void set_quiver3d(Quiver3DPlot& p, std::span<const double> x, std::span<const double> y,
                          std::span<const double> z, std::span<const double> u, std::span<const double> v,
                          std::span<const double> w, const std::vector<double>* c, const char* who) {
            check_quiver3d(who, x, y, z, u, v, w);
            if (c) read_back::check_quiver_c(c->size(), x.size(), who);
            if (c) p.c = read_back::own(std::span<const double>(*c));
            else if (x.size() != p.count()) p.c = CowVec<double>{};
            read_back::keep_aligned(p, x.size() == p.count());
            p.x = read_back::own(x);
            p.y = read_back::own(y);
            p.z = read_back::own(z);
            p.u = read_back::own(u);
            p.v = read_back::own(v);
            p.w = read_back::own(w);
        }
    } // namespace

    Axes3D& Axes3D::bar3d(PlaneOrientation orient,
                          std::span<const double> u, std::span<const double> v,
                          std::span<const double> heights, Bar3DOptions opts) {
        return bar3d(orient, u, v, heights, {}, std::move(opts));
    }

    Axes3D& Axes3D::bar3d(PlaneOrientation orient,
                          std::span<const double> u, std::span<const double> v,
                          std::span<const double> heights,
                          std::span<const double> bottoms, Bar3DOptions opts) {
        check_bar3d("Axes3D::bar3d", u, v, heights, bottoms);
        warn_math(d->mathtext, "Axes3D::bar3d", opts.name);
        d->cycle->resolve(opts.color);

        Bar3DPlot b;
        b.orient = orient;
        b.opts = std::move(opts);
        b.u = std::vector<double>(u.begin(), u.end());
        b.v = std::vector<double>(v.begin(), v.end());
        b.heights = std::vector<double>(heights.begin(), heights.end());
        if (!bottoms.empty()) b.bottoms = std::vector<double>(bottoms.begin(), bottoms.end());
        // Resolve the footprint to data units once.
        b.u_width = grid_spacing(u) * std::max(0.0f, b.opts.width);
        b.v_width = grid_spacing(v) * std::max(0.0f, b.opts.depth);
        b.data_stamp = next_snapshot_generation();
        b.id = d->new_id();
        d->bars3d.push_back(std::move(b));
        return *this;
    }

    Axes3D& Axes3D::surface(PlaneOrientation orient,
                            std::span<const double> u, std::span<const double> v,
                            std::span<const double> heights, SurfaceOptions opts) {
        check_surface("Axes3D::surface", u, v, heights);
        if (!std::isfinite(opts.vmin) || !std::isfinite(opts.vmax))
            throw std::invalid_argument("Axes3D::surface: vmin and vmax must be finite");
        if (opts.colormap) check_value_norm(opts, heights, "Axes3D::surface");
        warn_math(d->mathtext, "Axes3D::surface", opts.name);
        d->cycle->resolve(opts.color, !opts.colormap);

        SurfacePlot s;
        s.orient = orient;
        s.opts = std::move(opts);
        s.u = std::vector<double>(u.begin(), u.end());
        s.v = std::vector<double>(v.begin(), v.end());
        s.heights = std::vector<double>(heights.begin(), heights.end());
        s.data_stamp = next_snapshot_generation();
        s.id = d->new_id();
        d->surfaces.push_back(std::move(s));
        return *this;
    }

    namespace {
        std::vector<double> sorted_levels(const char* who, std::span<const double> levels) {
            if (levels.empty() || !std::ranges::all_of(levels, [](double v) { return std::isfinite(v); }))
                throw std::invalid_argument(std::string(who) + ": levels must be non-empty and finite");
            auto result = read_back::own(levels);
            std::ranges::sort(result);
            result.erase(std::unique(result.begin(), result.end()), result.end());
            return result;
        }

        void check_isosurface_options(const char* who, const IsosurfaceOptions& opts,
                                      std::span<const double> values, bool mathtext) {
            if (!std::isfinite(opts.vmin) || !std::isfinite(opts.vmax))
                throw std::invalid_argument(std::string(who) + ": vmin and vmax must be finite");
            if (opts.colormap) check_value_norm(opts, values, who);
            warn_math(mathtext, who, opts.name);
        }

        void store_field(IsosurfacePlot& p, std::span<const double> x, std::span<const double> y,
                         std::span<const double> z, std::span<const double> values) {
            p.x = read_back::own(x);
            p.y = read_back::own(y);
            p.z = read_back::own(z);
            p.values = read_back::own(values);
            if (p.data_stamp) p.meshes = std::make_shared<IsosurfaceMeshes>();
            p.data_stamp = p.meshes->field_stamp;
        }

        // A sample grid's rules, isosurface()'s and volume()'s.
        void check_grid(const char* who, std::span<const double> x, std::span<const double> y,
                        std::span<const double> z, std::span<const double> values) {
            for (const auto axis: {x, y, z}) {
                if (axis.size() < 2)
                    throw std::invalid_argument(std::string(who) + ": each axis needs at least two samples");
                const bool rising = axis[1] > axis[0];
                for (std::size_t i = 0; i < axis.size(); ++i)
                    if (!std::isfinite(axis[i]) || (i && (rising ? axis[i] <= axis[i - 1] : axis[i] >= axis[i - 1])))
                        throw std::invalid_argument(std::string(who) + ": axes must be finite and strictly monotone");
            }
            // Divide first so an overflowing product cannot pass the length check.
            if (values.size() / x.size() / y.size() != z.size() || values.size() != x.size() * y.size() * z.size())
                throw std::invalid_argument(std::string(who) + ": values must have length |x| * |y| * |z|");
        }

        void set_field(IsosurfacePlot& p, const char* who, std::span<const double> x,
                       std::span<const double> y, std::span<const double> z, std::span<const double> values) {
            check_grid(who, x, y, z, values);
            store_field(p, x, y, z, values);
        }

        // An omitted index list means Delaunay on ingest or resize. An explicit
        // list (even an empty one) always goes through the topology checks.
        void set_field(IsosurfaceTetPlot& p, const char* who, std::span<const double> x,
                       std::span<const double> y, std::span<const double> z, std::span<const double> values,
                       std::optional<std::span<const std::uint32_t>> tets = std::nullopt) {
            if (x.size() < 4 || x.size() != y.size() || x.size() != z.size() || x.size() != values.size())
                throw std::invalid_argument(std::string(who) + ": x, y, z and values must have equal length, at least four");
            if (!tets && x.size() != p.x.size()) {
                p.tets = delaunay_tetrahedralize(x, y, z);
            } else {
                for (const auto axis : {x, y, z})
                    if (!std::ranges::all_of(axis, [](double v) { return std::isfinite(v); }))
                        throw std::invalid_argument(std::string(who) + ": coordinates must be finite");
                if (tets) {
                    if (tets->empty() || tets->size() % 4 != 0 || std::ranges::max(*tets) >= x.size())
                        throw std::invalid_argument(std::string(who) + ": expected groups of four valid point indices");
                    p.tets = read_back::own(*tets);
                }
            }
            store_field(p, x, y, z, values);
        }

        // Stage the field, topology, cache and any replacement levels together.
        // Unchanged buffers stay shared, including explicit tets on a same-size edit.
        template <class Plot>
        void replace_field(Plot& p, const char* who, std::span<const double> x, std::span<const double> y,
                           std::span<const double> z, std::span<const double> values,
                           std::optional<std::span<const double>> levels = std::nullopt, auto... topology) {
            static_assert(std::is_nothrow_move_assignable_v<Plot>);
            auto next = p;
            if (levels) next.levels = sorted_levels(who, *levels);
            set_field(next, who, x, y, z, values, topology...);
            p = std::move(next);
        }

        template <class Plot>
        void add_field(auto& axes, std::vector<Plot>& plots, const char* who, std::span<const double> x,
                       std::span<const double> y, std::span<const double> z, std::span<const double> values,
                       std::span<const double> levels, IsosurfaceOptions opts, auto... topology) {
            Plot p;
            p.levels = sorted_levels(who, levels);
            set_field(p, who, x, y, z, values, topology...);
            check_isosurface_options(who, opts, values, axes.mathtext);
            axes.cycle->resolve(opts.color, !opts.colormap);
            p.opts = std::move(opts);
            p.id = axes.new_id();
            plots.push_back(std::move(p));
        }
    }

    Axes3D& Axes3D::isosurface(std::span<const double> x, std::span<const double> y,
                               std::span<const double> z, std::span<const double> values,
                               std::span<const double> levels, IsosurfaceOptions opts) {
        add_field(*d, d->isosurfaces, "Axes3D::isosurface", x, y, z, values, levels, std::move(opts));
        return *this;
    }

    namespace {
        void check_volume_options(const char* who, const VolumeOptions& o, const VolumePlot& p, bool mathtext) {
            const std::string w = who;
            if (!std::isfinite(o.vmin) || !std::isfinite(o.vmax))
                throw std::invalid_argument(w + ": vmin and vmax must be finite");
            if (!valid_opacity_depth(o.opacity_depth))
                throw std::invalid_argument(w + ": opacity_depth must be finite and above 0");
            if (const auto err = volume_opacity_error(o.opacity); err.message)
                throw std::invalid_argument(w + ": " + err.message);
            const auto vc = volume_coloring(p, o);
            check_norm(o.norm, vc.vmin, vc.vmax, who);
            warn_math(mathtext, who, o.name);
        }
    }

    Axes3D& Axes3D::volume(std::span<const double> x, std::span<const double> y, std::span<const double> z,
                           std::span<const double> values, VolumeOptions opts) {
        const char* who = "Axes3D::volume";
        check_grid(who, x, y, z, values);
        VolumePlot p;
        p.field = std::make_shared<VolumeField>(values);
        check_volume_options(who, opts, p, d->mathtext);
        p.warnings = d->volumes.empty() ? std::make_shared<VolumeWarnings>() : d->volumes.front().warnings;
        p.x = read_back::own(x);
        p.y = read_back::own(y);
        p.z = read_back::own(z);
        p.values = read_back::own(values);
        p.data_stamp = p.field->stamp;
        p.opts = std::move(opts);
        p.id = d->new_id();
        d->volumes.push_back(std::move(p));
        return *this;
    }

    Axes3D& Axes3D::isosurface_tet(std::span<const double> x, std::span<const double> y,
                                   std::span<const double> z, std::span<const double> values,
                                   std::span<const std::uint32_t> tets, std::span<const double> levels,
                                   IsosurfaceOptions opts) {
        add_field(*d, d->isosurface_tets, "Axes3D::isosurface_tet", x, y, z, values, levels, std::move(opts), tets);
        return *this;
    }

    Axes3D& Axes3D::isosurface_tet(std::span<const double> x, std::span<const double> y,
                                   std::span<const double> z, std::span<const double> values,
                                   std::span<const double> levels, IsosurfaceOptions opts) {
        add_field(*d, d->isosurface_tets, "Axes3D::isosurface_tet", x, y, z, values, levels, std::move(opts));
        return *this;
    }

    // Vertex validation shared by every surface_tri() overload and
    // set_surface_tri_data().
    namespace {
        void check_mesh_vertices(const char* who, std::span<const double> x,
                                 std::span<const double> y, std::span<const double> z,
                                 std::span<const double> colors) {
            const std::string w = who;
            // At least three vertices for a triangle.
            if (x.size() < 3)
                throw std::invalid_argument(w + ": a mesh needs at least three vertices");
            if (y.size() != x.size() || z.size() != x.size())
                throw std::invalid_argument(w + ": x, y and z must be the same length");
            if (!colors.empty() && colors.size() != x.size())
                throw std::invalid_argument(
                    w + ": colors must be empty or the same length as x -- a "
                    "value belongs to a vertex, and a triangle interpolates between its three");
            for (std::span<const double> s: {x, y, z, colors})
                for (double v: s)
                    if (!std::isfinite(v))
                        throw std::invalid_argument(w + ": values must be finite");
        }

        void check_mesh_opts(const SurfaceTriOptions& opts, std::span<const double> colors) {
            if (!std::isfinite(opts.vmin) || !std::isfinite(opts.vmax))
                throw std::invalid_argument("Axes3D::surface_tri: vmin and vmax must be finite");
            if (!colors.empty()) check_value_norm(opts, colors, "Axes3D::surface_tri");
        }

        // Explicit topology over `n` vertices.
        void check_tri(const char* who, std::span<const std::uint32_t> tri, std::size_t n) {
            const std::string w = who;
            // Empty topology is rejected: it would draw nothing.
            if (tri.empty())
                throw std::invalid_argument(w + ": tri must name at least one triangle");
            if (tri.size() % 3 != 0)
                throw std::invalid_argument(
                    w + ": tri must be a multiple of three -- three vertex "
                    "indices per triangle, row-major");
            for (const std::uint32_t i: tri)
                if (static_cast<std::size_t>(i) >= n)
                    throw std::invalid_argument(
                        w + ": every index in tri must be less than the vertex count");
        }

        // Builds the plot object once the topology is settled; `tri` is validated.
        SurfaceTriPlot make_mesh(std::span<const double> x, std::span<const double> y,
                                 std::span<const double> z,
                                 std::vector<std::uint32_t> tri,
                                 std::span<const double> colors, SurfaceTriOptions opts) {
            SurfaceTriPlot s;
            s.opts = std::move(opts);
            s.x = std::vector<double>(x.begin(), x.end());
            s.y = std::vector<double>(y.begin(), y.end());
            s.z = std::vector<double>(z.begin(), z.end());
            s.tri = std::move(tri);
            s.colors = copy_colors(colors);
            s.data_stamp = next_snapshot_generation();
            s.id = next_object_id();
            return s;
        }
    } // namespace

    Axes3D& Axes3D::surface_tri(std::span<const double> x, std::span<const double> y,
                                std::span<const double> z,
                                std::span<const std::uint32_t> tri, SurfaceTriOptions opts) {
        return surface_tri(x, y, z, tri, std::span<const double>{}, std::move(opts));
    }

    Axes3D& Axes3D::surface_tri(std::span<const double> x, std::span<const double> y,
                                std::span<const double> z,
                                std::span<const std::uint32_t> tri,
                                std::span<const double> colors, SurfaceTriOptions opts) {
        check_mesh_vertices("Axes3D::surface_tri", x, y, z, colors);
        check_mesh_opts(opts, colors);
        check_tri("Axes3D::surface_tri", tri, x.size());
        warn_math(d->mathtext, "Axes3D::surface_tri", opts.name);
        d->cycle->resolve(opts.color, colors.empty());

        // Degenerate triangles are kept so face counts match the caller's; the
        // normal is guarded in surface_tri_face().
        d->surface_tri.push_back(make_mesh(x, y, z,
                                           std::vector<std::uint32_t>(tri.begin(), tri.end()),
                                           colors, std::move(opts)));
        d->last_id = d->surface_tri.back().id;
        return *this;
    }

    Axes3D& Axes3D::surface_tri(std::span<const double> x, std::span<const double> y,
                                std::span<const double> z, PlaneOrientation orient,
                                SurfaceTriOptions opts) {
        return surface_tri(x, y, z, orient, std::span<const double>{}, std::move(opts));
    }

    Axes3D& Axes3D::surface_tri(std::span<const double> x, std::span<const double> y,
                                std::span<const double> z, PlaneOrientation orient,
                                std::span<const double> colors, SurfaceTriOptions opts) {
        check_mesh_vertices("Axes3D::surface_tri", x, y, z, colors);
        check_mesh_opts(opts, colors);

        // Project onto the two axes `orient` names. Only the triangulation uses
        // the orientation; afterwards only indices are stored.
        const Axis3Map m = axis_map(orient);
        std::span<const double> axis[3] = {x, y, z};
        std::vector<std::uint32_t> tri;
        if (!delaunay_triangulate(axis[m.u], axis[m.v], tri))
            throw std::invalid_argument(
                "Axes3D::surface_tri: these vertices have no triangulation in the plane "
                "given -- they are collinear there, or fewer than three of them are "
                "distinct. Rendering a blank box would be the worse answer; pick a "
                "different orientation, or pass the topology explicitly");

        warn_math(d->mathtext, "Axes3D::surface_tri", opts.name);
        d->cycle->resolve(opts.color, colors.empty());
        // A concave domain gets its convex hull filled (no masking yet).
        d->surface_tri.push_back(make_mesh(x, y, z, std::move(tri), colors,
                                           std::move(opts)));
        d->last_id = d->surface_tri.back().id;
        return *this;
    }

    Axes3D& Axes3D::scatter3d(std::span<const double> x, std::span<const double> y,
                              std::span<const double> z, Scatter3DOptions opts) {
        return scatter3d(x, y, z, std::span<const double>{}, ErrorBar3D{}, std::move(opts));
    }

    Axes3D& Axes3D::scatter3d(std::span<const double> x, std::span<const double> y,
                              std::span<const double> z, const ErrorBar3D& err,
                              Scatter3DOptions opts) {
        return scatter3d(x, y, z, std::span<const double>{}, err, std::move(opts));
    }

    Axes3D& Axes3D::scatter3d(std::span<const double> x, std::span<const double> y,
                              std::span<const double> z, std::span<const double> colors,
                              Scatter3DOptions opts) {
        return scatter3d(x, y, z, colors, ErrorBar3D{}, std::move(opts));
    }

    Axes3D& Axes3D::scatter3d(std::span<const double> x, std::span<const double> y,
                              std::span<const double> z, std::span<const double> colors,
                              const ErrorBar3D& err, Scatter3DOptions opts) {
        check_points3d("Axes3D::scatter3d", x, y, z, colors, kScatter3DRule);
        if (!std::isfinite(opts.vmin) || !std::isfinite(opts.vmax))
            throw std::invalid_argument("Axes3D::scatter3d: vmin and vmax must be finite");
        if (!colors.empty()) check_value_norm(opts, colors, "Axes3D::scatter3d");
        ErrorBar3DStore eb = take_error_bars3d(err, x.size(), "Axes3D::scatter3d");
        read_back::check_sizes(opts.sizes, x.size(), "Axes3D::scatter3d");
        warn_math(d->mathtext, "Axes3D::scatter3d", opts.name);
        d->cycle->resolve(opts.color, colors.empty());

        Scatter3DPlot s;
        s.sizes = std::move(opts.sizes);
        opts.sizes.clear();
        s.err = std::move(eb);
        s.opts = std::move(opts);
        s.x = std::vector<double>(x.begin(), x.end());
        s.y = std::vector<double>(y.begin(), y.end());
        s.z = std::vector<double>(z.begin(), z.end());
        s.colors = copy_colors(colors);
        s.data_stamp = next_snapshot_generation();
        s.id = d->new_id();
        d->scatter3d.push_back(std::move(s));
        return *this;
    }

    Axes3D& Axes3D::line3d(std::span<const double> x, std::span<const double> y,
                           std::span<const double> z, Line3DOptions opts) {
        return line3d(x, y, z, std::span<const double>{}, ErrorBar3D{}, std::move(opts));
    }

    Axes3D& Axes3D::line3d(std::span<const double> x, std::span<const double> y,
                           std::span<const double> z, const ErrorBar3D& err,
                           Line3DOptions opts) {
        return line3d(x, y, z, std::span<const double>{}, err, std::move(opts));
    }

    Axes3D& Axes3D::line3d(std::span<const double> x, std::span<const double> y,
                           std::span<const double> z, std::span<const double> colors,
                           Line3DOptions opts) {
        return line3d(x, y, z, colors, ErrorBar3D{}, std::move(opts));
    }

    Axes3D& Axes3D::line3d(std::span<const double> x, std::span<const double> y,
                           std::span<const double> z, std::span<const double> colors,
                           const ErrorBar3D& err, Line3DOptions opts) {
        // A path needs two points; one would draw nothing.
        check_points3d("Axes3D::line3d", x, y, z, colors, kLine3DRule);
        if (!std::isfinite(opts.vmin) || !std::isfinite(opts.vmax))
            throw std::invalid_argument("Axes3D::line3d: vmin and vmax must be finite");
        if (!colors.empty()) check_value_norm(opts, colors, "Axes3D::line3d");
        ErrorBar3DStore eb = take_error_bars3d(err, x.size(), "Axes3D::line3d");
        warn_math(d->mathtext, "Axes3D::line3d", opts.name);
        d->cycle->resolve(opts.color, colors.empty());

        Line3DPlot l;
        l.err = std::move(eb);
        l.opts = std::move(opts);
        l.x = std::vector<double>(x.begin(), x.end());
        l.y = std::vector<double>(y.begin(), y.end());
        l.z = std::vector<double>(z.begin(), z.end());
        l.colors = copy_colors(colors);
        l.data_stamp = next_snapshot_generation();
        l.id = d->new_id();
        d->lines3d.push_back(std::move(l));
        return *this;
    }

    // An unset amp is chosen from the data here and kept, as 2D's. A colormapped
    // field keeps a cycle color without using one up.
    void Axes3D::Impl::ingest_quiver3d(std::span<const double> x, std::span<const double> y,
                                       std::span<const double> z, std::span<const double> u,
                                       std::span<const double> v, std::span<const double> w,
                                       const std::span<const double>* c, Quiver3DOptions opts,
                                       const char* who) {
        check_quiver3d(who, x, y, z, u, v, w);
        if (c && c->size() != x.size())
            throw std::invalid_argument(std::string(who) + ": c must have one value per arrow");
        if (!std::isfinite(opts.vmin) || !std::isfinite(opts.vmax))
            throw std::invalid_argument(std::string(who) + ": vmin and vmax must be finite");
        if (opts.amp && !(std::isfinite(*opts.amp) && *opts.amp > 0.0))
            throw std::invalid_argument(std::string(who) + ": amp must be finite and > 0");
        Quiver3DPlot q;
        q.x = read_back::own(x);
        q.y = read_back::own(y);
        q.z = read_back::own(z);
        q.u = read_back::own(u);
        q.v = read_back::own(v);
        q.w = read_back::own(w);
        if (c) {
            q.c = read_back::own(*c);
            q.opts.norm = opts.norm;
            q.opts.vmin = opts.vmin;
            q.opts.vmax = opts.vmax;
            double lo = 0.0, hi = 1.0;
            quiver3d_value_range(q, lo, hi);
            check_norm(opts.norm, lo, hi, who);
        }
        if (!opts.amp) opts.amp = quiver3d_auto_amp(x, y, z, u, v, w);
        warn_math(mathtext, who, opts.name);
        cycle->resolve(opts.color, !c);
        q.opts = std::move(opts);
        q.data_stamp = next_snapshot_generation();
        q.id = new_id();
        quivers3d.push_back(std::move(q));
    }

    Axes3D& Axes3D::quiver3d(std::span<const double> x, std::span<const double> y,
                             std::span<const double> z, std::span<const double> u,
                             std::span<const double> v, std::span<const double> w,
                             Quiver3DOptions opts) {
        d->ingest_quiver3d(x, y, z, u, v, w, nullptr, std::move(opts), "Axes3D::quiver3d");
        return *this;
    }

    Axes3D& Axes3D::quiver3d(std::span<const double> x, std::span<const double> y,
                             std::span<const double> z, std::span<const double> u,
                             std::span<const double> v, std::span<const double> w,
                             std::span<const double> c, Quiver3DOptions opts) {
        d->ingest_quiver3d(x, y, z, u, v, w, &c, std::move(opts), "Axes3D::quiver3d");
        return *this;
    }

    std::shared_ptr<Plane2D> Axes3D::plane(PlaneOrientation orient, double offset,
                                           Plane2DOptions opts) {
        if (!std::isfinite(offset))
            throw std::invalid_argument("Axes3D::plane: offset must be finite");
        opts.alpha = std::clamp(opts.alpha, 0.0f, 1.0f);
        auto p = std::shared_ptr<Plane2D>(new Plane2D(orient, offset, opts));
        p->d->sheet.mathtext = d->mathtext;
        p->d->sheet.cycle = d->cycle;
        d->planes.push_back(p);
        d->last_plane_id = p->d->id;
        return p;
    }

    void Axes3D::Impl::ingest_text(TextContent c, TextStyle style, const char* who) {
        read_back::check_text(c, who);
        warn_math(mathtext && style.text.parse_math, who, c.text);
        texts.push_back({std::move(c), std::move(style), next_snapshot_generation(), new_id()});
    }

    Axes3D& Axes3D::text(std::string_view s, double x, double y, double z, TextOptions opts) {
        TextContent c;
        c.text = s;
        c.x = x;
        c.y = y;
        c.z = z;
        d->ingest_text(std::move(c), {std::move(opts), ArrowOptions{}}, "Axes3D::text");
        return *this;
    }

    Axes3D& Axes3D::text2d(std::string_view s, double fx, double fy, TextOptions opts) {
        TextContent c;
        c.text = s;
        c.x = Pos::fraction(fx);
        c.y = Pos::fraction(fy);
        d->ingest_text(std::move(c), {std::move(opts), ArrowOptions{}}, "Axes3D::text2d");
        return *this;
    }

    Axes3D& Axes3D::annotate(double x, double y, double z, std::string_view s, double dx, double dy,
                             TextOptions opts, ArrowOptions arrow) {
        TextContent c;
        c.text = s;
        c.x = x;
        c.y = y;
        c.z = z;
        c.arrow = true;
        c.dx = dx;
        c.dy = dy;
        d->ingest_text(std::move(c), {std::move(opts), arrow}, "Axes3D::annotate");
        return *this;
    }

    std::size_t Axes3D::plane_count() const { return d->planes.size(); }

    ObjectId Axes3D::last_plane() const { return d->last_plane_id; }
    bool Axes3D::remove_plane(ObjectId id) {
        if (d->remove_plane(id)) return true;
        object_remove::warn_missing("Axes3D::remove_plane", "plane", id);
        return false;
    }
    std::optional<std::size_t> Axes3D::plane_index(ObjectId id) const { return d->find_plane(id); }
    ObjectId Axes3D::last_object() const { return d->last_id; }
    bool Axes3D::remove(ObjectId id) { return object_remove::remove(*d, id, "Axes3D::remove"); }
    std::optional<ObjectLocation> Axes3D::find_object(ObjectId id) const {
        return to_location(d->find_object(id));
    }

    bool Axes3D::set_zorder(ObjectId id, int z) {
        if (const auto i = d->find_plane(id)) {
            auto& p = d->plane_at(*i);
            p.opts.zorder = z;
            p.zorder_stamp = next_snapshot_generation();
            return true;
        }
        return read_back::set_zorder(*d, id, z, "Axes3D::set_zorder");
    }

    std::optional<int> Axes3D::zorder(ObjectId id) const {
        if (const auto i = d->find_plane(id)) return d->plane_at(*i).opts.zorder;
        return read_back::zorder(*d, id, "Axes3D::zorder");
    }

    std::shared_ptr<Plane2D> Axes3D::plane_at(std::size_t i) const {
        if (i >= d->planes.size())
            throw std::out_of_range("Axes3D::plane_at: index " + std::to_string(i) +
                                    " out of range (plane_count() = " +
                                    std::to_string(d->planes.size()) + ")");
        return d->planes[i];
    }

    Axes3D& Axes3D::set_title(std::string_view text, float fontsize) {
        warn_math(d->mathtext, "Axes3D::set_title", text);
        d->title = text;
        d->title_stamps.title = next_snapshot_generation();
        d->axes_style.title_fontsize = fontsize;
        return *this;
    }

    Axes3D& Axes3D::set_xtitle(std::string_view text, float fontsize) {
        warn_math(d->mathtext, "Axes3D::set_xtitle", text);
        d->xtitle = text;
        d->title_stamps.xtitle = next_snapshot_generation();
        d->axes_style.xtitle_fontsize = fontsize;
        return *this;
    }

    Axes3D& Axes3D::set_ytitle(std::string_view text, float fontsize) {
        warn_math(d->mathtext, "Axes3D::set_ytitle", text);
        d->ytitle = text;
        d->title_stamps.ytitle = next_snapshot_generation();
        d->axes_style.ytitle_fontsize = fontsize;
        return *this;
    }

    Axes3D& Axes3D::set_ztitle(std::string_view text, float fontsize) {
        warn_math(d->mathtext, "Axes3D::set_ztitle", text);
        d->ztitle = text;
        d->title_stamps.ztitle = next_snapshot_generation();
        d->axes_style.ztitle_fontsize = fontsize;
        return *this;
    }

    Axes3D& Axes3D::set_xlim(double lo, double hi) {
        check_limits("Axes3D::set_xlim", lo, hi);
        check_limits_fit(d->xscale, lo, hi, "Axes3D::set_xlim");
        d->xmin = lo;
        d->xmax = hi;
        d->xlim_auto = false;
        d->limit_stamps.x = next_snapshot_generation();
        return *this;
    }

    Axes3D& Axes3D::set_ylim(double lo, double hi) {
        check_limits("Axes3D::set_ylim", lo, hi);
        check_limits_fit(d->yscale, lo, hi, "Axes3D::set_ylim");
        d->ymin = lo;
        d->ymax = hi;
        d->ylim_auto = false;
        d->limit_stamps.y = next_snapshot_generation();
        return *this;
    }

    Axes3D& Axes3D::set_zlim(double lo, double hi) {
        check_limits("Axes3D::set_zlim", lo, hi);
        check_limits_fit(d->zscale, lo, hi, "Axes3D::set_zlim");
        d->zmin = lo;
        d->zmax = hi;
        d->zlim_auto = false;
        d->limit_stamps.z = next_snapshot_generation();
        return *this;
    }

    Axes3D& Axes3D::set_xlim_auto() {
        d->xlim_auto = true;
        d->limit_stamps.x = next_snapshot_generation();
        return *this;
    }

    Axes3D& Axes3D::set_ylim_auto() {
        d->ylim_auto = true;
        d->limit_stamps.y = next_snapshot_generation();
        return *this;
    }

    Axes3D& Axes3D::set_zlim_auto() {
        d->zlim_auto = true;
        d->limit_stamps.z = next_snapshot_generation();
        return *this;
    }

    namespace {
        // As 2D's set_scale(): set limits the new scale can't place go back to
        // automatic, and the limit and tick lanes take fresh stamps.
        void set_scale3d(AxisScale& slot, double lo, double hi, bool& lim_auto,
                         unsigned long long& lim_stamp, unsigned long long& tick_stamp,
                         Scale scale, const ScaleOptions& o, const char* who) {
            slot = checked_axis_scale(scale, o, who);
            if (!lim_auto && !limits_fit(slot, lo, hi)) lim_auto = true;
            lim_stamp = next_snapshot_generation();
            tick_stamp = next_snapshot_generation();
        }
    } // namespace

    Axes3D& Axes3D::set_xscale(Scale scale, ScaleOptions opts) {
        set_scale3d(d->xscale, d->xmin, d->xmax, d->xlim_auto, d->limit_stamps.x,
                    d->style_stamps.xticks, scale, opts, "Axes3D::set_xscale");
        return *this;
    }

    Axes3D& Axes3D::set_yscale(Scale scale, ScaleOptions opts) {
        set_scale3d(d->yscale, d->ymin, d->ymax, d->ylim_auto, d->limit_stamps.y,
                    d->style_stamps.yticks, scale, opts, "Axes3D::set_yscale");
        return *this;
    }

    Axes3D& Axes3D::set_zscale(Scale scale, ScaleOptions opts) {
        set_scale3d(d->zscale, d->zmin, d->zmax, d->zlim_auto, d->limit_stamps.z,
                    d->style_stamps.zticks, scale, opts, "Axes3D::set_zscale");
        return *this;
    }

    Axes3D& Axes3D::set_xticks(std::span<const double> pos, std::vector<std::string> labels) {
        for (const auto& l : labels) warn_math(d->mathtext, "Axes3D::set_xticks", l);
        if (pos.empty()) d->xticks_override.reset();
        else d->xticks_override = make_tick_override(pos, std::move(labels));
        d->style_stamps.xticks = next_snapshot_generation();
        return *this;
    }

    Axes3D& Axes3D::set_yticks(std::span<const double> pos, std::vector<std::string> labels) {
        for (const auto& l : labels) warn_math(d->mathtext, "Axes3D::set_yticks", l);
        if (pos.empty()) d->yticks_override.reset();
        else d->yticks_override = make_tick_override(pos, std::move(labels));
        d->style_stamps.yticks = next_snapshot_generation();
        return *this;
    }

    Axes3D& Axes3D::set_zticks(std::span<const double> pos, std::vector<std::string> labels) {
        for (const auto& l : labels) warn_math(d->mathtext, "Axes3D::set_zticks", l);
        if (pos.empty()) d->zticks_override.reset();
        else d->zticks_override = make_tick_override(pos, std::move(labels));
        d->style_stamps.zticks = next_snapshot_generation();
        return *this;
    }

    namespace {
        void set_tick_format3d(std::string& slot, unsigned long long& stamp, std::string_view fmt,
                               bool math, const char* who) {
            if (!fmt.empty() && !tick_format_ok(fmt))
                throw std::invalid_argument(std::string(who) + ": \"" + std::string(fmt)
                                            + "\" is not one %f/%e/%g conversion and text");
            warn_math(math, who, fmt);
            slot = fmt;
            stamp = next_snapshot_generation();
        }
    } // namespace

    Axes3D& Axes3D::set_xtick_format(std::string_view fmt) {
        set_tick_format3d(d->xtick_format, d->style_stamps.xticks, fmt, d->mathtext,
                          "Axes3D::set_xtick_format");
        return *this;
    }

    Axes3D& Axes3D::set_ytick_format(std::string_view fmt) {
        set_tick_format3d(d->ytick_format, d->style_stamps.yticks, fmt, d->mathtext,
                          "Axes3D::set_ytick_format");
        return *this;
    }

    Axes3D& Axes3D::set_ztick_format(std::string_view fmt) {
        set_tick_format3d(d->ztick_format, d->style_stamps.zticks, fmt, d->mathtext,
                          "Axes3D::set_ztick_format");
        return *this;
    }

    Axes3D& Axes3D::grid(bool enable, GridOptions opts) {
        d->grid_enabled = enable;
        d->grid_opts = opts;
        d->style_stamps.grid = next_snapshot_generation();
        return *this;
    }

    Axes3D& Axes3D::set_axes_style(AxesStyle opts) {
        d->axes_style = std::move(opts);
        d->style_stamps.style = next_snapshot_generation();
        return *this;
    }

    Axes3D& Axes3D::set_box_style(Box3DStyle opts) {
        d->box_style = opts;
        d->style_stamps.box = next_snapshot_generation();
        return *this;
    }

    Axes3D& Axes3D::remove_legend() {
        d->legend_enabled = false;
        d->legend_reverse = false;
        d->legend_opts = {};
        d->style_stamps.legend = next_snapshot_generation();
        return *this;
    }
    Axes3D& Axes3D::legend(LegendOptions opts) {
        read_back::check_legend(opts, d->mathtext, [&](read_back::LegendSources& sources) {
            read_back::add_legend_sources(sources, *d);
            for (std::size_t i = 0; i < d->plane_count(); ++i)
                read_back::add_legend_sources(sources, d->plane_at(i).sheet);
        });
        d->legend_enabled = true;
        d->legend_reverse = false;
        d->legend_opts = std::move(opts);
        d->style_stamps.legend = next_snapshot_generation();
        return *this;
    }

    Axes3D& Axes3D::set_colorbar_style(ColorbarOptions opts) {
        d->colorbar_opts = std::move(opts);
        d->style_stamps.colorbar = next_snapshot_generation();
        return *this;
    }

    Axes3D& Axes3D::set_box_aspect(BoxAspect a) {
        if (!(a.x > 0.0) || !(a.y > 0.0) || !(a.z > 0.0) ||
            !std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(a.z))
            throw std::invalid_argument("Axes3D::set_box_aspect: sides must be finite and positive");
        d->aspect = a;
        d->aspect_mode = Aspect3D::Auto;
        d->style_stamps.aspect = next_snapshot_generation();
        return *this;
    }

    Axes3D& Axes3D::set_aspect(Aspect3D a) {
        d->aspect_mode = a;
        d->style_stamps.aspect = next_snapshot_generation();
        return *this;
    }

    Aspect3D Axes3D::aspect() const { return d->aspect_mode; }

    namespace {
        bool& pane_of(Box3DStyle& s, PlaneOrientation p) {
            switch (p) {
                case PlaneOrientation::XY: return s.pane_xy;
                case PlaneOrientation::YZ: return s.pane_yz;
                case PlaneOrientation::ZX: return s.pane_zx;
            }
            throw std::invalid_argument("Axes3D::set_box_visible: not a PlaneOrientation");
        }
    } // namespace

    Axes3D& Axes3D::set_xaxis_visible(bool on) {
        d->xaxis_on = on;
        d->style_stamps.axis = next_snapshot_generation();
        return *this;
    }

    Axes3D& Axes3D::set_yaxis_visible(bool on) {
        d->yaxis_on = on;
        d->style_stamps.axis = next_snapshot_generation();
        return *this;
    }

    Axes3D& Axes3D::set_zaxis_visible(bool on) {
        d->zaxis_on = on;
        d->style_stamps.axis = next_snapshot_generation();
        return *this;
    }

    bool Axes3D::xaxis_visible() const { return d->xaxis_on; }
    bool Axes3D::yaxis_visible() const { return d->yaxis_on; }
    bool Axes3D::zaxis_visible() const { return d->zaxis_on; }

    Axes3D& Axes3D::set_axis_visible(bool on) {
        d->xaxis_on = d->yaxis_on = d->zaxis_on = on;
        d->style_stamps.axis = next_snapshot_generation();
        return set_box_visible(on);
    }

    bool Axes3D::axis_visible() const {
        const Box3DStyle& b = d->box_style;
        return d->xaxis_on && d->yaxis_on && d->zaxis_on && b.pane_xy && b.pane_yz && b.pane_zx;
    }

    Axes3D& Axes3D::set_box_visible(bool on) {
        d->box_style.pane_xy = d->box_style.pane_yz = d->box_style.pane_zx = on;
        d->style_stamps.box = next_snapshot_generation();
        return *this;
    }

    Axes3D& Axes3D::set_box_visible(PlaneOrientation pane, bool on) {
        pane_of(d->box_style, pane) = on;
        d->style_stamps.box = next_snapshot_generation();
        return *this;
    }

    bool Axes3D::box_visible(PlaneOrientation pane) const {
        Box3DStyle b = d->box_style;
        return pane_of(b, pane);
    }

    // Every camera setter goes through clamp_camera(), as navigation does, and
    // stamps the camera so it wins over a drag made before it.
    Axes3D& Axes3D::set_view(double azimuth_deg, double elevation_deg) {
        Camera3D cam = d->camera;
        cam.azimuth = azimuth_deg;
        cam.elevation = elevation_deg;
        d->camera = clamp_camera(cam);
        d->camera_stamp = next_snapshot_generation();
        return *this;
    }

    Axes3D& Axes3D::set_camera(Camera3D cam) {
        d->camera = clamp_camera(cam);
        d->camera_stamp = next_snapshot_generation();
        return *this;
    }

    Camera3D Axes3D::camera() const { return d->camera; }

    Axes3D& Axes3D::set_default_camera(Camera3D cam) {
        d->default_camera = clamp_camera(cam);
        d->default_camera_set = true;
        return *this;
    }

    Axes3D& Axes3D::set_projection(Projection mode) {
        d->camera.projection = mode;
        d->camera_stamp = next_snapshot_generation();
        return *this;
    }

    Axes3D& Axes3D::set_fov(double degrees) {
        Camera3D cam = d->camera;
        cam.fov = degrees;
        d->camera = clamp_camera(cam);
        d->camera_stamp = next_snapshot_generation();
        return *this;
    }

    Axes3D& Axes3D::set_color_cycle(std::vector<Color> colors) {
        d->cycle->set(std::move(colors));
        return *this;
    }

    Axes3D& Axes3D::cla() {
        const bool mathtext = d->mathtext;
        const auto figure = d->figure;
        const CellId id = d->cell_id;
        const auto rect = d->rect;
        const int z = d->cell_zorder;
        const auto cell_stamps = d->cell_stamps;
        *d = Impl{}; // reset to defaults; as Axes::cla(), planes go with their ids
        d->figure = figure;
        d->cell_id = id;
        d->rect = rect;
        d->cell_zorder = z;
        d->cell_stamps = cell_stamps;
        d->mathtext = mathtext;
        return *this;
    }

    std::string Axes3D::title() const  { return d->title; }
    std::string Axes3D::xtitle() const { return d->xtitle; }
    std::string Axes3D::ytitle() const { return d->ytitle; }
    std::string Axes3D::ztitle() const { return d->ztitle; }

    Range Axes3D::xlim() const {
        const ResolvedLimits3D l = resolve_limits(d->build_snapshot());
        return { l.xmin, l.xmax };
    }

    Range Axes3D::ylim() const {
        const ResolvedLimits3D l = resolve_limits(d->build_snapshot());
        return { l.ymin, l.ymax };
    }

    Range Axes3D::zlim() const {
        const ResolvedLimits3D l = resolve_limits(d->build_snapshot());
        return { l.zmin, l.zmax };
    }

    Scale Axes3D::xscale() const { return d->xscale.kind; }
    Scale Axes3D::yscale() const { return d->yscale.kind; }
    Scale Axes3D::zscale() const { return d->zscale.kind; }

    std::size_t Axes3D::bar3d_count() const       { return d->bars3d.size(); }
    std::size_t Axes3D::surface_count() const     { return d->surfaces.size(); }
    std::size_t Axes3D::isosurface_count() const { return d->isosurfaces.size(); }
    std::size_t Axes3D::volume_count() const { return d->volumes.size(); }
    VolumeData Axes3D::volume_data(std::size_t i) const {
        return read_back::to_data(read_back::at(d->volumes, i, "Axes3D::volume_data"));
    }
    std::size_t Axes3D::isosurface_tet_count() const { return d->isosurface_tets.size(); }
    std::size_t Axes3D::surface_tri_count() const { return d->surface_tri.size(); }
    std::size_t Axes3D::scatter3d_count() const   { return d->scatter3d.size(); }
    std::size_t Axes3D::line3d_count() const      { return d->lines3d.size(); }
    std::size_t Axes3D::quiver3d_count() const    { return d->quivers3d.size(); }

    Bar3DData Axes3D::bar3d_data(std::size_t i) const {
        return read_back::to_data(read_back::at(d->bars3d, i, "bar3d_data"));
    }
    SurfaceData Axes3D::surface_data(std::size_t i) const {
        return read_back::to_data(read_back::at(d->surfaces, i, "surface_data"));
    }
    IsosurfaceData Axes3D::isosurface_data(std::size_t i) const {
        return read_back::to_data(read_back::at(d->isosurfaces, i, "Axes3D::isosurface_data"));
    }
    IsosurfaceTetData Axes3D::isosurface_tet_data(std::size_t i) const {
        return read_back::to_data(read_back::at(d->isosurface_tets, i, "Axes3D::isosurface_tet_data"));
    }
    SurfaceTriData Axes3D::surface_tri_data(std::size_t i) const {
        return read_back::to_data(read_back::at(d->surface_tri, i, "surface_tri_data"));
    }
    Scatter3DData Axes3D::scatter3d_data(std::size_t i) const {
        return read_back::to_data(read_back::at(d->scatter3d, i, "scatter3d_data"));
    }
    Line3DData Axes3D::line3d_data(std::size_t i) const {
        return read_back::to_data(read_back::at(d->lines3d, i, "line3d_data"));
    }
    Quiver3DData Axes3D::quiver3d_data(std::size_t i) const {
        return read_back::to_data(read_back::at(d->quivers3d, i, "quiver3d_data"));
    }

    std::size_t Axes3D::text_count() const { return d->texts.size(); }

    Text3DData Axes3D::text_data(std::size_t i) const {
        return read_back::to_data3d(read_back::at(d->texts, i, "Axes3D::text_data"));
    }

    // The content is replaced whole; the style stays.
    void Axes3D::Impl::set_text_data(std::size_t i, TextContent c, const char* who) {
        TextPlot& p = read_back::at(texts, i, who);
        read_back::check_text(c, who);
        warn_math(mathtext && p.opts.text.parse_math, who, c.text);
        p.content = std::move(c);
        p.data_stamp = next_snapshot_generation();
    }

    Axes3D& Axes3D::set_text_data(std::size_t i, const Text3DData& data) {
        const char* who = "Axes3D::set_text_data";
        d->set_text_data(i, read_back::content_of(data, who), who);
        return *this;
    }

    Axes3D& Axes3D::set_text_data(std::size_t i, std::string_view s, double x, double y, double z) {
        const char* who = "Axes3D::set_text_data";
        TextContent c = read_back::at(d->texts, i, who).content;
        c.text = s;
        c.x.v = x;   // keeps each coordinate's space: a text2d() stays one
        c.y.v = y;
        c.z = z;
        d->set_text_data(i, std::move(c), who);
        return *this;
    }

    // set_*_data(): find object i, validate as plotting would, then swap the data
    // in; nothing changes if either throws (as Axes::Impl::set_line_data()).
    Axes3D& Axes3D::set_bar3d_data(std::size_t i, PlaneOrientation orient,
                                   std::span<const double> u, std::span<const double> v,
                                   std::span<const double> heights,
                                   std::span<const double> bottoms) {
        const char* who = "Axes3D::set_bar3d_data";
        Bar3DPlot& p = read_back::at(d->bars3d, i, who);
        check_bar3d(who, u, v, heights, bottoms);
        // A footprint stays (the panel may have set it) unless its axis moved.
        if (!read_back::same(p.u.get(), u)) p.u_width = grid_spacing(u) * std::max(0.0f, p.opts.width);
        if (!read_back::same(p.v.get(), v)) p.v_width = grid_spacing(v) * std::max(0.0f, p.opts.depth);
        read_back::keep_aligned(p, u.size() == p.u.size() && v.size() == p.v.size());
        p.orient = orient;
        p.u = read_back::own(u);
        p.v = read_back::own(v);
        p.heights = read_back::own(heights);
        p.bottoms = read_back::own(bottoms);
        return *this;
    }
    Axes3D& Axes3D::set_bar3d_data(std::size_t i, PlaneOrientation orient,
                                   std::span<const double> u, std::span<const double> v,
                                   std::span<const double> heights) {
        return set_bar3d_data(i, orient, u, v, heights, {});
    }
    Axes3D& Axes3D::set_bar3d_data(std::size_t i, const Bar3DData& v) {
        return set_bar3d_data(i, v.orient, v.u, v.v, v.heights, v.bottoms);
    }

    Axes3D& Axes3D::set_surface_data(std::size_t i, PlaneOrientation orient,
                                     std::span<const double> u, std::span<const double> v,
                                     std::span<const double> heights) {
        const char* who = "Axes3D::set_surface_data";
        SurfacePlot& p = read_back::at(d->surfaces, i, who);
        check_surface(who, u, v, heights);
        read_back::keep_aligned(p, u.size() == p.u.size() && v.size() == p.v.size());
        p.orient = orient;
        p.u = read_back::own(u);
        p.v = read_back::own(v);
        p.heights = read_back::own(heights);
        return *this;
    }
    Axes3D& Axes3D::set_surface_data(std::size_t i, const SurfaceData& v) {
        return set_surface_data(i, v.orient, v.u, v.v, v.heights);
    }

    Axes3D& Axes3D::set_surface_tri_data(std::size_t i, std::span<const double> x,
                                         std::span<const double> y, std::span<const double> z,
                                         std::span<const std::uint32_t> tri,
                                         std::span<const double> colors) {
        const char* who = "Axes3D::set_surface_tri_data";
        SurfaceTriPlot& p = read_back::at(d->surface_tri, i, who);
        check_mesh_vertices(who, x, y, z, colors);
        check_tri(who, tri, x.size());
        read_back::keep_aligned(p, x.size() == p.x.size());
        p.x = read_back::own(x);
        p.y = read_back::own(y);
        p.z = read_back::own(z);
        p.tri = read_back::own(tri);
        p.colors = read_back::own(colors);
        return *this;
    }
    Axes3D& Axes3D::set_surface_tri_data(std::size_t i, std::span<const double> x,
                                         std::span<const double> y, std::span<const double> z,
                                         std::span<const std::uint32_t> tri) {
        return set_surface_tri_data(i, x, y, z, tri, {});
    }
    Axes3D& Axes3D::set_surface_tri_data(std::size_t i, std::span<const double> x,
                                         std::span<const double> y, std::span<const double> z,
                                         PlaneOrientation orient, std::span<const double> colors) {
        const char* who = "Axes3D::set_surface_tri_data";
        SurfaceTriPlot& p = read_back::at(d->surface_tri, i, who);
        check_mesh_vertices(who, x, y, z, colors);
        const Axis3Map m = axis_map(orient);
        std::span<const double> axis[3] = {x, y, z};
        std::span<const double> held[3] = {p.x.get(), p.y.get(), p.z.get()};
        std::vector<std::uint32_t> tri;
        if (read_back::same_values(axis[m.u], held[m.u]) && read_back::same_values(axis[m.v], held[m.v])) {
            tri = p.tri.get();
        } else if (!delaunay_triangulate(axis[m.u], axis[m.v], tri)) {
            throw std::invalid_argument(std::string(who) + ": these vertices have no triangulation in the "
                                        "plane given -- they are collinear there, or fewer than three of "
                                        "them are distinct");
        }
        return set_surface_tri_data(i, x, y, z, tri, colors);
    }
    Axes3D& Axes3D::set_surface_tri_data(std::size_t i, std::span<const double> x,
                                         std::span<const double> y, std::span<const double> z,
                                         PlaneOrientation orient) {
        return set_surface_tri_data(i, x, y, z, orient, std::span<const double>{});
    }
    Axes3D& Axes3D::set_isosurface_data(std::size_t i, const IsosurfaceData& v) {
        const char* who = "Axes3D::set_isosurface_data";
        auto& p = read_back::at(d->isosurfaces, i, who);
        replace_field(p, who, v.x, v.y, v.z, v.values, v.levels);
        return *this;
    }
    Axes3D& Axes3D::set_isosurface_data(std::size_t i, std::span<const double> x,
                                        std::span<const double> y, std::span<const double> z,
                                        std::span<const double> values) {
        const char* who = "Axes3D::set_isosurface_data";
        replace_field(read_back::at(d->isosurfaces, i, who), who, x, y, z, values);
        return *this;
    }
    Axes3D& Axes3D::set_isosurface_levels(std::size_t i, std::span<const double> levels) {
        const char* who = "Axes3D::set_isosurface_levels";
        auto& p = read_back::at(d->isosurfaces, i, who);
        p.levels = sorted_levels(who, levels);
        p.levels_stamp = next_snapshot_generation();
        return *this;
    }
    Axes3D& Axes3D::set_volume_data(std::size_t i, const VolumeData& v) {
        const char* who = "Axes3D::set_volume_data";
        auto& p = read_back::at(d->volumes, i, who);
        check_grid(who, v.x, v.y, v.z, v.values);
        auto next = p;
        next.x = v.x;
        next.y = v.y;
        next.z = v.z;
        next.values = v.values;
        next.field = std::make_shared<VolumeField>(v.values);
        next.data_stamp = next.field->stamp;
        p = std::move(next);
        return *this;
    }
    Axes3D& Axes3D::set_volume_data(std::size_t i, std::span<const double> values) {
        const char* who = "Axes3D::set_volume_data";
        auto& p = read_back::at(d->volumes, i, who);
        if (values.size() != p.values.size())
            throw std::invalid_argument(std::string(who) + ": values must have length |x| * |y| * |z|");
        auto next = p;
        next.values = read_back::own(values);
        next.field = std::make_shared<VolumeField>(values);
        next.data_stamp = next.field->stamp;
        p = std::move(next);
        return *this;
    }
    Axes3D& Axes3D::set_isosurface_tet_data(std::size_t i, const IsosurfaceTetData& v) {
        const char* who = "Axes3D::set_isosurface_tet_data";
        auto& p = read_back::at(d->isosurface_tets, i, who);
        replace_field(p, who, v.x, v.y, v.z, v.values, v.levels, std::span{v.tets});
        return *this;
    }
    Axes3D& Axes3D::set_isosurface_tet_data(std::size_t i, std::span<const double> x,
                                            std::span<const double> y, std::span<const double> z,
                                            std::span<const double> values) {
        const char* who = "Axes3D::set_isosurface_tet_data";
        replace_field(read_back::at(d->isosurface_tets, i, who), who, x, y, z, values);
        return *this;
    }
    Axes3D& Axes3D::set_isosurface_tet_levels(std::size_t i, std::span<const double> levels) {
        const char* who = "Axes3D::set_isosurface_tet_levels";
        auto& p = read_back::at(d->isosurface_tets, i, who);
        p.levels = sorted_levels(who, levels);
        p.levels_stamp = next_snapshot_generation();
        return *this;
    }
    Axes3D& Axes3D::set_surface_tri_data(std::size_t i, const SurfaceTriData& v) {
        return set_surface_tri_data(i, v.x, v.y, v.z, v.tri, v.colors);
    }

    Axes3D& Axes3D::set_scatter3d_data(std::size_t i, std::span<const double> x,
                                       std::span<const double> y, std::span<const double> z,
                                       std::span<const double> colors) {
        const char* who = "Axes3D::set_scatter3d_data";
        Scatter3DPlot& p = read_back::at(d->scatter3d, i, who);
        check_points3d(who, x, y, z, colors, kScatter3DRule);
        read_back::keep_aligned(p, x.size() == p.x.size());
        p.x = read_back::own(x);
        p.y = read_back::own(y);
        p.z = read_back::own(z);
        p.colors = read_back::own(colors);
        return *this;
    }
    Axes3D& Axes3D::set_scatter3d_data(std::size_t i, std::span<const double> x,
                                       std::span<const double> y, std::span<const double> z) {
        return set_scatter3d_data(i, x, y, z, {});
    }
    Axes3D& Axes3D::set_scatter3d_data(std::size_t i, const Scatter3DData& v) {
        read_back::check_sizes(v.sizes, v.x.size(), "Axes3D::set_scatter3d_data");
        set_scatter3d_data(i, v.x, v.y, v.z, v.colors);
        d->scatter3d[i].sizes = v.sizes;
        return *this;
    }

    Axes3D& Axes3D::set_line3d_data(std::size_t i, std::span<const double> x,
                                    std::span<const double> y, std::span<const double> z,
                                    std::span<const double> colors) {
        const char* who = "Axes3D::set_line3d_data";
        Line3DPlot& p = read_back::at(d->lines3d, i, who);
        check_points3d(who, x, y, z, colors, kLine3DRule);
        read_back::keep_aligned(p, x.size() == p.x.size());
        p.x = read_back::own(x);
        p.y = read_back::own(y);
        p.z = read_back::own(z);
        p.colors = read_back::own(colors);
        return *this;
    }
    Axes3D& Axes3D::set_line3d_data(std::size_t i, std::span<const double> x,
                                    std::span<const double> y, std::span<const double> z) {
        return set_line3d_data(i, x, y, z, {});
    }
    Axes3D& Axes3D::set_line3d_data(std::size_t i, const Line3DData& v) {
        return set_line3d_data(i, v.x, v.y, v.z, v.colors);
    }

    // With error bars: `err` checked against the new count before anything
    // changes, set after the points (which drop the old ones on a new count).
    Axes3D& Axes3D::set_scatter3d_data(std::size_t i, const Scatter3DData& v, const ErrorBar3D& err) {
        read_back::at(d->scatter3d, i, "Axes3D::set_scatter3d_data");
        ErrorBar3DStore e = take_error_bars3d(err, v.x.size(), "Axes3D::set_scatter3d_data");
        set_scatter3d_data(i, v);
        d->scatter3d[i].err = std::move(e);
        return *this;
    }
    Axes3D& Axes3D::set_line3d_data(std::size_t i, const Line3DData& v, const ErrorBar3D& err) {
        read_back::at(d->lines3d, i, "Axes3D::set_line3d_data");
        ErrorBar3DStore e = take_error_bars3d(err, v.x.size(), "Axes3D::set_line3d_data");
        set_line3d_data(i, v);
        d->lines3d[i].err = std::move(e);
        return *this;
    }
    // Options read back and replaced; the checks are the plotting calls'.
    SurfaceOptions Axes3D::surface_options(std::size_t i) const {
        return read_back::at(d->surfaces, i, "Axes3D::surface_options").opts;
    }
    IsosurfaceOptions Axes3D::isosurface_options(std::size_t i) const {
        return read_back::at(d->isosurfaces, i, "Axes3D::isosurface_options").opts;
    }
    IsosurfaceOptions Axes3D::isosurface_tet_options(std::size_t i) const {
        return read_back::at(d->isosurface_tets, i, "Axes3D::isosurface_tet_options").opts;
    }
    VolumeOptions Axes3D::volume_options(std::size_t i) const {
        return read_back::at(d->volumes, i, "Axes3D::volume_options").opts;
    }
    SurfaceTriOptions Axes3D::surface_tri_options(std::size_t i) const {
        return read_back::at(d->surface_tri, i, "Axes3D::surface_tri_options").opts;
    }
    Scatter3DOptions Axes3D::scatter3d_options(std::size_t i) const {
        const Scatter3DPlot& p = read_back::at(d->scatter3d, i, "Axes3D::scatter3d_options");
        Scatter3DOptions o = p.opts;
        o.sizes = p.sizes.get();
        return o;
    }
    Line3DOptions Axes3D::line3d_options(std::size_t i) const {
        return read_back::at(d->lines3d, i, "Axes3D::line3d_options").opts;
    }
    Axes3D& Axes3D::set_surface_options(std::size_t i, SurfaceOptions opts) {
        const char* who = "Axes3D::set_surface_options";
        SurfacePlot& p = read_back::at(d->surfaces, i, who);
        if (!std::isfinite(opts.vmin) || !std::isfinite(opts.vmax))
            throw std::invalid_argument(std::string(who) + ": vmin and vmax must be finite");
        if (opts.colormap) check_value_norm(opts, std::span<const double>(p.heights.data(), p.heights.size()), who);
        warn_math(d->mathtext, who, opts.name);
        read_back::replace_opts(p, std::move(opts));
        return *this;
    }
    Axes3D& Axes3D::set_isosurface_options(std::size_t i, IsosurfaceOptions opts) {
        const char* who = "Axes3D::set_isosurface_options";
        auto& p = read_back::at(d->isosurfaces, i, who);
        check_isosurface_options(who, opts, p.values, d->mathtext);
        read_back::replace_opts(p, std::move(opts));
        return *this;
    }
    Axes3D& Axes3D::set_isosurface_tet_options(std::size_t i, IsosurfaceOptions opts) {
        const char* who = "Axes3D::set_isosurface_tet_options";
        auto& p = read_back::at(d->isosurface_tets, i, who);
        check_isosurface_options(who, opts, p.values, d->mathtext);
        read_back::replace_opts(p, std::move(opts));
        return *this;
    }
    Axes3D& Axes3D::set_volume_options(std::size_t i, VolumeOptions opts) {
        const char* who = "Axes3D::set_volume_options";
        auto& p = read_back::at(d->volumes, i, who);
        check_volume_options(who, opts, p, d->mathtext);
        read_back::replace_opts(p, std::move(opts));
        return *this;
    }
    Axes3D& Axes3D::set_surface_tri_options(std::size_t i, SurfaceTriOptions opts) {
        const char* who = "Axes3D::set_surface_tri_options";
        SurfaceTriPlot& p = read_back::at(d->surface_tri, i, who);
        if (!std::isfinite(opts.vmin) || !std::isfinite(opts.vmax))
            throw std::invalid_argument(std::string(who) + ": vmin and vmax must be finite");
        if (!p.colors.empty()) check_value_norm(opts, std::span<const double>(p.colors.data(), p.colors.size()), who);
        warn_math(d->mathtext, who, opts.name);
        read_back::replace_opts(p, std::move(opts));
        return *this;
    }
    Axes3D& Axes3D::set_scatter3d_options(std::size_t i, Scatter3DOptions opts) {
        const char* who = "Axes3D::set_scatter3d_options";
        Scatter3DPlot& p = read_back::at(d->scatter3d, i, who);
        if (!std::isfinite(opts.vmin) || !std::isfinite(opts.vmax))
            throw std::invalid_argument(std::string(who) + ": vmin and vmax must be finite");
        read_back::check_sizes(opts.sizes, p.x.size(), who);
        if (!p.colors.empty()) check_value_norm(opts, std::span<const double>(p.colors.data(), p.colors.size()), who);
        warn_math(d->mathtext, who, opts.name);
        p.sizes = std::move(opts.sizes);
        opts.sizes.clear();
        read_back::replace_opts(p, std::move(opts));
        return *this;
    }
    Axes3D& Axes3D::set_line3d_options(std::size_t i, Line3DOptions opts) {
        const char* who = "Axes3D::set_line3d_options";
        Line3DPlot& p = read_back::at(d->lines3d, i, who);
        if (!std::isfinite(opts.vmin) || !std::isfinite(opts.vmax))
            throw std::invalid_argument(std::string(who) + ": vmin and vmax must be finite");
        if (!p.colors.empty()) check_value_norm(opts, std::span<const double>(p.colors.data(), p.colors.size()), who);
        warn_math(d->mathtext, who, opts.name);
        read_back::replace_opts(p, std::move(opts));
        return *this;
    }

    ErrorBar3DData Axes3D::scatter3d_errorbar(std::size_t i) const {
        return read_back::to_data(read_back::at(d->scatter3d, i, "Axes3D::scatter3d_errorbar").err);
    }
    ErrorBar3DData Axes3D::line3d_errorbar(std::size_t i) const {
        return read_back::to_data(read_back::at(d->lines3d, i, "Axes3D::line3d_errorbar").err);
    }
    Axes3D& Axes3D::set_scatter3d_errorbar(std::size_t i, const ErrorBar3D& err) {
        const char* who = "Axes3D::set_scatter3d_errorbar";
        Scatter3DPlot& p = read_back::at(d->scatter3d, i, who);
        read_back::set_errorbar3d(p, err, p.x.size(), who);
        return *this;
    }
    Axes3D& Axes3D::set_line3d_errorbar(std::size_t i, const ErrorBar3D& err) {
        const char* who = "Axes3D::set_line3d_errorbar";
        Line3DPlot& p = read_back::at(d->lines3d, i, who);
        read_back::set_errorbar3d(p, err, p.x.size(), who);
        return *this;
    }

    Axes3D& Axes3D::set_quiver3d_data(std::size_t i, const Quiver3DData& data) {
        const char* who = "Axes3D::set_quiver3d_data";
        set_quiver3d(read_back::at(d->quivers3d, i, who), data.x, data.y, data.z, data.u, data.v, data.w,
                     &data.c, who);
        return *this;
    }
    Axes3D& Axes3D::set_quiver3d_data(std::size_t i, std::span<const double> x, std::span<const double> y,
                                      std::span<const double> z, std::span<const double> u,
                                      std::span<const double> v, std::span<const double> w) {
        const char* who = "Axes3D::set_quiver3d_data";
        set_quiver3d(read_back::at(d->quivers3d, i, who), x, y, z, u, v, w, nullptr, who);
        return *this;
    }

    // --- Hiding plot objects ------------------------------------------------

    Axes3D& Axes3D::set_bar3d_visible(std::size_t i, bool visible) {
        read_back::set_visible(d->bars3d, i, visible, "Axes3D::set_bar3d_visible");
        return *this;
    }
    Axes3D& Axes3D::set_surface_visible(std::size_t i, bool visible) {
        read_back::set_visible(d->surfaces, i, visible, "Axes3D::set_surface_visible");
        return *this;
    }
    Axes3D& Axes3D::set_isosurface_visible(std::size_t i, bool visible) {
        read_back::set_visible(d->isosurfaces, i, visible, "Axes3D::set_isosurface_visible");
        return *this;
    }
    Axes3D& Axes3D::set_volume_visible(std::size_t i, bool visible) {
        read_back::set_visible(d->volumes, i, visible, "Axes3D::set_volume_visible");
        return *this;
    }
    bool Axes3D::volume_visible(std::size_t i) const {
        return read_back::visible(d->volumes, i, "Axes3D::volume_visible");
    }
    Axes3D& Axes3D::set_isosurface_tet_visible(std::size_t i, bool visible) {
        read_back::set_visible(d->isosurface_tets, i, visible, "Axes3D::set_isosurface_tet_visible");
        return *this;
    }
    Axes3D& Axes3D::set_surface_tri_visible(std::size_t i, bool visible) {
        read_back::set_visible(d->surface_tri, i, visible, "Axes3D::set_surface_tri_visible");
        return *this;
    }
    Axes3D& Axes3D::set_scatter3d_visible(std::size_t i, bool visible) {
        read_back::set_visible(d->scatter3d, i, visible, "Axes3D::set_scatter3d_visible");
        return *this;
    }
    Axes3D& Axes3D::set_line3d_visible(std::size_t i, bool visible) {
        read_back::set_visible(d->lines3d, i, visible, "Axes3D::set_line3d_visible");
        return *this;
    }
    Axes3D& Axes3D::set_quiver3d_visible(std::size_t i, bool visible) {
        read_back::set_visible(d->quivers3d, i, visible, "Axes3D::set_quiver3d_visible");
        return *this;
    }
    Axes3D& Axes3D::set_text_visible(std::size_t i, bool visible) {
        read_back::set_visible(d->texts, i, visible, "Axes3D::set_text_visible");
        return *this;
    }

    bool Axes3D::bar3d_visible(std::size_t i) const {
        return read_back::visible(d->bars3d, i, "Axes3D::bar3d_visible");
    }
    bool Axes3D::surface_visible(std::size_t i) const {
        return read_back::visible(d->surfaces, i, "Axes3D::surface_visible");
    }
    bool Axes3D::isosurface_visible(std::size_t i) const {
        return read_back::visible(d->isosurfaces, i, "Axes3D::isosurface_visible");
    }
    bool Axes3D::isosurface_tet_visible(std::size_t i) const {
        return read_back::visible(d->isosurface_tets, i, "Axes3D::isosurface_tet_visible");
    }
    bool Axes3D::surface_tri_visible(std::size_t i) const {
        return read_back::visible(d->surface_tri, i, "Axes3D::surface_tri_visible");
    }
    bool Axes3D::scatter3d_visible(std::size_t i) const {
        return read_back::visible(d->scatter3d, i, "Axes3D::scatter3d_visible");
    }
    bool Axes3D::line3d_visible(std::size_t i) const {
        return read_back::visible(d->lines3d, i, "Axes3D::line3d_visible");
    }
    bool Axes3D::quiver3d_visible(std::size_t i) const {
        return read_back::visible(d->quivers3d, i, "Axes3D::quiver3d_visible");
    }
    bool Axes3D::text_visible(std::size_t i) const {
        return read_back::visible(d->texts, i, "Axes3D::text_visible");
    }
} // namespace sextant
