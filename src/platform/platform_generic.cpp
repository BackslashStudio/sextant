#include "platform.h"
#if defined(_WIN32)
#include <windows.h>
#include <stdexcept>
#endif

// Windows and Linux: every thread may own a window, no context lock is needed,
// and the clipboard is GLFW's to read. macOS has none of that; see
// macos/platform_macos.mm. A headless export on Windows draws into a hidden
// window, which costs nothing there; Linux has a windowless context instead
// (linux/offscreen_egl.cpp), since its windows need a display.
namespace sextant::platform {
#if defined(_WIN32)
    bool in_dll() {
        // Even the static library can be linked into a DLL (e.g. an extension).
        static const wchar_t anchor = 0;
        HMODULE module = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, &anchor, &module))
            throw std::runtime_error("cannot identify the headless export module");
        return module != GetModuleHandleW(nullptr);
    }
#endif

    bool this_thread_owns_windows() { return true; }

    void lock_current_gl_context() {
    }

    void unlock_current_gl_context() {
    }

    bool read_clipboard(std::string&) { return false; }

    bool console_input_ready() { return false; }

    void set_app_icon(const unsigned char*, int) {}

#if !defined(__linux__)   // Linux's are in linux/offscreen_egl.cpp
    OffscreenGL* create_offscreen_gl() { return nullptr; }

    void destroy_offscreen_gl(OffscreenGL*) {
    }

    void make_offscreen_gl_current(OffscreenGL*) {
    }

    void* offscreen_gl_proc_address(const char*) { return nullptr; }

    const char* offscreen_gl_hint() { return ""; }
#endif
} // namespace sextant::platform
