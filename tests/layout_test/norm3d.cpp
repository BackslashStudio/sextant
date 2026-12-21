// ColorNorm on the 3D colormapped kinds (surface, surface_tri, scatter3d,
// line3d): the call's check over the resolved range, colours against the
// norm's own formula, values with no colour not drawn (GL, SVG) or hit, the
// colorbar, the per-pixel norm on meshes and paths, and SVG gradient stops
// through the norm. Part of sextant_layout_test; see layout_test.h.
#include "layout_test.h"
#include "renderer/line3d.h"
#include "renderer/scatter3d.h"
#include "colormaps.h"
#include "color_norm.h"
#include "hint.h"

namespace lt {
    using namespace sextant;

    namespace {
        using V = std::vector<double>;
        constexpr int W = 420, H = 360;

        template <class F>
        bool throws_invalid(F&& f) {
            try {
                f();
            } catch (const std::invalid_argument&) {
                return true;
            }
            return false;
        }

        // Looking down +x (y across the screen, z up), no furniture; x spans
        // `xlo`..`xhi` so a surface's heights can be its colour values.
        FigureSnapshot bare(double xlo = 0.0, double xhi = 1.0) {
            FigureSnapshot fs = make_snapshot3d(1, 1, 1);
            RenderSnapshot3D* s = fs.axes[0].snap3d();
            s->camera.projection = Projection::Orthographic;
            s->camera.azimuth = 0.0;
            s->camera.elevation = 0.0;
            s->box_style.pane_xy = s->box_style.pane_yz = s->box_style.pane_zx = false;
            s->grid_enabled = false;
            s->xticks_override = std::vector<Tick>{};
            s->yticks_override = std::vector<Tick>{};
            s->zticks_override = std::vector<Tick>{};
            s->xmin = xlo;
            s->xmax = xhi;
            s->ymin = s->zmin = 0.0;
            s->ymax = s->zmax = 1.0;
            s->xlim_auto = s->ylim_auto = s->zlim_auto = false;
            return fs;
        }

        struct Image {
            int w = 0, h = 0;
            std::vector<unsigned char> px;
            const unsigned char* at(float x, float y) const {
                const int xi = static_cast<int>(std::lround(x)), yi = static_cast<int>(std::lround(y));
                if (xi < 0 || yi < 0 || xi >= w || yi >= h) return nullptr;
                return px.data() + (static_cast<std::size_t>(yi) * w + xi) * 4;
            }
        };

        Image render(const FigureSnapshot& fs, const std::string& stem) {
            {
                GLContext ctx({.width = W, .height = H, .title = "layout_test", .visible = false});
                RenderDevice dev;
                DataRenderer data;
                export_figure_png(dev, data, fs, stem + ".png", W, H, 1);
            }
            export_figure_svg(fs, stem + ".svg", W, H, SvgExportOptions{}.vectorize());
            Image im;
            int comp = 0;
            unsigned char* p = stbi_load((stem + ".png").c_str(), &im.w, &im.h, &comp, 4);
            if (p) {
                im.px.assign(p, p + static_cast<std::size_t>(im.w) * im.h * 4);
                stbi_image_free(p);
            }
            return im;
        }

        Image load_png(const std::string& path) {
            Image im;
            int comp = 0;
            unsigned char* p = stbi_load(path.c_str(), &im.w, &im.h, &comp, 4);
            if (p) {
                im.px.assign(p, p + static_cast<std::size_t>(im.w) * im.h * 4);
                stbi_image_free(p);
            }
            return im;
        }

        // Two figures through one warm renderer (the second reuses whatever the
        // first cached), then the second through a cold one.
        std::array<Image, 3> render_warm(const FigureSnapshot& a, const FigureSnapshot& b, const std::string& stem) {
            {
                GLContext ctx({.width = W, .height = H, .title = "layout_test", .visible = false});
                RenderDevice dev;
                DataRenderer data;
                export_figure_png(dev, data, a, stem + "_a.png", W, H, 1);
                export_figure_png(dev, data, b, stem + "_b.png", W, H, 1);
            }
            {
                GLContext ctx({.width = W, .height = H, .title = "layout_test", .visible = false});
                RenderDevice dev;
                DataRenderer data;
                export_figure_png(dev, data, b, stem + "_cold.png", W, H, 1);
            }
            return {load_png(stem + "_a.png"), load_png(stem + "_b.png"), load_png(stem + "_cold.png")};
        }

        // A quad facing the eye (x = 0.5), its colour value `lo` on the left
        // edge and `hi` on the right, so the value depends on screen x only.
        SurfaceTriPlot facing_quad(double lo, double hi, const ColorNorm& n) {
            SurfaceTriPlot m;
            m.x = V{0.5, 0.5, 0.5, 0.5};
            m.y = V{0.1, 0.9, 0.9, 0.1};
            m.z = V{0.1, 0.1, 0.9, 0.9};
            m.tri = std::vector<std::uint32_t>{0, 1, 2, 0, 2, 3};
            m.colors = V{lo, hi, hi, lo};
            m.opts.shading = 0.0f;
            m.opts.norm = n;
            m.id = 9601;
            return m;
        }

