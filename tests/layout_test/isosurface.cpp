// Isosurface extraction: level, gradient, welding and topology on both kinds of input.
#include "layout_test.h"
#include "isosurface.h"

#include <array>
#include <map>

namespace lt {
    namespace {
        using namespace sextant;
        using Index = std::size_t;

        bool normals_match(const IsosurfaceMesh& mesh, auto gradient, double min_cos = 1.0 - 1e-12) {
            if (mesh.positions.empty() || mesh.normals.size() != mesh.positions.size()) return false;
            for (Index i = 0; i < mesh.positions.size(); ++i) {
                const Vec3 n = mesh.normals[i];
                if (!(std::abs(length(n) - 1.0) < 1e-12 &&
                      dot(n, normalize(gradient(mesh.positions[i]))) >= min_cos)) return false;
            }
            return true;
        }

        // Count by index, not by coordinates: an unwelded seam is a boundary too.
        bool closed(const IsosurfaceMesh& mesh, int euler, auto gradient) {
            if (mesh.tri.empty() || mesh.tri.size() % 3 != 0) return false;
            struct Incidence { int count = 0, balance = 0; };
            std::map<std::pair<Index, Index>, Incidence> edges;
            std::set<std::array<Index, 3>> faces;
            std::set<std::array<double, 3>> points;
            for (Vec3 p : mesh.positions) points.insert({p.x, p.y, p.z});
            if (points.size() != mesh.positions.size()) return false;
            std::vector<bool> used(points.size());
            for (Index i = 0; i < mesh.tri.size(); i += 3) {
                for (Index j = 0; j < 3; ++j) {
                    const Index a = mesh.tri[i + j], b = mesh.tri[i + (j + 1) % 3];
                    if (a == b || a >= used.size()) return false;
                    used[a] = true;
                    auto& edge = edges[std::minmax(a, b)];
                    ++edge.count;
                    edge.balance += a < b ? 1 : -1;
                }
                const Vec3 a = mesh.positions[mesh.tri[i]], b = mesh.positions[mesh.tri[i + 1]];
                const Vec3 c = mesh.positions[mesh.tri[i + 2]];
                std::array<Index, 3> face{mesh.tri[i], mesh.tri[i + 1], mesh.tri[i + 2]};
                std::sort(face.begin(), face.end());
                if (!faces.insert(face).second) return false;
                if (!(dot(cross(b - a, c - a), gradient((a + b + c) * (1.0 / 3))) > 0)) return false;
            }
            return std::ranges::all_of(used, [](bool v) { return v; }) &&
                   std::ranges::all_of(edges, [](const auto& e) {
                       return e.second.count == 2 && e.second.balance == 0;
                   }) &&
                   static_cast<int>(points.size() + mesh.tri.size() / 3) - static_cast<int>(edges.size()) == euler;
        }

