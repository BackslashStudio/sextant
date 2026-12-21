#pragma once
// Image input is row by row. Store the pixel at (col, row) in the same
// x-slowest order as a sampled field, keeping its channels together.
#include <algorithm>
#include <cstddef>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace sextant {

template<class T, class U>
std::vector<T> image_grid(std::span<const U> data, int rows, int cols, int channels,
                          const std::string& who) {
    if (rows < 1 || cols < 1)
        throw std::invalid_argument(who + ": rows and cols must be positive");
    const auto w = static_cast<std::size_t>(cols), h = static_cast<std::size_t>(rows);
    const auto n = static_cast<std::size_t>(channels);
    if (data.size() / n / w < h)
        throw std::invalid_argument(who + ": data too small for the image");
    std::vector<T> grid(w * h * n);
    for (std::size_t x = 0; x < w; ++x)
        for (std::size_t y = 0; y < h; ++y)
            for (std::size_t c = 0; c < n; ++c)
                grid[(x * h + y) * n + c] = static_cast<T>(data[(y * w + x) * n + c]);
    return grid;
}

// After validating the image shape. Missing labels are empty; a short
// prefix of the image need not be a prefix of the grid.
inline void image_grid_labels(std::vector<std::string>& labels, int rows, int cols) {
    if (labels.empty()) return;
    const auto w = static_cast<std::size_t>(cols), h = static_cast<std::size_t>(rows);
    const auto count = std::min(labels.size(), w * h);
    // The greatest grid index is the last labelled row of the rightmost
    // labelled column, not necessarily the last label in image order.
    const auto last_x = std::min(count, w) - 1;
    const auto last_y = (count - 1 - last_x) / w;
    std::vector<std::string> grid(last_x * h + last_y + 1);
    for (std::size_t k = 0; k < count; ++k)
        grid[(k % w) * h + k / w] = std::move(labels[k]);
    labels = std::move(grid);
}

} // namespace sextant