        std::string read_file(const std::string& path) {
            std::ifstream f(path, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        }

        // The colormap entry the norm's own formula picks for `v` (the oracle),
        // written out here rather than through the library's norm_t(): log is
        // linear in ln v, two-slope maps vmin..centre..vmax onto 0..0.5..1, and
        // boundaries spread the bands evenly, band i of n at i / (n - 1). The
        // fits are the tests' own (every norm here fits its range).
        Color oracle(Colormap cmap, const ColorNorm& n, double vmin, double vmax, double v) {
            double t = (v - vmin) / (vmax - vmin);
            if (n.kind == ColorNorm::Kind::Log)
                t = (std::log(v) - std::log(vmin)) / (std::log(vmax) - std::log(vmin));
            else if (n.kind == ColorNorm::Kind::TwoSlope)
                t = v < n.center ? 0.5 * (v - vmin) / (n.center - vmin) : 0.5 + 0.5 * (v - n.center) / (vmax - n.center);
            else if (n.kind == ColorNorm::Kind::Boundaries) {
                const std::size_t bands = n.bounds.size() - 1;
                std::size_t i = 0;
                while (i + 1 < bands && v >= n.bounds[i + 1]) ++i;
                t = bands > 1 ? static_cast<double>(i) / static_cast<double>(bands - 1) : 0.5;
            }
            t = std::clamp(t, 0.0, 1.0);
            const int k = std::min(255, static_cast<int>(t * 255.0));
            const uint8_t* e = colormaps::get(cmap) + k * 4;
            return {e[0] / 255.0f, e[1] / 255.0f, e[2] / 255.0f, 1.0f};
        }

        bool same_rgb(const Color& a, const Color& b) {
            return std::abs(a.r - b.r) < 1e-6f && std::abs(a.g - b.g) < 1e-6f && std::abs(a.b - b.b) < 1e-6f;
        }

        // A pixel within `tol` (0..255) of `c` on every channel.
        bool px_is(const unsigned char* p, const Color& c, int tol) {
            if (!p) return false;
            const float ch[3] = {c.r, c.g, c.b};
            for (int k = 0; k < 3; ++k)
                if (std::abs(static_cast<int>(p[k]) - static_cast<int>(std::lround(ch[k] * 255.0f))) > tol) return false;
            return true;
        }
        // Nothing drawn: the figure's white or the axes' light grey, a neutral
        // no colormap entry here comes near.
        bool px_bg(const unsigned char* p) {
            return p && p[0] > 225 && p[0] == p[1] && p[1] == p[2];
        }

    } // namespace

    namespace svg_probe {
        int max_diff(const unsigned char* p, int r, int g, int b) {
            if (!p) return 999;
            return std::max({std::abs(p[0] - r), std::abs(p[1] - g), std::abs(p[2] - b)});
        }

        // Every <linearGradient> whose id starts with `prefix`: its axis and its
        // stops (offset, r, g, b).
        std::vector<Grad> gradients(const std::string& svg, const std::string& prefix) {
            std::vector<Grad> out;
            const std::string open = "<linearGradient id=\"" + prefix;
            for (std::size_t at = svg.find(open); at != std::string::npos; at = svg.find(open, at + 1)) {
                Grad g;
                const auto id = at + std::string_view("<linearGradient id=\"").size();
                g.id = svg.substr(id, svg.find('"', id) - id);
                const std::size_t end = svg.find("</linearGradient>", at);
                g.end = end;
                const std::string body = svg.substr(at, end - at);
                auto num = [&](const char* key) {
                    const std::size_t k = body.find(key);
                    return k == std::string::npos ? 0.0f : std::stof(body.substr(k + std::strlen(key)));
                };
                g.x1 = num(" x1=\"");
                g.y1 = num(" y1=\"");
                g.x2 = num(" x2=\"");
                g.y2 = num(" y2=\"");
                for (std::size_t s = body.find("<stop offset=\""); s != std::string::npos;
                     s = body.find("<stop offset=\"", s + 1)) {
                    float f = 0;
                    int r = 0, gg = 0, b = 0;
                    if (std::sscanf(body.c_str() + s, "<stop offset=\"%f\" stop-color=\"rgb(%d,%d,%d)", &f, &r, &gg,
                                    &b) == 4)
                        g.stops.push_back({f, static_cast<float>(r), static_cast<float>(gg), static_cast<float>(b)});
                }
                out.push_back(std::move(g));
            }
            return out;
        }
    } // namespace svg_probe
    using namespace svg_probe;

