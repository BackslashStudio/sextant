// A fully transparent object must not take a peel layer. Two wavy sheets
// stacked in z, seen at a grazing angle: the front one at alpha 0 crosses the
// view ray many times. Every visible layer has the same colour, so the expected
// pixel depends only on how many visible layers the ray crosses: a ray cast
// counts them, the PNG says how many were composited. Part of
// sextant_layout_test; see layout_test.h.
#include "layout_test.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace lt {
    void test_peel_transparent_layers() {
        std::printf("\n[3D: a transparent object takes no peel layer]\n");
        using namespace sextant;

        constexpr int W = 360, H = 300, N = 161;
        constexpr float kAlpha = 0.3f;
        constexpr double kPi = 3.14159265358979;

        auto scene = [&](float back_alpha) {
            FigureSnapshot fs = make_snapshot3d(1, 1, 1);
            RenderSnapshot3D* s = fs.axes[0].snap3d();
            s->camera.projection = Projection::Orthographic;
            s->camera.azimuth = -90.0; // looking along +y, across the waves
            s->camera.elevation = 6.0;
            s->box_style.pane_xy = s->box_style.pane_yz = s->box_style.pane_zx = false;
            s->grid_enabled = false;
            s->xticks_override = std::vector<Tick>{};
            s->yticks_override = std::vector<Tick>{};
            s->zticks_override = std::vector<Tick>{};
            s->xmin = 0; s->xmax = 1; s->xlim_auto = false;
            s->ymin = 0; s->ymax = 1; s->ylim_auto = false;
            s->zmin = -1; s->zmax = 1; s->zlim_auto = false;

            std::vector<double> g(N), h(static_cast<std::size_t>(N) * N);
            for (int i = 0; i < N; ++i) g[i] = static_cast<double>(i) / (N - 1);
            for (int i = 0; i < N; ++i)
                for (int j = 0; j < N; ++j)
                    h[static_cast<std::size_t>(i) * N + j] = 0.15 * std::sin(2.0 * kPi * 4.0 * g[j]);

            SurfacePlot sp;
            sp.u = g;
            sp.v = g;
            sp.opts.color = Color{1.0f, 0.0f, 0.0f, 1.0f};
            sp.opts.shading = 0.0f; // the expected pixel is the colour itself
            sp.heights = h;
            sp.opts.alpha = back_alpha;
            s->surfaces.push_back(sp); // back (lower) sheet
            for (double& v: h) v += 0.05;
            sp.heights = h;
            sp.opts.alpha = 0.0f;
            s->surfaces.push_back(sp); // front (upper) sheet, invisible
            return fs;
        };

        struct Img {
            unsigned char* px = nullptr;
            int w = 0, h = 0;
            ~Img() { if (px) stbi_image_free(px); }
            const unsigned char* at(int x, int y) const { return px + (y * w + x) * 4; }
        };
        auto render = [&](const FigureSnapshot& fs, const std::string& stem, Img& im) {
            {
                GLContext ctx({.width = W, .height = H, .title = "layout_test", .visible = false});
                RenderDevice dev;
                DataRenderer data_r;
                export_figure_png(dev, data_r, fs, stem + ".png", W, H, 1); // default peel layers
            }
            int comp = 0;
            im.px = stbi_load((stem + ".png").c_str(), &im.w, &im.h, &comp, 4);
            return im.px != nullptr && im.w == W && im.h == H;
        };

        const FigureSnapshot lit = scene(kAlpha);
        Img bg, im;
        const bool rendered = render(scene(0.0f), "peel_transparent_bg", bg) && render(lit, "peel_transparent", im);
        check(rendered, "transparent layers: both renders decode at the requested size");
        if (!rendered) return;

        // Ray-cast crossings per sheet; pixels whose count changes within the
        // pixel (silhouettes, fold lines) are skipped.
        const FigureLayout lay = compute_figure_layout(lit, W, H);
        const Projector3D& proj = lay.cells[0].box3d->proj;
        const Transform3D& tf = proj.transform();
        std::array<std::vector<std::array<Vec3, 3>>, 2> tris;
        for (int k = 0; k < 2; ++k) {
            const SurfacePlot& sp = lit.axes[0].snap3d()->surfaces[k];
            for (std::size_t i = 0; i + 1 < N; ++i)
                for (std::size_t j = 0; j + 1 < N; ++j) {
                    SurfaceCell c;
                    surface_cell(sp, i, j, tf, c);
                    Vec3 b[4];
                    for (int q = 0; q < 4; ++q) b[q] = tf.to_box(c.p[q].x, c.p[q].y, c.p[q].z);
                    tris[k].push_back({b[0], b[1], b[2]});
                    tris[k].push_back({b[0], b[2], b[3]});
                }
        }
        // Every query lies inside pixel (floor(x), floor(y)), so each pixel lists
        // the triangles whose projected bounds, padded by a pixel, cover it.
        // Testing all 51,200 per query took over 30 minutes in Debug.
        std::array<std::vector<std::vector<int>>, 2> bins;
        for (int k = 0; k < 2; ++k) {
            bins[k].assign(static_cast<std::size_t>(W) * H, {});
            for (std::size_t n = 0; n < tris[k].size(); ++n) {
                float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f;
                for (const Vec3& v: tris[k][n]) {
                    const Px3 q = proj.project_box(v);
                    x0 = std::min(x0, q.x); x1 = std::max(x1, q.x);
                    y0 = std::min(y0, q.y); y1 = std::max(y1, q.y);
                }
                const int ix0 = std::max(0, static_cast<int>(std::floor(x0)) - 1);
                const int ix1 = std::min(W - 1, static_cast<int>(std::floor(x1)) + 1);
                const int iy0 = std::max(0, static_cast<int>(std::floor(y0)) - 1);
                const int iy1 = std::min(H - 1, static_cast<int>(std::floor(y1)) + 1);
                for (int y = iy0; y <= iy1; ++y)
                    for (int x = ix0; x <= ix1; ++x)
                        bins[k][static_cast<std::size_t>(y) * W + x].push_back(static_cast<int>(n));
            }
        }
        auto crossings_all = [&](int k, float x, float y) {
            const Projector3D::Ray3 r = proj.ray_from_pixel(x, y);
            int hits = 0;
            for (const auto& t: tris[k])
                if (tri_ray_t(r, t[0], t[1], t[2]) != kTriRayMiss) ++hits;
            return hits;
        };
        auto crossings = [&](int k, float x, float y) {
            const Projector3D::Ray3 r = proj.ray_from_pixel(x, y);
            const int px = std::clamp(static_cast<int>(std::floor(x)), 0, W - 1);
            const int py = std::clamp(static_cast<int>(std::floor(y)), 0, H - 1);
            int hits = 0;
            for (const int n: bins[k][static_cast<std::size_t>(py) * W + px]) {
                const auto& t = tris[k][static_cast<std::size_t>(n)];
                if (tri_ray_t(r, t[0], t[1], t[2]) != kTriRayMiss) ++hits;
            }
            return hits;
        };
        // The bins against the exhaustive count on a spread of pixels.
        int sampled = 0, bin_misses = 0;
        for (int p = 0; p < W * H; p += 397) {
            const float cx = (p % W) + 0.5f, cy = (p / W) + 0.5f;
            for (int k = 0; k < 2; ++k) {
                ++sampled;
                if (crossings(k, cx, cy) != crossings_all(k, cx, cy)) ++bin_misses;
            }
        }
        check(sampled > 400 && bin_misses == 0,
              "transparent layers: binned ray counts match the exhaustive count on sampled pixels");
        auto stable = [&](int k, float cx, float cy, int c0) {
            return crossings(k, cx - 0.45f, cy) == c0 && crossings(k, cx + 0.45f, cy) == c0 &&
                   crossings(k, cx, cy - 0.45f) == c0 && crossings(k, cx, cy + 0.45f) == c0;
        };

        int pixels = 0, wrong = 0, exhausting = 0;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const float cx = x + 0.5f, cy = y + 0.5f;
                const int back = crossings(0, cx, cy);
                // Within the default 8 layers on its own, so any loss is the
                // invisible sheet taking layers.
                if (back == 0 || back > 8 || !stable(0, cx, cy, back)) continue;
                const double g0 = bg.at(x, y)[1];
                if (g0 < 1.0) continue;
                ++pixels;
                // With the invisible sheet's crossings it exceeds them: what the
                // check is sensitive to.
                if (back + crossings(1, cx, cy) > 8) ++exhausting;
                // Green channel: background * (1 - a)^n (the layer colour has none).
                const double t = std::max(im.at(x, y)[1] / g0, 1e-6);
                const double got = std::log(t) / std::log(1.0 - kAlpha);
                if (std::fabs(got - back) > 0.5) ++wrong;
            }
        std::printf("  %d pixels, %d where both sheets cross more than 8 times, %d wrong\n",
                    pixels, exhausting, wrong);
        check(pixels > 1000 && exhausting > 500,
              "transparent layers: the scene has pixels the invisible sheet would push past 8 layers");
        check(wrong == 0, "transparent layers: every pixel composites exactly the visible sheet's layers");
    }
}
