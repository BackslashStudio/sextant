#include "../platform.h"

#include <chrono>
#include <dlfcn.h>
#include <initializer_list>
#include <poll.h>
#include <pthread.h>
#include <unistd.h>
#include <stdexcept>
#include <string>
#include <thread>
#include <OpenGL/OpenGL.h>
#import <AppKit/AppKit.h>

namespace sextant::platform {
    bool this_thread_owns_windows() { return pthread_main_np() != 0; }

    PreserveCurrentGL::PreserveCurrentGL() : previous_(CGLGetCurrentContext()) {}

    PreserveCurrentGL::~PreserveCurrentGL() {
        if (CGLGetCurrentContext() != previous_)
            CGLSetCurrentContext(static_cast<CGLContextObj>(previous_));
    }

    // CGLGetCurrentContext() is null on a thread with no context current, which
    // is every thread but a render thread between make-current and teardown --
    // so the lock is simply skipped there rather than guessing at a context.
    void lock_current_gl_context() {
        if (CGLContextObj ctx = CGLGetCurrentContext()) CGLLockContext(ctx);
    }

    void unlock_current_gl_context() {
        CGLContextObj ctx = CGLGetCurrentContext();
        if (!ctx) return;
        CGLUnlockContext(ctx);
        // The lock is not fair, and the next frame would take it again within
        // microseconds. The main thread waits on it to move or resize the window
        // -- GLFW's patched update, and AppKit's own layer display during a live
        // resize -- and would wait for seconds (the beachball). A short gap after
        // the swap lets a waiter in; with no waiter it costs nothing a vsynced
        // frame would notice.
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }

    void set_app_icon(const unsigned char* rgba, int size) {
        @autoreleasepool {
            NSBundle* bundle = [NSBundle mainBundle];
            if ([bundle objectForInfoDictionaryKey:@"CFBundleIconFile"] ||
                [bundle objectForInfoDictionaryKey:@"CFBundleIconName"])
                return; // a real Mac app keeps its own icon
            NSBitmapImageRep* rep = [[NSBitmapImageRep alloc]
                initWithBitmapDataPlanes:nullptr pixelsWide:size pixelsHigh:size
                bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO
                colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:size * 4 bitsPerPixel:32];
            if (!rep) return;
            // NSBitmapImageRep wants premultiplied alpha; the source is straight.
            unsigned char* dst = [rep bitmapData];
            for (int i = 0; i < size * size; ++i) {
                const unsigned a = rgba[i * 4 + 3];
                for (int c = 0; c < 3; ++c)
                    dst[i * 4 + c] = static_cast<unsigned char>((rgba[i * 4 + c] * a + 127) / 255);
                dst[i * 4 + 3] = static_cast<unsigned char>(a);
            }
            NSImage* img = [[NSImage alloc] initWithSize:NSMakeSize(size, size)];
            [img addRepresentation:rep];
            [NSApp setApplicationIconImage:img];
        }
    }

    bool console_input_ready() {
        pollfd p{STDIN_FILENO, POLLIN, 0};
        // POLLHUP/POLLNVAL too: a closed or absent stdin reads EOF at once.
        return poll(&p, 1, 0) > 0 && (p.revents & (POLLIN | POLLHUP | POLLNVAL)) != 0;
    }

    // NSPasteboard is documented thread-safe, so the render thread reads it
    // itself instead of asking the pump and waiting a frame for the answer.
    // Writes still go through the request queue: they are not urgent, and one
    // path for them is one path to get wrong.
    bool read_clipboard(std::string& out) {
        @autoreleasepool {
            NSPasteboard* pb = [NSPasteboard generalPasteboard];
            NSString* s = [pb stringForType:NSPasteboardTypeString];
            out = s ? [s UTF8String] : "";
        }
        return true;
    }

