// hidpi.hpp -- desktop display-scale (HiDPI) reporting.
//
// The engine's logical space stays 420x760; what the shell
// needs from the display is the device-pixel scale so the
// initial window size, the shaped-text raster scale and the
// presentation scale agree with the physical display instead
// of only with whatever window size happened to be requested.
// Sources, in precedence order:
//   1. Xft.dpi (X resource database / RESOURCE_MANAGER): what
//      GNOME/KDE/Xfce publish for X11 apps; scale = dpi/96.
//   2. XRANDR output geometry: mode pixels vs physical mm of
//      the output the window sits on; scale = dpi/96.
//   3. 1.0, logged.
// libXrandr headers are not assumed: the library is dlopen()ed
// and the three entry points resolved dynamically (same
// pattern as the Vulkan core), with the stable Xrandr ABI
// structs declared locally. Absence is logged, never fatal.
// The pure conversions are unit-tested (tests/desktop/
// test_hidpi.cpp); the X queries run under Xvfb in the suite.
#pragma once

#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

#include <X11/Xlib.h>
#include <X11/Xresource.h>

namespace fusion_hidpi {

// Scale is clamped to a sane desktop range; a bogus dpi
// (virtual displays reporting 0mm, stale resources) must not
// produce a 10x window.
inline double clamp_scale(double scale) {
    if (!(scale > 0.0)) return 1.0;
    if (scale < 0.5) return 0.5;
    if (scale > 4.0) return 4.0;
    return scale;
}

inline double scale_from_dpi(double dpi) {
    if (!(dpi > 0.0)) return 1.0;
    return clamp_scale(dpi / 96.0);
}

// Parse an Xft.dpi resource value ("192", "144.0", junk).
// Returns <= 0 when unusable.
inline double parse_xft_dpi(const char *value) {
    if (!value) return -1;
    char *end = nullptr;
    double dpi = strtod(value, &end);
    if (end == value || !(dpi > 0.0) || dpi > 1000.0) return -1;
    return dpi;
}

// XRANDR output: pixels across vs physical width in mm.
// mm <= 0 (projectors, virtual outputs) is unusable.
inline double scale_from_output(int px_w, int mm_w) {
    if (px_w <= 0 || mm_w <= 0) return -1;
    double dpi = px_w / (mm_w / 25.4);
    return scale_from_dpi(dpi);
}

struct Report {
    double scale = 1.0;
    double xft_dpi = -1;   // <=0: not published
    double randr_scale = -1;
    std::string source = "default 1.0 (no Xft.dpi, no XRANDR)";
};

// ---- XRANDR via dlopen (stable ABI, declared locally) -------
namespace detail {
typedef unsigned long XID_;
struct XRRScreenResources {
    Time timestamp;
    Time configTimestamp;
    int ncrtc;
    XID_ *crtcs;
    int noutput;
    XID_ *outputs;
    int nmode;
    void *modes;
};
struct XRRCrtcInfo {
    Time timestamp;
    int x, y;
    unsigned int width, height;
    XID_ mode;
    unsigned short rotation;
    int noutput;
    XID_ *outputs;
    unsigned short rotations;
    int npossible;
    XID_ *possible;
};
struct XRROutputInfo {
    Time timestamp;
    XID_ crtc;
    char *name;
    int nameLen;
    unsigned long mm_width;
    unsigned long mm_height;
    unsigned short connection; // 0 = connected
    unsigned short subpixel_order;
    int ncrtc;
    XID_ *crtcs;
    int nclone;
    XID_ *clones;
    int nmode;
    int npreferred;
    XID_ *modes;
};
typedef XRRScreenResources *(*GetResourcesFn)(Display *, Window);
typedef XRRCrtcInfo *(*GetCrtcFn)(Display *, XRRScreenResources *,
                                  XID_);
typedef XRROutputInfo *(*GetOutputFn)(Display *,
                                      XRRScreenResources *, XID_);
typedef void (*FreeResourcesFn)(XRRScreenResources *);
typedef void (*FreeCrtcFn)(XRRCrtcInfo *);
typedef void (*FreeOutputFn)(XRROutputInfo *);
} // namespace detail

// Scale of the output containing point (px, py), or the first
// connected output when the point is on none. -1 = unknown.
inline double randr_scale_at(Display *dpy, Window root, int px,
                             int py) {
    using namespace detail;
    // RTLD_NODELETE and never dlclose: libXrandr registers an
    // Xlib extension close hook; unloading it makes the later
    // XCloseDisplay jump into unmapped code (reproduced).
    void *lib = dlopen("libXrandr.so.2",
                       RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
    if (!lib)
        lib = dlopen("libXrandr.so",
                     RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
    if (!lib) return -1;
    auto get_res = (GetResourcesFn)dlsym(
        lib, "XRRGetScreenResourcesCurrent");
    auto get_crtc = (GetCrtcFn)dlsym(lib, "XRRGetCrtcInfo");
    auto get_out = (GetOutputFn)dlsym(lib, "XRRGetOutputInfo");
    auto free_res = (FreeResourcesFn)dlsym(
        lib, "XRRFreeScreenResources");
    auto free_crtc = (FreeCrtcFn)dlsym(lib, "XRRFreeCrtcInfo");
    auto free_out = (FreeOutputFn)dlsym(lib, "XRRFreeOutputInfo");
    double result = -1;
    if (get_res && get_crtc && get_out) {
        XRRScreenResources *res = get_res(dpy, root);
        if (res) {
            double first = -1;
            for (int i = 0; i < res->noutput; i++) {
                XRROutputInfo *out = get_out(dpy, res, res->outputs[i]);
                if (!out) continue;
                if (out->connection == 0 && out->crtc != 0) {
                    XRRCrtcInfo *crtc = get_crtc(dpy, res, out->crtc);
                    if (crtc) {
                        double s = scale_from_output(
                            (int)crtc->width, (int)out->mm_width);
                        if (s > 0 && first < 0) first = s;
                        if (s > 0 && px >= crtc->x &&
                            px < crtc->x + (int)crtc->width &&
                            py >= crtc->y &&
                            py < crtc->y + (int)crtc->height)
                            result = s;
                        if (free_crtc) free_crtc(crtc);
                    }
                }
                if (free_out) free_out(out);
                if (result > 0) break;
            }
            if (result < 0) result = first;
            if (free_res) free_res(res);
        }
    }
    return result; // lib stays loaded (see above)
}

// Full report for a display; logs one auditable line.
inline Report query(Display *dpy, Window root) {
    Report report;
    const char *xft = XGetDefault(dpy, "Xft", "dpi");
    report.xft_dpi = parse_xft_dpi(xft);
    report.randr_scale = randr_scale_at(dpy, root, 0, 0);
    if (report.xft_dpi > 0) {
        report.scale = scale_from_dpi(report.xft_dpi);
        report.source = "Xft.dpi";
    } else if (report.randr_scale > 0) {
        report.scale = report.randr_scale;
        report.source = "XRANDR output";
    }
    printf("desktop: display scale %.3f (source=%s xft_dpi=%.1f "
           "randr_scale=%.3f)\n",
           report.scale, report.source.c_str(), report.xft_dpi,
           report.randr_scale);
    return report;
}

} // namespace fusion_hidpi
