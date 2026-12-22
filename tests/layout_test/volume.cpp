// Volumes against a CPU ray marcher that shares no marching, scale or norm code with src/:
// it takes only the pixel's ray (Projector3D) and the colormap table from there.
#include "layout_test.h"
#include "colormaps.h"
#include "figure_impl.h"

#include <array>
#include <functional>
#include <random>

namespace lt {
    namespace {
        using namespace sextant;
        using Triple = std::array<double, 3>;
        constexpr int W = 320, H = 280;
        const double kNaN = std::numeric_limits<double>::quiet_NaN();

        struct Axis {
            double lo = -1, hi = 1;
            Scale scale = Scale::Linear;
            ScaleOptions opts{};

            double fwd(double v) const {
                if (scale == Scale::Linear) return v;
                const double b = std::log(opts.base);
                if (scale == Scale::Log) return std::log(v) / b;
                const double adj = opts.linscale / (1 - 1 / opts.base), a = std::abs(v);
                if (a <= opts.linthresh) return v * adj;
                return std::copysign(opts.linthresh * (adj + std::log(a / opts.linthresh) / b), v);
            }
            double inv(double s) const {
                if (scale == Scale::Linear) return s;
                if (scale == Scale::Log) return std::pow(opts.base, s);
                const double adj = opts.linscale / (1 - 1 / opts.base), a = std::abs(s);
                if (a <= opts.linthresh * adj) return s / adj;
                return std::copysign(opts.linthresh * std::pow(opts.base, a / opts.linthresh - adj), s);
            }
            double data(double box, double side) const {
                return inv(fwd(lo) + (box / side + 0.5) * (fwd(hi) - fwd(lo)));
            }
            double drawn(const std::vector<double>& v, double side) const {
                std::vector<double> s;
                for (double a : v) if (scale != Scale::Log || a > 0) s.push_back(fwd(a));
                return std::abs((s.back() - s.front()) / (fwd(hi) - fwd(lo)) * side);
            }
        };

        struct Scene {
            VolumeData field;
            VolumeOptions opts;
            std::array<Axis, 3> axes{};
            Camera3D camera{};
            Triple side{1, 1, 1};
            bool wall = false; // an opaque red sheet at x = 0
            int steps = 700;
        };

        // The field at a data point; NaN outside it or in a cell touching a NaN.
        double sample(const VolumeData& f, const Triple& p) {
            const std::vector<double>* axes[3] = {&f.x, &f.y, &f.z};
            std::size_t c[3];
            double w[3];
            for (int a = 0; a < 3; ++a) {
                const auto& v = *axes[a];
                std::size_t i = 0;
                while (i + 1 < v.size() && (p[a] - v[i]) * (p[a] - v[i + 1]) > 0) ++i;
                if (i + 1 >= v.size()) return kNaN;
                c[a] = i;
                w[a] = (p[a] - v[i]) / (v[i + 1] - v[i]);
            }
            double sum = 0;
            for (std::size_t m = 0; m < 8; ++m) {
                const std::size_t b[3] = {m & 1, m >> 1 & 1, m >> 2 & 1};
                double k = 1;
                for (int a = 0; a < 3; ++a) k *= b[a] ? w[a] : 1 - w[a];
                sum += k * f.values[((c[0] + b[0]) * f.y.size() + c[1] + b[1]) * f.z.size() + c[2] + b[2]];
            }
            return sum;
        }

        struct Range { double lo = 0, hi = 0; };
        Range color_range(const Scene& s) {
            if (s.opts.vmin != s.opts.vmax) return {s.opts.vmin, s.opts.vmax};
            Range r{1e300, -1e300};
            for (double v : s.field.values) {
                if (!std::isfinite(v) || (s.opts.norm.kind == ColorNorm::Kind::Log && v <= 0)) continue;
                r = {std::min(r.lo, v), std::max(r.hi, v)};
            }
            return r;
        }

