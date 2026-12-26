#pragma once
#include <cstdio>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace sextant {
    inline constexpr int kDefaultTickCount = 7;

    struct Tick {
        double value;
        std::string label;
        // The label was made here, not given: a tick format (set_xtick_format())
        // replaces it.
        bool auto_label = false;
    };

    // Explicit ticks from caller positions; a position without a label gets "%g"
    // (marked auto_label).
    inline std::vector<Tick> make_tick_override(std::span<const double> pos,
                                                std::vector<std::string> labels) {
        std::vector<Tick> ticks;
        ticks.reserve(pos.size());
        for (std::size_t i = 0; i < pos.size(); ++i) {
            if (i < labels.size()) {
                ticks.push_back({pos[i], std::move(labels[i])});
            } else {
                char buf[32];
                std::snprintf(buf, sizeof(buf), "%g", pos[i]);
                ticks.push_back({pos[i], buf, true});
            }
        }
        return ticks;
    }

    // A 3D box's unlabelled minor tick positions per axis (AxesStyle::minor_xticks).
    struct MinorTicks3D {
        std::vector<double> x, y, z;
    };
} // namespace sextant
