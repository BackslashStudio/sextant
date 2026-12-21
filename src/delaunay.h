#pragma once
// Delaunay meshes for planar and spatial samples, computed once at ingest.
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace sextant {
    // Bowyer-Watson triangulation of (u[i], v[i]): writes three indices per
    // triangle into `tri`, counter-clockwise in the u-v plane. Indices refer to the
    // caller's array; coincident points are skipped but keep their slots (so
    // `colors`/`hint_labels` stay aligned). Returns false for fewer than three
    // distinct points or all collinear. Runs once at ingest.
    bool delaunay_triangulate(std::span<const double> u, std::span<const double> v,
                              std::vector<std::uint32_t>& tri);

    // Four caller indices per tetrahedron, with (b-a) x (c-a) pointing
    // toward d. Exact duplicates use their first slot. Throws invalid_argument
    // for mismatched or non-finite input or no three-dimensional hull.
    std::vector<std::uint32_t> delaunay_tetrahedralize(std::span<const double> x, std::span<const double> y,
                                                       std::span<const double> z);
} // namespace sextant
