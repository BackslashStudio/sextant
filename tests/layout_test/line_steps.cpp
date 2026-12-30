// The 2D line's step drawstyle (LineOptions::drawstyle): step_vertices() per
// mode, NaN and loop; the GL stroke against the SVG element's vertices; plane
// strokes; limits unchanged.
// Part of sextant_layout_test; see layout_test.h.
#include "layout_test.h"
#include "describe.h"
#include "line_steps.h"

namespace lt {
    using namespace sextant;

    namespace {
        using Pts = std::vector<std::pair<double, double>>;

        Pts expand(const std::vector<double>& x, const std::vector<double>& y, DrawStyle ds,
                   bool loop) {
            std::vector<double> ox, oy;
            step_vertices(x.data(), y.data(), x.size(), ds, loop, ox, oy);
            Pts out;
            for (std::size_t i = 0; i < ox.size(); ++i) out.emplace_back(ox[i], oy[i]);
            return out;
        }

        // One 2D axes over fixed 0..10 limits holding `lp`.
        FigureSnapshot one_axes(LinePlot lp, unsigned long long gen = 1) {
            FigureSnapshot fs;
            FigureAxesSnapshot fa;
            fa.slot = AxesSlot{1, 1, 1};
            RenderSnapshot& s = *fa.snap2d();
            s.xmin = 0.0;
            s.xmax = 10.0;
            s.xlim_auto = false;
            s.ymin = 0.0;
            s.ymax = 10.0;
            s.ylim_auto = false;
            s.lines.push_back(std::move(lp));
            fs.axes.push_back(std::move(fa));
            fs.generation = fs.data_generation = gen;
            return fs;
        }

        // (2,2) (5,8) (8,4), thick red.
        LinePlot stairs(DrawStyle ds, LineStyle ls = LineStyle::Solid) {
            LinePlot lp;
            lp.x = std::vector<double>{2.0, 5.0, 8.0};
            lp.y = std::vector<double>{2.0, 8.0, 4.0};
            lp.opts.color = Color{0.8f, 0.0f, 0.0f, 1.0f};
            lp.opts.linewidth = 6.0f;
            lp.opts.linestyle = ls;
            lp.opts.drawstyle = ds;
            return lp;
        }

        std::string read_file(const std::string& path) {
            std::ifstream f(path, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        }

        // The SVG's first <polyline> points, as pixel pairs.
        std::vector<std::pair<float, float>> polyline_points(const std::string& svg) {
            std::vector<std::pair<float, float>> out;
            const std::size_t p = svg.find("<polyline ");
            if (p == std::string::npos) return out;
            const std::size_t q = svg.find("points=\"", p);
            if (q == std::string::npos) return out;
            std::string pts = svg.substr(q + 8, svg.find('"', q + 8) - (q + 8));
            std::replace(pts.begin(), pts.end(), ',', ' ');
            std::istringstream in(pts);
            float a = 0.0f, b = 0.0f;
            while (in >> a >> b) out.emplace_back(a, b);
            return out;
        }

        struct Png {
            int w = 0, h = 0;
            std::vector<unsigned char> px;

            explicit Png(const char* path) {
                int comp = 0;
                unsigned char* p = stbi_load(path, &w, &h, &comp, 4);
                if (p) px.assign(p, p + static_cast<std::size_t>(w) * h * 4);
                stbi_image_free(p);
            }

            bool red(int x, int y) const {
                if (x < 0 || y < 0 || x >= w || y >= h || px.empty()) return false;
                const unsigned char* p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
                return p[0] > 120 && p[1] < 100 && p[2] < 100;
            }

            // Red pixels in the 7x7 box around (x, y).
            int ink(float x, float y) const {
                int lit = 0;
                for (int dy = -3; dy <= 3; ++dy)
                    for (int dx = -3; dx <= 3; ++dx)
                        lit += red(static_cast<int>(x) + dx, static_cast<int>(y) + dy);
                return lit;
            }
        };
    } // namespace