    // --- surface ---
    void test_surface3d_norm() {
        std::printf("\n[3D: surface under a ColorNorm]\n");
        try {
            auto fig = Figure::create();
            auto ax = fig->add_subplot3d(1, 1, 1);
            const V u{0.0, 1.0}, v{0.0, 1.0};
            const V neg{-1.0, -2.0, 0.0, -3.0}, pos{1.0, 2.0, 3.0, 4.0};
            check(throws_invalid([&] { ax->surface(PlaneOrientation::XY, u, v, neg, {.colormap = true, .norm = ColorNorm::log()}); }) &&
                      throws_invalid([&] {
                          ax->surface(PlaneOrientation::XY, u, v, pos, {.colormap = true, .norm = ColorNorm::two_slope(9.0f)});
                      }) &&
                      throws_invalid([&] {
                          ax->surface(PlaneOrientation::XY, u, v, pos, {.colormap = true, .norm = ColorNorm::boundaries({2.0, 1.0})});
                      }) &&
                      throws_invalid([&] {
                          ax->surface(PlaneOrientation::XY, u, v, pos,
                                      {.colormap = true, .vmin = -1.0f, .vmax = 4.0f, .norm = ColorNorm::log()});
                      }),
                  "call: a norm that doesn't fit the resolved range throws (log over no height above 0, a centre "
                  "outside, bad boundaries, log with vmin <= 0)");
            check(!throws_invalid([&] { ax->surface(PlaneOrientation::XY, u, v, neg, {.norm = ColorNorm::log()}); }) &&
                      !throws_invalid([&] {
                          ax->surface(PlaneOrientation::XY, u, v, V{-1.0, 1.0, 4.0, 2.0}, {.colormap = true, .norm = ColorNorm::log()});
                      }),
                  "call: no check without `colormap`; a log norm's own range starts at the smallest height above 0");
            SurfacePlot sp;
            sp.u = u;
            sp.v = v;
            sp.heights = V{-1.0, 1.0, 4.0, 2.0};
            sp.opts.colormap = true;
            sp.opts.norm = ColorNorm::log();
            double lo = 0, hi = 0;
            surface_value_range(sp, lo, hi);
            check(lo == 1.0 && hi == 4.0, "range: under log, the own range skips heights <= 0");
        } catch (const std::exception& e) {
            check(false, std::string("surface norm: unexpected exception: ") + e.what());
        }

        // Three cells side by side across the screen (orient YZ: u is y, v is
        // z, the height is x and is the colour), unshaded. Rows of equal
        // height, so cell k's value is the mean of rows k and k + 1.
        FigureSnapshot fs = bare(-5.0, 120.0);
        RenderSnapshot3D& s = *fs.axes[0].snap3d();
        SurfacePlot sp;
        sp.orient = PlaneOrientation::YZ;
        sp.u = V{0.1, 0.35, 0.65, 0.9};
        sp.v = V{0.15, 0.85};
        const double rows[4] = {-2.0, -2.0, 10.0, 100.0}; // cell means -2, 4, 55
        std::vector<double> h;
        for (const double r: rows) h.insert(h.end(), {r, r});
        sp.heights = h;
        sp.opts.colormap = true;
        sp.opts.shading = 0.0f;
        sp.opts.vmin = 1.0f;
        sp.opts.vmax = 100.0f;
        sp.opts.norm = ColorNorm::log();
        sp.opts.colorbar = true;
        sp.id = 9101;
        s.surfaces.push_back(sp);

        // Colours against the formula, the mask.
        {
            const ValueColoring vc = surface_coloring(sp);
            SurfaceCell c;
            const Transform3D tf;
            bool colours = true;
            const double mean[3] = {-2.0, 4.0, 55.0};
            for (std::size_t k = 0; k < 3; ++k) {
                surface_cell(sp, k, 0, tf, c);
                if (k == 0) {
                    colours = colours && surface_cell_masked(c, vc);
                    continue;
                }
                colours = colours && !surface_cell_masked(c, vc) && c.value == mean[k] &&
                          same_rgb(surface_cell_color(sp, c, vc), oracle(sp.opts.cmap, sp.opts.norm, 1.0, 100.0, mean[k]));
            }
            SurfacePlot ts = sp;
            ts.opts.norm = ColorNorm::two_slope(10.0f);
            const ValueColoring tc = surface_coloring(ts);
            surface_cell(ts, 1, 0, tf, c);
            const bool two = same_rgb(surface_cell_color(ts, c, tc), oracle(ts.opts.cmap, ts.opts.norm, 1.0, 100.0, 4.0));
            SurfacePlot bs = sp;
            bs.opts.norm = ColorNorm::boundaries({0.0, 5.0, 50.0});
            const ValueColoring bc = surface_coloring(bs);
            surface_cell(bs, 2, 0, tf, c);
            const bool bnd_out = surface_cell_masked(c, bc); // 55 is past the last boundary
            surface_cell(bs, 1, 0, tf, c);
            const bool bnd = !surface_cell_masked(c, bc) &&
                             same_rgb(surface_cell_color(bs, c, bc), oracle(bs.opts.cmap, bs.opts.norm, 1.0, 100.0, 4.0));
            check(colours && two && bnd && bnd_out,
                  "colour: each cell's mean through the log, two-slope and boundary norms, as the formula; a mean "
                  "with no colour (<= 0 under log, outside the boundaries) is masked");
        }

        const Image im = render(fs, "norm3d_surface");
        const FigureLayout lay = compute_figure_layout(fs, W, H);
        const Projector3D& proj = lay.cells[0].box3d->proj;
        auto centre = [&](int k) { return proj.project(0.0, (sp.u[k] + sp.u[k + 1]) * 0.5, 0.5); };
        const Px3 c0 = centre(0), c1 = centre(1), c2 = centre(2);
        check(px_bg(im.at(c0.x, c0.y)) && px_is(im.at(c1.x, c1.y), oracle(sp.opts.cmap, sp.opts.norm, 1, 100, 4.0), 1) &&
                  px_is(im.at(c2.x, c2.y), oracle(sp.opts.cmap, sp.opts.norm, 1, 100, 55.0), 1),
              "gl: a cell coloured through the log norm; the cell with no colour not drawn");

        const std::vector<Surface3DPolygon> plan = plan_surfaces3d(proj, s.surfaces);
        bool none_masked = true;
        for (const auto& p: plan) none_masked = none_masked && p.cell != 0;
        check(plan.size() == 4 && none_masked, "svg: the masked cell has no polygons (two triangles per drawn cell)");

        const auto hit0 = find_pick3d(s, proj, c0.x, c0.y, nullptr, 3.0f);
        const auto hit1 = find_pick3d(s, proj, c1.x, c1.y, nullptr, 3.0f);
        check(!hit0 && hit1, "pick: a masked cell is not hit, a drawn one is");

        RenderSnapshot3D b = s;
        b.surfaces[0].opts.norm = ColorNorm::boundaries({0.0, 5.0, 50.0, 200.0});
        const auto reqs = find_colorbar_requests(s);
        const auto br = find_colorbar_requests(b);
        check(reqs.size() == 1 && reqs[0].vmin == 1.0f && reqs[0].vmax == 100.0f && reqs[0].bounds.empty() &&
                  br.size() == 1 && br[0].bounds.size() == 4 && br[0].vmin == 0.0f && br[0].vmax == 200.0f,
              "colorbar: over the resolved range; stepped at the boundaries under a boundary norm");
    }

