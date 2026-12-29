// Option-struct description: every field of every public option
// struct is listed, in declaration order, reachable for reading and writing,
// and survives a round trip through text; every enum name maps back.
#include "layout_test.h"
#include "describe.h"
#include "yaml_describe.h"

#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <type_traits>
#include <vector>

namespace lt {
    using namespace sextant;

    namespace {
        template <class>
        constexpr bool kAlwaysFalse = false;

        // --- one leaf <-> text ------------------------------------------------

        std::string num(double d, int digits) {
            char buf[40];
            std::snprintf(buf, sizeof buf, "%.*g", digits, d);
            return buf;
        }

        std::string encode_color(const Color& c) {
            return num(c.r, 9) + " " + num(c.g, 9) + " " + num(c.b, 9) + " " + num(c.a, 9);
        }

        Color decode_color(const std::string& s) {
            Color c;
            std::sscanf(s.c_str(), "%f %f %f %f", &c.r, &c.g, &c.b, &c.a);
            return c;
        }

        // A vector as its size, then each element after a unit separator.
        constexpr char kSep = '\x1f';

        std::vector<std::string> split(const std::string& s) {
            std::vector<std::string> out;
            std::size_t at = s.find(kSep);
            while (at != std::string::npos) {
                const std::size_t next = s.find(kSep, at + 1);
                out.push_back(s.substr(at + 1, next == std::string::npos ? next : next - at - 1));
                at = next;
            }
            return out;
        }

        // Every leaf type describe.h promises; anything else fails to compile.
        template <class X>
        std::string encode(const X& x) {
            if constexpr (std::is_same_v<X, bool>) return x ? "true" : "false";
            else if constexpr (std::is_enum_v<X>) return std::string(enum_name(x));
            else if constexpr (std::is_same_v<X, Colormap>) return x.name();
            else if constexpr (std::is_same_v<X, int> || std::is_same_v<X, std::size_t>)
                return std::to_string(x);
            else if constexpr (std::is_same_v<X, float>) return num(x, 9);
            else if constexpr (std::is_same_v<X, double>) return num(x, 17);
            else if constexpr (std::is_same_v<X, std::string>) return x;
            else if constexpr (std::is_same_v<X, Color>) return encode_color(x);
            else if constexpr (std::is_same_v<X, std::optional<Color>>)
                return x ? "+" + encode_color(*x) : "-";
            else if constexpr (std::is_same_v<X, std::optional<double>>)
                return x ? "+" + num(*x, 17) : "-";
            else if constexpr (std::is_same_v<X, std::optional<float>>)
                return x ? "+" + num(*x, 9) : "-";
            else if constexpr (std::is_same_v<X, std::optional<int>>)
                return x ? "+" + std::to_string(*x) : "-";
            else if constexpr (std::is_same_v<X, std::optional<bool>>)
                return x ? (*x ? "+true" : "+false") : "-";
            else if constexpr (std::is_same_v<X, std::optional<Range>>)
                return x ? "+" + num(x->lo, 17) + " " + num(x->hi, 17) : "-";
            else if constexpr (std::is_same_v<X, std::vector<double>>) {
                std::string s = std::to_string(x.size());
                for (double d : x) s += kSep + num(d, 17);
                return s;
            } else if constexpr (std::is_same_v<X, std::vector<bool>>) {
                std::string s = std::to_string(x.size());
                for (bool b : x) s += kSep + std::string(b ? "1" : "0");
                return s;
            } else if constexpr (std::is_same_v<X, std::vector<std::string>>) {
                std::string s = std::to_string(x.size());
                for (const auto& e : x) s += kSep + e;
                return s;
            } else if constexpr (std::is_same_v<X, std::vector<Color>>) {
                std::string s = std::to_string(x.size());
                for (const auto& c : x) s += kSep + encode_color(c);
                return s;
            } else if constexpr (std::is_same_v<X, std::vector<VolumeOpacity>>) {
                std::string s = std::to_string(x.size());
                for (const auto& e : x) s += kSep + num(e.value, 17) + " " + num(e.alpha, 9);
                return s;
            } else if constexpr (std::is_same_v<X, decltype(LegendOptions::entries)>) {
                if (!x) return "auto";
                std::string s = std::to_string(x->size());
                for (const auto& entry : *x) s += kSep + std::to_string(entry.id);
                return s;
            } else if constexpr (std::is_same_v<X, std::vector<SvgExportOptions::Rule>>) {
                // This fixture has no figure, so round-trip figure-wide rules.
                std::string s = std::to_string(x.size());
                for (const auto& r : x) s += kSep + num(r.dpi, 9);
                return s;
            } else static_assert(kAlwaysFalse<X>, "describe.h: a leaf type the list does not name");
        }