    // -------------------------------------------------------------------------
    // step_vertices(): each mode, loop, NaN
    // -------------------------------------------------------------------------
    void test_line_steps() {
        std::printf("\n[2D line: step drawstyle, the vertices]\n");

        // The middle of two values whose sum is past a double's range.
        check(std::isfinite(expand({1e308, 1.2e308}, {2, 8}, DrawStyle::StepsMid, false)[1].first),
              "steps: the middle of two huge values is finite");

        const std::vector<double> x{0.0, 2.0, 4.0}, y{0.0, 4.0, 1.0};
        check(expand(x, y, DrawStyle::Default, false) == Pts{{0, 0}, {2, 4}, {4, 1}},
              "steps: Default strokes the points themselves");
        check(expand(x, y, DrawStyle::StepsPre, false) ==
              Pts{{0, 0}, {0, 4}, {2, 4}, {2, 1}, {4, 1}},
              "steps: pre rises at each point's x to the next value, then runs flat");
        check(expand(x, y, DrawStyle::StepsPost, false) ==
              Pts{{0, 0}, {2, 0}, {2, 4}, {4, 4}, {4, 1}},
              "steps: post runs flat at each value to the next x, then rises");
        check(expand(x, y, DrawStyle::StepsMid, false) ==
              Pts{{0, 0}, {1, 0}, {1, 4}, {2, 4}, {3, 4}, {3, 1}, {4, 1}},
              "steps: mid rises halfway between the two x values");

        // The midpoint is taken in data units, so on a log axis it is not the
        // visual middle (matplotlib's choice).
        {
            const auto p = expand({1.0, 100.0}, {0.0, 1.0}, DrawStyle::StepsMid, false);
            check(p.size() == 4 && p[1].first == 50.5 && p[2].first == 50.5,
                  "steps: mid uses the data-space mean of x (50.5 between 1 and 100)");
        }

        // A loop steps the closing pair and ends on its corner; the closing
        // segment runs from there to the first point.
        {
            const auto p = expand(x, y, DrawStyle::StepsPre, true);
            check(p == Pts{{0, 0}, {0, 4}, {2, 4}, {2, 1}, {4, 1}, {4, 0}},
                  "steps: a looped pre path steps the closing pair (4,1) -> (0,0) as "
                  "(4,0), and does not repeat the first point");
            StrokePath sp;
            sp.build(x.data(), y.data(), x.size(), DrawStyle::StepsPre, true);
            check(sp.n == 6 && sp.segment_count() == 6,
                  "steps: and the stroked path has 6 vertices and 6 segments, the "
                  "last one closing");
            StrokePath open;
            open.build(x.data(), y.data(), x.size(), DrawStyle::StepsPost, false);
            check(open.n == 5 && open.segment_count() == 4, "steps: an open path does not close");
        }

        // NaN: a pair with a non-finite end draws none of its steps; its
        // neighbours draw theirs.
        {
            const double nan = std::numeric_limits<double>::quiet_NaN();
            const std::vector<double> nx{0.0, 1.0, 2.0, 3.0}, ny{0.0, nan, 2.0, 3.0};
            for (DrawStyle ds: {DrawStyle::StepsPre, DrawStyle::StepsMid, DrawStyle::StepsPost}) {
                std::vector<double> ox, oy;
                step_vertices(nx.data(), ny.data(), nx.size(), ds, false, ox, oy);
                auto finite = [&](std::size_t i) {
                    return std::isfinite(ox[i]) && std::isfinite(oy[i]);
                };
                int drawn = 0;
                double drawn_from = 0.0;
                for (std::size_t i = 0; i + 1 < ox.size(); ++i)
                    if (finite(i) && finite(i + 1)) {
                        if (drawn++ == 0) drawn_from = ox[i];
                    }
                const int want = ds == DrawStyle::StepsMid ? 3 : 2;
                check(drawn == want && drawn_from == 2.0,
                      std::string("steps: ") + std::string(enum_name(ds)) +
                      " with a NaN at point 1 draws only the (2,2) -> (3,3) step (" +
                      std::to_string(drawn) + " segments)");
            }
        }

        // Fewer than two points: nothing to step.
        {
            const auto p = expand({4.0}, {4.0}, DrawStyle::StepsMid, true);
            StrokePath sp;
            const double one = 4.0;
            sp.build(&one, &one, 1, DrawStyle::StepsMid, true);
            check(p.size() == 1 && sp.segment_count() == 0,
                  "steps: a one-point line has no step and no segment");
        }

        // An all-equal loop has no stroke, even after stepping.
        {
            const double v[] = {2, 2, 2};
            StrokePath path;
            path.build(v, v, 3, DrawStyle::StepsMid, true);
            StrokeVertices verts;
            verts.build(path);
            check(verts.size() == 1 && verts.segment_count() == 0,
                  "repeats: a single distinct point has no closing segment");
        }

        // Limits: every corner lies in the points' box, so the steps cannot move one.
        {
            const std::vector<ScatterPlot> no_s;
            const std::vector<BarPlot> no_b;
            const std::vector<HeatmapPlot> no_h;
            const std::vector<ScatterZPlot> no_z;
            const std::vector<LinePlot> d{stairs(DrawStyle::Default)};
            const DataBounds db = auto_scale(AllPlotData{d, no_s, no_b, no_h, no_z}, 0.0);
            bool same = true;
            for (DrawStyle ds: {DrawStyle::StepsPre, DrawStyle::StepsMid, DrawStyle::StepsPost}) {
                const std::vector<LinePlot> s{stairs(ds)};
                const DataBounds sb = auto_scale(AllPlotData{s, no_s, no_b, no_h, no_z}, 0.0);
                same = same && sb.xmin == db.xmin && sb.xmax == db.xmax &&
                       sb.ymin == db.ymin && sb.ymax == db.ymax;
            }
            check(same, "steps: the drawstyle does not move an auto limit");
        }
    }