    // --- surface_tri ---
    void test_surface_tri_norm() {
        std::printf("\n[3D: surface_tri under a ColorNorm]\n");
        const V x{0.5, 0.5, 0.5, 0.5}, y{0.1, 0.9, 0.9, 0.1}, z{0.1, 0.1, 0.9, 0.9};
        const std::vector<std::uint32_t> tri{0, 1, 2, 0, 2, 3};
        try {
            auto fig = Figure::create();
            auto ax = fig->add_subplot3d(1, 1, 1);
            check(throws_invalid([&] {
                      ax->surface_tri(x, y, z, tri, V{-1.0, 0.0, -2.0, -3.0}, {.norm = ColorNorm::log()});
                  }) &&
                      throws_invalid([&] {
                          ax->surface_tri(x, y, z, tri, V{1.0, 2.0, 3.0, 4.0}, {.norm = ColorNorm::two_slope(0.0f)});
                      }) &&
                      !throws_invalid([&] { ax->surface_tri(x, y, z, tri, {.norm = ColorNorm::log()}); }),
                  "call: a norm that doesn't fit the colours' resolved range throws; none checked without colours");
        } catch (const std::exception& e) {
            check(false, std::string("surface_tri norm: unexpected exception: ") + e.what());
        }

        // A quad facing the eye, the value 1 on the left edge and 100 on the
        // right (so it depends only on screen x), under log over 1..100.
        FigureSnapshot fs = bare();
        RenderSnapshot3D& s = *fs.axes[0].snap3d();
        SurfaceTriPlot m;
        m.x = x;
        m.y = y;
        m.z = z;
        m.tri = tri;
        m.colors = V{1.0, 100.0, 100.0, 1.0};
        m.opts.shading = 0.0f;
        m.opts.norm = ColorNorm::log();
        m.id = 9201;
        s.surface_tri.push_back(m);

        {
            const ValueColoring vc = surface_tri_coloring(m);
            bool ok = vc.kind == ColorNorm::Kind::Log && vc.vmin == 1.0 && vc.vmax == 100.0;
            for (std::size_t i = 0; i < 4; ++i)
                ok = ok && same_rgb(surface_tri_vertex_color(m, i, vc), oracle(m.opts.cmap, m.opts.norm, 1, 100, m.colors[i]));
            check(ok, "colour: each vertex through the norm, as the formula");
        }

        const Image im = render(fs, "norm3d_mesh");
        const FigureLayout lay = compute_figure_layout(fs, W, H);
        const Projector3D& proj = lay.cells[0].box3d->proj;
        // Where the value is 10: a tenth... 1 + 99 f = 10.
        const double f10 = 9.0 / 99.0;
        const Px3 p10 = proj.project(0.5, 0.1 + 0.8 * f10, 0.5);
        const Color want = oracle(m.opts.cmap, m.opts.norm, 1, 100, 10.0);
        const Color linear = oracle(m.opts.cmap, ColorNorm{}, 1, 100, 10.0);
        const unsigned char* got = im.at(p10.x, p10.y);
        std::printf("  gl: value 10 drew (%d,%d,%d), log wants (%.0f,%.0f,%.0f)\n", got ? got[0] : -1, got ? got[1] : -1,
                    got ? got[2] : -1, want.r * 255, want.g * 255, want.b * 255);
        check(px_is(got, want, 6) && !px_is(got, linear, 20),
              "gl: the norm per pixel on the interpolated value (log 10 is mid-map, not near the start)");

        // SVG: each stop matches the raster where it lands.
        {
            const std::vector<Grad> gs = gradients(read_file("norm3d_mesh.svg"), "meshGrad");
            int worst = 0, tested = 0;
            bool counts = !gs.empty();
            for (const Grad& g: gs) {
                counts = counts && g.stops.size() == 33;
                for (const auto& st: g.stops) {
                    if (st[0] < 0.03f || st[0] > 0.97f) continue; // the quad's edges
                    const float sx = g.x1 + (g.x2 - g.x1) * st[0];
                    const Px3 mid = proj.project(0.5, 0.5, 0.5);
                    // The value is constant up the screen; sample at mid height.
                    worst = std::max(worst, max_diff(im.at(sx, mid.y), static_cast<int>(st[1]), static_cast<int>(st[2]),
                                                     static_cast<int>(st[3])));
                    ++tested;
                }
            }
            std::printf("  svg: %zu gradients, %d stops tested, worst %d/255 from the raster\n", gs.size(), tested, worst);
            check(counts && tested > 20 && worst <= 6,
                  "svg: under log the gradient has 33 stops through the norm, each matching the raster where it lands");
        }

        // A face with a vertex the norm gives no colour is not drawn or hit.
        {
            RenderSnapshot3D t = s;
            t.surface_tri[0].colors = V{1.0, 100.0, 100.0, -1.0}; // face 1 (0, 2, 3) masked
            const std::vector<SurfaceTriPolygon> plan = plan_surface_tri3d(proj, t.surface_tri);
            const ValueColoring vc = surface_tri_coloring(t.surface_tri[0]);
            SurfaceTriFace f0, f1;
            const Transform3D tf;
            surface_tri_face(t.surface_tri[0], 0, tf, f0);
            surface_tri_face(t.surface_tri[0], 1, tf, f1);
            // Face 1's centroid (y, z) = (0.633, 0.633)... below the diagonal is face 0.
            const Px3 in1 = proj.project(0.5, 0.3, 0.7), in0 = proj.project(0.5, 0.7, 0.3);
            const auto hit1 = find_pick3d(t, proj, in1.x, in1.y, nullptr, 3.0f);
            const auto hit0 = find_pick3d(t, proj, in0.x, in0.y, nullptr, 3.0f);
            check(plan.size() == 1 && !surface_tri_face_masked(t.surface_tri[0], f0, vc) &&
                      surface_tri_face_masked(t.surface_tri[0], f1, vc) && !hit1 && hit0,
                  "mask: a face with a vertex <= 0 under log is not planned or hit; its neighbour is");
            FigureSnapshot ft = fs;
            *ft.axes[0].snap3d() = t;
            const Image mi = render(ft, "norm3d_mesh_masked");
            check(px_bg(mi.at(in1.x, in1.y)) && !px_bg(mi.at(in0.x, in0.y)), "gl: the masked face is not drawn");
        }

        RenderSnapshot3D b = s;
        b.surface_tri[0].opts.colorbar = true;
        b.surface_tri[0].opts.norm = ColorNorm::boundaries({1.0, 10.0, 100.0});
        const auto br = find_colorbar_requests(b);
        check(br.size() == 1 && br[0].bounds.size() == 3, "colorbar: stepped under a boundary norm");
    }

