#pragma once

#if defined(__APPLE__) && !defined(NDEBUG)
#include "sextant/export.h"
#include <atomic>

namespace sextant {
// Debug-only seam for window_test, which links the shared library. Runs on
// the window thread before servicing an export, never on the submitting thread.
extern SEXTANT_API std::atomic<void (*)()> before_window_export;
} // namespace sextant
#endif
