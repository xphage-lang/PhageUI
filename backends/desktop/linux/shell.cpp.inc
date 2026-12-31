// shell.cpp.inc -- Fusion desktop shell, Linux/X11 runner.
//
// Appended to the generated engine TU by build.sh (the same
// TU shape as the Android shell: XPhage engine C++ with its
// main renamed, then this file). The scene is
// examples/widgets.xp; the shell owns only the window, input
// forwarding and presentation -- no widget logic in C++.
// Platform-neutral frame building lives in shell_core.hpp;
// this file is the X11 window/input/presentation runner:
//   - VK_KHR_xlib_surface swapchain through the shared Vulkan
//     core, loud offscreen+blit fallback when the ICD has no
//     Xlib surface (labelled blit-fallback, never claimed as
//     swapchain);
//   - shaped text (kind 6) via HarfBuzz/FreeType/fontconfig
//     (text_shaper.hpp), metrics fed back to the engine;
//   - X11 selection clipboard (CLIPBOARD + PRIMARY,
//     UTF8_STRING, INCR) wired to fusion_clipboard_*;
//   - XIM input method with preedit callbacks, dead-key
//     compose fallback, wired to fusion_ime_*;
//   - HiDPI display scale from Xft.dpi / XRANDR (hidpi.hpp)
//     driving initial window size + text raster scale.
// Wayland lives in wayland_shell.cpp.inc. Android remains the
// product focus; this is the desktop proof slice, not a
// release (the Fusion release hold stands).
//
// Modes:
//   (default)        window, run until closed / q (unfocused)
//   --frames N       present N frames then exit 0 (CI proof)
//   --capture f.ppm  XGetImage the window after the last frame
//   --offscreen f.ppm  no window: Vulkan readback to PPM
//   --width/--height window size (default logical * HiDPI
//                    scale; scene stays 420x760, uniform scale)
//   --dump-state f   auditable shell/engine state on exit

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#define VK_USE_PLATFORM_XLIB_KHR
#include "backends/desktop/linux/shell_core.hpp"
#include "backends/desktop/linux/hidpi.hpp"
#include "backends/desktop/linux/x11_clipboard.hpp"
#include "backends/desktop/linux/x11_ime.hpp"

namespace {

using namespace fusion_shell;

bool capture_window(Display *dpy, Window win, int w, int h,
                    const char *path) {
    XSync(dpy, False);
    usleep(50000); // let the present land in the X server
    XImage *img = XGetImage(dpy, win, 0, 0, (unsigned)w, (unsigned)h,
                            AllPlanes, ZPixmap);
    if (!img) {
        printf("desktop: XGetImage failed (capture unavailable)\n");
        return false;
    }
    std::vector<unsigned char> rgba((size_t)w * h * 4);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            unsigned long px = XGetPixel(img, x, y);
            size_t at = ((size_t)y * w + x) * 4;
            rgba[at] = (unsigned char)((px & img->red_mask) >>
                                       __builtin_ctzl(img->red_mask));
            rgba[at + 1] = (unsigned char)((px & img->green_mask) >>
                                           __builtin_ctzl(img->green_mask));
            rgba[at + 2] = (unsigned char)((px & img->blue_mask) >>
                                           __builtin_ctzl(img->blue_mask));
            rgba[at + 3] = 255;
        }
    XDestroyImage(img);
    if (!write_ppm(path, rgba, w, h)) {
        printf("desktop: cannot write %s\n", path);
        return false;
    }
    printf("desktop: CAPTURE-OK %s %dx%d\n", path, w, h);
    return true;
}

struct X11Runner {
    Shell *s;
    Display *dpy = nullptr;
    Window win = None;
    fusion_x11::Clipboard clipboard;
    fusion_x11::Ime ime;
    bool running = true;
    long long max_frames = 0;

    // Engine copy/cut landed (seq bump): own the selections.
    void poll_clipboard_seq() {
        long long seq = fusion_clipboard_seq(s->engine);
        if (seq != s->last_clipboard_seq) {
            s->last_clipboard_seq = seq;
            clipboard.own(fusion_clipboard_get(s->engine));
        }
    }
    void request_paste(bool primary = false) {
        clipboard.request_paste(now_ms(), primary);
    }
    void drain_all() {
        drain_events(s);
        drain_hooks(s, [this](const std::string &hook) {
            if (hook == "clipboard-paste") request_paste();
        });
        poll_clipboard_seq();
    }