        void shells(bool torus) {
            // The sphere passes exactly through samples, including all six poles.
            const double radius = torus ? 5.25 : 9.0;
            const double level = radius * radius;
            const double major = torus ? 12.0 : 0.0;
            const auto field = [=](double x, double y, double z) {
                const double d = std::hypot(x, y) - major;
                return torus ? d * d + z * z : x * x + y * y + z * z;
            };
            const auto gradient = [=](Vec3 p) {
                const double f = torus ? 1.0 - major / std::hypot(p.x, p.y) : 1.0;
                return Vec3{p.x * f, p.y * f, p.z};
            };
            std::vector<double> xy, z, px, py, pz, values;
            const int extent = torus ? 19 : 11;
            for (int i = -extent; i <= extent; ++i) xy.push_back(i);
            for (int k = -11; k <= 11; ++k) z.push_back(k);
            for (double a : xy) for (double b : xy) for (double c : z) {
                px.push_back(a);
                py.push_back(b);
                pz.push_back(c);
                values.push_back(field(a, b, c));
            }

            // An explicit fan around the cube diagonal. Alternate the winding to
            // exercise signed determinants independently of the grid extractor.
            std::vector<std::uint32_t> tets;
            const auto dx = static_cast<std::uint32_t>(xy.size() * z.size());
            const auto dy = static_cast<std::uint32_t>(z.size());
            const std::uint32_t ring[]{dx, dx + dy, dy, dy + 1, 1, dx + 1, dx};
            for (std::uint32_t a = 0; a + dx + dy + 1 < values.size(); ++a) {
                if (a % dy == dy - 1 || a % dx >= dx - dy) continue;
                for (int j = 0; j < 6; ++j) {
                    tets.insert(tets.end(), {a, a + dx + dy + 1, a + ring[j], a + ring[j + 1]});
                    if (j % 2) std::swap(tets.back(), tets[tets.size() - 2]);
                }
            }

            // Each unit-grid edge of a Freudenthal tetrahedron runs from the
            // componentwise floor to the ceil. Recover the fraction independently
            // from each nonconstant coordinate, including on a body diagonal.
            const auto on_edge = [&](Vec3 p) {
                const Vec3 a{std::floor(p.x), std::floor(p.y), std::floor(p.z)};
                const Vec3 b{std::ceil(p.x), std::ceil(p.y), std::ceil(p.z)};
                const double t = std::max({p.x - a.x, p.y - a.y, p.z - a.z});
                return length(p - (a + (b - a) * t)) < 1e-11 &&
                       std::abs(std::lerp(field(a.x, a.y, a.z), field(b.x, b.y, b.z), t) - level) < 1e-11;
            };
            // Trilinear interpolation agrees with edge interpolation even on
            // diagonals for the separable sphere. For the torus only the xy
            // mixed derivative contributes: |f_xy| <= major/r, error <= |f_xy|/4
            // on a unit diagonal (r > 5 throughout the crossed cells).
            const auto on_level = [&](Vec3 p) {
                const double x = std::floor(p.x), y = std::floor(p.y), w = std::floor(p.z);
                const auto row = [&](double b, double c) {
                    return std::lerp(field(x, b, c), field(x + 1, b, c), p.x - x);
                };
                const auto plane = [&](double c) {
                    return std::lerp(row(y, c), row(y + 1, c), p.y - y);
                };
                const double v = std::lerp(plane(w), plane(w + 1), p.z - w);
                return std::abs(v - level) < (torus ? 0.6 : 1e-11);
            };
            for (bool tet : {false, true}) {
                const auto mesh = tet ? extract_isosurface_tet(px, py, pz, values, tets, level)
                                      : extract_isosurface(xy, xy, z, values, level);
                const std::string label = std::string(tet ? "tet " : "grid ") + (torus ? "torus: " : "sphere: ");
                check(closed(mesh, torus ? 0 : 2, gradient),
                      label + "closed and outward, no duplicate points or faces, correct Euler count");
                const auto spans = [&](double Vec3::*axis, double limit) {
                    if (mesh.positions.empty()) return false;
                    const auto [lo, hi] = std::ranges::minmax_element(mesh.positions, {}, axis);
                    return std::abs((*lo).*axis + limit) <= 1 && std::abs((*hi).*axis - limit) <= 1;
                };
                check(spans(&Vec3::x, major + radius) && spans(&Vec3::y, major + radius) && spans(&Vec3::z, radius),
                      label + "reaches all six analytic extrema within one grid cell");
                check(!mesh.positions.empty() && std::ranges::all_of(mesh.positions, on_edge),
                      label + "every vertex is a linear crossing on a tetrahedron edge");
                if (!tet) check(!mesh.positions.empty() && std::ranges::all_of(mesh.positions, on_level),
                                label + "trilinear level within the diagonal interpolation bound");
                check(normals_match(mesh, gradient, 0.999), label + "unit normals within 2.6 degrees of increasing field");
            }
        }

