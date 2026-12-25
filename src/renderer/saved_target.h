#pragma once

namespace sextant {
    // The caller's framebuffer (draw and read) and renderbuffer bindings and
    // viewport, saved before an offscreen target is made or bound and put back
    // afterwards, at the latest by the destructor, so a host that renders inside
    // its own FBO keeps it. Current context only.
    struct SavedTarget {
        SavedTarget() = default;
        ~SavedTarget() { restore(); }
        SavedTarget(const SavedTarget&) = delete;
        SavedTarget& operator=(const SavedTarget&) = delete;

        int draw = 0;
        int read = 0;
        int renderbuffer = 0;
        int viewport[4] = {0, 0, 0, 0};
        bool held = false;

        void save();
        // Restores what save() took, once; nothing if nothing is held.
        void restore();
    };
} // namespace sextant