    // --- scatter3d ---
    void test_scatter3d_norm() {
        std::printf("\n[3D: scatter3d under a ColorNorm]\n");
        const V x{0.5, 0.5, 0.5}, y{0.2, 0.5, 0.8}, z{0.5, 0.5, 0.5};
        try {
            auto fig = Figure::create();
            auto ax = fig->add_subplot3d(1, 1, 1);
            check(throws_invalid([&] { ax->scatter3d(x, y, z, V{0.0, -1.0, -2.0}, {.norm = ColorNorm::log()}); }) &&
                      throws_invalid([&] {
                          ax->scatter3d(x, y, z, V{1.0, 2.0, 3.0}, {.norm = ColorNorm::boundaries({1.0})});
                      }) &&
                      !throws_invalid([&] { ax->scatter3d(x, y, z, {.norm = ColorNorm::log()}); }),
                  "call: a norm that doesn't fit the colours' resolved range throws; none checked without colours");
        } catch (const std::exception& e) {
            check(false, std::string("scatter3d norm: unexpected exception: ") + e.what());
        }

        FigureSnapshot fs = bare();
        RenderSnapshot3D& s = *fs.axes[0].snap3d();
        Scatter3DPlot p;
        p.x = x;
        p.y = y;
        p.z = z;
        p.colors = V{1.0, 7.0, 20.0}; // 20 is outside the boundaries
        p.opts.size = 24.0f;
        p.opts.depthshade = 0.0f;
        p.opts.norm = ColorNorm::boundaries({0.0, 5.0, 10.0});
        p.id = 9301;
        s.scatter3d.push_back(p);

        const ValueColoring vc = scatter3d_coloring(p);
        check(vc.kind == ColorNorm::Kind::Boundaries && !scatter3d_masked(p, vc, 0) && !scatter3d_masked(p, vc, 1) &&
                  scatter3d_masked(p, vc, 2) &&
                  same_rgb(scatter3d_point_color(p, 0, vc), oracle(p.opts.cmap, p.opts.norm, 1, 20, 1.0)) &&
                  same_rgb(scatter3d_point_color(p, 1, vc), oracle(p.opts.cmap, p.opts.norm, 1, 20, 7.0)),
              "colour: each point's band, as the formula; one outside the boundaries masked");
        {
            // A scatter3d's z is a coordinate, not its colour: nothing masks by it.
            Scatter3DPlot zp = p;
            zp.colors = V{};
            zp.z = V{-1.0, -1.0, -1.0};
            zp.opts.norm = ColorNorm::log();
            check(!marker_hidden(zp, 0), "mask: not by z (a coordinate) under the series' norm");
        }

        const Image im = render(fs, "norm3d_scatter");
        const FigureLayout lay = compute_figure_layout(fs, W, H);
        const Projector3D& proj = lay.cells[0].box3d->proj;
        const Px3 q0 = proj.project(0.5, 0.2, 0.5), q1 = proj.project(0.5, 0.5, 0.5), q2 = proj.project(0.5, 0.8, 0.5);
        check(px_is(im.at(q0.x, q0.y), oracle(p.opts.cmap, p.opts.norm, 1, 20, 1.0), 1) &&
                  px_is(im.at(q1.x, q1.y), oracle(p.opts.cmap, p.opts.norm, 1, 20, 7.0), 1) && px_bg(im.at(q2.x, q2.y)),
              "gl: points coloured by band; the one outside the boundaries not drawn");
        const auto plan = plan_scatter3d(proj, s.scatter3d);
        check(plan.size() == 2, "svg: the masked point has no marker");
        const auto hit2 = find_pick3d(s, proj, q2.x, q2.y, nullptr, 3.0f);
        const auto hit1 = find_pick3d(s, proj, q1.x, q1.y, nullptr, 3.0f);
        check(!hit2 && hit1 && hit1->element == 1, "pick: the masked point is not hit");

        s.scatter3d[0].opts.colorbar = true;
        const auto reqs = find_colorbar_requests(s);
        check(reqs.size() == 1 && reqs[0].bounds == std::vector<double>({0.0, 5.0, 10.0}),
              "colorbar: stepped at the boundaries");
    }