        // Where v is along the colorbar, and its place on the colormap; NaN: no color.
        std::pair<double, double> on_bar(const ColorNorm& n, Range r, double v) {
            switch (n.kind) {
                case ColorNorm::Kind::Linear: break;
                case ColorNorm::Kind::Log: {
                    const double t = v > 0 ? std::log(v / r.lo) / std::log(r.hi / r.lo) : kNaN;
                    return {t, t};
                }
                case ColorNorm::Kind::TwoSlope: {
                    const double t = v < n.center ? 0.5 * (v - r.lo) / (n.center - r.lo)
                                                  : 1 - 0.5 * (r.hi - v) / (r.hi - n.center);
                    return {t, t};
                }
                case ColorNorm::Kind::Boundaries: {
                    const auto& b = n.bounds;
                    std::size_t i = 0;
                    while (i + 2 < b.size() && v >= b[i + 1]) ++i;
                    const double q = static_cast<double>(i) + (v - b[i]) / (b[i + 1] - b[i]);
                    const bool out = v < b.front() || v > b.back();
                    return {q, out ? kNaN : static_cast<double>(i) / static_cast<double>(b.size() - 2)};
                }
            }
            const double t = r.hi != r.lo ? (v - r.lo) / (r.hi - r.lo) : 0;
            return {t, t};
        }

        double opacity(const Scene& s, Range r, double q) {
            std::vector<std::array<double, 2>> c;
            for (const auto& p : s.opts.opacity)
                if (const double at = on_bar(s.opts.norm, r, p.value).first; !std::isnan(at)) c.push_back({at, p.alpha});
            if (s.opts.opacity.empty()) c = {{0, 0}, {1, 0.3}};
            std::ranges::sort(c); // a reversed range runs the bar backwards
            if (q <= c.front()[0]) return c.front()[1];
            for (std::size_t i = 1; i < c.size(); ++i)
                if (q <= c[i][0])
                    return c[i - 1][1] + (c[i][1] - c[i - 1][1]) * (q - c[i - 1][0]) / (c[i][0] - c[i - 1][0]);
            return c.back()[1];
        }

        Triple march(const Scene& s, const Projector3D& proj, const Triple& paper, double px, double py) {
            const auto ray = proj.ray_from_pixel(static_cast<float>(px), static_cast<float>(py));
            const Triple o{ray.origin.x, ray.origin.y, ray.origin.z}, d{ray.dir.x, ray.dir.y, ray.dir.z};
            double t0 = proj.has_eye_point() ? 1e-3 : -1e9, t1 = 1e9, unit = 0, longest = 0;
            for (std::size_t a = 0; a < 3; ++a) {
                unit += d[a] * d[a];
                const double u = (-s.side[a] / 2 - o[a]) / d[a], v = (s.side[a] / 2 - o[a]) / d[a];
                if (d[a] == 0) {
                    if (std::abs(o[a]) > s.side[a] / 2) return paper;
                    continue;
                }
                t0 = std::max(t0, std::min(u, v));
                t1 = std::min(t1, std::max(u, v));
            }
            const std::vector<double>* grid[3] = {&s.field.x, &s.field.y, &s.field.z};
            for (std::size_t a = 0; a < 3; ++a) longest = std::max(longest, s.axes[a].drawn(*grid[a], s.side[a]));
            Triple back = paper;
            if (s.wall && d[0] != 0) {
                const double hit = -o[0] / d[0];
                if (hit > t0 && hit < t1) {
                    t1 = hit;
                    back = {Color::Red.r, Color::Red.g, Color::Red.b};
                }
            }
            if (!(t0 < t1)) return back;

            const Range r = color_range(s);
            const std::uint8_t* map = colormaps::get(s.opts.cmap);
            const double dt = (t1 - t0) / s.steps, ds = dt * std::sqrt(unit) / (longest * s.opts.opacity_depth);
            Triple rgb{};
            double through = 1;
            for (int i = 0; i < s.steps && through > 1e-4; ++i) {
                Triple p;
                for (std::size_t a = 0; a < 3; ++a) p[a] = s.axes[a].data(o[a] + (t0 + (i + 0.5) * dt) * d[a], s.side[a]);
                const double v = sample(s.field, p);
                if (!std::isfinite(v)) continue;
                const auto [q, t] = on_bar(s.opts.norm, r, v);
                if (std::isnan(t)) continue;
                const double hide = 1 - std::pow(1 - opacity(s, r, q) * s.opts.alpha, ds);
                const double at = std::clamp(t, 0.0, 1.0) * 255;
                const int k = std::min(254, static_cast<int>(at));
                for (int c = 0; c < 3; ++c)
                    rgb[static_cast<std::size_t>(c)] += through * hide *
                        std::lerp(map[4 * k + c] / 255.0, map[4 * k + 4 + c] / 255.0, at - k);
                through *= 1 - hide;
            }
            for (std::size_t c = 0; c < 3; ++c) rgb[c] += through * back[c];
            return rgb;
        }