        void grid() {
            const std::vector<double> x{5, 3, 1, -2}, y{0, 0.25, 1}, z{4, 2};
            std::vector<double> values;
            for (double a : x) for (double b : y) for (double c : z)
                values.push_back(a * a + 2 * b - c);
            // Only the interval [3,1] crosses. Its squared term interpolates
            // to 4x-3. Unequal steps on the right must still give d(x^2)/dx=2x.
            const auto mesh = extract_isosurface(x, y, z, values, 5.0);
            check(!mesh.positions.empty() && std::ranges::all_of(mesh.positions, [](Vec3 p) {
                return std::abs(4 * p.x - 3 + 2 * p.y - p.z - 5) < 1e-12;
            }), "grid: x slowest, descending uneven axes, crossings in data coordinates");
            check(normals_match(mesh, [](Vec3 p) { return Vec3{2 * p.x, 2, -1}; }),
                  "grid: interpolate central and one-sided derivatives before normalizing");
            const auto faces_up = [](const IsosurfaceMesh& m) {
                if (m.tri.empty()) return false;
                for (Index i = 0; i < m.tri.size(); i += 3) {
                    const Vec3 a = m.positions[m.tri[i]], b = m.positions[m.tri[i + 1]];
                    const Vec3 c = m.positions[m.tri[i + 2]];
                    if (!(dot(cross(b - a, c - a), m.normals[m.tri[i]]) > 0)) return false;
                }
                return true;
            };
            check(faces_up(mesh), "grid: winding faces increasing values with one descending axis");
            const std::vector<double> rz{2, 4};
            std::vector<double> flipped;
            for (double a : x) for (double b : y) for (double c : rz)
                flipped.push_back(a * a + 2 * b - c);
            check(faces_up(extract_isosurface(x, y, rz, flipped, 5.0)),
                  "grid: winding faces increasing values with an even number of descending axes");
            check(extract_isosurface(x, y, z, values, 40).tri.empty(), "grid: a level outside the field draws nothing");

            const std::vector<double> axis{0, 1, 2, 3}, heights{0, 1};
            values.clear();
            for (int i = 0; i < 16; ++i) values.insert(values.end(), {0, 1});
            const auto sheet = extract_isosurface(axis, axis, heights, values, 0.5);
            check(sheet.positions.size() == 49 && sheet.tri.size() == 9 * 8 * 3,
                  "grid: nine adjacent cubes share all half-step crossings of the horizontal sheet");
            values[10] = std::numeric_limits<double>::quiet_NaN(); // (1,1,0)
            const auto hole = extract_isosurface(axis, axis, heights, values, 0.5);
            check(hole.tri.size() == 5 * 8 * 3 && std::ranges::all_of(hole.positions, [](Vec3 p) {
                return p.x >= 2 || p.y >= 2;
            }), "grid: a NaN removes all four incident cubes, not just the touching tetrahedra");
            check(normals_match(hole, [](Vec3) { return Vec3{0, 0, 1}; }),
                  "grid: a NaN outside a retained cube does not poison its normals");
        }

        void exact_faces() {
            const std::vector<double> axis{0, 1};
            const std::vector<double> x{0, 1, 0, 0, 0}, y{0, 0, 1, 0, 0}, z{0, 0, 0, 1, -1};
            const std::vector<std::uint32_t> tets{0, 1, 2, 3, 4, 2, 1, 0};
            for (double sign : {1.0, -1.0}) {
                const std::vector<double> grid_values{0, sign, 0, sign, 0, sign, 0, sign};
                const auto sheet = extract_isosurface(axis, axis, axis, grid_values, 0);
                const auto plane = [](Vec3 p) { return p.z == 0; };
                check(sheet.tri.size() == 6 && sheet.positions.size() == 4 &&
                      std::ranges::all_of(sheet.positions, plane) &&
                      normals_match(sheet, [=](Vec3) { return Vec3{0, 0, sign}; }),
                      "grid: the bottom face is drawn for both z and -z");
                const std::vector<double> values{0, 0, 0, sign, sign};
                const auto face = extract_isosurface_tet(x, y, z, values, tets, 0);
                check(face.tri.size() == 3 && face.positions.size() == 3 &&
                      std::ranges::all_of(face.positions, plane),
                      "tet: an exact shared face appears once with both tips above or both below");
            }
        }