        template <class X>
        void decode(X& x, const std::string& s) {
            if constexpr (std::is_same_v<X, bool>) x = s == "true";
            else if constexpr (std::is_enum_v<X>) x = enum_from_name<X>(s).value_or(X{});
            else if constexpr (std::is_same_v<X, Colormap>) x = Colormap::from_name(s);
            else if constexpr (std::is_same_v<X, int>) x = std::stoi(s);
            else if constexpr (std::is_same_v<X, std::size_t>) x = static_cast<std::size_t>(std::stoull(s));
            else if constexpr (std::is_same_v<X, float>) x = std::strtof(s.c_str(), nullptr);
            else if constexpr (std::is_same_v<X, double>) x = std::strtod(s.c_str(), nullptr);
            else if constexpr (std::is_same_v<X, std::string>) x = s;
            else if constexpr (std::is_same_v<X, Color>) x = decode_color(s);
            else if constexpr (std::is_same_v<X, std::optional<Color>>) {
                if (s == "-") x.reset();
                else x = decode_color(s.substr(1));
            } else if constexpr (std::is_same_v<X, std::optional<double>>) {
                if (s == "-") x.reset();
                else x = std::strtod(s.c_str() + 1, nullptr);
            } else if constexpr (std::is_same_v<X, std::optional<float>>) {
                if (s == "-") x.reset();
                else x = std::strtof(s.c_str() + 1, nullptr);
            } else if constexpr (std::is_same_v<X, std::optional<int>>) {
                if (s == "-") x.reset();
                else x = std::stoi(s.substr(1));
            } else if constexpr (std::is_same_v<X, std::optional<bool>>) {
                if (s == "-") x.reset();
                else x = s == "+true";
            } else if constexpr (std::is_same_v<X, std::optional<Range>>) {
                if (s == "-") x.reset();
                else {
                    Range r;
                    std::sscanf(s.c_str() + 1, "%lf %lf", &r.lo, &r.hi);
                    x = r;
                }
            } else if constexpr (std::is_same_v<X, std::vector<double>>) {
                x.clear();
                for (const auto& e : split(s)) x.push_back(std::strtod(e.c_str(), nullptr));
            } else if constexpr (std::is_same_v<X, std::vector<bool>>) {
                x.clear();
                for (const auto& e : split(s)) x.push_back(e == "1");
            } else if constexpr (std::is_same_v<X, std::vector<std::string>>) {
                x = split(s);
            } else if constexpr (std::is_same_v<X, std::vector<Color>>) {
                x.clear();
                for (const auto& e : split(s)) x.push_back(decode_color(e));
            } else if constexpr (std::is_same_v<X, std::vector<VolumeOpacity>>) {
                x.clear();
                for (const auto& e : split(s)) {
                    VolumeOpacity o;
                    std::sscanf(e.c_str(), "%lf %f", &o.value, &o.alpha);
                    x.push_back(o);
                }
            } else if constexpr (std::is_same_v<X, std::vector<SvgExportOptions::Rule>>) {
                x.clear();
                for (const auto& e : split(s)) x.push_back({{}, {}, std::strtof(e.c_str(), nullptr)});
            } else if constexpr (std::is_same_v<X, decltype(LegendOptions::entries)>) {
                x.reset();
                if (s != "auto") {
                    x.emplace();
                    for (const auto& e : split(s)) x->push_back({std::stoull(e)});
                }
            } else static_assert(kAlwaysFalse<X>, "describe.h: a leaf type the list does not name");
        }

