#pragma once
#include "plot_objects.h"
#include <memory>
#include <mutex>

namespace sextant {

// Thread-safe latest-value-wins holder for a FigureSnapshot: the caller thread
// store()s, the render thread load()s once per frame. A plain mutex is enough
// at that rate.
class SnapshotBox {
public:
    void store(std::shared_ptr<const FigureSnapshot> s) {
        std::scoped_lock lk(mutex_);
        snapshot_ = std::move(s);
    }

    // Stores `s` and runs `commit` under the lock, only if the box still holds
    // `expected`: the render thread's patch, built from `expected`, must not
    // replace a newer caller publish, and what it journals (`commit`) must be
    // what it stored. Lock order: this box, then whatever `commit` takes.
    template <class F>
    bool compare_and_store(const std::shared_ptr<const FigureSnapshot>& expected,
                           std::shared_ptr<const FigureSnapshot> s, F&& commit) {
        std::scoped_lock lk(mutex_);
        if (snapshot_ != expected) return false;
        snapshot_ = std::move(s);
        commit();
        return true;
    }

    std::shared_ptr<const FigureSnapshot> load() const {
        std::scoped_lock lk(mutex_);
        return snapshot_;
    }

private:
    mutable std::mutex                    mutex_;
    std::shared_ptr<const FigureSnapshot> snapshot_;
};

} // namespace sextant
