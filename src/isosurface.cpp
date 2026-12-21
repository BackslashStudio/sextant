#include "isosurface.h"
#include "coord_transform3d.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <set>
#include <unordered_map>
#include <utility>

namespace sextant {
    namespace {
        using Index = std::size_t;
        using Tet = std::array<Index, 4>;
        using Samples = std::span<const double>;

        // A common power of two for grid coordinates or field values keeps
        // differences in range without changing a gradient's direction.
        double unit_scale(std::initializer_list<Samples> arrays) {
            double largest = 0;
            for (Samples array : arrays) for (double v : array)
                if (std::isfinite(v)) largest = std::max(largest, std::abs(v));
            int exponent = 0;
            std::frexp(largest, &exponent);
            return std::ldexp(1.0, std::min(-exponent, std::numeric_limits<double>::max_exponent - 1));
        }

        // Local edges in units of 2^exponent. Form triple products in these
        // units so neither winding nor volume depends on the scene's scale.
        struct LocalEdges {
            Vec3 u, v, w;
            int exponent;
        };

        LocalEdges local_edges(Vec3 a, Vec3 b, Vec3 c, Vec3 d) {
            Vec3 u = b - a, v = c - a, w = d - a;
            const auto extent = [](Vec3 p) { return std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)}); };
            double largest = std::max({extent(u), extent(v), extent(w)});
            int shift = 0;
            if (!std::isfinite(largest)) {
                u = b * 0.5 - a * 0.5;
                v = c * 0.5 - a * 0.5;
                w = d * 0.5 - a * 0.5;
                largest = std::max({extent(u), extent(v), extent(w)});
                shift = 1;
            }
            int exponent = 0;
            std::frexp(largest, &exponent);
            exponent = std::max(exponent, 1 - std::numeric_limits<double>::max_exponent);
            const double scale = std::ldexp(1.0, -exponent);
            return {u * scale, v * scale, w * scale, exponent + shift};
        }

        struct Edge {
            Index a, b;
            bool operator==(const Edge&) const = default;
        };

        struct EdgeHash {
            Index operator()(Edge e) const { return e.a * 0x9e3779b9u + e.b; }
        };

        // Both inputs march the same way. Compute sample positions and gradients
        // only on a weld miss; a grid need not materialize either array.
        template<class Position, class Gradient>
        struct Marcher {
            Samples values;
            double level;
            Position position;
            Gradient gradient;
            IsosurfaceMesh mesh;
            std::unordered_map<Edge, Index, EdgeHash> vertices;
            std::set<std::array<Index, 3>> exact_faces;

            // Strict crossings run low to high, independent of tet winding.
            // An exact endpoint comes last and is shared by all its edges.
            Index vertex(Index lo, Index hi) {
                const bool exact = values[hi] == level;
                const Edge key{exact ? hi : lo, hi};
                const auto [it, inserted] = vertices.try_emplace(key, mesh.positions.size());
                if (!inserted) return it->second;

                const Vec3 a = position(lo), b = position(hi);
                Vec3 p = b, g = gradient(hi);
                if (!exact) {
                    // Interpolate from the nearer end: 1-t can round to zero
                    // even when the small distance is representable.
                    double left = level - values[lo], right = values[hi] - level;
                    if (!std::isfinite(left) || !std::isfinite(right)) {
                        left = level * 0.5 - values[lo] * 0.5;
                        right = values[hi] * 0.5 - level * 0.5;
                    }
                    const double ratio = std::min(left, right) / std::max(left, right);
                    const double t = ratio / (1 + ratio);
                    const auto interpolate = [=](Vec3 u, Vec3 v) {
                        if (left > right) std::swap(u, v);
                        return Vec3{std::lerp(u.x, v.x, t), std::lerp(u.y, v.y, t), std::lerp(u.z, v.z, t)};
                    };
                    p = interpolate(a, b);
                    g = interpolate(gradient(lo), g);
                }
                // A stationary point has no preferred normal. The crossed edge
                // still gives a direction of increase.
                double n = std::hypot(g.x, g.y, g.z);
                if (!(n > 0) || !std::isfinite(n)) {
                    g = b - a;
                    n = std::hypot(g.x, g.y, g.z);
                    if (!std::isfinite(n)) {
                        g = b * 0.25 - a * 0.25;
                        n = std::hypot(g.x, g.y, g.z);
                    }
                    if (values[lo] > level) g = g * -1;
                }
                mesh.positions.push_back(p);
                mesh.normals.push_back({g.x / n, g.y / n, g.z / n});
                return it->second;
            }

            void triangle(Index a, Index b, Index c, bool positive) {
                if (!positive) std::swap(b, c);
                mesh.tri.insert(mesh.tri.end(), {a, b, c});
            }

            void march(Tet tet, bool positive) {
                // Track the parity of grouping the original vertices as low,
                // high, exact. A rounded crossing can coincide with a tip, so
                // winding must come from this order, not the cut positions.
                Index lo[4], hi[4], exact[4];
                int nl = 0, nh = 0, ne = 0, swaps = 0;
                for (Index i : tet) {
                    if (values[i] < level) {
                        swaps += nh + ne;
                        lo[nl++] = i;
                    } else if (values[i] > level) {
                        swaps += ne;
                        hi[nh++] = i;
                    } else exact[ne++] = i;
                }
                if (swaps % 2) positive = !positive;
                // A whole level face belongs to either side, but only once.
                if (ne == 3) {
                    const Index tip = nl ? lo[0] : hi[0];
                    std::array<Index, 3> face{exact[0], exact[1], exact[2]};
                    std::sort(face.begin(), face.end());
                    if (exact_faces.insert(face).second)
                        triangle(vertex(tip, exact[0]), vertex(tip, exact[1]), vertex(tip, exact[2]),
                                 nl ? positive : !positive);
                    return;
                }
                if (nl == 0 || nh == 0) return;
                for (int i = 0; i < ne; ++i) hi[nh++] = exact[i];
                if (nl == 1) {
                    triangle(vertex(lo[0], hi[0]), vertex(lo[0], hi[1]), vertex(lo[0], hi[2]), positive);
                } else if (nh == 1) {
                    triangle(vertex(lo[0], hi[0]), vertex(lo[1], hi[0]), vertex(lo[2], hi[0]), positive);
                } else {
                    // Two against two: split the quad across (lo0,hi0)-(lo1,hi1).
                    // An exact high endpoint collapses its half to an edge.
                    triangle(vertex(lo[0], hi[0]), vertex(lo[1], hi[1]), vertex(lo[1], hi[0]), positive);
                    if (values[hi[1]] != level)
                        triangle(vertex(lo[0], hi[0]), vertex(lo[0], hi[1]), vertex(lo[1], hi[1]), positive);
                }
            }
        };

        // Derivative of the local quadratic on unequal steps (the ordinary
        // central difference on equal steps). A hole acts like a boundary.
        double derivative(Samples axis, Index i, Samples values, Index p, Index stride,
                          double coord_scale, double value_scale) {
            const bool left = i > 0 && std::isfinite(values[p - stride]);
            const bool right = i + 1 < axis.size() && std::isfinite(values[p + stride]);
            const double x = axis[i] * coord_scale, v = values[p] * value_scale;
            const double dl = left ? x - axis[i - 1] * coord_scale : 0;
            const double dr = right ? axis[i + 1] * coord_scale - x : 0;
            const double prev = left ? (v - values[p - stride] * value_scale) / dl : 0;
            const double next = right ? (values[p + stride] * value_scale - v) / dr : 0;
            if (!left || !right) return prev + next;
            // Neither weight can be recovered as one minus the other when
            // adjacent steps differ by more than a mantissa's worth.
            return prev * (dr / (dl + dr)) + next * (dl / (dl + dr));
        }
    } // namespace

    IsosurfaceMesh extract_isosurface(Samples x, Samples y, Samples z, Samples values, double level) {
        const Index dx = y.size() * z.size(), dy = z.size();
        const double cs = unit_scale({x, y, z}), vs = unit_scale({values});
        const auto position = [&](Index p) { return Vec3{x[p / dx], y[p % dx / dy], z[p % dy]}; };
        const auto gradient = [&](Index p) {
            return Vec3{derivative(x, p / dx, values, p, dx, cs, vs),
                        derivative(y, p % dx / dy, values, p, dy, cs, vs),
                        derivative(z, p % dy, values, p, 1, cs, vs)};
        };
        Marcher<decltype(position), decltype(gradient)> marcher{values, level, position, gradient};
        // Freudenthal: the six paths from 000 to 111, one per permutation
        // of the steps. The face diagonal thus agrees across every cube wall.
        const Index steps[]{dx, dy, 1};
        const int reversed = (x.front() > x.back()) + (y.front() > y.back()) + (z.front() > z.back());
        const bool positive = reversed % 2 == 0;
        const Index diagonal = dx + dy + 1;
        for (Index i = 1; i < x.size(); ++i) {
            for (Index j = 1; j < y.size(); ++j) {
                for (Index k = 1; k < z.size(); ++k) {
                    const Index a = (i - 1) * dx + (j - 1) * dy + k - 1;
                    const Index b = a + diagonal;
                    double low = values[a], high = values[a];
                    bool valid = true;
                    for (Index p : {a, a + 1, a + dy, a + dy + 1, b - dy - 1, b - dy, b - 1, b}) {
                        if (!std::isfinite(values[p])) { valid = false; break; }
                        low = std::min(low, values[p]);
                        high = std::max(high, values[p]);
                    }
                    if (!valid || low == high || level < low || level > high) continue;
                    // Cyclic permutations of xyz preserve the grid's orientation;
                    // exchanging the final two steps reverses it.
                    for (int first = 0; first < 3; ++first) {
                        const Index next = a + steps[first];
                        marcher.march({a, next, b - steps[(first + 2) % 3], b}, positive);
                        marcher.march({a, next, b - steps[(first + 1) % 3], b}, !positive);
                    }
                }
            }
        }
        return std::move(marcher.mesh);
    }

    IsosurfaceMesh extract_isosurface_tet(Samples x, Samples y, Samples z, Samples values,
                                         std::span<const std::uint32_t> tets, double level) {
        const double vs = unit_scale({values});
        const auto position = [&](Index p) { return Vec3{x[p], y[p], z[p]}; };
        const auto tet = [&](Index i) { return Tet{tets[i], tets[i + 1], tets[i + 2], tets[i + 3]}; };
        struct Sum {
            Vec3 gradient;
            double weight = 0;
            int exponent = 0;

            // Accumulate in the largest incident tet's units. The cofactor
            // numerator scales as length squared and the volume as length cubed.
            void add(Vec3 g, double volume, int e) {
                if (weight == 0) exponent = e;
                if (e > exponent) {
                    const double ratio = std::ldexp(1.0, exponent - e);
                    gradient = gradient * (ratio * ratio);
                    weight *= ratio * ratio * ratio;
                    exponent = e;
                }
                const double ratio = std::ldexp(1.0, e - exponent);
                gradient = gradient + g * (ratio * ratio);
                weight += volume * (ratio * ratio * ratio);
            }

            Vec3 mean() const {
                return {std::ldexp(gradient.x / weight, -exponent),
                        std::ldexp(gradient.y / weight, -exponent),
                        std::ldexp(gradient.z / weight, -exponent)};
            }
        };
        std::vector<Sum> sums(x.size());
        struct Crossing { Index offset; bool positive; };
        std::vector<Crossing> crossing;
        for (Index i = 0; i < tets.size(); i += 4) {
            const auto points = tet(i);
            const auto [a, b, c, d] = points;
            if (!std::isfinite(values[a]) || !std::isfinite(values[b]) ||
                !std::isfinite(values[c]) || !std::isfinite(values[d])) continue;
            if (a == b || a == c || a == d || b == c || b == d || c == d) continue;
            const auto [u, v, w, exponent] = local_edges(position(a), position(b), position(c), position(d));
            const Vec3 vw = cross(v, w);
            const double det = dot(u, vw);
            constexpr double tolerance = 16 * std::numeric_limits<double>::epsilon();
            // The scale must not depend on which corner was listed first.
            const double longest = std::max({length(u), length(v), length(w),
                                             length(u - v), length(u - w), length(v - w)});
            if (std::abs(det) <= tolerance * longest * longest * longest) continue;
            // Solve for the constant gradient times six times the volume.
            // The determinant's magnitude cancels, but its sign matters.
            const double base = values[a] * vs;
            const Vec3 weighted = (vw * (values[b] * vs - base) + cross(w, u) * (values[c] * vs - base) +
                                   cross(u, v) * (values[d] * vs - base)) * (det < 0 ? -1.0 : 1.0);
            double low = values[a], high = values[a];
            for (Index p : points) {
                sums[p].add(weighted, std::abs(det), exponent);
                low = std::min(low, values[p]);
                high = std::max(high, values[p]);
            }
            if (low != high && low <= level && level <= high) crossing.push_back({i, det > 0});
        }
        // Even uncut neighbours contribute to the two endpoint means.
        const auto gradient = [&](Index p) { return sums[p].mean(); };
        Marcher<decltype(position), decltype(gradient)> marcher{values, level, position, gradient};
        for (auto [offset, positive] : crossing) marcher.march(tet(offset), positive);
        return std::move(marcher.mesh);
    }
} // namespace sextant