        // A struct as {path: text}, which is also how two of them compare.
        template <class T>
        std::map<std::string, std::string> write(const T& o) {
            std::map<std::string, std::string> doc;
            for_each_leaf(o, [&](std::string_view path, const auto& x) {
                doc[std::string(path)] = encode(x);
            });
            return doc;
        }

        template <class T>
        void read(T& o, const std::map<std::string, std::string>& doc) {
            for_each_leaf(o, [&](std::string_view path, auto& x) {
                if (auto it = doc.find(std::string(path)); it != doc.end()) decode(x, it->second);
            });
        }

        // --- a value no default has -----------------------------------------

        template <class E>
        E next_value(E e) {
            const auto names = enum_names<E>();
            for (std::size_t i = 0; i < names.size(); ++i)
                if (names[i].value == e) return names[(i + 1) % names.size()].value;
            return names[0].value;
        }

        template <class X>
        void perturb(X& x, int k) {
            const float f = 0.03125f * static_cast<float>(k + 1);
            if constexpr (std::is_same_v<X, bool>) x = !x;
            else if constexpr (std::is_enum_v<X>) x = next_value(x);
            else if constexpr (std::is_same_v<X, Colormap>) x = Colormap::Plasma.reversed();
            else if constexpr (std::is_same_v<X, int>) x += 7 + k;
            else if constexpr (std::is_same_v<X, std::size_t>) x += 7 + static_cast<std::size_t>(k);
            else if constexpr (std::is_same_v<X, float>) x += 0.5f + static_cast<float>(k);
            else if constexpr (std::is_same_v<X, double>) x += 0.25 + k;
            else if constexpr (std::is_same_v<X, std::string>) x += "#" + std::to_string(k);
            else if constexpr (std::is_same_v<X, Color>) x = {x.r * 0.5f + f, 0.125f, 0.25f, 0.5f};
            else if constexpr (std::is_same_v<X, std::optional<Color>>)
                x = Color{f, 0.375f, 0.625f, 0.75f};
            else if constexpr (std::is_same_v<X, std::optional<double>>) x = 1.5 + k;
            else if constexpr (std::is_same_v<X, std::optional<float>>) x = 2.5f + static_cast<float>(k);
            else if constexpr (std::is_same_v<X, std::optional<int>>) x = 7 + k;
            else if constexpr (std::is_same_v<X, std::optional<bool>>) x = (k % 2) == 0;
            else if constexpr (std::is_same_v<X, std::optional<Range>>) x = Range{-0.5 - k, 1.0 / 3.0 + k};
            else if constexpr (std::is_same_v<X, std::vector<double>>) {
                x.push_back(0.5 + k);
                x.push_back(-1.0 / 3.0);
            } else if constexpr (std::is_same_v<X, std::vector<bool>>) {
                x.push_back((k % 2) == 0);
                x.push_back(true);
                x.push_back(false);
            } else if constexpr (std::is_same_v<X, std::vector<std::string>>) {
                x.push_back("h" + std::to_string(k));
                x.push_back("");
                x.push_back("a b");
            } else if constexpr (std::is_same_v<X, std::vector<Color>>) {
                x.push_back(Color{f, 0.25f, 0.5f, 1.0f});
                x.push_back(Color::Red);
            } else if constexpr (std::is_same_v<X, std::vector<VolumeOpacity>>) {
                x.push_back({-1.0 / 3.0, f});
                x.push_back({1.5 + k, 0.75f});
            } else if constexpr (std::is_same_v<X, std::vector<SvgExportOptions::Rule>>) {
                x = SvgExportOptions{}.vectorize().raster_res(144).rules;
            } else if constexpr (std::is_same_v<X, decltype(LegendOptions::entries)>) {
                x = std::vector<LegendEntry>{{13}, {7}, {13}};
            } else static_assert(kAlwaysFalse<X>, "describe.h: a leaf type the list does not name");
        }