        std::shared_ptr<Figure> build(const Scene& s, bool draw = true) {
            auto fig = Figure::create({.width = W, .height = H});
            auto ax = fig->add_subplot3d(1, 1, 1);
            ax->set_axis_visible(false).grid(false).set_box_aspect({s.side[0], s.side[1], s.side[2]});
            ax->set_camera(s.camera);
            ax->set_xscale(s.axes[0].scale, s.axes[0].opts).set_yscale(s.axes[1].scale, s.axes[1].opts)
              .set_zscale(s.axes[2].scale, s.axes[2].opts);
            ax->set_xlim(s.axes[0].lo, s.axes[0].hi).set_ylim(s.axes[1].lo, s.axes[1].hi)
              .set_zlim(s.axes[2].lo, s.axes[2].hi);
            if (draw) ax->volume(s.field.x, s.field.y, s.field.z, s.field.values, s.opts);
            if (s.wall) {
                const double x[]{0, 0, 0, 0}, y[]{-1, 1, 1, -1}, z[]{-1, -1, 1, 1};
                const std::uint32_t tri[]{0, 1, 2, 0, 2, 3};
                ax->surface_tri(x, y, z, tri, {.color = Color::Red, .shading = 0});
            }
            return fig;
        }

        Triple pixel(const RgbaImage& img, int x, int y) {
            const std::size_t at = 4 * static_cast<std::size_t>(y * img.width + x);
            return {img.pixels[at] / 255.0, img.pixels[at + 1] / 255.0, img.pixels[at + 2] / 255.0};
        }

        class Bench {
        public:
            RgbaImage draw(Figure& fig) {
                return render_figure_rgba(dev_, data, detail::FigureAccess::impl(fig).build_figure_snapshot(), W, H);
            }

            // Worst channel error over a pixel lattice. A pixel may take any value
            // the oracle gives within half a pixel, for silhouettes and holes.
            double error(const RgbaImage& img, Figure& fig, const Scene& s, int& inked) {
                const auto layout = compute_figure_layout(detail::FigureAccess::impl(fig).build_figure_snapshot(), W, H);
                const auto& proj = layout.cells[0].box3d->proj;
                const Triple paper = pixel(img, 0, 0);
                double worst = 0;
                inked = 0;
                for (int y = 5; y < H; y += 13)
                    for (int x = 5; x < W; x += 13) {
                        const PlotRect& f = proj.frame(); // the scene is clipped to it
                        if (x < f.x + 1 || y < f.y + 1 || x + 2 > f.x + f.w || y + 2 > f.y + f.h) continue;
                        Triple lo{9, 9, 9}, hi{-9, -9, -9};
                        for (const auto& [dx, dy] : {std::pair{0.5, 0.5}, {0.0, 0.0}, {1.0, 0.0}, {0.0, 1.0}, {1.0, 1.0}}) {
                            const Triple c = march(s, proj, paper, x + dx, y + dy);
                            for (std::size_t k = 0; k < 3; ++k) {
                                lo[k] = std::min(lo[k], c[k]);
                                hi[k] = std::max(hi[k], c[k]);
                            }
                        }
                        inked += lo[0] + lo[1] + lo[2] < paper[0] + paper[1] + paper[2] - 0.1;
                        for (std::size_t k = 0; k < 3; ++k) {
                            const double got = img.pixels[4 * static_cast<std::size_t>(y * W + x) + k] / 255.0;
                            worst = std::max({worst, lo[k] - got, got - hi[k]});
                        }
                    }
                return worst;
            }

            void compare(const std::string& name, const Scene& s, double tolerance = 0.012) {
                auto fig = build(s);
                int inked = 0;
                const double worst = error(draw(*fig), *fig, s, inked);
                check(inked > 40 && worst <= tolerance, "volume: " + name + " matches the CPU march (worst "
                      + std::to_string(worst) + ", " + std::to_string(inked) + " pixels)");
            }

            DataRenderer data;

