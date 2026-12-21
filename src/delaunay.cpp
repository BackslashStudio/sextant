#include "delaunay.h"
#include "coord_transform3d.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <random>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace sextant {
    namespace {
        struct Pt {
            double x = 0.0, y = 0.0;
        };

        struct Tri {
            std::uint32_t a = 0, b = 0, c = 0; // into the working point array
            bool alive = true;
        };

        double cross2(Pt o, Pt p, Pt q) {
            return (p.x - o.x) * (q.y - o.y) - (p.y - o.y) * (q.x - o.x);
        }

        // Whether `d` is strictly inside the circle through CCW a, b, c (lifted
        // determinant). Strict, so cocircular points (a regular grid) terminate.
        bool in_circumcircle(Pt a, Pt b, Pt c, Pt d) {
            const double ax = a.x - d.x, ay = a.y - d.y;
            const double bx = b.x - d.x, by = b.y - d.y;
            const double cx = c.x - d.x, cy = c.y - d.y;
            const double det = (ax * ax + ay * ay) * (bx * cy - cx * by)
                               - (bx * bx + by * by) * (ax * cy - cx * ay)
                               + (cx * cx + cy * cy) * (ax * by - bx * ay);
            return det > 0.0;
        }
    } // namespace

    bool delaunay_triangulate(std::span<const double> u, std::span<const double> v,
                              std::vector<std::uint32_t>& tri) {
        tri.clear();
        const std::size_t n = std::min(u.size(), v.size());
        if (n < 3) return false;

        // ---- Deduplicate, keeping the caller's indices -------------------------
        // Each distinct point keeps its first caller index. Sorted, with a
        // tolerance relative to the point set's extent.
        double lo_x = std::numeric_limits<double>::max();
        double hi_x = -std::numeric_limits<double>::max();
        double lo_y = std::numeric_limits<double>::max();
        double hi_y = -std::numeric_limits<double>::max();
        for (std::size_t i = 0; i < n; ++i) {
            lo_x = std::min(lo_x, u[i]);
            hi_x = std::max(hi_x, u[i]);
            lo_y = std::min(lo_y, v[i]);
            hi_y = std::max(hi_y, v[i]);
        }
        const double span = std::max(hi_x - lo_x, hi_y - lo_y);
        if (!(span > 0.0)) return false; // every point in one place
        const double eps = span * 1e-12;

        std::vector<std::uint32_t> order(n);
        for (std::size_t i = 0; i < n; ++i) order[i] = static_cast<std::uint32_t>(i);
        std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) {
            if (u[a] != u[b]) return u[a] < u[b];
            if (v[a] != v[b]) return v[a] < v[b];
            return a < b;
        });

        std::vector<Pt> pts; // the distinct points
        std::vector<std::uint32_t> src; // pts[k] is the caller's src[k]
        for (const std::uint32_t i: order) {
            if (!pts.empty() && std::fabs(pts.back().x - u[i]) <= eps
                && std::fabs(pts.back().y - v[i]) <= eps)
                continue;
            pts.push_back({u[i], v[i]});
            src.push_back(i);
        }
        if (pts.size() < 3) return false;

        // ---- The super-triangle ------------------------------------------------
        // Large enough that no real circumcircle reaches its corners.
        const double cx = (lo_x + hi_x) * 0.5;
        const double cy = (lo_y + hi_y) * 0.5;
        const double r = span * 20.0;
        const std::uint32_t s0 = static_cast<std::uint32_t>(pts.size());
        pts.push_back({cx - 2.0 * r, cy - r});
        pts.push_back({cx + 2.0 * r, cy - r});
        pts.push_back({cx, cy + 2.0 * r});

        std::vector<Tri> tris;
        tris.push_back({s0, s0 + 1, s0 + 2, true});

        // ---- Bowyer-Watson -----------------------------------------------------
        std::vector<std::pair<std::uint32_t, std::uint32_t>> edges;
        std::vector<char> shared;
        for (std::uint32_t p = 0; p < s0; ++p) {
            const Pt d = pts[p];
            edges.clear();
            for (Tri& t: tris) {
                if (!t.alive) continue;
                if (!in_circumcircle(pts[t.a], pts[t.b], pts[t.c], d)) continue;
                t.alive = false;
                edges.push_back({t.a, t.b});
                edges.push_back({t.b, t.c});
                edges.push_back({t.c, t.a});
            }
            // The hole boundary: edges of exactly one deleted triangle (compared
            // undirected).
            shared.assign(edges.size(), 0);
            for (std::size_t i = 0; i < edges.size(); ++i)
                for (std::size_t j = i + 1; j < edges.size(); ++j)
                    if ((edges[i].first == edges[j].second && edges[i].second == edges[j].first) ||
                        (edges[i].first == edges[j].first && edges[i].second == edges[j].second)) {
                        shared[i] = 1;
                        shared[j] = 1;
                    }
            for (std::size_t i = 0; i < edges.size(); ++i) {
                if (shared[i]) continue;
                std::uint32_t a = edges[i].first, b = edges[i].second;
                // Ensure CCW winding, as in_circumcircle() requires.
                if (cross2(pts[a], pts[b], d) < 0.0) std::swap(a, b);
                tris.push_back({a, b, p, true});
            }
            // Compact now so the scan stays over live triangles.
            tris.erase(std::remove_if(tris.begin(), tris.end(),
                                      [](const Tri& t) { return !t.alive; }),
                       tris.end());
        }

        // ---- Back to the caller's indices --------------------------------------
        for (const Tri& t: tris) {
            if (!t.alive) continue;
            // Triangles touching the super-triangle are outside the hull.
            if (t.a >= s0 || t.b >= s0 || t.c >= s0) continue;
            // Drop zero-area artefacts of nearly collinear points.
            if (cross2(pts[t.a], pts[t.b], pts[t.c]) == 0.0) continue;
            tri.push_back(src[t.a]);
            tri.push_back(src[t.b]);
            tri.push_back(src[t.c]);
        }
        // Collinear input leaves nothing; the caller throws.
        return !tri.empty();
    }

    namespace {
        using Vertex = std::uint32_t;
        using Corners = std::array<Vertex, 4>;
        using Face = std::array<Vertex, 3>;
        constexpr std::size_t outside = std::numeric_limits<std::size_t>::max();

        // Interleave 21 bits per coordinate for a Morton walk through [-1,1]^3.
        std::uint64_t spread(double x) {
            std::uint64_t bits = static_cast<std::uint64_t>((x + 1) * 0x1p20);
            bits = (bits | bits << 32) & 0x1f00000000ffffULL;
            bits = (bits | bits << 16) & 0x1f0000ff0000ffULL;
            bits = (bits | bits << 8) & 0x100f00f00f00f00fULL;
            bits = (bits | bits << 4) & 0x10c30c30c30c30c3ULL;
            return (bits | bits << 2) & 0x1249249249249249ULL;
        }

        // These predicates require round-to-nearest binary64 arithmetic,
        // without reassociation or implicit contraction. Only explicit
        // std::fma calls should fuse a product and an addition.

        // TwoSum: the exact sum is the rounded result plus its tail.
        double sum_tail(double a, double b, double sum) {
            const double part = sum - a;
            return (a - (sum - part)) + (b - part);
        }

        double product_tail(double a, double b, double product) {
#ifdef __MINGW32__
            // MinGW's software fma can lose bits after cancellation. Use
            // Dekker's split instead, forcing the splitter product to round
            // before subtraction even on targets permitting contraction.
            const auto high = [](double x) {
                const volatile double scaled = 134217729.0 * x; // 2^27 + 1
                return scaled - (scaled - x);
            };
            const double ah = high(a), al = a - ah, bh = high(b), bl = b - bh;
            return al * bl - (((product - ah * bh) - al * bh) - ah * bl);
#else
            return std::fma(a, b, -product);
#endif
        }

        // Slow path for uncertain determinant signs. Keep the rounding residual
        // of each sum (TwoSum) and product in increasing order of magnitude.
        // Rounding a near tie differently on opposite sides of a coplanar face
        // would leave a flat tetrahedron, even if each error were tiny.
        struct Expansion {
            // Carry the exponent separately: even a representable volume
            // can give an underflowing fifth-degree sphere determinant.
            struct Term {
                double fraction;
                int exponent;

                Term(double x = 0, int shift = 0) {
                    fraction = std::frexp(x, &exponent);
                    exponent += shift;
                }
            };
            std::vector<Term> terms;

            void add(Term value) {
                if (value.fraction == 0) return;
                std::size_t n = 0;
                for (Term term : terms) {
                    if (value.fraction == 0) {
                        value = term;
                        continue;
                    }
                    if (value.exponent < term.exponent) std::swap(value, term);
                    const int shift = term.exponent - value.exponent;
                    if (shift < -54) {
                        terms[n++] = term; // disjoint mantissas
                        continue;
                    }
                    const double a = value.fraction, b = std::ldexp(term.fraction, shift);
                    const double sum = a + b, error = sum_tail(a, b, sum);
                    if (error != 0) terms[n++] = Term(error, value.exponent);
                    value = Term(sum, value.exponent);
                }
                terms.resize(n);
                if (value.fraction != 0) terms.push_back(value);
            }

            Expansion(double value = 0, int shift = 0) { add(Term(value, shift)); }
            double value() const {
                // The last term determines the sign, but after cancellation
                // the lower terms can still affect the direction of a normal.
                double sum = 0;
                for (Term term : terms) sum += std::ldexp(term.fraction, term.exponent);
                return sum;
            }
            double sign() const { return terms.empty() ? 0 : terms.back().fraction; }

            friend Expansion operator+(Expansion a, const Expansion& b) {
                for (Term term : b.terms) a.add(term);
                return a;
            }
            friend Expansion operator-(Expansion a, const Expansion& b) {
                for (Term term : b.terms) {
                    term.fraction = -term.fraction;
                    a.add(term);
                }
                return a;
            }
            friend Expansion operator*(const Expansion& a, const Expansion& b) {
                Expansion result;
                for (Term x : a.terms) for (Term y : b.terms) {
                    const double product = x.fraction * y.fraction;
                    const int shift = x.exponent + y.exponent;
                    result.add(Term(product_tail(x.fraction, y.fraction, product), shift));
                    result.add(Term(product, shift));
                }
                return result;
            }
        };

        // Most exact ties need just a handful of terms. In the normal
        // range we can accumulate them directly on the stack; if any sum
        // spills, propagate that flag and repeat with unbounded expansions.
        struct ShortExpansion {
            double terms[16]{};
            unsigned size = 0;
            bool spilled = false;

            ShortExpansion(double value = 0) {
                if (value != 0) terms[size++] = value;
            }
            void add(double value) {
                if (value == 0) return;
                unsigned n = 0;
                for (unsigned i = 0; i < size; ++i) {
                    const double sum = value + terms[i], tail = sum_tail(value, terms[i], sum);
                    if (tail != 0) terms[n++] = tail;
                    value = sum;
                }
                size = n;
                if (value == 0) return;
                if (size == std::size(terms)) spilled = true;
                else terms[size++] = value;
            }
            double sign() const { return size ? terms[size - 1] : 0; }
            friend ShortExpansion operator+(ShortExpansion a, const ShortExpansion& b) {
                a.spilled |= b.spilled;
                for (unsigned i = 0; i < b.size; ++i) a.add(b.terms[i]);
                return a;
            }
            friend ShortExpansion operator-(ShortExpansion a, const ShortExpansion& b) {
                a.spilled |= b.spilled;
                for (unsigned i = 0; i < b.size; ++i) a.add(-b.terms[i]);
                return a;
            }
            friend ShortExpansion operator*(const ShortExpansion& a, const ShortExpansion& b) {
                ShortExpansion result;
                result.spilled = a.spilled || b.spilled;
                for (unsigned i = 0; i < a.size; ++i) for (unsigned j = 0; j < b.size; ++j) {
                    const double product = a.terms[i] * b.terms[j];
                    result.add(product_tail(a.terms[i], b.terms[j], product));
                    result.add(product);
                }
                return result;
            }
        };

        template<class Number>
        struct Relative {
            Number x, y, z;
            Relative(Vec3 a, Vec3 p) : x(Number(a.x) - p.x), y(Number(a.y) - p.y), z(Number(a.z) - p.z) {}
            Relative(Vec3 a, int sa, Vec3 p, int sp)
                : x(Number(a.x, sa) - Number(p.x, sp)), y(Number(a.y, sa) - Number(p.y, sp)),
                  z(Number(a.z, sa) - Number(p.z, sp)) {}
            Number squared() const { return x * x + y * y + z * z; }
        };

        // Measure thickness against a plane through a long baseline and the
        // point farthest from it. Compute this one normal with residuals: on
        // narrow strips cancellation can otherwise rotate the plane wildly.
        bool full_dimension(const std::vector<Vec3>& points) {
            Vec3 lo = points.front(), hi = lo;
            for (Vec3 p : points) {
                lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
                hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
            }
            const Vec3 span = hi - lo;
            const double tolerance = 1e-12 * length(span);
            // Use the extremes of the longest axis. Break every tie by
            // coordinates so neither the line nor the plane depends on slots.
            auto axis = &Vec3::x;
            if (span.y > span.*axis) axis = &Vec3::y;
            if (span.z > span.*axis) axis = &Vec3::z;
            const auto [first, last] = std::ranges::minmax_element(points, {}, [axis](Vec3 p) {
                return std::tuple{p.*axis, p.x, p.y, p.z};
            });
            const Vec3 a = *first, b = *last;
            const Vec3 c = *std::ranges::max_element(points, {}, [&](Vec3 p) {
                const Vec3 area = cross(b - a, p - a);
                return std::tuple{dot(area, area), p.x, p.y, p.z};
            });
            const Relative<Expansion> u(b, a), v(c, a);
            const Vec3 normal{(u.y * v.z - u.z * v.y).value(), (u.z * v.x - u.x * v.z).value(),
                              (u.x * v.y - u.y * v.x).value()};
            const double area = length(normal);
            if (area <= tolerance * length(b - a)) return false;
            const double limit = tolerance * area;
            return std::ranges::any_of(points, [&](Vec3 p) { return std::abs(dot(normal, p - a)) > limit; });
        }

        template<class T>
        T triple(const Relative<T>& a, const Relative<T>& b, const Relative<T>& c) {
            return a.x * (b.y * c.z - b.z * c.y) + a.y * (b.z * c.x - b.x * c.z) + a.z * (b.x * c.y - b.y * c.x);
        }

        // Expand the lifted determinant about the query p. Positive means
        // inside. Give each super vertex an additional common height M -> +inf:
        // compare the coefficient of M first, then the ordinary determinant.
        // Thus no super vertex can cut off a real circumsphere, however large.
        auto sphere_det(Corners v, Vertex super, bool height, auto relative) {
            const auto a = relative(v[0]), b = relative(v[1]), c = relative(v[2]), d = relative(v[3]);
            using T = decltype(a.x);
            const auto lift = [&](int i, const Relative<T>& r) -> T {
                if (height) return v[i] >= super ? 1.0 : 0.0;
                return r.squared();
            };
            return lift(0, a) * triple(b, c, d) - lift(1, b) * triple(a, c, d) +
                   lift(2, c) * triple(a, b, d) - lift(3, d) * triple(a, b, c);
        }

        // Propagate first-order rounding corrections through the same
        // determinant, including the tails of coordinate differences. Unlike
        // a full expansion this stage needs only two doubles per intermediate.
        struct Corrected {
            double high, low;
            Corrected(double h, double l = 0) : high(h), low(l) {}
            friend Corrected operator+(Corrected a, Corrected b) {
                const double sum = a.high + b.high, tail = sum_tail(a.high, b.high, sum);
                return {sum, tail + (a.low + b.low)};
            }
            friend Corrected operator-(Corrected a, Corrected b) {
                return a + Corrected(-b.high, -b.low);
            }
            friend Corrected operator*(Corrected a, Corrected b) {
                const double product = a.high * b.high;
                const double tail = product_tail(a.high, b.high, product);
                return {product, tail + (a.high * b.low + a.low * b.high)};
            }
        };

        constexpr double epsilon = std::numeric_limits<double>::epsilon();

        double norm1(Vec3 v) { return std::abs(v.x) + std::abs(v.y) + std::abs(v.z); }

        // Recover the translated input before scaling on the slow path: two
        // distinct samples may have rounded to the same normalized double.
        struct Input {
            std::span<const double> x, y, z;
            Vec3 base;
            int shift;
            bool normal_range;
            Vec3 translated(Vertex i) const { return Vec3{x[i], y[i], z[i]} - base; }

            double refine(const std::vector<Vec3>& points, Vertex index, double bound, auto determinant) const {
                if (normal_range) {
                    // Each monomial incurs fewer than 20 roundings including
                    // subtractions. After restoring their first-order terms,
                    // allow 64^2 eps^2 for pairs of errors and rounding the
                    // corrections, relative to the absolute monomial sum.
                    const auto value = determinant([&](Vertex i) { return Relative<Corrected>(points[i], points[index]); });
                    const double refined = value.high + value.low;
                    if (std::abs(refined) > 4096 * epsilon * epsilon * bound) return refined;
                    const auto exact = determinant([&](Vertex i) { return Relative<ShortExpansion>(points[i], points[index]); });
                    if (!exact.spilled) return exact.sign();
                }
                const Vec3 query = translated(index);
                return determinant([&](Vertex i) {
                    return Relative<Expansion>(i < x.size() ? translated(i) : points[i], i < x.size() ? shift : 0,
                                               query, shift);
                }).sign();
            }
        };

        // Local exact zero certificate for five corners of any axis-aligned
        // box: the squared values on each axis are affine on two coordinates,
        // so the lift column is a linear combination of the other columns.
        bool box_tie(const std::vector<Vec3>& points, Corners v, Vec3 p) {
            Vec3 other = p;
            for (Vertex i : v) {
                const Vec3 a = points[i];
                if (other.x == p.x) other.x = a.x;
                if (other.y == p.y) other.y = a.y;
                if (other.z == p.z) other.z = a.z;
                if ((a.x != p.x && a.x != other.x) || (a.y != p.y && a.y != other.y) ||
                    (a.z != p.z && a.z != other.z)) return false;
            }
            return true;
        }

        bool in_sphere(const Input& input, const std::vector<Vec3>& points, Corners v, Vertex index, Vertex super) {
            const Vec3 p = points[index];
            // Bound the sum of absolute monomials by products of L1 norms.
            // Inside the roundoff band refine the sign rather than declaring
            // unrelated near ties cospherical.
            double r[4];
            bool artificial = false;
            for (int i = 0; i < 4; ++i) {
                r[i] = norm1(points[v[i]] - p);
                artificial |= v[i] >= super;
            }
            const auto sign = [&](bool height) {
                const auto determinant = [&](auto relative) { return sphere_det(v, super, height, relative); };
                const double det = determinant([&](Vertex i) { return Relative<double>(points[i], p); });
                double bound = 0;
                if (height) {
                    for (int i = 0; i < 4; ++i) if (v[i] >= super)
                        bound += r[(i + 1) % 4] * r[(i + 2) % 4] * r[(i + 3) % 4];
                } else bound = r[0] * r[1] * r[2] * r[3] * (r[0] + r[1] + r[2] + r[3]);
                // Keep the error estimate in the normal range even when the
                // products themselves underflow.
                const double tolerance = 32 * epsilon * std::max(bound, 0x1p-900);
                if (std::abs(det) > tolerance) return det;
                if (input.normal_range && !artificial && box_tie(points, v, p)) return 0.0;
                return input.refine(points, index, bound, determinant);
            };
            if (artificial) {
                const double coefficient = sign(true);
                if (coefficient != 0) return coefficient > 0;
            }
            // Symbolically raise each successive lift by an infinitesimal
            // dominating all earlier perturbations. Only exact ties favour
            // the existing cell, avoiding removal of whole cospherical stars.
            return sign(false) > 0;
        }

        struct Cell {
            Corners v;
            std::array<std::size_t, 4> adjacent{outside, outside, outside, outside};
            Vertex tested = std::numeric_limits<Vertex>::max();
            bool removed = false;

            // Face i points toward the omitted corner, so coning it to an
            // interior point preserves the positive orientation.
            Face face(int i) const {
                Face f{v[(i + 1) % 4], v[(i + 2) % 4], v[(i + 3) % 4]};
                if (i % 2 == 0) std::swap(f[0], f[1]);
                return f;
            }
        };

        struct Boundary {
            Face face;
            std::size_t neighbour, slot;
        };

        struct Side {
            Vertex end;
            std::size_t cell, next;
            int slot;
        };

        struct Tetrahedralization {
            Input input;
            const std::vector<Vec3>& points;
            Vertex super;
            std::vector<Cell> cells;
            std::vector<std::size_t> spare, cavity;
            std::vector<Boundary> boundary;
            std::vector<std::size_t> head;
            std::vector<Side> sides;
            std::size_t start = 0;

            Tetrahedralization(Input samples, const std::vector<Vec3>& pts)
                : input(samples), points(pts), super(static_cast<Vertex>(pts.size() - 4)), head(pts.size(), outside) {
                cells.reserve(7 * pts.size());
                cells.push_back({{super, super + 1, super + 2, super + 3}});
            }

            // Walk from the previous insertion through a face separating the
            // query from the current cell. In a regular triangulation each
            // such crossing increases the interpolated lift at the query, so
            // consistent signs preclude cycles, even across tied cells.
            std::size_t locate(Vertex index) const {
                const Vec3 p = points[index];
                std::size_t current = start;
                for (std::size_t steps = 0; steps < cells.size(); ++steps) {
                    const Cell& cell = cells[current];
                    std::size_t next = outside;
                    unsigned uncertain = 0;
                    for (int i = 0; i < 4; ++i) {
                        const auto [a, b, c] = cell.face(i);
                        const Vec3 u = points[a] - p, v = points[b] - p, w = points[c] - p;
                        const double det = dot(u, cross(v, w));
                        const double error = 16 * epsilon * std::max(norm1(u) * norm1(v) * norm1(w), 0x1p-900);
                        if (det > error) {
                            next = cell.adjacent[i];
                            break;
                        }
                        if (det >= -error) uncertain |= 1u << i;
                    }
                    if (next == outside) {
                        // Any conflict seeds the cavity. Only refine ambiguous
                        // orientations if we still need to cross a face.
                        if (in_sphere(input, points, cell.v, index, super)) return current;
                        for (int i = 0; i < 4; ++i) if (uncertain & (1u << i)) {
                            const auto [a, b, c] = cell.face(i);
                            const double bound = norm1(points[a] - p) * norm1(points[b] - p) * norm1(points[c] - p);
                            const double side = input.refine(points, index, bound, [&](auto relative) {
                                return triple(relative(a), relative(b), relative(c));
                            });
                            if (side > 0) {
                                next = cell.adjacent[i];
                                break;
                            }
                        }
                        if (next == outside) break;
                    }
                    current = next;
                }
                throw std::runtime_error("Delaunay: point location failed");
            }

            void find_cavity(Vertex index) {
                cavity.assign(1, locate(index));
                cells[cavity.front()].removed = true;
                cells[cavity.front()].tested = index;
                boundary.clear();
                for (std::size_t k = 0; k < cavity.size(); ++k) {
                    const Cell& cell = cells[cavity[k]];
                    for (int i = 0; i < 4; ++i) {
                        const std::size_t other = cell.adjacent[i];
                        std::size_t slot = 0;
                        if (other != outside) {
                            Cell& neighbour = cells[other];
                            if (neighbour.tested != index) {
                                neighbour.tested = index;
                                neighbour.removed = in_sphere(input, points, neighbour.v, index, super);
                                if (neighbour.removed) cavity.push_back(other);
                            }
                            if (neighbour.removed) continue;
                            // Save the reciprocal slot before recycling any cavity
                            // IDs: a neighbour can border several removed cells.
                            const auto& links = neighbour.adjacent;
                            slot = std::ranges::find(links, cavity[k]) - links.begin();
                            if (slot == links.size()) throw std::logic_error("Delaunay: inconsistent adjacency");
                        }
                        boundary.push_back({cell.face(i), other, slot});
                    }
                }
            }

            void insert(Vertex index) {
                find_cavity(index);
                spare.insert(spare.end(), cavity.begin(), cavity.end());
                sides.clear();
                for (const auto& [face, neighbour, slot] : boundary) {
                    if (spare.empty()) {
                        start = cells.size();
                        cells.emplace_back();
                    } else {
                        start = spare.back();
                        spare.pop_back();
                    }
                    Cell& cell = cells[start];
                    cell = Cell{{face[0], face[1], face[2], index}};
                    cell.adjacent[3] = neighbour;
                    if (neighbour != outside) cells[neighbour].adjacent[slot] = start;
                    // The other three faces meet across oppositely directed
                    // boundary edges. Bucket by first vertex just for this star.
                    for (int j = 0; j < 3; ++j) {
                        const Vertex a = face[(j + 1) % 3], b = face[(j + 2) % 3];
                        std::size_t match = head[b];
                        while (match != outside && sides[match].end != a) match = sides[match].next;
                        if (match == outside) {
                            sides.push_back({b, start, head[a], j});
                            head[a] = sides.size() - 1;
                        } else {
                            const Side& side = sides[match];
                            cell.adjacent[j] = side.cell;
                            cells[side.cell].adjacent[side.slot] = start;
                        }
                    }
                }
                for (const auto& item : boundary) for (Vertex v : item.face) head[v] = outside;
            }
        };
    } // namespace

    std::vector<std::uint32_t> delaunay_tetrahedralize(std::span<const double> x, std::span<const double> y,
                                                       std::span<const double> z) {
        if (x.size() != y.size() || x.size() != z.size())
            throw std::invalid_argument("Axes3D::isosurface_tet: x, y and z must have equal length");
        if (x.size() > std::numeric_limits<Vertex>::max() - 4)
            throw std::invalid_argument("Axes3D::isosurface_tet: too many points for 32-bit indices");
        constexpr auto degenerate = "Axes3D::isosurface_tet: these vertices have no tetrahedralization -- "
                                    "they are coplanar, or fewer than four of them are distinct";
        if (x.size() < 4) throw std::invalid_argument(degenerate);

        // Translate large offsets only where subtraction is exact (the smaller
        // magnitude is at least half the larger). Then use one power of two for
        // all axes, avoiding both an overflowing span and a tiny reciprocal.
        double largest = 0;
        const auto origin = [&](std::span<const double> axis) {
            for (double value : axis) if (!std::isfinite(value))
                throw std::invalid_argument("Axes3D::isosurface_tet: coordinates must be finite");
            const auto [lo, hi] = std::ranges::minmax(axis);
            const double base = (lo > 0 && hi - lo <= lo) || (hi < 0 && hi - lo <= -hi) ? lo : 0;
            largest = std::max({largest, std::abs(lo - base), std::abs(hi - base)});
            return base;
        };
        const Vec3 base{origin(x), origin(y), origin(z)};
        int exponent = 0;
        std::frexp(largest, &exponent);
        std::vector<Vec3> points;
        std::vector<Vertex> slots;
        points.reserve(x.size() + 4);
        slots.reserve(x.size());
        bool normal_range = true;
        for (Vertex i = 0; i < x.size(); ++i) {
            const Vec3 p{std::ldexp(x[i] - base.x, -exponent), std::ldexp(y[i] - base.y, -exponent),
                         std::ldexp(z[i] - base.z, -exponent)};
            // Every nonzero coordinate then has quantum >= 2^-180, so even
            // fifth-degree products and their roundoff tails stay in range.
            if ((x[i] != base.x && std::abs(p.x) < 0x1p-128) || (y[i] != base.y && std::abs(p.y) < 0x1p-128) ||
                (z[i] != base.z && std::abs(p.z) < 0x1p-128)) normal_range = false;
            points.push_back(p);
            slots.push_back(i);
        }
        if (!full_dimension(points)) throw std::invalid_argument(degenerate);
        // Keep the first caller slot for each point. This order also breaks
        // Morton ties deterministically for scattered samples.
        std::ranges::sort(slots, {}, [&](Vertex i) { return std::tuple{x[i], y[i], z[i], i}; });
        const auto repeats = std::ranges::unique(slots, {}, [&](Vertex i) { return std::tie(x[i], y[i], z[i]); });
        slots.erase(repeats.begin(), repeats.end());

        // Biased randomized insertion: seed a coarse mesh before filling in
        // each finer round in Morton order. This limits the size of exposed
        // planar fronts. Each coarser round samples one point in four; the
        // high four bits encode the round above the 60-bit Morton key.
        std::mt19937 random(731);
        std::vector<std::pair<std::uint64_t, Vertex>> order;
        order.reserve(slots.size());
        for (Vertex i = 0; i < slots.size(); ++i) {
            const Vec3 p = points[slots[i]];
            const auto morton = spread(p.x) | spread(p.y) << 1 | spread(p.z) << 2;
            const auto round = std::countl_zero(static_cast<std::uint32_t>(random()) | 1u) / 2;
            order.emplace_back((std::uint64_t{15} - round) << 60 | morton >> 3, i);
        }
        std::ranges::sort(order);
        points.insert(points.end(), {{8, 8, 8}, {8, -8, -8}, {-8, -8, 8}, {-8, 8, -8}});
        Tetrahedralization mesh({x, y, z, base, -exponent, normal_range}, points);
        for (const auto& entry : order) mesh.insert(slots[entry.second]);
        std::vector<Vertex> result;
        result.reserve(4 * (mesh.cells.size() - mesh.spare.size()));
        for (const Cell& cell : mesh.cells) {
            if (cell.removed || std::ranges::max(cell.v) >= mesh.super) continue;
            result.insert(result.end(), cell.v.begin(), cell.v.end());
        }
        if (result.empty()) throw std::invalid_argument(degenerate);
        return result;
    }
} // namespace sextant