        // --- the layout check ---------------------------------------------------

        // Each direct field starts at the first offset its alignment allows
        // after the previous one, and the last ends where sizeof(T) says, so
        // no field is missing (unless it fits in padding) or out of order.
        struct LayoutWalk {
            const char* base;
            std::size_t end = 0;
            std::string bad;

            template <class X>
            void operator()(std::string_view name, const X& x) {
                const auto off = static_cast<std::size_t>(reinterpret_cast<const char*>(&x) - base);
                const std::size_t want = (end + alignof(X) - 1) / alignof(X) * alignof(X);
                if (off != want && bad.empty()) bad = std::string(name);
                end = off + sizeof(X);
            }
        };

        template <class T>
        void check_struct(const char* name) {
            const std::string who = std::string("describe ") + name + ": ";

            const T def{};
            LayoutWalk lay{reinterpret_cast<const char*>(&def)};
            describe(lay, def);
            const std::size_t padded = (lay.end + alignof(T) - 1) / alignof(T) * alignof(T);
            check(lay.bad.empty() && padded == sizeof(T),
                  who + "fields cover the struct in declaration order"
                  + (lay.bad.empty() ? "" : " (gap before '" + lay.bad + "')")
                  + " (" + std::to_string(padded) + " of " + std::to_string(sizeof(T)) + " bytes)");

            std::vector<std::string> paths;
            for_each_leaf(def, [&](std::string_view p, const auto&) { paths.emplace_back(p); });
            check(!paths.empty() && std::set<std::string>(paths.begin(), paths.end()).size() == paths.size(),
                  who + "leaf paths unique");

            T moved{};
            int k = 0;
            for_each_leaf(moved, [&](std::string_view, auto& x) { perturb(x, k++); });
            const auto d0 = write(def);
            const auto d1 = write(moved);
            std::string same;
            for (const auto& [path, text] : d1)
                if (d0.at(path) == text) same += " " + path;
            check(same.empty(), who + "every field writable" + (same.empty() ? "" : ", unchanged:" + same));

            T back{};
            read(back, d1);
            check(write(back) == d1, who + "text round trip");

            // --- YAML: defaults omitted, a full round trip, absent = unchanged ---
            {
                namespace y = sextant::yaml;
                check(y::to_node(def, T{}).map.empty(), who + "yaml: a default struct writes nothing");

                std::set<std::string> data;
                for_each_leaf(moved, [&](std::string_view p, const auto& x) {
                    const auto dot = p.rfind('.');
                    const auto field = dot == std::string_view::npos ? p : p.substr(dot + 1);
                    if (y::is_data_field(field, x, std::is_same_v<T, BarOptions>)) data.insert(std::string(p));
                });
                auto without_data = [&](std::map<std::string, std::string> m) {
                    for (const auto& p : data) m.erase(p);
                    return m;
                };

                const y::Node diff = y::to_node(moved, T{});
                const std::string text = y::emit(diff);
                T rt{};
                y::Issues issues;
                bool parsed = true;
                try { y::from_node(y::parse(text), rt, issues); }
                catch (const std::exception& e) { parsed = false; check(false, who + "yaml: emitted text does not parse: " + e.what()); }
                if (parsed) {
                    check(issues.empty(), who + "yaml: reads rt without issues" + (issues.empty() ? "" : ": " + issues.list[0]));
                    check(without_data(write(rt)) == without_data(d1), who + "yaml: round trip");
                    check(y::emit(y::to_node(rt, T{})) == text, who + "yaml: round trip is stable text");
                }
                T unchanged = moved;
                y::Issues none;
                y::from_node(y::Node::make_map(), unchanged, none);
                check(none.empty() && write(unchanged) == d1, who + "yaml: absent keys leave fields unchanged");
            }
        }