    // -------------------------------------------------------------------------
    // Rendered: GL ink along the SVG's vertices, the cache key, dashes, planes
    // -------------------------------------------------------------------------
    void test_line_steps_rendered() {
        std::printf("\n[2D line: step drawstyle, rendered]\n");

        const int W = 400, H = 320;
        const DrawStyle modes[] = {DrawStyle::Default, DrawStyle::StepsPre, DrawStyle::StepsMid,
                                   DrawStyle::StepsPost};
        {
            GLContext ctx({.width = W, .height = H, .title = "layout_test", .visible = false});
            RenderDevice dev;
            DataRenderer data;
            // One DataRenderer and the same data generation: the stroke cache must
            // key on the drawstyle, or every render reuses the first's buffer.
            for (DrawStyle ds: modes) {
                const std::string base = "line_steps_" + std::string(enum_name(ds));
                FigureSnapshot fs = one_axes(stairs(ds));
                export_figure_png(dev, data, fs, base + ".png", W, H, 1);
                export_figure_svg(fs, base + ".svg", W, H);
            }
            FigureSnapshot fs = one_axes(stairs(DrawStyle::StepsPost, LineStyle::Dashed), 2);
            export_figure_png(dev, data, fs, "line_steps_dashed.png", W, H, 1);
        }

        const CoordTransform tr = compute_figure_layout(one_axes(stairs(DrawStyle::Default)), W, H)
                                      .cells[0].tr;

        // Each SVG carries the expansion, and the GL raster has ink at the middle
        // of every segment the SVG draws.
        for (DrawStyle ds: modes) {
            const std::string base = "line_steps_" + std::string(enum_name(ds));
            const auto pts = polyline_points(read_file(base + ".svg"));
            const std::size_t want = ds == DrawStyle::Default ? 3 : ds == DrawStyle::StepsMid ? 7 : 5;
            check(pts.size() == want,
                  "steps rendered: " + base + ".svg carries " + std::to_string(want) +
                  " vertices (" + std::to_string(pts.size()) + ")");
            const Png png((base + ".png").c_str());
            check(png.w == W && png.h == H, "steps rendered: " + base + ".png decoded");
            int missing = 0;
            for (std::size_t i = 0; i + 1 < pts.size(); ++i)
                if (png.ink(0.5f * (pts[i].first + pts[i + 1].first),
                            0.5f * (pts[i].second + pts[i + 1].second)) == 0)
                    ++missing;
            check(!pts.empty() && missing == 0,
                  "steps rendered: the GL stroke has ink at the middle of each SVG segment (" +
                  base + ", " + std::to_string(missing) + " missing)");
        }

        // Where only one style draws: the post step's flat run along y = 2, and
        // the straight line's first segment through (3.5, 5).
        {
            const Png straight("line_steps_default.png"), post("line_steps_steps_post.png"),
                      pre("line_steps_steps_pre.png");
            const float rx = tr.to_px(3.5), ry = tr.to_py(2.0);
            const float dx = tr.to_px(3.5), dy = tr.to_py(5.0);
            std::printf("  (3.5,2): straight %d, post %d; (3.5,5): straight %d, post %d\n",
                        straight.ink(rx, ry), post.ink(rx, ry), straight.ink(dx, dy), post.ink(dx, dy));
            check(post.ink(rx, ry) > 0 && straight.ink(rx, ry) == 0 && pre.ink(rx, ry) == 0,
                  "steps rendered: post runs flat at the first value, where neither the "
                  "straight line nor pre draws");
            check(straight.ink(dx, dy) > 0 && post.ink(dx, dy) == 0,
                  "steps rendered: and the straight segment is gone");
        }

        // Dashes run along the expanded path: the flat run (2,2) -> (5,2) of the
        // dashed post line has both dash and gap.
        {
            const Png png("line_steps_dashed.png");
            int on = 0, off = 0;
            const int y = static_cast<int>(tr.to_py(2.0));
            for (int x = static_cast<int>(tr.to_px(2.3)); x <= static_cast<int>(tr.to_px(4.7)); ++x)
                (png.red(x, y) ? on : off) += 1;
            std::printf("  dashed flat run: %d on, %d off\n", on, off);
            check(on > 0 && off > 0, "steps rendered: a dashed step line is dashed along its runs");
        }

        // NaN: SVG has no break in a polyline, so a line is cut into one
        // element per finite run, and no `nan` reaches the file.
        for (DrawStyle ds: modes) {
            const double nan = std::numeric_limits<double>::quiet_NaN();
            LinePlot lp = stairs(ds);
            lp.x = std::vector<double>{1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0};
            lp.y = std::vector<double>{1.0, 3.0, nan, 4.0, 6.0, 5.0, 2.0};
            const std::string base = "line_steps_nan_" + std::string(enum_name(ds));
            export_figure_svg(one_axes(lp), base + ".svg", W, H);
            const std::string svg = read_file(base + ".svg");
            std::size_t runs = 0;
            for (std::size_t p = svg.find("<polyline "); p != std::string::npos;
                 p = svg.find("<polyline ", p + 1))
                ++runs;
            check(svg.find("nan") == std::string::npos && runs == 2,
                  "steps rendered: a NaN cuts the SVG line into two polylines, none with nan (" +
                  base + ", " + std::to_string(runs) + " polylines)");
        }

        // Check raster segments up to each gap and dashes after it.
        {
            const double nan = std::numeric_limits<double>::quiet_NaN();
            const double inf = std::numeric_limits<double>::infinity();
            struct Case {
                const char* name;
                std::vector<double> x, y;
                bool loop = false;
            };
            const Case cases[] = {
                {"pairs", {1, 4, nan, 1, 4, nan, 6, 9}, {2, 2, nan, 5, 5, nan, 8, 8}},
                {"long_runs", {1, 2, 4, 5, 6, 8, 9}, {1, 4, 2, nan, 3, 8, 5}},
                {"ends", {nan, 1, 4, 5, nan, 7, 9, nan}, {1, 2, 6, nan, 1, 7, 3, nan}},
                {"infinite", {1, 4, 5, 6, 9}, {2, 6, inf, 3, 8}},
                {"lone_point", {1, 4, nan, 5, nan, 6, 9}, {2, 6, 1, 5, 1, 3, 8}},
                {"loop", {1, 2, nan, 9, 6}, {1, 8, nan, 8, 2}, true},
            };
            GLContext ctx({.width = W, .height = H, .title = "layout_test", .visible = false});
            RenderDevice dev;
            DataRenderer data;
            unsigned long long gen = 10;
            for (const Case& c: cases)
                for (LineStyle ls: {LineStyle::Solid, LineStyle::Dashed}) {
                    LinePlot lp = stairs(DrawStyle::Default, ls);
                    lp.x = c.x;
                    lp.y = c.y;
                    lp.opts.loop = c.loop;
                    const std::string file = std::string("line_gap_") + c.name + ".png";
                    export_figure_png(dev, data, one_axes(lp, ++gen), file, W, H, 1);
                    const Png png(file.c_str());
                    int segments = 0, missing = 0;
                    const std::size_t n = c.x.size();
                    for (std::size_t i = 0; i < n; ++i) {
                        const std::size_t j = (i + 1) % n;
                        if (j == 0 && !c.loop) continue;
                        if (!std::isfinite(c.x[i] + c.y[i] + c.x[j] + c.y[j])) continue;
                        ++segments;
                        // Several places along it: one may fall in a dash's gap.
                        int ink = 0;
                        for (double t = 0.3; t < 0.75; t += 0.05)
                            ink += png.ink(tr.to_px(c.x[i] + t * (c.x[j] - c.x[i])),
                                           tr.to_py(c.y[i] + t * (c.y[j] - c.y[i]))) > 0;
                        missing += ls == LineStyle::Solid ? ink < 9 : ink < 3;
                    }
                    check(segments >= 2 && missing == 0,
                          std::string("line gaps: every segment beside a gap is drawn (") + c.name +
                          (ls == LineStyle::Solid ? ", solid, " : ", dashed, ") + std::to_string(missing) + " of " +
                          std::to_string(segments) + " missing)");
                    // Probe halfway across the gap for a stray segment.
                    int bridged = 0, gaps = 0;
                    const auto good = [&](std::size_t i) { return std::isfinite(c.x[i] + c.y[i]); };
                    for (std::size_t i = 0; i + 1 < n; ++i) {
                        std::size_t j = i + 1;
                        while (j < n && !good(j)) ++j;
                        if (!good(i) || j == n || j == i + 1) continue;
                        ++gaps;
                        bridged += png.ink(tr.to_px(0.5 * (c.x[i] + c.x[j])), tr.to_py(0.5 * (c.y[i] + c.y[j]))) > 0;
                    }
                    check(gaps > 0 && bridged == 0, std::string("line gaps: no ink across a gap (") + c.name + ")");
                }

            // The outside quadrant of a right-angle miter is empty if either
            // neighbour looks like an end cap. Steps can introduce repeats too.
            for (DrawStyle ds: modes) {
                LinePlot box = stairs(ds);
                box.opts.loop = true;
                box.opts.linewidth = 20.0f;
                box.x = std::vector<double>{2, 8, 8, 8, 2, 2};
                box.y = std::vector<double>{2, 2, 2, 8, 8, 2};
                export_figure_png(dev, data, one_axes(box, ++gen), "line_repeat.png", W, H, 1);
                const Png png("line_repeat.png");
                check(png.red(static_cast<int>(tr.to_px(2)) - 5, static_cast<int>(tr.to_py(2)) + 5) &&
                      png.red(static_cast<int>(tr.to_px(8)) + 5, static_cast<int>(tr.to_py(2)) + 5),
                      "repeats: miter at the seam and interior corner, " + std::string(enum_name(ds)));
            }

            // Only the stroke drops repeats, not the original marker samples.
            {
                LinePlot line = stairs(DrawStyle::StepsPost);
                line.x = std::vector<double>{2, 8, 8, 8};
                line.y = std::vector<double>{2, 2, 2, 8};
                line.opts.marker = MarkerStyle::Circle;
                export_figure_svg(one_axes(line), "line_repeat.svg", W, H);
                const std::string svg = read_file("line_repeat.svg");
                int circles = 0;
                for (auto p = svg.find("<circle"); p != std::string::npos; p = svg.find("<circle", p + 1)) ++circles;
                check(polyline_points(svg).size() == 3 && circles == 4,
                      "repeats: SVG joins three distinct vertices but marks all four samples");
            }

            // Dashes restart after a gap but continue across a loop's seam.
            const auto draw = [&](const char* file, const std::vector<double>& x, const std::vector<double>& y, bool loop) {
                LinePlot lp = stairs(DrawStyle::Default, LineStyle::Dashed);
                lp.x = x;
                lp.y = y;
                lp.opts.loop = loop;
                export_figure_png(dev, data, one_axes(lp, ++gen), file, W, H, 1);
            };
            draw("line_gap_alone.png", {1, 9}, {3, 3}, false);
            draw("line_gap_after.png", {1, 1, 1, nan, 1, 1, 9}, {20, 30, 30, nan, 3, 3, 3}, false);
            check(same_picture("line_gap_alone.png", "line_gap_after.png"),
                  "line gaps: the dashes start anew after a gap");
            draw("line_box.png", {2, 8, 8, 2}, {2, 2, 8, 8}, true);
            draw("line_box_repeat.png", {2, 8, 8, 2, 2}, {2, 2, 8, 8, 2}, true);
            check(same_picture("line_box.png", "line_box_repeat.png"),
                  "repeats: explicitly repeating a loop's first point leaves its dashed stroke unchanged");
            draw("line_gap_open.png", {9, 6, 1, 2}, {8, 2, 1, 8}, false);
            draw("line_gap_looped.png", {1, 2, nan, 9, 6}, {1, 8, nan, 8, 2}, true);
            check(same_picture("line_gap_open.png", "line_gap_looped.png"),
                  "line gaps: a loop's dashes carry over the seam");

            draw("line_gap_repeat.png", {1, 2, nan, 9, 6, 6, 1}, {1, 8, nan, 8, 2, 2, 1}, true);
            check(same_picture("line_gap_open.png", "line_gap_repeat.png"),
                  "repeats: a gapped loop keeps its joins and dash phase across a repeated seam");

            // The SVG of the gapped loop has one run, the closing segment inside it.
            LinePlot lp = stairs(DrawStyle::Default);
            lp.x = std::vector<double>{1, 2, nan, 9, 6};
            lp.y = std::vector<double>{1, 8, nan, 8, 2};
            lp.opts.loop = true;
            export_figure_svg(one_axes(lp), "line_gap_loop.svg", W, H);
            check(polyline_points(read_file("line_gap_loop.svg")).size() == 4, "line gaps: the SVG closes a gapped loop too");

            // Two crossing runs of a translucent line share one opacity.
            lp.opts.loop = false;
            lp.opts.alpha = 0.5f;
            lp.x = std::vector<double>{1, 9, nan, 1, 9};
            lp.y = std::vector<double>{1, 9, nan, 9, 1};
            export_figure_svg(one_axes(lp), "line_gap_alpha.svg", W, H);
            const std::string svg = read_file("line_gap_alpha.svg");
            const std::string open = "<g opacity=\"0.5\">";
            const std::size_t g = svg.find(open);
            const std::size_t end = g == std::string::npos ? g : svg.find("</g>", g);
            int runs = 0;
            for (std::size_t at = svg.find("<polyline ", g); at < end; at = svg.find("<polyline ", at + 1)) ++runs;
            check(end != std::string::npos && runs == 2 && svg.find(open, g + 1) == std::string::npos &&
                      svg.find("stroke-opacity=\"0.5\"") == std::string::npos,
                  "line gaps: the SVG paints a translucent line's runs as one");
        }

        // A plane strokes the same expansion.
        {
            auto plane_segs = [](DrawStyle ds, bool loop) {
                PlaneSnapshot p;
                p.orient = PlaneOrientation::XY;
                LinePlot lp = stairs(ds);
                lp.opts.loop = loop;
                p.sheet.lines.push_back(lp);
                return plane_geometry(p).segs.size();
            };
            const std::size_t d = plane_segs(DrawStyle::Default, false);
            const std::size_t m = plane_segs(DrawStyle::StepsMid, false);
            const std::size_t ml = plane_segs(DrawStyle::StepsMid, true);
            std::printf("  plane: %zu straight, %zu mid, %zu mid looped\n", d, m, ml);
            PlaneSnapshot gapped;
            LinePlot lp = stairs(DrawStyle::Default);
            lp.x = std::vector<double>{1, 2, 3, 4, 5};
            lp.y = std::vector<double>{1, 2, std::numeric_limits<double>::quiet_NaN(), 4, 5};
            gapped.sheet.lines.push_back(lp);
            check(plane_geometry(gapped).segs.size() == 2, "steps rendered: a plane skips the segments of a gap");
            check(d == 2 && m == 6 && ml == 9,
                  "steps rendered: a plane strokes the steps too, the closing pair included");
        }
    }
} // namespace lt