    // -------------------------------------------------------------------------
    // A GL context with no window: what savefig() draws into when no window is
    // open. CGL needs neither the main thread nor GLFW, so an export asked for
    // from a worker thread is served there and then, instead of queueing a
    // hidden window to a main thread that may never pump.
    // -------------------------------------------------------------------------
    struct OffscreenGL {
        CGLContextObj cgl = nullptr;
        // What was current on the creating thread, put back when this one goes.
        // Null for every caller but a render thread exporting its own figure,
        // which is the one case where clearing instead would leave a live render
        // loop with no context. Safe to hold raw: that context is this thread's,
        // and this thread is inside the export.
        CGLContextObj previous = nullptr;
    };

    namespace {
        // The windowed path asks GLFW for 4.1 core and the export has to agree
        // with it pixel for pixel, so this asks CGL for the same profile -- and
        // falls back the same way, dropping kCGLPFAAccelerated where no GPU
        // matched (a CI runner, a VNC session) to admit Apple's software
        // renderer. That retry is exactly what cmake/glfw/0001 adds for a
        // window; tests/gl_probe/cgl_probe.cpp is where this list was measured.
        // No depth or stencil in the format itself: nothing is ever drawn to
        // this context's own buffers, and FboReadback brings its own.
        CGLPixelFormatObj choose_pixel_format() {
            const CGLPixelFormatAttribute attrs[] = {
                kCGLPFAAccelerated, // dropped on the retry: must stay first
                kCGLPFAOpenGLProfile, static_cast<CGLPixelFormatAttribute>(kCGLOGLPVersion_GL4_Core),
                kCGLPFAColorSize, static_cast<CGLPixelFormatAttribute>(24),
                kCGLPFAAlphaSize, static_cast<CGLPixelFormatAttribute>(8),
                static_cast<CGLPixelFormatAttribute>(0)
            };
            for (const CGLPixelFormatAttribute* a : {attrs, attrs + 1}) {
                CGLPixelFormatObj pix = nullptr;
                GLint n = 0;
                if (CGLChoosePixelFormat(a, &pix, &n) == kCGLNoError && pix && n > 0)
                    return pix;
                if (pix) CGLReleasePixelFormat(pix);
            }
            return nullptr;
        }
    } // namespace

    OffscreenGL* create_offscreen_gl() {
        CGLPixelFormatObj pix = choose_pixel_format();
        if (!pix)
            throw std::runtime_error(
                "CGLChoosePixelFormat: no offscreen OpenGL 4.1 core pixel format, "
                "accelerated or software");

        CGLContextObj cgl = nullptr;
        const CGLError err = CGLCreateContext(pix, nullptr, &cgl);
        CGLReleasePixelFormat(pix);
        if (err != kCGLNoError || !cgl)
            throw std::runtime_error(std::string("CGLCreateContext failed: ") +
                                     CGLErrorString(err));

        CGLContextObj previous = CGLGetCurrentContext();
        CGLSetCurrentContext(cgl);
        return new OffscreenGL{cgl, previous};
    }

    void destroy_offscreen_gl(OffscreenGL* c) {
        if (!c) return;
        if (CGLGetCurrentContext() == c->cgl) CGLSetCurrentContext(c->previous);
        CGLDestroyContext(c->cgl);
        delete c;
    }

    void make_offscreen_gl_current(OffscreenGL* c) {
        CGLSetCurrentContext(c ? c->cgl : nullptr);
    }

    // dlsym on the framework, which is what GLFW's own NSGL loader does: the
    // same addresses, so a headless export and a window share one GLAD table
    // whichever of them loaded it.
    void* offscreen_gl_proc_address(const char* name) {
        static void* framework = dlopen(
            "/System/Library/Frameworks/OpenGL.framework/Versions/Current/OpenGL",
            RTLD_LAZY | RTLD_LOCAL);
        return framework ? dlsym(framework, name) : nullptr;
    }

    const char* offscreen_gl_hint() { return ""; }
} // namespace sextant::platform