        void uneven_steps() {
            std::vector<double> x{-0x1p54, 0, 1};
            const std::vector<double> axis{0, 1};
            for (int direction = 0; direction < 2; ++direction) {
                std::vector<double> values;
                for (double a : x) for (double b : axis) values.insert(values.end(), 2, a * a + b);
                const auto mesh = extract_isosurface(x, axis, axis, values, 0.5);
                int hits = 0;
                bool vertical = true;
                for (Index i = 0; i < mesh.positions.size(); ++i) {
                    if (mesh.positions[i].x != 0) continue;
                    ++hits;
                    vertical &= length(mesh.normals[i] - Vec3{0, 1, 0}) < 1e-12;
                }
                check(hits > 0 && vertical, "grid: x^2+y has zero x derivative at 0 even with a 2^54 step ratio");
                std::reverse(x.begin(), x.end());
            }
        }

        void tet_geometry() {
            // The first three points are collinear, but expanding the determinant
            // against the fourth leaves roundoff. Only the last tet has volume.
            const std::vector<double> x{0, 1, 2, 0, 1}, y{0, 1, 2, 0.1, 0}, z{0, 1, 2, 1, 1};
            const std::vector<double> values{0, 1, 1, 1, 1};
            const std::vector<std::uint32_t> tets{0, 1, 2, 3, 0, 1, 3, 1, 0, 1, 3, 4};
            const auto mesh = extract_isosurface_tet(x, y, z, values, tets, 0.5);
            check(mesh.tri.size() == 3 && mesh.positions.size() == 3 &&
                  std::ranges::all_of(mesh.positions, [](Vec3 p) { return p.z == 0.5; }),
                  "tet: flat and repeated-index neighbours leave only the valid triangle");
            check(normals_match(mesh, [](Vec3) { return Vec3{0, 0, 1}; }),
                  "tet: flat neighbours contribute nothing to the valid gradient");

            std::vector<std::uint32_t> tet{0, 1, 2, 3};
            const double h = 0x1p-25;
            const std::vector<double> tx{0, 1, 1, 1}, ty{0, 0, h, 0}, tz{0, 0, 0, h}, tf{0, 1, 1, 1};
            int dropped = 0;
            do {
                if (extract_isosurface_tet(tx, ty, tz, tf, tet, 0.5).tri.empty()) ++dropped;
            } while (std::next_permutation(tet.begin(), tet.end()));
            check(dropped == 24, "tet: the same nearly flat tetrahedron is dropped in all 24 vertex orders");

            const auto balanced = [](const IsosurfaceMesh& quad) {
                const auto& q = quad.tri;
                if (q.size() != 6) return false;
                int opposed = 0;
                for (Index i = 0; i < 3; ++i) for (Index j = 0; j < 3; ++j)
                    if (q[i] == q[3 + (j + 1) % 3] && q[(i + 1) % 3] == q[3 + j]) ++opposed;
                return opposed == 1;
            };
            const double s = 1e-110;
            const std::vector<double> sx{0, s, 0, 0}, sy{0, 0, s, 0}, sz{0, 0, 0, s}, f{-1, -1, 1, 1};
            check(balanced(extract_isosurface_tet(sx, sy, sz, f, tet, 0)),
                  "tet: both halves traverse their shared diagonal in opposite directions at 1e-110");
            const double d = 0x1p-60;
            const std::vector<double> rx{0, 1, 0, 0}, ry{1, 1, 2, 1}, rz{0, 0, 0, 1}, rf{-d, -d, 1, d};
            check(balanced(extract_isosurface_tet(rx, ry, rz, rf, tet, 0)),
                  "tet: diagonal stays balanced when a crossing rounds onto the low tip");
        }