    void handle_key(XKeyEvent *ev) {
        s->keys_received++;
        clipboard.note_time(ev->time);
        bool ctrl = (ev->state & ControlMask) != 0;
        bool shift = (ev->state & ShiftMask) != 0;
        bool was_composing = ime.composing();
        std::string committed;
        KeySym sym = NoSymbol;
        int len = ime.lookup(ev, &committed, &sym);
        if (len < 0) return; // dead key swallowed as preedit
        long long code = map_keysym(sym, ctrl, shift);
        if (code == 22) { // Ctrl+V: sync system clipboard first
            request_paste();
            return;
        }
        if (code >= 0 && (ctrl || committed.empty() ||
                          committed.size() == 1)) {
            if (code == 'q' && max_frames == 0 &&
                s->engine.focus < 0) {
                running = false;
                return;
            }
            fusion_key(s->engine, code);
            drain_all();
            return;
        }
        if (!committed.empty()) {
            // Printable/IME text: commit through the IME
            // contract so preedit state and undo agree. Plain
            // ASCII in a focused field takes the same path
            // (one undo entry per commit, like Android).
            if (s->engine.focus >= 0 &&
                s->engine.kind[s->engine.focus] ==
                    FUSION_TEXT_FIELD) {
                if (!was_composing) fusion_ime_begin(s->engine);
                fusion_ime_commit(s->engine, committed);
            } else if (committed == "q" && max_frames == 0) {
                running = false;
                return;
            } else if (committed.size() == 1) {
                fusion_key(s->engine,
                           (unsigned char)committed[0]);
            }
            drain_all();
        }
    }
};