    // --- line3d ---
    void test_line3d_norm() {
        std::printf("\n[3D: line3d under a ColorNorm]\n");
        const V x{0.5, 0.5, 0.5}, y{0.1, 0.5, 0.9}, z{0.5, 0.5, 0.5};
        try {
            auto fig = Figure::create();
            auto ax = fig->add_subplot3d(1, 1, 1);
            check(throws_invalid([&] { ax->line3d(x, y, z, V{-1.0, 0.0, -2.0}, {.norm = ColorNorm::log()}); }) &&
                      !throws_invalid([&] { ax->line3d(x, y, z, {.norm = ColorNorm::log()}); }),
                  "call: a norm that doesn't fit the colours' resolved range throws; none checked without colours");
        } catch (const std::exception& e) {
            check(false, std::string("line3d norm: unexpected exception: ") + e.what());
        }

        // Left segment 1 -> 100 under log; right segment ends at -1 (masked).
        FigureSnapshot fs = bare();
        RenderSnapshot3D& s = *fs.axes[0].snap3d();
        Line3DPlot l;
        l.x = x;
        l.y = y;
        l.z = z;
        l.colors = V{1.0, 100.0, -1.0};
        l.opts.linewidth = 12.0f;
        l.opts.depthshade = 0.0f;
        l.opts.norm = ColorNorm::log();
        l.id = 9401;
        s.lines3d.push_back(l);

        const ValueColoring vc = line3d_coloring(l);
        check(vc.vmin == 1.0 && vc.vmax == 100.0 && !line3d_segment_masked(l, vc, 0) && line3d_segment_masked(l, vc, 1) &&
                  same_rgb(line3d_point_color(l, 1, vc), oracle(l.opts.cmap, l.opts.norm, 1, 100, 100.0)),
              "colour: ends through the norm; a segment with an end <= 0 under log masked");

        const Image im = render(fs, "norm3d_line");
        const FigureLayout lay = compute_figure_layout(fs, W, H);
        const Projector3D& proj = lay.cells[0].box3d->proj;
        const double f10 = 9.0 / 99.0;
        const Px3 p10 = proj.project(0.5, 0.1 + 0.4 * f10, 0.5), pr = proj.project(0.5, 0.7, 0.5);
        const Color want = oracle(l.opts.cmap, l.opts.norm, 1, 100, 10.0);
        const unsigned char* got = im.at(p10.x, p10.y);
        std::printf("  gl: value 10 drew (%d,%d,%d), log wants (%.0f,%.0f,%.0f)\n", got ? got[0] : -1, got ? got[1] : -1,
                    got ? got[2] : -1, want.r * 255, want.g * 255, want.b * 255);
        check(px_is(got, want, 6) && px_bg(im.at(pr.x, pr.y)),
              "gl: the norm per pixel along the segment; the masked segment not drawn");

        const auto plan = plan_lines3d(proj, s.lines3d);
        check(plan.size() == 1 && plan[0].index == 0, "svg: the masked segment is not planned");
        {
            const std::vector<Grad> gs = gradients(read_file("norm3d_line.svg"), "lineGrad");
            int worst = 0, tested = 0;
            for (const Grad& g: gs)
                for (const auto& st: g.stops) {
                    if (st[0] < 0.05f || st[0] > 0.95f) continue; // round caps
                    const float sx = g.x1 + (g.x2 - g.x1) * st[0], sy = g.y1 + (g.y2 - g.y1) * st[0];
                    worst = std::max(worst, max_diff(im.at(sx, sy), static_cast<int>(st[1]), static_cast<int>(st[2]),
                                                     static_cast<int>(st[3])));
                    ++tested;
                }
            std::printf("  svg: %zu gradients, %d stops tested, worst %d/255 from the raster\n", gs.size(), tested, worst);
            check(gs.size() == 1 && gs[0].stops.size() == 33 && worst <= 6,
                  "svg: the segment's gradient through the norm, matching the raster");
        }
        const Px3 v2 = proj.project(0.5, 0.9, 0.5), v1 = proj.project(0.5, 0.5, 0.5);
        check(!find_pick3d(s, proj, v2.x, v2.y, nullptr, 3.0f) && find_pick3d(s, proj, v1.x, v1.y, nullptr, 3.0f),
              "pick: a vertex with no colour is not hit");
    }

