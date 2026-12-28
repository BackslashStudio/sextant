// Isosurface extraction: level, gradient, welding and topology on both kinds of input.
#include "layout_test.h"
#include "isosurface.h"
#include "delaunay.h"
#include "figure_impl.h"
#include "hint.h"
#include "renderer/surface_tri.h"

#include <array>
#include <map>
#include <random>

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

        std::vector<std::uint32_t> mesh_points(const std::vector<Vec3>& points, double scale = 1, double offset = 0) {
            std::vector<double> x, y, z;
            for (Vec3 p : points) {
                x.push_back(offset + scale * p.x);
                y.push_back(offset + scale * p.y);
                z.push_back(offset + scale * p.z);
            }
            return delaunay_tetrahedralize(x, y, z);
        }

        // Check in the fixture's units even when the input's volume would
        // overflow or underflow. The hull volumes below are known analytically.
        bool valid_tetrahedra(const std::vector<Vec3>& points, double volume, const std::vector<std::uint32_t>& tets) {
            if (tets.empty() || tets.size() % 4 != 0) return false;
            std::vector<bool> used(points.size());
            for (Index i : tets) {
                if (i >= points.size()) return false;
                used[i] = true;
            }
            std::set<std::array<double, 3>> distinct;
            for (Index i = 0; i < points.size(); ++i) {
                const Vec3 p = points[i];
                if (used[i] != distinct.insert({p.x, p.y, p.z}).second) return false;
            }
            using Face = std::array<Index, 3>;
            std::map<Face, std::vector<Index>> opposite;
            double sum = 0;
            for (Index i = 0; i < tets.size(); i += 4) {
                const Vec3 a = points[tets[i]], u = points[tets[i + 1]] - a;
                const Vec3 v = points[tets[i + 2]] - a, w = points[tets[i + 3]] - a;
                const double det = dot(u, cross(v, w));
                if (!(det > 0)) return false;
                sum += det / 6;
                // Solve the three bisector equations for the circumcentre.
                const Vec3 centre = a + (cross(v, w) * dot(u, u) + cross(w, u) * dot(v, v) +
                                         cross(u, v) * dot(w, w)) * (0.5 / det);
                const double radius = length(centre - a);
                for (Vec3 p : points)
                    if (length(centre - p) < radius - 1e-10 * std::max(1.0, radius)) return false;
                for (Index j = 0; j < 4; ++j) {
                    Face face{tets[i + (j + 1) % 4], tets[i + (j + 2) % 4], tets[i + (j + 3) % 4]};
                    std::sort(face.begin(), face.end());
                    opposite[face].push_back(tets[i + j]);
                }
            }
            if (std::abs(sum - volume) > 1e-12 * volume) return false;
            for (const auto& [face, tips] : opposite) {
                const Vec3 a = points[face[0]];
                const Vec3 normal = cross(points[face[1]] - a, points[face[2]] - a);
                const auto side = [&](Vec3 p) { return dot(normal, p - a); };
                const double first = side(points[tips[0]]);
                if (tips.size() == 2) {
                    if (first * side(points[tips[1]]) >= 0) return false;
                } else if (tips.size() == 1) {
                    // A single owner is legal only on a supporting plane.
                    for (Vec3 p : points)
                        if (std::copysign(1.0, first) * side(p) < -1e-13 * length(normal)) return false;
                } else return false;
            }
            return true;
        }

        bool delaunay_mesh(const std::vector<Vec3>& points, double volume, double scale = 1, double offset = 0) {
            return valid_tetrahedra(points, volume, mesh_points(points, scale, offset));
        }

        void delaunay3d() {
            std::vector<Vec3> lattice;
            for (int i = 0; i < 5; ++i) for (int j = 0; j < 5; ++j) for (int k = 0; k < 5; ++k)
                lattice.push_back({0.25 * i, 0.25 * j, 0.25 * k});
            check(delaunay_mesh(lattice, 1), "Delaunay: cospherical grid cubes tile the hull with empty spheres");
            std::mt19937 rng(42);
            std::shuffle(lattice.begin(), lattice.end(), rng);
            check(delaunay_mesh(lattice, 1, 0x1p950, 0x1p996), "Delaunay: shuffled grid at a large offset");
            // Non-binary spacing: coplanar faces still need consistent signs
            // while walking, even where a missing point exposes larger cells.
            std::vector<Vec3> incomplete;
            for (int i = 0; i < 6; ++i) for (int j = 0; j < 6; ++j) for (int k = 0; k < 6; ++k) {
                if (i == 3 && j == 3 && k == 3) continue;
                incomplete.push_back({i / 5., j / 5., k / 5.});
            }
            check(delaunay_mesh(incomplete, 1), "Delaunay: an incomplete grid fills the missing sample's neighbourhood");
            std::mt19937 perturb(1729);
            std::uniform_real_distribution<double> jitter(-1e-12, 1e-12);
            for (Vec3& p : incomplete) {
                if (p.x > 0 && p.x < 1 && p.y > 0 && p.y < 1 && p.z > 0 && p.z < 1)
                    p = p + Vec3{jitter(perturb), jitter(perturb), jitter(perturb)};
            }
            check(delaunay_mesh(incomplete, 1), "Delaunay: tiny perturbations resolve near-cospherical samples");
            std::vector<Vec3> box;
            for (double a : {-1., 0., 2.}) for (double b : {0., 0.1, 0.7, 1.}) for (int k = 0; k < 5; ++k)
                box.push_back({a, b, k / 3.0});
            box.push_back({0, 0.7, 1});
            std::shuffle(box.begin(), box.end(), std::mt19937(731));
            check(delaunay_mesh(box, 4), "Delaunay: shuffled uneven grid retains the first duplicate slot");
            for (Vec3& p : box) if (p.x == 0 && p.y == 0.1 && p.z == 1) p.z = 0.75;
            check(delaunay_mesh(box, 4), "Delaunay: one displaced grid sample preserves empty spheres");

            // The fifth point misses the unit simplex's sphere by z*(z-1)
            // in squared distance. Even one ULP rules out an exact box tie.
            using Tet = std::array<Index, 4>;
            const auto near_box = [](double z) {
                const auto indices = mesh_points({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, z}});
                std::vector<Tet> cells;
                for (Index i = 0; i < indices.size(); i += 4) {
                    Tet cell{indices[i], indices[i + 1], indices[i + 2], indices[i + 3]};
                    std::ranges::sort(cell);
                    cells.push_back(cell);
                }
                std::ranges::sort(cells);
                return cells;
            };
            check(near_box(std::nextafter(1., 0.)) == std::vector<Tet>{{0, 1, 2, 4}, {0, 1, 3, 4}, {0, 2, 3, 4}},
                  "Delaunay: one ULP inside the sphere gives three cells sharing the polar edge");
            check(near_box(std::nextafter(1., 2.)) == std::vector<Tet>{{0, 1, 2, 3}, {1, 2, 3, 4}},
                  "Delaunay: one ULP outside the sphere gives two cells sharing the equatorial face");

            // A triangular bipyramid on the sphere of radius five. Moving a
            // pole tangentially makes it exterior by h^2 in squared distance:
            // the equatorial face survives. Moving an equatorial vertex instead
            // makes the polar edge Delaunay. Both changes round away in 25+h^2.
            for (double h : {0x1p-36, 0x1p-100}) {
                const auto bipyramid = [](double equator, double pole) {
                    return mesh_points({{5, equator, 0}, {-3, 4, 0}, {-3, -4, 0}, {0, 0, 5}, {pole, 0, -5}});
                };
                check(bipyramid(0, h).size() == 8 && bipyramid(h, 0).size() == 12,
                      "Delaunay: opposite near-ties select the equatorial face or the polar edge");
            }
            for (Vec3& p : lattice) p = {p.x + p.y, p.y + p.z, p.z + p.x};
            check(delaunay_mesh(lattice, 2), "Delaunay: tilted coplanar hull facets and collinear edge points");
            const std::vector<Vec3> simplex{{0, 0, 0}, {1, 0, 0}, {0, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 0}};
            check(delaunay_mesh(simplex, 1.0 / 6, 1e-300), "Delaunay: tiny simplex uses first slots without renumbering");
            // The tiny simplex's four corners cannot form a cell: the extra
            // sample inside it needs a complete four-cell star. Its in-sphere
            // determinant underflows in units of the whole cloud.
            const auto cluster = [](double h) {
                return std::vector<Vec3>{{0, 0, 0}, {h, 0, 0}, {0, h, 0}, {0, 0, h}, {h / 4, h / 4, h / 4},
                                         {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
            };
            const auto nested = mesh_points(cluster(0x1p-230));
            // Enlarge the inner simplex for the oracle only. The star scales
            // uniformly, and the six axis points stay cospherical with centre
            // (1+h)/2 on each axis; the interior point stays outside that sphere
            // (squared distance minus squared radius = h*(4-9h)/16).
            check(std::ranges::count(nested, 4u) == 4 && valid_tetrahedra(cluster(0.125), 1.0 / 6, nested),
                  "Delaunay: a complete outward-facing star fills the tiny simplex without overlaps");
            const auto split = mesh_points({{0, 0, 0}, {1e300, 0, 0}, {0, 1e300, 0}, {0, 0, 1e300}, {1e-300, 0, 0}});
            // Every interior position on the edge gives the same two cells.
            check(split.size() == 8 && valid_tetrahedra({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0.5, 0, 0}},
                                                         1.0 / 6, split),
                  "Delaunay: a distinct edge point splits the simplex into two positive cells");
            std::vector<Vec3> cloud;
            for (double a : {0., 1.}) for (double b : {0., 1.}) for (double c : {0., 1.}) cloud.push_back({a, b, c});
            std::uniform_real_distribution<double> sample(0, 1);
            for (int i = 0; i < 150; ++i) cloud.push_back({sample(rng), sample(rng), sample(rng)});
            check(delaunay_mesh(cloud, 1), "Delaunay: scattered samples fill the box, paired interior faces, empty spheres");
            // A shallow dent in the samples is still filled to the top of the box.
            cloud.push_back({0.5, 0.5, 1 - 1e-9});
            check(delaunay_mesh(cloud, 1), "Delaunay: the super vertices do not clip a very large hull circumsphere");
            check(delaunay_mesh({{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}, 4.0 / 3),
                  "Delaunay: cospherical octahedron, no flat equatorial tetrahedron");

            const auto rejects = [](const std::vector<Vec3>& points) {
                try { mesh_points(points); } catch (const std::invalid_argument&) { return true; }
                return false;
            };
            check(rejects({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}) &&
                  rejects({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 0, 0}}), "Delaunay: need four distinct points");
            check(rejects({{0, 0, 0}, {1, 2, 3}, {2, 4, 6}, {3, 6, 9}}), "Delaunay: reject collinear samples");
            check(rejects({{0, 0, 0}, {1, 1, 2}, {0, 1, 1}, {2, 3, 5}, {-1, 1, 0}}) &&
                  rejects({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 1e-15}}), "Delaunay: reject coplanar samples");
            check(rejects({{0, 0, 0}, {0.1, 0.17, 0.3}, {0.3, 0.51, 0.9}, {0.7, 1.19, 2.1}}),
                  "Delaunay: roundoff on a line is not a third dimension");
            check(rejects({{0, 0, 0}, {123456789, 123456787, 246913576}, {876543210, 876543214, 1753086424},
                           {1, 1, 2}}), "Delaunay: a narrow strip on z=x+y is still coplanar");
            constexpr double n = 0x1p28;
            const Vec3 b{n, n + 1, n};
            check(rejects({{0, 0, 0}, b, {n - 2, n, n}, b * 0.5}),
                  "Delaunay: cancelled plane normal retains the low term in N+2");
            // The box diagonal is approximately sqrt(2) for both heights.
            // Probe either side of the thickness threshold in every input order.
            const auto rejection_count = [&](double height) {
                const Vec3 points[]{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, height}};
                std::array<int, 4> order{0, 1, 2, 3};
                int rejected = 0;
                do {
                    if (rejects({points[order[0]], points[order[1]], points[order[2]], points[order[3]]})) ++rejected;
                } while (std::next_permutation(order.begin(), order.end()));
                return rejected;
            };
            check(rejection_count(1.2e-12) == 24, "Delaunay: reject all permutations below the thickness threshold");
            check(rejection_count(1.6e-12) == 0, "Delaunay: accept all permutations above the thickness threshold");
            cloud.push_back({0, std::numeric_limits<double>::quiet_NaN(), 0});
            check(rejects(cloud), "Delaunay: reject non-finite coordinates even with a valid mesh elsewhere");
            bool mismatch = false;
            const std::vector<double> x{0, 1, 0, 0}, y{0, 0, 1, 0}, z{0, 0, 0, 1, 2};
            try { delaunay_tetrahedralize(x, y, z); } catch (const std::invalid_argument&) { mismatch = true; }
            check(mismatch, "Delaunay: reject unequal lengths rather than silently meshing a prefix");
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

        Color plasma(double t);

        void scales() {
            const std::vector<double> axis{0, 1};
            const std::vector<double> large{-1e308, -1e308, -1e308, -1e308, 1e308, 1e308, 1e308, 1e308};
            const auto sheet = extract_isosurface(axis, axis, axis, large, 0);
            check(normals_match(sheet, [](Vec3) { return Vec3{1, 0, 0}; }) &&
                  std::ranges::all_of(sheet.positions, [](Vec3 p) { return p.x == 0.5; }),
                  "grid: finite samples can straddle a level by more than the largest double");
            auto fig = Figure::create({.width = 320, .height = 240});
            auto ax = fig->add_subplot3d(1, 1, 1);
            ax->set_axis_visible(false);
            const auto empty = fig->render_rgba();
            const double levels[]{0};
            ax->isosurface(axis, axis, axis, large, levels, {.colormap = true, .cmap = Colormap::Plasma, .shading = 0});
            const auto mapped = fig->render_rgba();
            ax->set_isosurface_options(0, {.color = plasma(0.5), .shading = 0});
            check(render_differs(empty, mapped) && same_render(mapped, fig->render_rgba()),
                  "colour: level zero maps to the midpoint even when the field span overflows");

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

            // The shade depends on the box's shape alone, not on the units of the axes.
            const auto shade = [](double span) {
                Transform3D tf;
                tf.xmax = tf.ymax = tf.zmax = span;
                return isosurface_shade({0, 0, 0}, {0.6, 0, 0.8}, tf, tf.box_scales(), 1.0);
            };
            check(shade(1) < 0.99f && shade(1e-200) == shade(1) && shade(1e200) == shade(1),
                  "colour: shading is the same on axes spanning 1e-200, 1 and 1e200");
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

        std::string panel_text(const FigureSnapshot& fs);

        void tet_object() {
            auto fig = Figure::create();
            auto ax = fig->add_subplot3d(1, 1, 1);
            ax->set_color_cycle({Color::Red, Color::Blue});
            const std::vector<double> x{0, 20, 0, 0}, y{0, 0, 20, 0}, z{0, 0, 0, 20}, levels{4, -1, 4};
            const std::vector<std::uint32_t> tets{3, 2, 0, 1};
            const double nan = std::numeric_limits<double>::quiet_NaN();
            const double bad[]{0, nan, 0, 0}, flat[]{0, 0, 0, 0}, few[]{0, 1, 2};
            const auto invalid = [](auto call) {
                try { call(); } catch (const std::invalid_argument&) { return true; }
                return false;
            };
            for (const auto& indices : std::vector<std::vector<std::uint32_t>>{{}, {0, 1, 2}, {0, 1, 2, 4}})
                check(invalid([&] { ax->isosurface_tet(x, y, z, z, indices, levels); }), "tet: invalid topology rejected");
            check(invalid([&] { ax->isosurface_tet(few, few, few, few, tets, levels); }) &&
                  invalid([&] { ax->isosurface_tet(x, few, z, z, tets, levels); }) &&
                  invalid([&] { ax->isosurface_tet(x, y, z, few, levels); }) &&
                  invalid([&] { ax->isosurface_tet(bad, y, z, z, tets, levels); }) &&
                  invalid([&] { ax->isosurface_tet(x, y, flat, z, levels); }) &&
                  invalid([&] { ax->isosurface_tet(x, y, z, z, tets, {}); }) &&
                  invalid([&] { ax->isosurface_tet(x, y, z, z, bad); }) && ax->isosurface_tet_count() == 0,
                  "tet: invalid points, values, Delaunay domain or levels add nothing");
            ax->isosurface_tet(x, y, z, z, tets, levels);
            const auto id = ax->last_object();
            const auto data = ax->isosurface_tet_data(0);
            check(data.x == x && data.y == y && data.z == z && data.values == z && data.tets == tets &&
                  data.levels == std::vector<double>{-1, 4} && ax->isosurface_count() == 0 &&
                  ax->xlim().lo == -1 && ax->ylim().hi == 21 && ax->zlim().hi == 21,
                  "tet: explicit topology and sorted unique levels, limits from all points");
            const auto snapshot = [&] { return detail::FigureAccess::impl(*fig).build_figure_snapshot(); };
            const auto fs = snapshot();
            const auto& scene = *fs.axes[0].snap3d();
            const auto text = panel_text(fs);
            check(text.find("Topology") != std::string::npos && text.find("Tetrahedra: 1") != std::string::npos &&
                  text.find("4: 1 triangle") != std::string::npos && text.find("Add level") != std::string::npos &&
                  text.find("4 points") != std::string::npos,
                  "tet: topology and level counts, level controls and point table share the Data tab");
            Transform3D tf;
            tf.xmin = tf.ymin = tf.zmin = -1;
            tf.xmax = tf.ymax = tf.zmax = 21;
            Camera3D cam;
            cam.elevation = 90;
            cam.projection = Projection::Orthographic;
            const Projector3D proj(tf, cam, {0, 0, 400, 400}, 0.1f);
            const auto q = proj.project(1, 1, 4), miss = proj.project(14, 14, 4);
            const auto hit = find_pick3d(scene, proj, q.x, q.y);
            check(hit && hit->kind == PickKind::IsosurfaceTet && hit->element == 1 &&
                  pick_object_id(scene, hit->kind, hit->object) == id &&
                  format_pick3d(scene, *hit) == "x=0, y=0, z=4, level=4" && !find_pick3d(scene, proj, miss.x, miss.y),
                  "tet: pick identifies the level after an empty one and reports the nearest crossing");
            ax->set_isosurface_tet_options(0, {.colormap = true, .colorbar = true, .name = "density", .alpha = 0.4f});
            const auto yaml = fig->style_yaml();
            ax->set_isosurface_tet_options(0, {}).set_isosurface_tet_levels(0, std::span(levels).first(1));
            check(fig->apply_style_yaml(yaml).empty() && ax->isosurface_tet_options(0).alpha == 0.4f &&
                  ax->isosurface_tet_options(0).color && ax->isosurface_tet_options(0).color->r == Color::Red.r &&
                  ax->isosurface_tet_data(0).levels == std::vector<double>{4} &&
                  find_colorbar_requests(*snapshot().axes[0].snap3d()).size() == 1,
                  "tet: style restores the colour scale but not levels");
            ax->set_isosurface_tet_visible(0, false);
            check(!ax->isosurface_tet_visible(0) && ax->xlim().hi == 1, "tet: hidden points do not set limits");
            ax->set_isosurface_tet_visible(0, true).set_isosurface_tet_data(0, x, y, flat, bad);
            check(ax->isosurface_tet_data(0).tets == tets && std::isnan(ax->isosurface_tet_data(0).values[1]),
                  "tet: same count keeps explicit topology even when moving into a plane");
            const double a[]{0, 20, 0, 0, 2}, b[]{0, 0, 20, 0, 2}, c[]{0, 0, 0, 20, 2};
            ax->set_isosurface_tet_data(0, a, b, c, c);
            const auto split = ax->isosurface_tet_data(0);
            check(split.tets.size() == 16 && split.levels == std::vector<double>{4},
                  "tet: adding an interior point replaces explicit topology by four Delaunay cells, keeping levels");
            ax->set_isosurface_tet_data(0, a, b, a, c);
            check(ax->isosurface_tet_data(0).tets == split.tets, "tet: moving points also keeps generated topology");
            ax->set_isosurface_tet_data(0, data);
            auto broken = split;
            broken.tets.clear();
            check(invalid([&] { ax->set_isosurface_tet_data(0, broken); }) &&
                  invalid([&] { ax->set_isosurface_tet_data(0, a, b, a, c); }) &&
                  invalid([&] { ax->set_isosurface_tet_levels(0, {}); }) && ax->isosurface_tet_data(0).tets == tets &&
                  ax->isosurface_tet_data(0).levels == data.levels && ax->isosurface_tet_data(0).z == z,
                  "tet: struct replaces topology and levels; failed updates leave the field intact");
            check(ax->remove(id) && ax->isosurface_tet_count() == 0 && !ax->remove(id), "tet: remove by original id");
        }

        void tet_sphere() {
            auto fig = Figure::create({.width = 380, .height = 320});
            auto ax = fig->add_subplot3d(1, 1, 1);
            std::vector<double> axis, x, y, z, values;
            for (int i = -5; i <= 5; ++i) axis.push_back(i);
            for (double a : axis) for (double b : axis) for (double c : axis) {
                x.push_back(a); y.push_back(b); z.push_back(c);
                values.push_back(a * a + b * b + c * c);
            }
            const double levels[]{16.5};
            ax->set_axis_visible(false).isosurface_tet(x, y, z, values, levels, {.color = Color::Red, .alpha = 0.5f});
            const auto fs = detail::FigureAccess::impl(*fig).build_figure_snapshot();
            const auto& p = fs.axes[0].snap3d()->isosurface_tets[0];
            const auto sheets = isosurface_levels(p);
            check(sheets.size() == 1, "tet: Delaunay field produces one sheet");
            if (sheets.empty()) return;
            const auto& mesh = *sheets[0].mesh;
            const auto grid_mesh = extract_isosurface(axis, axis, axis, values, levels[0]);
            const auto area = [](const IsosurfaceMesh& m) {
                double sum = 0;
                for (Index i = 0; i < m.tri.size(); i += 3) {
                    const auto a = m.positions[m.tri[i]];
                    sum += length(cross(m.positions[m.tri[i + 1]] - a, m.positions[m.tri[i + 2]] - a)) / 2;
                }
                return sum;
            };
            // Linear interpolation of each squared coordinate over a unit cell errs by at most 1/4.
            check(closed(mesh, 2, [](Vec3 v) { return v; }) && std::ranges::all_of(mesh.positions, [&](Vec3 v) {
                      return std::abs(dot(v, v) - levels[0]) <= 0.75 + 1e-12;
                  }) && std::abs(area(mesh) / area(grid_mesh) - 1) < 0.01,
                  "tet: Delaunay sphere is closed at the grid level with matching area");
            const auto svg = fig->render_svg(SvgExportOptions{}.vectorize());
            check(svg.svg.find("<linearGradient") != std::string::npos && svg.svg.find("<image ") == std::string::npos &&
                  p.meshes->extractions == 1, "tet: vector SVG shades the shared mesh");
            const auto lit = fig->render_rgba();
            ax->set_isosurface_tet_visible(0, false);
            check(render_differs(lit, fig->render_rgba()), "tet: translucent shell draws");
        }

        void grid_pick() {
            auto fig = Figure::create();
            auto ax = fig->add_subplot3d(1, 1, 1);
            const double axis[]{-1, 1}, levels[]{-0.5, 0.25};
            // f = -z. Looking down, the negative level hides the positive one.
            const double field[]{1, -1, 1, -1, 1, -1, 1, -1};
            ax->isosurface(axis, axis, axis, field, levels);
            const auto id = ax->last_object();
            const auto location = ax->find_object(id);
            auto fs = detail::FigureAccess::impl(*fig).build_figure_snapshot();
            auto& scene = *fs.axes[0].snap3d();
            auto& p = scene.isosurfaces[0];
            const auto drawn = isosurface_levels(p);
            Transform3D tf;
            tf.xmin = tf.ymin = tf.zmin = -2;
            tf.xmax = tf.ymax = tf.zmax = 2;
            Camera3D cam;
            cam.elevation = 90;
            cam.projection = Projection::Orthographic;
            const Projector3D proj(tf, cam, {0, 0, 400, 400}, 0.1f);
            const auto q = proj.project(0.95, 0.98, 0);
            const auto hit = find_pick3d(scene, proj, q.x, q.y);
            check(hit && hit->kind == PickKind::Isosurface && location && location->index == 0 &&
                  location->kind == hit->kind &&
                  pick_object_id(scene, hit->kind, hit->object) == id && hit->element == 0 &&
                  format_pick3d(scene, *hit) == "x=1, y=1, z=0.5, level=-0.5",
                  "pick: the front level's index, object and nearest vertex, not the cursor");
            const auto miss = proj.project(1.2, 0, 0);
            check(!find_pick3d(scene, proj, miss.x, miss.y), "pick: outside both sheets misses");
            p.opts.colormap = true;
            p.opts.norm = ColorNorm::log();
            const auto back = find_pick3d(scene, proj, q.x, q.y);
            check(back && back->element == 1 && format_pick3d(scene, *back) == "x=1, y=1, z=-0.25, level=0.25",
                  "pick: log masking exposes the back sheet without renumbering it");
            p.opts.visible = false;
            check(!find_hint3d(scene, proj, q.x, q.y) && drawn.size() == 2 && p.meshes->extractions == 2,
                  "pick: hidden sheets miss and hovering reuses both drawn meshes");

            ax->set_isosurface_options(0, {.colormap = true, .name = "field", .alpha = 0.4f, .shading = 0.8f});
            const auto yaml = fig->style_yaml();
            ax->set_isosurface_options(0, {}).set_isosurface_levels(0, std::span(levels).last(1));
            check(fig->apply_style_yaml(yaml).empty() && ax->isosurface_options(0).colormap &&
                  ax->isosurface_options(0).name == "field" && ax->isosurface_options(0).alpha == 0.4f &&
                  ax->isosurface_options(0).shading == 0.8f &&
                  ax->isosurface_data(0).levels == std::vector<double>{0.25},
                  "style: appearance round-trips without restoring the level list");
        }

        void grid_object() {
            auto fig = Figure::create();
            auto ax = fig->add_subplot3d(1, 1, 1);
            ax->set_color_cycle({Color::Red, Color::Blue});
            const std::vector<double> x{30, 20, 10}, y{-5, 15}, z{12, 13, 32};
            std::vector<double> values(18, 1.0);
            const std::vector<double> levels{8, -1, 8, 4, -1};
            const double nan = std::numeric_limits<double>::quiet_NaN();
            const auto invalid = [](auto call) {
                try { call(); } catch (const std::invalid_argument&) { return true; }
                return false;
            };
            for (const auto& bad : std::vector<std::vector<double>>{{0}, {0, 0, 1}, {0, 2, 1}, {2, nan, 0}})
                check(invalid([&] { ax->isosurface(bad, y, z, values, levels); }), "grid: invalid axis rejected");
            check(invalid([&] { ax->isosurface(x, y, z, x, levels); }), "grid: wrong field length rejected");
            check(invalid([&] { ax->isosurface(x, y, z, values, {}); }), "grid: empty levels rejected");
            const double bad_levels[]{0, nan};
            check(invalid([&] { ax->isosurface(x, y, z, values, bad_levels); }) && ax->isosurface_count() == 0,
                  "grid: non-finite level rejected, no objects added on error");
            ax->isosurface(x, y, z, values, levels);
            const auto id = ax->last_object();
            const auto data = ax->isosurface_data(0);
            check(ax->isosurface_count() == 1 && data.x == x && data.y == y && data.z == z && data.values == values &&
                  data.levels == std::vector<double>{-1, 4, 8}, "grid: one object, levels sorted and unique");
            check(ax->xlim().lo == 9 && ax->xlim().hi == 31 && ax->ylim().lo == -6 && ax->ylim().hi == 16 &&
                  ax->zlim().lo == 11 && ax->zlim().hi == 33, "grid: padded extent even with no crossings");
            ax->set_isosurface_options(0, {.name = "field", .shading = 0.7f, .zorder = 4});
            const auto opts = ax->isosurface_options(0);
            check(opts.color && opts.color->r == Color::Red.r && opts.name == "field" && opts.shading == 0.7f &&
                  opts.zorder == 4, "grid: rejected calls take no cycle colour and option replacement preserves it");
            ax->set_isosurface_visible(0, false);
            check(!ax->isosurface_visible(0) && ax->xlim().lo == 0 && ax->xlim().hi == 1,
                  "grid: hiding removes the field from automatic limits");
            ax->set_isosurface_visible(0, true);
            values[3] = nan;
            ax->set_isosurface_data(0, x, y, z, values);
            check(std::isnan(ax->isosurface_data(0).values[3]) && ax->isosurface_data(0).levels == data.levels,
                  "grid: span replacement takes holes and keeps levels");
            auto replacement = data;
            replacement.levels = {7, 5, 7};
            ax->set_isosurface_data(0, replacement);
            replacement.levels.clear();
            replacement.x[0] = 50;
            check(invalid([&] { ax->set_isosurface_data(0, replacement); }) &&
                  invalid([&] { ax->set_isosurface_data(0, x, y, z, y); }) &&
                  invalid([&] { ax->set_isosurface_levels(0, bad_levels); }) &&
                  ax->isosurface_data(0).levels == std::vector<double>{5, 7} &&
                  ax->isosurface_data(0).x == x && ax->isosurface_data(0).values == data.values,
                  "grid: struct replaces both; bad setters change neither");
            check(ax->remove(id) && ax->isosurface_count() == 0 && !ax->remove(id), "grid: remove by original id");
            bool missing = false;
            try { ax->set_isosurface_levels(0, levels); } catch (const std::out_of_range&) { missing = true; }
            check(missing, "grid: missing object throws out_of_range");
        }

        std::string panel_text(const FigureSnapshot& fs) {
            ImGuiContext* ctx = ImGui::CreateContext();
            ImGui::SetCurrentContext(ctx);
            auto& io = ImGui::GetIO();
            io.DisplaySize = ImVec2(500, 800);
            io.IniFilename = nullptr;
            io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
            io.Fonts->AddFontDefault();
            FigureWindowState st;
            FigureEditBox box;
            auto panel = panel_ctx(fs, box, st);
            ImGui::NewFrame();
            ImGui::SetNextWindowSize(io.DisplaySize);
            ImGui::Begin("Data");
            draw_data_panel(panel, st.data); // settle the tab bar before logging its contents
            ImGui::End();
            ImGui::Render();
            ImGui::NewFrame();
            ImGui::Begin("Data");
            ImGui::LogToBuffer();
            draw_data_panel(panel, st.data);
            const std::string text = ctx->LogBuffer.c_str();
            ImGui::LogFinish();
            ImGui::End();
            ImGui::Render();
            ImGui::DestroyContext(ctx);
            return text;
        }

        void grid_panel(const FigureSnapshot& fs) {
            const auto text = panel_text(fs);
            check(text.find("Grid: 2 x 2 x 2") != std::string::npos &&
                  text.find("Value range: -1 to 1") != std::string::npos &&
                  text.find("-0.5: 8 triangles") != std::string::npos &&
                  text.find("0.5: 8 triangles") != std::string::npos &&
                  text.find("Colour by level") != std::string::npos && text.find("Add level") != std::string::npos,
                  "grid: Data tab reports the grid, field range and both sheet sizes above Appearance");
        }

        Color plasma(double t) {
            const auto* rgb = colormaps::get(Colormap::Plasma) + 4 * static_cast<int>(255 * t);
            return {rgb[0] / 255.0f, rgb[1] / 255.0f, rgb[2] / 255.0f, 1};
        }

        void level_colors() {
            auto fig = Figure::create({.width = 380, .height = 320});
            auto ax = fig->add_subplot3d(1, 1, 1);
            ax->set_axis_visible(false).set_xlim(-1, 1).set_ylim(-1, 1).set_zlim(-1, 1);
            const auto snapshot = [&] { return detail::FigureAccess::impl(*fig).build_figure_snapshot(); };
            const double axis[]{-1, 1}, x[]{-1, 1, 2}, levels[]{1};
            const double inf = std::numeric_limits<double>::infinity();
            const double field[]{-2, -2, -2, -2, 6, 6, 6, 6, inf, inf, inf, inf};
            IsosurfaceOptions opts{.colormap = true, .cmap = Colormap::Plasma, .shading = 0};
            ax->isosurface(x, axis, axis, field, levels, opts);
            const auto single = fig->render_rgba();
            ax->set_isosurface_options(0, {.color = plasma(3.0 / 8), .shading = 0});
            check(same_render(single, fig->render_rgba()), "colour: even one level maps over the finite field, not the levels");
            const double both[]{-1, 1};
            opts.vmin = 0.1f;
            opts.vmax = 10;
            opts.norm = ColorNorm::log();
            ax->set_isosurface_levels(0, both).set_isosurface_options(0, opts);
            const auto logarithmic = fig->render_rgba();
            ax->set_isosurface_levels(0, levels).set_isosurface_options(0, {.color = plasma(0.5), .shading = 0});
            check(render_differs(single, logarithmic) && same_render(logarithmic, fig->render_rgba()),
                  "colour: log uses the declared range and omits the nonpositive sheet");
            opts.colorbar = true;
            opts.name = "density";
            ax->set_isosurface_options(0, opts);
            const auto mapped = snapshot();
            const auto bars = find_colorbar_requests(*mapped.axes[0].snap3d());
            check(bars.size() == 1 && bars[0].name == opts.name && bars[0].vmin == opts.vmin && bars[0].vmax == 10 &&
                  bars[0].cmap == opts.cmap && collect_legend_entries(*mapped.axes[0].snap3d()).empty(),
                  "colour: named log scale, no single-colour key");
            opts.vmin = -1;
            bool rejected = false;
            try { ax->set_isosurface_options(0, opts); } catch (const std::invalid_argument&) { rejected = true; }
            check(rejected && ax->isosurface_options(0).vmin > 0, "colour: invalid norm edit preserves the options");
            ax->set_isosurface_options(0, {.color = Color::Orange, .colorbar = true, .name = "shell"});
            const auto flat = snapshot();
            const auto keys = collect_legend_entries(*flat.axes[0].snap3d());
            check(keys.size() == 1 && keys[0].kind == LegendKind::Bar && keys[0].name == "shell" &&
                  keys[0].color.g == Color::Orange.g && find_colorbar_requests(*flat.axes[0].snap3d()).empty(),
                  "colour: flat swatch but no scale");
        }

        void translucent_shells(bool tet) {
            auto fig = Figure::create({.width = 380, .height = 320});
            auto ax = fig->add_subplot3d(1, 1, 1);
            ax->set_axis_visible(false).set_xlim(-1, 1).set_ylim(-1, 1).set_zlim(-1, 1);
            const double x[]{-1, 1, 1, -1}, y[]{-1, -1, 1, 1}, z[]{0, 0, 0, 0};
            const std::uint32_t tri[]{0, 1, 2, 0, 2, 3};
            ax->surface_tri(x, y, z, tri, {.color = Color::Blue, .alpha = 0.5f, .shading = 0});
            const auto sheet = fig->render_rgba();
            const double axis[]{-1, -0.5, 0, 0.5, 1}, levels[]{0.21, 0.81};
            std::vector<double> px, py, pz, field;
            for (double a : axis) for (double b : axis) for (double c : axis) {
                px.push_back(a); py.push_back(b); pz.push_back(c);
                field.push_back(a * a + b * b + c * c);
            }
            const IsosurfaceOptions opts{.colormap = true, .cmap = Colormap::Plasma, .alpha = 0.4f, .shading = 0};
            std::vector<std::uint32_t> tets;
            if (tet) {
                tets = delaunay_tetrahedralize(px, py, pz);
                ax->isosurface_tet(px, py, pz, field, tets, levels, opts);
            } else ax->isosurface(axis, axis, axis, field, levels, opts);
            const auto shells = fig->render_rgba();
            if (tet) ax->set_isosurface_tet_visible(0, false);
            else ax->set_isosurface_visible(0, false);
            // Independent compositing path: submit the same triangles as two ordinary meshes.
            // With lighting off their face normals don't matter. The plane cuts through both,
            // so the middle pixels require five layers with the blue sheet in the middle.
            for (double level : levels) {
                const auto mesh = tet ? extract_isosurface_tet(px, py, pz, field, tets, level)
                                      : extract_isosurface(axis, axis, axis, field, level);
                SurfaceTriData m;
                for (Vec3 p : mesh.positions) {
                    m.x.push_back(p.x);
                    m.y.push_back(p.y);
                    m.z.push_back(p.z);
                }
                for (auto i : mesh.tri) m.tri.push_back(static_cast<std::uint32_t>(i));
                ax->surface_tri(m.x, m.y, m.z, m.tri, {.color = plasma(level / 3), .alpha = 0.4f, .shading = 0});
            }
            check(render_differs(sheet, shells) && same_render(shells, fig->render_rgba()),
                  std::string(tet ? "tet" : "grid") +
                  ": two translucent levels and an intersecting mesh peel like three explicit meshes");
        }

        void grid_render() {
            constexpr int W = 380, H = 320;
            GLContext ctx({.width = W, .height = H, .title = "layout_test", .visible = false});
            RenderDevice dev;
            DataRenderer renderer;
            auto fig = Figure::create({.width = W, .height = H});
            auto ax = fig->add_subplot3d(1, 1, 1);
            ax->set_axis_visible(false).grid(false).set_xlim(-1, 1).set_ylim(-1, 1).set_zlim(-1, 1);
            ax->set_camera({.azimuth = -60, .elevation = 35, .projection = Projection::Orthographic});
            const auto snapshot = [&] { return detail::FigureAccess::impl(*fig).build_figure_snapshot(); };
            const auto draw = [&](const FigureSnapshot& s) { return render_figure_rgba(dev, renderer, s, W, H); };
            const auto cold = [&] {
                DataRenderer fresh;
                return render_figure_rgba(dev, fresh, snapshot(), W, H);
            };
            const std::vector<double> axis{-1, 1};
            // Two sheets, gradient toward -x. Compare with explicitly triangulated planes:
            // their two-sided face lighting must equal the constant vertex lighting.
            const std::vector<double> v{1, 1, 1, 1, -1, -1, -1, -1}, levels{-0.5, 0.5};
            ax->isosurface(axis, axis, axis, v, levels, {.color = Color::Red, .shading = 1});
            const auto first = snapshot();
            const auto original = draw(first);
            grid_panel(first);
            check(renderer.isosurface_extractions() == 2, "grid: two levels extracted on first draw");
            ax->set_isosurface_visible(0, false);
            check(render_differs(original, cold()), "grid: visible sheets paint the frame");
            const double y[]{-1, 1, 1, -1}, z[]{-1, -1, 1, 1};
            const std::uint32_t tri[]{0, 1, 2, 0, 2, 3};
            for (double a : levels) {
                const double x[]{a, a, a, a};
                ax->surface_tri(x, y, z, tri, {.color = Color::Red, .shading = 1});
            }
            check(same_render(original, cold()), "grid: shaded sheets match two explicit surface_tri planes");
            ax->set_surface_tri_visible(0, false).set_surface_tri_visible(1, false).set_isosurface_visible(0, true);
            ax->set_xlim(-0.7, 1.3);
            auto pan = snapshot();
            pan.data_generation = first.data_generation;
            const auto moved = draw(pan);
            check(render_differs(original, moved) && same_render(moved, cold()) && renderer.isosurface_extractions() == 2,
                  "grid: pan changes projection without extracting");
            const double changed[]{0.9, 0.5, 0.9};
            ax->set_isosurface_levels(0, changed);
            const auto edited = snapshot();
            check(edited.axes[0].snap3d()->isosurfaces[0].values.data() ==
                  first.axes[0].snap3d()->isosurfaces[0].values.data() &&
                  ax->isosurface_data(0).levels == std::vector<double>{0.5, 0.9},
                  "grid: level edit shares the volume across snapshots");
            const auto sheets = draw(edited);
            check(render_differs(moved, sheets) && same_render(sheets, cold()) && renderer.isosurface_extractions() == 3,
                  "grid: one new level extracted even when the retained level changes index");
            const double vy[]{-1, -1, 1, 1, -1, -1, 1, 1};
            ax->set_isosurface_data(0, axis, axis, axis, vy);
            const auto replaced = draw(snapshot());
            check(render_differs(sheets, replaced) && same_render(replaced, cold()) && renderer.isosurface_extractions() == 5,
                  "grid: replacing an equal-sized field re-extracts both levels");

            // Only the centre is below the level. The coarse shell has radial
            // vertex normals that differ markedly from its planar face normals.
            IsosurfaceData sphere;
            sphere.x = sphere.y = sphere.z = {-2, -1, 0, 1, 2};
            sphere.levels = {0.85};
            for (double a : sphere.x) for (double b : sphere.y) for (double c : sphere.z)
                sphere.values.push_back(a * a + b * b + c * c);
            ax->set_xlim(-1, 1).set_isosurface_data(0, sphere);
            const auto shell = snapshot();
            const auto lit = draw(shell);
            // The front octant's y,x,z step order cuts a triangle at -Y, +X
            // and halfway from +X to +Z. Its normals are radial. Orthographic
            // projection preserves barycentric weights, so probe two interior
            // pixels with very different blends of the three vertex shades.
            const auto layout = compute_figure_layout(shell, W, H);
            const auto& proj = layout.cells[0].box3d->proj;
            const auto light = normalize(kBar3DLight);
            const auto interpolated = [&](double wx, double wxz) {
                const auto q = proj.project(0.85 * (wx + wxz / 2), -0.85 * 0.2, 0.85 * wxz / 2);
                const int u = static_cast<int>(q.x), vpx = static_cast<int>(q.y);
                if (u < 0 || u >= W || vpx < 0 || vpx >= H) return false;
                const double shade = -0.2 * light.y + wx * light.x + wxz * (light.x + light.z) / std::sqrt(2.0);
                const double red = lit.pixels[4 * (vpx * W + u)] / 255.0;
                return std::abs(red - Color::Red.r * shade) < 0.02;
            };
            check(interpolated(0.6, 0.2) && interpolated(0.2, 0.6),
                  "grid: interior pixels interpolate unequal vertex shades, not one shade per triangle");
            ax->set_box_aspect({1, 1, 0.5});
            const auto squashed = draw(snapshot());
            check(render_differs(lit, squashed) && same_render(squashed, cold()) && renderer.isosurface_extractions() == 6,
                  "grid: box aspect refreshes vertex shading without extracting");
            ax->set_isosurface_options(0, {.shading = 0});
            const auto unlit = draw(snapshot());
            const auto mesh = extract_isosurface(sphere.x, sphere.y, sphere.z, sphere.values, sphere.levels[0]);
            SurfaceTriData reference;
            for (auto p : mesh.positions) {
                reference.x.push_back(p.x);
                reference.y.push_back(p.y);
                reference.z.push_back(p.z);
            }
            for (auto k : mesh.tri) reference.tri.push_back(static_cast<std::uint32_t>(k));
            ax->set_isosurface_visible(0, false).set_surface_tri_data(0, reference).set_surface_tri_visible(0, true);
            check(render_differs(squashed, cold()), "grid: Gouraud shading differs from flat face lighting");
            ax->set_surface_tri_options(0, {.shading = 0});
            check(same_render(unlit, cold()) && renderer.isosurface_extractions() == 6,
                  "grid: unlit shell matches surface_tri with the same triangles; shading edit reuses mesh");
            ax->set_surface_tri_visible(0, false);
            const auto blank = cold();
            const double outside[]{100};
            ax->set_isosurface_visible(0, true).set_isosurface_levels(0, outside);
            check(render_differs(unlit, blank) && same_render(draw(snapshot()), blank),
                  "grid: changing to a level without crossings leaves no geometry");

            // The last slice has no geometry. Including it in the float anchor
            // would collapse the entire sheet along x.
            const double nan = std::numeric_limits<double>::quiet_NaN();
            const std::vector<double> unit{0, 1};
            ax->set_xlim(0, 1).set_ylim(0, 1).set_zlim(0, 1);
            ax->set_isosurface_data(0, {{0, 1, 1e9}, unit, unit, {0, 0, 1, 1, 0, 0, 1, 1, nan, nan, nan, nan}, {0.5}});
            const auto wide = draw(snapshot());
            ax->set_isosurface_data(0, {unit, unit, unit, {0, 0, 1, 1, 0, 0, 1, 1}, {0.5}});
            const auto narrow = cold();
            check(render_differs(narrow, blank) && same_render(wide, narrow),
                  "grid: a distant unused slice does not collapse a local sheet");

            // A mixed-kind group followed by a line-only group.
            ax->set_surface_tri_visible(1, true).line3d(unit, unit, unit, {.zorder = 1});
            const auto scene = snapshot();
            const auto before = draw(scene);
            const auto extractions = renderer.isosurface_extractions();
            SvgRasterContext raster;
            raster.draw = [&](const RenderSnapshot3D& group, const Projector3D& p, SvgRasterTarget target, float dpi) {
                return render_svg_group(renderer, group, p, target, dpi, 1);
            };
            SvgSaveReport report;
            const auto both = render_figure_svg(scene, W, H, {}, &report, nullptr, raster);
            const auto after = draw(scene);
            check(both.find("<image ") < both.rfind("<image ") && same_render(before, after) &&
                  renderer.isosurface_extractions() == extractions,
                  "grid: a later line-only SVG group does not evict the window mesh");
            const auto vector = SvgExportOptions{}.vectorize();
            const auto doc = render_figure_svg(scene, W, H, vector, &report, nullptr, raster);
            check(!report.raster_fallback && report.warning.empty() && doc.find("<image ") == std::string::npos,
                  "grid: vector isosurfaces don't require a raster group");
            const auto retry = render_figure_svg(scene, W, H, {}, &report);
            check(report.raster_fallback && report.warning.find("isosurface") == std::string::npos && retry == doc,
                  "grid: unavailable rasterization falls back to the complete vector scene");
            // A window holds A. Export a different selection B twice, also
            // exporting B while its outer document is waiting for a raster group.
            // Count calls at extraction, not just misses in the window's GL cache.
            const auto& cache = *scene.axes[0].snap3d()->isosurfaces[0].meshes;
            const auto start = cache.extractions;
            const double other[]{0.25};
            ax->set_isosurface_levels(0, other);
            const auto newer = snapshot();
            int nested = 0;
            raster.axes = {ax.get()};
            raster.draw = [&](const RenderSnapshot3D&, const Projector3D&, SvgRasterTarget, float) {
                if (!render_figure_svg(newer, W, H, vector).empty()) ++nested;
                return RgbaImage{1, 1, {0, 0, 0, 0}};
            };
            for (std::size_t n = 1; n <= 2; ++n) {
                render_figure_svg(newer, W, H, SvgExportOptions{}.vectorize(ax, 0), &report, nullptr, raster);
                check(report.warning.empty() && cache.extractions == start + n,
                      "grid: an export shares B with a nested export, then releases it");
                const auto window = draw(scene);
                check(same_render(before, window) && cache.extractions == start + n,
                      "grid: exporting B does not evict the window's A");
            }
            check(nested == 2, "grid: each document ran one nested export while rendering its raster group");
            ax->set_isosurface_visible(0, false);
            render_figure_svg(snapshot(), W, H, vector, &report);
            check(!report.raster_fallback && report.warning.empty(), "grid: hidden isosurfaces never force rasterization");
        }
    } // namespace

    // A shown figure has a dedicated export renderer. Its SVG groups arrive
    // as separate window submissions, but must age the cache as one document.
    void test_isosurface_windowed() {
        using namespace sextant;
        auto fig = Figure::create({.width = 320, .height = 240});
        auto ax = fig->add_subplot3d(1, 1, 1);
        const double axis[]{0, 1}, field[]{0, 0, 0, 0, 1, 1, 1, 1}, fixed[]{0.1};
        ax->isosurface(axis, axis, axis, field, fixed);
        ax->isosurface(axis, axis, axis, field, fixed, {.zorder = 1});
        fig->show(false);
        bool rendered = true;
        for (double level : {0.2, 0.4, 0.6, 0.2}) {
            ax->set_isosurface_levels(1, std::span(&level, 1));
            const auto result = fig->render_svg(SvgExportOptions{}.raster_res(96));
            rendered &= !result.report.raster_fallback && result.svg.find("<image ") < result.svg.rfind("<image ");
        }
        std::size_t extractions = 0;
        detail::FigureAccess::impl(*fig).render_via_window([&](RenderDevice&, DataRenderer& data) {
            extractions = data.isosurface_extractions();
            return RgbaImage{};
        });
        fig->close();
        // Four if stale meshes accumulate, eight if every group sweeps its peers.
        check(rendered && extractions == 5,
              "grid: SVG exports keep the fixed level but re-extract a retired level on return");
    }

    void test_isosurface() {
        delaunay3d();
        grid_object();
        tet_object();
        tet_sphere();
        grid_pick();
        level_colors();
        translucent_shells(false);
        translucent_shells(true);
        grid_render();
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