        void scales() {
            const std::vector<double> axis{0, 1};
            const std::vector<double> large{-1e308, -1e308, -1e308, -1e308, 1e308, 1e308, 1e308, 1e308};
            const auto sheet = extract_isosurface(axis, axis, axis, large, 0);
            check(normals_match(sheet, [](Vec3) { return Vec3{1, 0, 0}; }) &&
                  std::ranges::all_of(sheet.positions, [](Vec3 p) { return p.x == 0.5; }),
                  "grid: finite samples can straddle a level by more than the largest double");

            const std::vector<std::uint32_t> tet{0, 1, 2, 3};
            const std::vector<double> values{1e-17, -1, -1, -1};
            for (double s : {1.0, 1e-110, 1e110, 0x1p-1022}) {
                const std::vector<double> x{0, s, 0, 0}, y{0, 0, s, 0}, z{0, 0, 0, s};
                const auto mesh = extract_isosurface_tet(x, y, z, values, tet, 0);
                check(mesh.tri.size() == 3 && normals_match(mesh, [](Vec3) { return Vec3{-1, -1, -1}; }) &&
                      std::ranges::all_of(mesh.positions, [=](Vec3 p) {
                          // At the smallest scale even the expected displacement rounds to zero.
                          return std::abs((p.x + p.y + p.z) / s - (s * 1e-17) / s) < 1e-30;
                      }), "tet: a crossing close to a sample survives coordinate scale " + std::to_string(std::ilogb(s)) + " (base 2)");
            }
        }

        void tetrahedra() {
            const std::vector<double> x{0, 1, 0, 0, 0}, y{0, 0, 1, 0, 0}, z{0, 0, 0, 1, -3};
            const std::vector<std::uint32_t> tets{0, 1, 2, 3, 2, 0, 1, 4};
            std::vector<double> values{0, 1, 2, 3, 3};
            const auto mesh = extract_isosurface_tet(x, y, z, values, tets, 0.5);
            check(mesh.tri.size() == 6 && mesh.positions.size() == 4 &&
                  std::ranges::all_of(mesh.positions, [](Vec3 p) {
                      return std::abs(p.x + 2 * p.y + (p.z > 0 ? 3 * p.z : -p.z) - 0.5) < 1e-12;
                  }), "tet: linear level in each tetrahedron, the shared edge welded despite opposite winding");
            // Gradients (1,2,3) and (1,2,-1) with volumes 1:3 give (1,2,0)
            // on the shared face. The two remaining crossings are 1/6 out.
            check(normals_match(mesh, [](Vec3 p) { return Vec3{1, 2, p.z > 0 ? 3 * p.z : p.z / 3}; }),
                  "tet: weight raw gradients by absolute volume, then interpolate along the edge");
            auto far_x = x, far_y = y, far_z = z, far_values = values;
            far_x.push_back(1e110);
            far_y.push_back(0);
            far_z.push_back(0);
            far_values.push_back(0);
            const auto distant = extract_isosurface_tet(far_x, far_y, far_z, far_values, tets, 0.5);
            const auto same = [](Vec3 a, Vec3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
            check(!mesh.tri.empty() && mesh.tri == distant.tri &&
                  std::ranges::equal(mesh.positions, distant.positions, same) &&
                  std::ranges::equal(mesh.normals, distant.normals, same),
                  "tet: an unused distant point changes neither geometry nor volume-weighted normals");
            values[4] = std::numeric_limits<double>::quiet_NaN();
            const auto half = extract_isosurface_tet(x, y, z, values, tets, 0.5);
            check(half.tri.size() == 3 && half.positions.size() == 3 &&
                  normals_match(half, [](Vec3) { return Vec3{1, 2, 3}; }),
                  "tet: a NaN removes just its tetrahedron from geometry and gradients");
            values = {1, 1, 1, 0, 0};
            const auto face = extract_isosurface_tet(x, y, z, values, tets, 1);
            check(face.tri.size() == 3 && face.positions.size() == 3,
                  "tet: an exact shared face appears once");
            values = {1, 0, 0, 0, 0};
            const auto point = extract_isosurface_tet(x, y, z, values, tets, 1);
            check(point.tri.empty() && point.positions.empty(), "tet: a point contact leaves no collapsed face or stray vertex");
        }
    } // namespace

    void test_isosurface() {
        grid();
        exact_faces();
        uneven_steps();
        tet_geometry();
        tetrahedra();
        scales();
        shells(false);
        shells(true);
    }
} // namespace lt