int run_window(Shell *s, const Options &opt) {
    Display *dpy = XOpenDisplay(nullptr);
    if (!dpy) {
        printf("desktop: cannot open X display (DISPLAY unset?); "
               "use --offscreen for the headless runner\n");
        return 3;
    }
    int screen = DefaultScreen(dpy);
    Window root = RootWindow(dpy, screen);
    fusion_hidpi::Report hidpi = fusion_hidpi::query(dpy, root);
    s->display_scale = hidpi.scale;
    int win_w = opt.win_w > 0
                    ? opt.win_w
                    : (int)(kLogicalW * hidpi.scale + 0.5);
    int win_h = opt.win_h > 0
                    ? opt.win_h
                    : (int)(kLogicalH * hidpi.scale + 0.5);
    Window win = XCreateSimpleWindow(
        dpy, root, 0, 0, (unsigned)win_w, (unsigned)win_h, 0,
        BlackPixel(dpy, screen), BlackPixel(dpy, screen));
    XStoreName(dpy, win, "Fusion UI (desktop shell)");
    XSelectInput(dpy, win,
                 ExposureMask | StructureNotifyMask | KeyPressMask |
                     ButtonPressMask | ButtonReleaseMask |
                     PointerMotionMask | PropertyChangeMask |
                     FocusChangeMask);
    Atom wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, win, &wm_delete, 1);
    XMapWindow(dpy, win);
    XSync(dpy, False);

    X11Runner runner;
    runner.s = s;
    runner.dpy = dpy;
    runner.win = win;
    runner.max_frames = opt.max_frames;
    runner.clipboard.init(dpy, win);
    runner.clipboard.on_paste =
        [&runner](bool ok, const std::string &text) {
            if (ok) {
                fusion_clipboard_sync(runner.s->engine, text);
                fusion_key(runner.s->engine, 22); // Ctrl+V paste
                printf("desktop: clipboard paste landed (%zu "
                       "bytes)\n",
                       text.size());
            }
            runner.drain_all();
        };
    runner.ime.on_preedit =
        [&runner](bool active, const std::string &preedit) {
            if (active) {
                fusion_ime_begin(runner.s->engine);
                fusion_ime_update(runner.s->engine, preedit);
            } else {
                fusion_ime_cancel(runner.s->engine);
            }
        };
    runner.ime.init(dpy, win);
    runner.ime.set_focus(true);

    std::vector<const char *> exts = {VK_KHR_SURFACE_EXTENSION_NAME,
                                      VK_KHR_XLIB_SURFACE_EXTENSION_NAME};
    bool blit_fallback = false;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    bool swapchain_ok = s->renderer.init_instance(exts);
    if (swapchain_ok) {
        surface = s->renderer.create_xlib_surface(dpy, win);
        swapchain_ok = surface != VK_NULL_HANDLE &&
                       s->renderer.init_device(surface);
    }
    if (swapchain_ok) {
        swapchain_ok = upload_atlas(s) &&
                       s->renderer.create_swapchain(
                           surface, (uint32_t)win_w, (uint32_t)win_h);
    }
    if (!swapchain_ok) {
        printf("desktop: Vulkan swapchain unavailable (%s); "
               "falling back to offscreen-render + XPutImage blit "
               "(presentation is NOT swapchain in this mode)\n",
               s->renderer.last_error.c_str());
        s->renderer.shutdown();
        s->atlas = fusion_vk::Texture{};
        s->text_atlas = fusion_vk::Texture{};
        s->image_texes.clear();
        s->image_hashes.clear();
        if (!s->renderer.init_instance({}) ||
            !s->renderer.init_device(VK_NULL_HANDLE) ||
            !upload_atlas(s) ||
            !s->renderer.create_offscreen(kLogicalW, kLogicalH,
                                          VK_FORMAT_R8G8B8A8_UNORM)) {
            printf("desktop: no Vulkan device for blit fallback "
                   "either: %s\n",
                   s->renderer.last_error.c_str());
            runner.ime.shutdown();
            XCloseDisplay(dpy);
            return 3;
        }
        blit_fallback = true;
    }
    s->mode = blit_fallback ? "blit-fallback" : "swapchain";
    printf("desktop: device %s mode=%s window=%dx%d scale=%.3f\n",
           s->renderer.device_name.c_str(), s->mode.c_str(), win_w,
           win_h, hidpi.scale);

    long long presented = 0;
    int cur_w = win_w, cur_h = win_h;
    while (runner.running) {
        while (XPending(dpy) > 0) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            if (runner.ime.filter(&ev)) continue;
            if (runner.clipboard.handle_event(ev)) continue;
            float scale = (float)cur_w / kLogicalW;
            float scale_h = (float)cur_h / kLogicalH;
            if (scale_h < scale) scale = scale_h;
            float offset_y = ((float)cur_h / scale - kLogicalH) / 2.0f;
            auto logical = [&](int px, int py, long long *lx,
                               long long *ly) {
                *lx = (long long)(px / scale);
                *ly = (long long)(py / scale - offset_y);
            };
            if (ev.type == ClientMessage &&
                (Atom)ev.xclient.data.l[0] == wm_delete) {
                runner.running = false;
            } else if (ev.type == FocusIn) {
                runner.ime.set_focus(true);
            } else if (ev.type == FocusOut) {
                runner.ime.set_focus(false);
            } else if (ev.type == ConfigureNotify) {
                if (ev.xconfigure.width != cur_w ||
                    ev.xconfigure.height != cur_h) {
                    cur_w = ev.xconfigure.width;
                    cur_h = ev.xconfigure.height;
                    if (!blit_fallback && cur_w > 0 && cur_h > 0)
                        s->renderer.recreate_swapchain(
                            (uint32_t)cur_w, (uint32_t)cur_h);
                }
            } else if (ev.type == ButtonPress ||
                       ev.type == ButtonRelease) {
                s->pointer_events++;
                runner.clipboard.note_time(ev.xbutton.time);
                long long lx, ly;
                logical(ev.xbutton.x, ev.xbutton.y, &lx, &ly);
                if (ev.xbutton.button == 4 || ev.xbutton.button == 5) {
                    if (ev.type == ButtonPress) {
                        long long id =
                            fusion_scroll_at(s->engine, lx, ly);
                        if (id >= 0)
                            fusion_scroll_by(
                                s->engine, id,
                                ev.xbutton.button == 4 ? -48 : 48);
                    }
                } else if (ev.xbutton.button == 2) {
                    // Middle-click pastes PRIMARY (X11 custom).
                    if (ev.type == ButtonPress)
                        runner.request_paste(true);
                } else if (ev.xbutton.button == 1) {
                    if (ev.type == ButtonPress) {
                        fusion_pointer_move(s->engine, lx, ly);
                        fusion_pointer_down(s->engine, lx, ly);
                    } else {
                        fusion_pointer_up(s->engine, lx, ly);
                        runner.drain_all();
                    }
                }
            } else if (ev.type == MotionNotify) {
                long long lx, ly;
                logical(ev.xmotion.x, ev.xmotion.y, &lx, &ly);
                fusion_pointer_move(s->engine, lx, ly);
            } else if (ev.type == KeyPress) {
                runner.handle_key(&ev.xkey);
            }
        }
        runner.clipboard.poll(now_ms());
        if (!runner.running) break;

        float scale = (float)cur_w / kLogicalW;
        float scale_h = (float)cur_h / kLogicalH;
        if (scale_h < scale) scale = scale_h;
        if (scale <= 0) scale = 1.0f;
        s->raster_scale = scale;
        float offset_y = ((float)cur_h / scale - kLogicalH) / 2.0f;

        std::vector<fusion_dl::Vertex> verts;
        std::vector<fusion_vk::Segment> segments;
        std::string error;
        if (!build_frame(s, &verts, &segments, &error)) {
            printf("desktop: frame build failed: %s\n", error.c_str());
            runner.ime.shutdown();
            XCloseDisplay(dpy);
            return 1;
        }
        runner.drain_all();
        if (!s->dl_changed && opt.max_frames == 0 && presented > 0) {
            usleep(8000);
            continue;
        }
        if (blit_fallback) {
            fusion_vk::PushConstants push{
                (float)kLogicalW, (float)kLogicalH, 1.0f, 0.0f,
                (float)kLogicalH, 0.0f};
            std::vector<unsigned char> rgba;
            if (!s->renderer.render_offscreen(
                    reinterpret_cast<const fusion_vk::Vertex *>(
                        verts.data()),
                    (uint32_t)verts.size(), segments, push, 0.05f,
                    0.05f, 0.10f) ||
                !s->renderer.readback_offscreen(&rgba)) {
                printf("desktop: blit render failed: %s\n",
                       s->renderer.last_error.c_str());
                runner.ime.shutdown();
                XCloseDisplay(dpy);
                return 1;
            }
            // Nearest-neighbour scale logical -> window (the
            // swapchain path scales in the shader; this is
            // only the no-swapchain fallback presentation).
            std::vector<unsigned char> img((size_t)cur_w * cur_h * 4,
                                           0);
            for (int y = 0; y < cur_h; y++) {
                int ly = (int)(y / scale - offset_y);
                if (ly < 0 || ly >= kLogicalH) continue;
                for (int x = 0; x < cur_w; x++) {
                    int lx = (int)(x / scale);
                    if (lx < 0 || lx >= kLogicalW) continue;
                    const unsigned char *src =
                        &rgba[((size_t)ly * kLogicalW + lx) * 4];
                    unsigned char *dst =
                        &img[((size_t)y * cur_w + x) * 4];
                    dst[0] = src[2]; dst[1] = src[1];
                    dst[2] = src[0]; dst[3] = 255; // BGRA for XImage
                }
            }
            XImage *ximg = XCreateImage(
                dpy, DefaultVisual(dpy, screen), 24, ZPixmap, 0,
                (char *)img.data(), (unsigned)cur_w, (unsigned)cur_h,
                32, 0);
            if (!ximg) {
                printf("desktop: XCreateImage failed\n");
                runner.ime.shutdown();
                XCloseDisplay(dpy);
                return 1;
            }
            XPutImage(dpy, win, DefaultGC(dpy, screen), ximg, 0, 0, 0,
                      0, (unsigned)cur_w, (unsigned)cur_h);
            ximg->data = nullptr; // img vector owns the pixels
            XDestroyImage(ximg);
            XFlush(dpy);
            presented++;
        } else {
            fusion_vk::PushConstants push{
                (float)s->renderer.swapchain_width(),
                (float)s->renderer.swapchain_height(), scale,
                offset_y, (float)kLogicalH, 0.0f};
            fusion_vk::PresentResult result =
                s->renderer.present_frame(
                    reinterpret_cast<const fusion_vk::Vertex *>(
                        verts.data()),
                    (uint32_t)verts.size(), segments, push, 0.05f,
                    0.05f, 0.10f);
            if (result == fusion_vk::PresentResult::kRecreate) {
                if (cur_w > 0 && cur_h > 0)
                    s->renderer.recreate_swapchain((uint32_t)cur_w,
                                                   (uint32_t)cur_h);
                continue;
            }
            if (result == fusion_vk::PresentResult::kError) {
                printf("desktop: present failed: %s\n",
                       s->renderer.last_error.c_str());
                runner.ime.shutdown();
                XCloseDisplay(dpy);
                return 1;
            }
            presented++;
        }
        if (opt.max_frames > 0 && presented >= opt.max_frames) {
            if (opt.capture_path)
                capture_window(dpy, win, cur_w, cur_h,
                               opt.capture_path);
            break;
        }
        if (opt.max_frames == 0) usleep(8000); // ~120 Hz cap
    }
    s->renderer.wait_idle();
    printf("desktop: WINDOW-OK presented=%lld dl_cmds=%lld "
           "shaped_cmds=%lld mode=%s on %s\n",
           presented, s->dl_cmds, s->shaped_cmds, s->mode.c_str(),
           s->renderer.device_name.c_str());
    dump_state(s, opt.dump_path);
    runner.ime.shutdown();
    XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    using namespace fusion_shell;
    setvbuf(stdout, nullptr, _IOLBF, 0); // auditable logs
    Options opt;
    if (!parse_options(argc, argv, &opt)) return 2;
    Shell shell;
    shell.renderer.log_fn = log_line;
    fusion_set_root(shell.engine, build_Widgets(shell.engine));
    int rc = opt.offscreen_path
                 ? run_offscreen(&shell, opt.offscreen_path)
                 : run_window(&shell, opt);
    if (opt.offscreen_path) dump_state(&shell, opt.dump_path);
    shutdown_shell(&shell);
    return rc;
}