        private:
            RenderDevice dev_;
        };

        std::vector<double> steps(double lo, double hi, int n) {
            std::vector<double> v;
            for (int i = 0; i < n; ++i) v.push_back(lo + (hi - lo) * i / (n - 1));
            return v;
        }

        VolumeData grid(std::vector<double> x, std::vector<double> y, std::vector<double> z,
                        const std::function<double(double, double, double)>& f) {
            VolumeData d{std::move(x), std::move(y), std::move(z), {}};
            for (double a : d.x) for (double b : d.y) for (double c : d.z) d.values.push_back(f(a, b, c));
            return d;
        }

        double blob(double x, double y, double z) {
            return std::exp(-3 * ((x - 0.2) * (x - 0.2) + y * y + (z + 0.1) * (z + 0.1)));
        }

        void rendered() {
            GLContext ctx({.width = W, .height = H, .title = "layout_test", .visible = false});
            Bench bench;
            const auto even = steps(-1, 1, 12);
            const Scene base{.field = grid(even, even, even, blob)};

            {   // Uniform material seen square on: 1 - (1 - a)^(L / D) exactly.
                const std::vector<double> ends{-1, 1};
                Scene s{.field = grid(ends, ends, ends, [](double, double, double) { return 0.5; }),
                        .opts = {.vmin = 0, .vmax = 1, .opacity = {{0.5, 0.06f}}},
                        .camera = {.azimuth = 0, .elevation = 0}, .side = {0.5, 1, 1}};
                auto fig = build(s);
                const auto shot = bench.draw(*fig);
                const Triple img = pixel(shot, W / 2, H / 2), paper = pixel(shot, 0, 0);
                const double hide = 1 - std::pow(1 - 0.06, 5.0); // half the longest side, D a tenth of it
                const std::uint8_t* c = colormaps::get(Colormap::Viridis) + 4 * 127;
                bool ok = true;
                for (std::size_t k = 0; k < 3; ++k) ok &= std::abs(img[k] - (hide * c[k] / 255.0 + (1 - hide) * paper[k])) < 0.006;
                check(ok, "volume: a uniform block follows the opacity formula");

                s.opts.opacity = {{0.5, 1.0f}};
                fig = build(s);
                const Triple solid = pixel(bench.draw(*fig), W / 2, H / 2);
                ok = true;
                for (std::size_t k = 0; k < 3; ++k) ok &= std::abs(solid[k] - c[k] / 255.0) < 0.006;
                check(ok, "volume: alpha 1 is solid");
            }

            bench.compare("orthographic", base);
            Scene s = base;
            s.camera = {.azimuth = 35, .elevation = 20, .projection = Projection::Perspective, .fov = 60};
            bench.compare("perspective", s);

            // From inside: aim behind the centre so the eye lands in the box.
            s.camera = {.azimuth = 0, .elevation = 0, .target = {-0.45, 0, 0}, .zoom = 1,
                        .projection = Projection::Perspective, .fov = 120};
            {
                auto fig = build(s);
                const auto layout = compute_figure_layout(detail::FigureAccess::impl(*fig).build_figure_snapshot(), W, H);
                const Vec3 eye = layout.cells[0].box3d->proj.eye_point();
                check(std::abs(eye.x) < 0.5 && std::abs(eye.y) < 0.5 && std::abs(eye.z) < 0.5,
                      "volume: the inside camera is inside (x " + std::to_string(eye.x) + ")");
            }
            bench.compare("camera inside the box", s);

            s = base;
            s.side = {1, 0.6, 0.4};
            s.opts.alpha = 0.7f;
            s.opts.opacity_depth = 0.04f;
            bench.compare("box aspect, alpha and opacity depth", s);

            s = base;
            s.field = grid({1, 0.7, 0.1, -0.2, -0.9, -1}, {-1, -0.95, 0, 0.3, 1}, steps(1, -1, 7), blob);
            bench.compare("uneven and descending axes", s);

            s = base;
            s.axes[0] = {0.5, -0.6};
            s.axes[2] = {1.4, -0.3};
            bench.compare("inverted limits that clip", s);

            s = base;
            s.field = grid({-1, 0.01, 0.1, 0.5, 2, 30, 100}, even, steps(1, 1000, 9),
                           [](double x, double y, double z) { return std::sin(x / 9) + y + std::log10(z); });
            s.axes[0] = {0.02, 100, Scale::Log};
            s.axes[2] = {1, 1000, Scale::Log, {.base = 2}};
            bench.compare("log axes", s);
            s.axes[0] = {100, 0.02, Scale::Log};
            bench.compare("inverted log axis", s);

            s = base;
            s.field = grid({-100, -20, -3, 0.5, 4, 60, 100}, even, even,
                           [](double x, double y, double z) { return std::tanh(x / 20) + y * z; });
            s.axes[0] = {-100, 100, Scale::Symlog, {.linthresh = 2}};
            bench.compare("symlog axis", s);

            s = base;
            s.field.values[(6 * 12 + 6) * 12 + 6] = kNaN;
            s.field.values[(2 * 12 + 9) * 12 + 4] = std::numeric_limits<double>::infinity();
            bench.compare("holes at samples that are not finite", s, 0.02);

            s = base;
            s.wall = true;
            bench.compare("opaque sheet inside", s);

            // Norms, with a curve whose bends fall inside cells.
            s = base;
            s.opts.opacity = {{0.1, 0.0f}, {0.35, 0.6f}, {0.4, 0.05f}, {0.9, 0.3f}};
            bench.compare("opacity curve", s);
            s.opts.vmin = 0.8f;
            s.opts.vmax = 0.2f;
            bench.compare("reversed color range", s);
            s.opts.vmin = s.opts.vmax = 0;
            s.opts.norm = ColorNorm::two_slope(0.25f);
            bench.compare("two-slope norm", s);
            s.opts.norm = ColorNorm::boundaries({0.05, 0.2, 0.5, 0.6, 0.95});
            s.steps = 2500;
            bench.compare("boundary norm", s, 0.02);

            s = base;
            s.field = grid(even, even, even, [](double x, double y, double z) {
                return 1e5 * std::pow(10, 5 * (blob(x, y, z) - 1)) - (z > 0.8 ? 1e5 : 0);
            });
            s.opts.norm = ColorNorm::log();
            s.steps = 2500;
            bench.compare("log norm over five decades", s, 0.02);

            {   // One linear field at two resolutions is one picture.
                const auto ramp = [](double x, double y, double z) { return x + 0.5 * y - z; };
                Scene coarse{.field = grid(steps(-1, 1, 3), steps(-1, 1, 3), steps(-1, 1, 3), ramp)};
                Scene fine{.field = grid(steps(-1, 1, 41), steps(-1, 1, 41), steps(-1, 1, 41), ramp)};
                auto a = build(coarse), b = build(fine);
                const auto ia = bench.draw(*a), ib = bench.draw(*b);
                int worst = 0;
                for (std::size_t i = 0; i < ia.pixels.size(); ++i) worst = std::max(worst, std::abs(ia.pixels[i] - ib.pixels[i]));
                check(worst <= 2, "volume: resampling a field keeps the picture (worst " + std::to_string(worst) + "/255)");
            }

            {   // The oracle can tell: a slightly different volume fails it.
                Scene other = base;
                other.opts.opacity_depth = 0.12f;
                auto fig = build(base);
                int inked = 0;
                check(bench.error(bench.draw(*fig), *fig, other, inked) > 0.03, "volume: a wrong opacity depth is caught");
            }

            // Appearance edits send no field; data does.
            auto fig = build(base);
            auto ax = fig->add_subplot3d(1, 1, 1); // the one build() made
            const auto before = bench.draw(*fig);
            const auto uploads = bench.data.volume_uploads();
            auto o = ax->volume_options(0);
            o.vmin = 0.2f;
            o.vmax = 0.7f;
            o.opacity = {{0.2, 0.1f}, {0.6, 0.4f}};
            o.norm = ColorNorm::two_slope(0.3f);
            ax->set_volume_options(0, o);
            check(render_differs(before, bench.draw(*fig)) && bench.data.volume_uploads() == uploads,
                  "volume: range, norm and curve edits upload no field");
            auto values = base.field.values;
            std::ranges::reverse(values);
            ax->set_volume_data(0, values);
            bench.draw(*fig);
            check(bench.data.volume_uploads() == uploads + 1, "volume: new values upload once");
            ax->set_volume_visible(0, false);
            check(same_render(bench.draw(*fig), bench.draw(*build(base, false))), "volume: hidden draws nothing");
        }