        template <class E>
        void check_enum(const char* name) {
            const std::string who = std::string("enum names ") + name + ": ";
            const auto names = enum_names<E>();
            std::set<std::string_view> seen;
            bool dense = true, maps_back = true;
            for (std::size_t i = 0; i < names.size(); ++i) {
                seen.insert(names[i].name);
                dense = dense && static_cast<std::size_t>(names[i].value) == i;
                maps_back = maps_back && enum_from_name<E>(enum_name(names[i].value)) == names[i].value;
            }
            check(seen.size() == names.size() && !seen.contains(""), who + "unique and non-empty");
            check(dense, who + "every value, in order");
            check(maps_back && !enum_from_name<E>("no such name"), who + "name -> value -> name");
        }
    } // namespace

    void test_describe() {
#define STRUCT(T) check_struct<T>(#T);
        STRUCT(Vec3) STRUCT(BoxAspect) STRUCT(ColorNorm)
        STRUCT(ErrorBarOptions) STRUCT(LineOptions) STRUCT(ScatterOptions) STRUCT(ScatterZOptions)
        STRUCT(BarOptions) STRUCT(HistOptions) STRUCT(EcdfOptions) STRUCT(AxLineOptions) STRUCT(AxSpanOptions)
        STRUCT(FillOptions) STRUCT(QuiverOptions)
        STRUCT(HeatmapOptions) STRUCT(ImageOptions) STRUCT(HeatmapRecOptions) STRUCT(HeatmapTriOptions)
        STRUCT(Hist2dOptions) STRUCT(HistHexOptions) STRUCT(BoxWhiskerOptions) STRUCT(ContourOptions)
        STRUCT(ViolinOptions)
        STRUCT(GridOptions)
        STRUCT(PolyOptions) STRUCT(CircleOptions) STRUCT(WedgeOptions) STRUCT(PieOptions)
        STRUCT(Spine) STRUCT(Spines) STRUCT(AxesStyle) STRUCT(LegendOptions) STRUCT(ColorbarOptions) STRUCT(SuptitleOptions) STRUCT(SharedTitleOptions)
        STRUCT(FigureMargins) STRUCT(TextOptions) STRUCT(ArrowOptions)
        STRUCT(FigureOptions) STRUCT(SvgExportOptions) STRUCT(PngExportOptions)
        STRUCT(Camera3D) STRUCT(Plane2DOptions) STRUCT(Bar3DOptions) STRUCT(SurfaceOptions)
        STRUCT(SurfaceTriOptions) STRUCT(IsosurfaceOptions) STRUCT(VolumeOptions) STRUCT(ErrorBar3DOptions) STRUCT(Scatter3DOptions)
        STRUCT(Line3DOptions) STRUCT(Quiver3DOptions) STRUCT(Box3DStyle)
#undef STRUCT

#define ENUM(E) check_enum<E>(#E);
        ENUM(LineStyle) ENUM(MarkerStyle) ENUM(CapStyle) ENUM(AxisPosition)
        ENUM(LegendAnchor) ENUM(ColorbarAnchor) ENUM(HAlign) ENUM(PanelTheme) ENUM(MathFontset) ENUM(Projection)
        ENUM(PlaneOrientation) ENUM(VAlign) ENUM(Coords) ENUM(ArrowHead) ENUM(DrawStyle) ENUM(Orientation)
        ENUM(ColorNorm::Kind) ENUM(SvgExportOptions::PlaneImage)
#undef ENUM

        // Nesting flattens to dotted paths; a const struct walks too.
        const LineOptions lo{};
        const Camera3D cam{};
        const auto lw = write(lo);
        const auto cw = write(cam);
        check(lw.contains("errorbar.whisker_from_box") && lw.contains("errorbar.box_line") &&
              lw.contains("errorbar.box_line_color"), "describe: the error box stroke fields are nested leaves");
        check(lw.contains("errorbar.capsize") && cw.contains("target.z") && !cw.contains("target"),
              "describe: nested structs flatten to dotted paths");
        const auto sw = write(AxesStyle{});
        check(sw.contains("spines.bottom.on") && sw.contains("spines.left.color")
                  && sw.contains("spines.top.on") && sw.contains("spines.right.color") && !sw.contains("spines"),
              "describe: edges and their fields flatten inside AxesStyle");
        check(lw.at("linestyle") == "solid" && write(LegendOptions{}).at("anchor") == "outside_rt",
              "describe: enums written by name");

        // --- YAML by hand: spellings, errors, exact numbers ----------------------
        {
            namespace y = sextant::yaml;
            const auto run = [](const char* text, auto& opts) {
                y::Issues is;
                y::from_node(y::parse(text), opts, is);
                return is.list;
            };
            const auto has = [](const std::vector<std::string>& l, const char* what) {
                for (const auto& s : l) if (s.find(what) != std::string::npos) return true;
                return false;
            };

            LineOptions lo2;
            auto iss = run("linewidth: 2.5\ncolor: \"#ff000080\"\nlinestyle: dashed\nerrorbar:\n  capsize: 4\n", lo2);
            check(iss.empty() && lo2.linewidth == 2.5f && lo2.linestyle == LineStyle::Dashed && lo2.errorbar.capsize == 4.0f
                      && lo2.color && lo2.color->r == 1.0f && lo2.color->a == 128.0f / 255.0f,
                  "yaml: a hand-written document sets fields, nested too");

            const LineOptions before;
            LineOptions lo3 = before;
            iss = run("linewidth: abc\nlinestyle: wavy\ncolour: red\nerrorbar:\n  capsiz: 3\n  capsize: \"4\"\nmarker: [1]\n", lo3);
            check(has(iss, "linewidth: expected a number, got 'abc'") && has(iss, "linestyle: unknown value 'wavy'")
                      && has(iss, "unknown keys skipped: colour") && has(iss, "errorbar: unknown keys skipped: capsiz")
                      && has(iss, "errorbar.capsize: expected a number") && has(iss, "marker: expected a name"),
                  "yaml: wrong values and unknown keys are reported by path");
            check(write(lo3) == write(before), "yaml: a rejected value leaves its field as it was");

            LineOptions lo4;
            iss = run("color: red\nname: 7\n", lo4);
            check(iss.empty() && lo4.color && lo4.color->r == Color::Red.r && lo4.color->g == Color::Red.g && lo4.name == "7", "yaml: a color by name; a number read as text for a string");
            iss = run("color: [0.25, 0.5, 0.75]\n", lo4);
            check(iss.empty() && lo4.color && lo4.color->r == 0.25f && lo4.color->b == 0.75f && lo4.color->a == 1.0f, "yaml: a color as [r, g, b]");
            iss = run("color: puce\n", lo4);
            check(has(iss, "color:"), "yaml: an unknown color name is reported");

            QuiverOptions qo;
            qo.amp = 2.0;
            iss = run("amp: null\n", qo);
            check(iss.empty() && !qo.amp, "yaml: null empties an optional");
            iss = run("amp: 3\n", qo);
            check(iss.empty() && qo.amp && *qo.amp == 3.0, "yaml: a value fills an optional");
            QuiverOptions qbase;
            qbase.amp = 1.5;
            QuiverOptions qd;
            qd.amp = std::nullopt;
            check(y::to_node(qd, qbase).find("amp") != nullptr,
                  "yaml: an emptied optional against a set default is written (null)");

            // Numbers: shortest text that reads back exactly, specials included.
            const double ds[] = {0.1, 1.0 / 3.0, 1e-300, 1e300, 123456789.123456789, -0.0, 5e-324,
                                 std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(),
                                 std::numeric_limits<double>::quiet_NaN(), 100000.0, 3.0};
            bool exact = true;
            for (double d : ds) {
                QuiverOptions a;
                a.amp = d;
                QuiverOptions b;
                y::Issues is;
                y::from_node(y::parse(y::emit(y::to_node(a, QuiverOptions{}))), b, is);
                const bool same_d = b.amp && (std::isnan(d) ? std::isnan(*b.amp)
                                                            : (*b.amp == d && std::signbit(*b.amp) == std::signbit(d)));
                exact = exact && is.empty() && same_d;
            }
            check(exact, "yaml: doubles round-trip exactly (incl. -0, denormal, inf, nan)");
            const float fs[] = {0.1f, 1.0f / 3.0f, 1e-30f, 3e38f, 0.5f, 16777217.0f};
            bool fexact = true;
            for (float f : fs) {
                HeatmapOptions a;
                a.vmin = f;
                HeatmapOptions b;
                y::Issues is;
                y::from_node(y::parse(y::emit(y::to_node(a, HeatmapOptions{}))), b, is);
                fexact = fexact && is.empty() && b.vmin == f;
            }
            check(fexact, "yaml: floats round-trip exactly");
            LineOptions thin;
            thin.linewidth = 0.1f;
            check(y::emit(y::to_node(thin, LineOptions{})).find("linewidth: 0.1\n") != std::string::npos,
                  "yaml: a float is written in its shortest form, not 0.10000000149");

            // Color: hex for multiples of 1/255, a list otherwise.
            LineOptions c1;
            c1.color = Color::from_hex(0x336699);
            LineOptions c2;
            c2.color = {0.3f, 0.6f, 0.9f, 1.0f};
            const std::string t1 = y::emit(y::to_node(c1, LineOptions{}));
            const std::string t2 = y::emit(y::to_node(c2, LineOptions{}));
            check(t1.find("color: \"#336699\"") != std::string::npos && t2.find("color: [") != std::string::npos,
                  "yaml: a color is hex when exact, a list when not");

            // Data never goes in a style.
            ScatterOptions so;
            so.sizes = {1, 2, 3};
            so.hint_labels = {"a", "b"};
            so.size = 9.0f;
            const y::Node sn = y::to_node(so, ScatterOptions{});
            check(!sn.find("sizes") && !sn.find("hint_labels") && sn.find("size"), "yaml: per-point arrays are not written");
            BarOptions bo;
            bo.bottom = {1, 2};
            bo.widths = {1, 2};
            bo.colors = {Color::Red, Color::Blue};
            const auto bar_node = y::to_node(bo, BarOptions{});
            check(!bar_node.find("widths") && !bar_node.find("colors"), "yaml: bar widths and colors are data");
            Bar3DOptions b3;
            b3.bottom = 5.0f;
            check(!y::to_node(bo, BarOptions{}).find("bottom") && y::to_node(b3, Bar3DOptions{}).find("bottom"),
                  "yaml: bottom is data in bar() and a number in bar3d()");

            // Shape errors do not throw.
            LineOptions lo5;
            iss = run("- 1\n- 2\n", lo5);
            check(has(iss, "expected a mapping"), "yaml: a list where a mapping belongs is reported");
            iss = run("errorbar: 3\n", lo5);
            check(has(iss, "errorbar: expected a mapping"), "yaml: a scalar where a nested struct belongs is reported");
            iss = run("", lo5);
            check(iss.empty(), "yaml: an empty document changes nothing");

            // Strings that look like other types come back as strings.
            LineOptions lo6;
            lo6.name = "1.5";
            LineOptions lo7;
            y::Issues is7;
            const std::string t6 = y::emit(y::to_node(lo6, LineOptions{}));
            y::from_node(y::parse(t6), lo7, is7);
            check(t6.find("name: \"1.5\"") != std::string::npos && lo7.name == "1.5" && is7.empty(),
                  "yaml: a number-like string is quoted and returns as that string");

            // Lists of colors and of strings.
            StackOptions st;
            st.colors = {Color::Red, {0.3f, 0.6f, 0.9f, 1.0f}};
            st.names = {"a b", "", "true"};
            StackOptions st2;
            y::Issues is8;
            y::from_node(y::parse(y::emit(y::to_node(st, StackOptions{}))), st2, is8);
            check(is8.empty() && st2.colors.size() == 2 && st2.colors[0].r == Color::Red.r && st2.colors[1].g == 0.6f && st2.names == st.names, "yaml: lists of colors and of strings");
        }
    }
} // namespace lt
