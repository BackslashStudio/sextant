#pragma once
// A single level in data space. Inputs have already been validated at ingest.
#include <sextant/axes3d.h>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace sextant {
    struct IsosurfaceMesh {
        std::vector<Vec3> positions;
        std::vector<Vec3> normals; // unit, toward increasing values
        std::vector<std::size_t> tri; // three indices per triangle
    };

    // Rectilinear sample grid: values[(i * y.size() + j) * z.size() + k]
    // at (x[i], y[j], z[k]). Each axis can run in either direction.
    IsosurfaceMesh extract_isosurface(std::span<const double> x, std::span<const double> y,
                                     std::span<const double> z, std::span<const double> values,
                                     double level);

    // Four point indices per tetrahedron, in either winding.
    IsosurfaceMesh extract_isosurface_tet(std::span<const double> x, std::span<const double> y,
                                         std::span<const double> z, std::span<const double> values,
                                         std::span<const std::uint32_t> tets, double level);
} // namespace sextant