        void model() {
            const std::vector<double> x{0, 1}, y{5, 3, 2}, z{-1, 4}, v{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, kNaN};
            auto fig = Figure::create({.width = W, .height = H});
            auto ax = fig->add_subplot3d(1, 1, 1);
            const auto throws = [](auto&& f) {
                try { f(); } catch (const std::invalid_argument&) { return true; }
                return false;
            };
            const auto rejects = [&](VolumeOptions o) { return throws([&] { ax->volume(x, y, z, v, o); }); };
            const double inf = std::numeric_limits<double>::infinity();
            check(throws([&] { ax->volume(std::vector{0.0}, y, z, v); }) &&
                  throws([&] { ax->volume(std::vector{0.0, 0.0}, y, z, v); }) &&
                  throws([&] { ax->volume(std::vector{0.0, inf}, y, z, v); }) &&
                  throws([&] { ax->volume(x, std::vector<double>{0, 2, 1}, z, v); }) &&
                  throws([&] { ax->volume(x, y, z, x); }), "volume: a bad grid throws");
            check(rejects({.opacity = {{1, 0.1f}, {1, 0.2f}}}) && rejects({.opacity = {{2, 0.1f}, {1, 0.2f}}}) &&
                  rejects({.opacity = {{kNaN, 0.1f}}}) && rejects({.opacity = {{inf, 0.1f}}}) &&
                  rejects({.opacity = {{1, 1.1f}}}) && rejects({.opacity = {{1, -0.1f}}}) &&
                  rejects({.opacity = {{1, std::numeric_limits<float>::quiet_NaN()}}}) &&
                  rejects({.opacity_depth = 0}) && rejects({.opacity_depth = -1}) &&
                  rejects({.opacity_depth = std::numeric_limits<float>::infinity()}), "volume: bad options throw");
            check(ax->volume_count() == 0, "volume: a throw adds nothing");

            ax->volume(x, y, z, v, {.opacity = {{1, 0.5f}}, .colorbar = true, .name = "rho", .zorder = 2});
            const auto d = ax->volume_data(0);
            check(ax->volume_count() == 1 && d.x == x && d.y == y && d.z == z && d.values.size() == v.size() &&
                  std::equal(v.begin(), v.end() - 1, d.values.begin()) && std::isnan(d.values.back()),
                  "volume: data reads back");
            const auto o = ax->volume_options(0);
            check(o.name == "rho" && o.zorder == 2 && o.opacity == std::vector<VolumeOpacity>{{1, 0.5f}} &&
                  ax->volume_visible(0), "volume: options read back");
            check(throws([&] { ax->set_volume_data(0, x); }) &&
                  throws([&] { ax->set_volume_data(0, VolumeData{x, y, x, x}); }) &&
                  throws([&] { ax->set_volume_options(0, {.opacity_depth = 0}); }) &&
                  ax->volume_data(0).x == x && ax->volume_options(0).name == "rho", "volume: a failed setter changes nothing");

            const auto shot = [&] { return detail::FigureAccess::impl(*fig).build_figure_snapshot(); };
            const auto layout = compute_figure_layout(shot(), W, H);
            const auto& tf = layout.cells[0].box3d->proj.transform();
            check(tf.xmin <= 0 && tf.xmax >= 1 && tf.ymin <= 2 && tf.ymax >= 5 && tf.zmin <= -1 && tf.zmax >= 4,
                  "volume: limits hold the whole grid");
            check(layout.cells[0].colorbars.size() == 1, "volume: colorbar shown");
            const auto first = shot();
            const std::vector<double> next(v.size(), 3.0);
            ax->set_volume_data(0, next);
            const auto second = shot();
            check(first.axes[0].snap3d()->volumes[0].data_stamp != second.axes[0].snap3d()->volumes[0].data_stamp &&
                  first.axes[0].snap3d()->volumes[0].id == second.axes[0].snap3d()->volumes[0].id &&
                  first.axes[0].snap3d()->volumes[0].values[1] == 1.0,
                  "volume: new values take a new stamp, keep the id and leave old snapshots alone");
        }
    } // namespace

    void test_volume() {
        model();
        rendered();
    }
}