    // --- SVG: boundary steps ---
    void test_scene3d_svg_norm() {
        std::printf("\n[3D SVG: gradients under a boundary norm]\n");
        FigureSnapshot fs = bare();
        RenderSnapshot3D& s = *fs.axes[0].snap3d();
        SurfaceTriPlot m;
        m.x = V{0.5, 0.5, 0.5, 0.5};
        m.y = V{0.1, 0.9, 0.9, 0.1};
        m.z = V{0.1, 0.1, 0.5, 0.5};
        m.tri = std::vector<std::uint32_t>{0, 1, 2, 0, 2, 3};
        m.colors = V{0.0, 9.0, 9.0, 0.0};
        m.opts.shading = 0.0f;
        m.opts.norm = ColorNorm::boundaries({0.0, 3.0, 6.0, 9.0});
        s.surface_tri.push_back(m);
        Line3DPlot l;
        l.x = V{0.5, 0.5};
        l.y = V{0.1, 0.9};
        l.z = V{0.8, 0.8};
        l.colors = V{0.0, 9.0};
        l.opts.linewidth = 8.0f;
        l.opts.depthshade = 0.0f;
        l.opts.norm = ColorNorm::boundaries({0.0, 3.0, 6.0, 9.0});
        s.lines3d.push_back(l);
        render(fs, "norm3d_bands");
        const std::string svg = read_file("norm3d_bands.svg");
        // Three bands: six stops, in pairs at the crossings (1/3, 2/3).
        auto stepped = [](const Grad& g) {
            if (g.stops.size() != 6) return false;
            for (int k = 0; k < 6; k += 2)
                if (g.stops[k][1] != g.stops[k + 1][1] || g.stops[k][2] != g.stops[k + 1][2]) return false;
            return std::abs(g.stops[1][0] - g.stops[2][0]) < 1e-4f && std::abs(g.stops[3][0] - g.stops[4][0]) < 1e-4f;
        };
        const std::vector<Grad> mg = gradients(svg, "meshGrad"), lg = gradients(svg, "lineGrad");
        bool ok = !mg.empty() && lg.size() == 1;
        for (const Grad& g: mg) ok = ok && stepped(g);
        ok = ok && stepped(lg[0]) && std::abs(lg[0].stops[1][0] - 1.0f / 3.0f) < 1e-3f;
        check(ok, "svg: under a boundary norm each band is flat, with a hard step where the value crosses a boundary");
    }
    // --- paths the first tests leave out (review) ---
    void test_norm3d_paths() {
        std::printf("\n[3D: norm paths -- two-slope GL, warm cache, peel, wide log SVG, picks, setters]\n");
        const FigureSnapshot base = bare();
        const FigureLayout lay = compute_figure_layout(base, W, H);
        const Projector3D& proj = lay.cells[0].box3d->proj;
        // Screen point where the quad's value is `lo + f (hi - lo)`.
        auto at_f = [&](double f) { return proj.project(0.5, 0.1 + 0.8 * f, 0.5); };

        // Two-slope in the shader: 0..2..10, value 1 is a quarter up the map
        // (linear would put it at a tenth).
        {
            FigureSnapshot fs = bare();
            fs.axes[0].snap3d()->surface_tri.push_back(facing_quad(0.0, 10.0, ColorNorm::two_slope(2.0f)));
            const Image im = render(fs, "norm3d_twoslope");
            const ColorNorm n = ColorNorm::two_slope(2.0f);
            const Px3 p1 = at_f(0.1), p6 = at_f(0.6);
            check(px_is(im.at(p1.x, p1.y), oracle(Colormap::Viridis, n, 0, 10, 1.0), 6) &&
                      !px_is(im.at(p1.x, p1.y), oracle(Colormap::Viridis, ColorNorm{}, 0, 10, 1.0), 20) &&
                      px_is(im.at(p6.x, p6.y), oracle(Colormap::Viridis, n, 0, 10, 6.0), 6),
                  "gl: the two-slope branch per pixel on a mesh (value 1 a quarter up the map, 6 at three quarters)");
        }

        // Only the norm changes between two frames of one renderer: the second
        // must match a cold render (the cache keys on the norm).
        {
            FigureSnapshot a = bare(), b = bare();
            a.axes[0].snap3d()->surface_tri.push_back(facing_quad(1.0, 100.0, ColorNorm{}));
            b.axes[0].snap3d()->surface_tri.push_back(facing_quad(1.0, 100.0, ColorNorm::log()));
            Line3DPlot l;
            l.x = V{0.5, 0.5};
            l.y = V{0.1, 0.9};
            l.z = V{0.95, 0.95};
            l.colors = V{1.0, 100.0};
            l.opts.linewidth = 8.0f;
            l.opts.depthshade = 0.0f;
            l.id = 9602;
            a.axes[0].snap3d()->lines3d.push_back(l);
            l.opts.norm = ColorNorm::log();
            b.axes[0].snap3d()->lines3d.push_back(l);
            const auto ims = render_warm(a, b, "norm3d_warm");
            const Px3 m10 = at_f(9.0 / 99.0), l10 = proj.project(0.5, 0.1 + 0.8 * 9.0 / 99.0, 0.95);
            const Color want = oracle(Colormap::Viridis, ColorNorm::log(), 1, 100, 10.0);
            check(px_is(ims[1].at(m10.x, m10.y), want, 6) && px_is(ims[1].at(l10.x, l10.y), want, 6) &&
                      !px_is(ims[0].at(m10.x, m10.y), want, 20) && ims[1].px == ims[2].px,
                  "gl: a norm edit alone on a warm renderer re-colours mesh and path, as a cold render");
        }

        // Translucent (the depth-peeled programs) under a boundary norm: the
        // band colour blended over what lies behind.
        {
            FigureSnapshot fs = bare();
            SurfaceTriPlot m = facing_quad(0.0, 9.0, ColorNorm::boundaries({0.0, 3.0, 6.0, 9.0}));
            m.opts.alpha = 0.5f;
            fs.axes[0].snap3d()->surface_tri.push_back(m);
            const Image im = render(fs, "norm3d_peel");
            const Px3 bg = proj.project(0.5, 0.05, 0.5);
            const unsigned char* b = im.at(bg.x, bg.y);
            bool ok = b != nullptr;
            int worst = 0;
            for (const double f: {1.0 / 6.0, 0.5, 5.0 / 6.0}) {
                const Color c = oracle(Colormap::Viridis, m.opts.norm, 0, 9, 9.0 * f);
                const Px3 q = at_f(f);
                const unsigned char* p = im.at(q.x, q.y);
                if (!p || !b) { ok = false; break; }
                worst = std::max(worst, max_diff(p, static_cast<int>(std::lround(0.5 * c.r * 255 + 0.5 * b[0])),
                                                 static_cast<int>(std::lround(0.5 * c.g * 255 + 0.5 * b[1])),
                                                 static_cast<int>(std::lround(0.5 * c.b * 255 + 0.5 * b[2]))));
            }
            std::printf("  peel: worst %d/255 from the blended band colour\n", worst);
            check(ok && worst <= 4, "gl: a translucent mesh under a boundary norm blends each band's colour");
        }

        // A wide log ramp in SVG: 1..1e6 puts most of the map near the left
        // edge; between any two stops the raster stays near their blend.
        {
            FigureSnapshot fs = bare();
            fs.axes[0].snap3d()->surface_tri.push_back(facing_quad(1.0, 1e6, ColorNorm::log()));
            const Image im = render(fs, "norm3d_widelog");
            const std::vector<Grad> gs = gradients(read_file("norm3d_widelog.svg"), "meshGrad");
            const Px3 mid = proj.project(0.5, 0.5, 0.5);
            int worst = 0, tested = 0;
            std::size_t stops = 0;
            for (const Grad& g: gs) {
                stops = std::max(stops, g.stops.size());
                for (std::size_t k = 0; k + 1 < g.stops.size(); ++k) {
                    const auto& s0 = g.stops[k];
                    const auto& s1 = g.stops[k + 1];
                    const float f = 0.5f * (s0[0] + s1[0]);
                    const float sx = g.x1 + (g.x2 - g.x1) * f;
                    if (f < 0.01f || f > 0.99f || std::abs(sx - std::lround(sx)) > 0.25f) continue;
                    worst = std::max(worst, max_diff(im.at(sx, mid.y), static_cast<int>(0.5f * (s0[1] + s1[1])),
                                                     static_cast<int>(0.5f * (s0[2] + s1[2])),
                                                     static_cast<int>(0.5f * (s0[3] + s1[3]))));
                    ++tested;
                }
            }
            std::printf("  svg wide log: %zu stops, %d midpoints tested, worst %d/255\n", stops, tested, worst);
            check(stops >= 33 && tested > 5 && worst <= 10,
                  "svg: a wide log ramp's stops follow the map, so the raster between stops matches their blend");
        }

        // A path whose only segment is masked is not hit at its coloured end.
        {
            FigureSnapshot fs = bare();
            RenderSnapshot3D& s = *fs.axes[0].snap3d();
            Line3DPlot l;
            l.x = V{0.5, 0.5};
            l.y = V{0.2, 0.8};
            l.z = V{0.5, 0.5};
            l.colors = V{1.0, -1.0};
            l.opts.linewidth = 6.0f;
            l.opts.norm = ColorNorm::log();
            l.id = 9603;
            s.lines3d.push_back(l);
            const Px3 v0 = proj.project(0.5, 0.2, 0.5);
            const bool masked = !find_pick3d(s, proj, v0.x, v0.y, nullptr, 3.0f);
            s.lines3d[0].opts.norm = ColorNorm{};
            const bool linear = find_pick3d(s, proj, v0.x, v0.y, nullptr, 3.0f).has_value();
            check(masked && linear, "pick: a vertex whose every segment the norm masks is not hit (linear: it is)");
        }

        // The options setters check the norm as the plotting calls do.
        try {
            auto fig = Figure::create();
            auto ax = fig->add_subplot3d(1, 1, 1);
            const V x{0.5, 0.5, 0.5}, y{0.2, 0.5, 0.8}, z{0.5, 0.5, 0.5}, c{1.0, 2.0, 4.0};
            const std::vector<std::uint32_t> tri{0, 1, 2};
            ax->surface_tri(x, y, z, tri, c).scatter3d(x, y, z, c).line3d(x, y, z, c);
            ax->surface(PlaneOrientation::XY, V{0.0, 1.0}, V{0.0, 1.0}, V{1.0, 2.0, 3.0, 4.0}, {.colormap = true});
            auto mo = ax->surface_tri_options(0);
            mo.norm = ColorNorm::two_slope(9.0f);
            auto so = ax->scatter3d_options(0);
            so.norm = ColorNorm::boundaries({3.0, 1.0});
            auto lo = ax->line3d_options(0);
            lo.norm = ColorNorm::log();
            lo.vmin = -1.0f;
            lo.vmax = 4.0f;
            auto uo = ax->surface_options(0);
            uo.norm = ColorNorm::two_slope(0.0f);
            const bool thrown = throws_invalid([&] { ax->set_surface_tri_options(0, mo); }) &&
                                throws_invalid([&] { ax->set_scatter3d_options(0, so); }) &&
                                throws_invalid([&] { ax->set_line3d_options(0, lo); }) &&
                                throws_invalid([&] { ax->set_surface_options(0, uo); });
            mo.norm = ColorNorm::log();
            ax->set_surface_tri_options(0, mo);
            check(thrown && ax->surface_tri_options(0).norm.kind == ColorNorm::Kind::Log &&
                      ax->scatter3d_options(0).norm.kind == ColorNorm::Kind::Linear,
                  "setters: a norm that doesn't fit the resolved range throws and leaves the options; a fitting one applies");
        } catch (const std::exception& e) {
            check(false, std::string("norm setters: unexpected exception: ") + e.what());
        }
    }
} // namespace lt
