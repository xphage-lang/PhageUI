// test_clipboard_incr.cpp -- INCR protocol unit test for
// x11_clipboard.hpp, two X connections in one process (the
// engine's large-paste insert cost must not gate the wire
// protocol proof; the driver test covers INCR receive into
// the real shell, this covers both directions byte-exact).
// Run under Xvfb by run_desktop.sh.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <string>

#include <X11/Xlib.h>
#include <X11/Xatom.h>

#include "backends/desktop/linux/x11_clipboard.hpp"

static int failures = 0;
static void check(bool ok, const char *name) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok) failures++;
}

int main() {
    Display *dpy_a = XOpenDisplay(nullptr);
    Display *dpy_b = XOpenDisplay(nullptr);
    if (!dpy_a || !dpy_b) {
        printf("FAIL cannot open X displays\n");
        return 1;
    }
    Window win_a = XCreateSimpleWindow(
        dpy_a, DefaultRootWindow(dpy_a), 0, 0, 10, 10, 0, 0, 0);
    Window win_b = XCreateSimpleWindow(
        dpy_b, DefaultRootWindow(dpy_b), 0, 0, 10, 10, 0, 0, 0);
    XSelectInput(dpy_a, win_a, PropertyChangeMask);
    XSelectInput(dpy_b, win_b, PropertyChangeMask);
    XSync(dpy_a, False);
    XSync(dpy_b, False);

    Atom clipboard = XInternAtom(dpy_a, "CLIPBOARD", False);
    Atom utf8 = XInternAtom(dpy_a, "UTF8_STRING", False);
    Atom incr = XInternAtom(dpy_a, "INCR", False);
    Atom prop = XInternAtom(dpy_b, "FUSION_TEST_INCR", False);

    std::string big;
    while (big.size() < 40 * 1024)
        big += "INCR payload \xe0\xa6\xac\xe0\xa6\xbe\xe0\xa6\x82 ";
    big.resize(40 * 1024);

    // Direction 1: Clipboard (A) serves INCR to raw client (B).
    fusion_x11::Clipboard clip;
    clip.init(dpy_a, win_a);
    clip.own(big);
    check(clip.owns_clipboard(), "clipboard owns CLIPBOARD");
    XConvertSelection(dpy_b, clipboard, utf8, prop, win_b,
                      CurrentTime);
    XFlush(dpy_b);
    std::string received;
    bool receiving_incr = false;
    bool done = false;
    for (int iter = 0; iter < 1000 && !done; iter++) {
        while (XPending(dpy_a) > 0) {
            XEvent ev;
            XNextEvent(dpy_a, &ev);
            clip.handle_event(ev);
        }
        while (XPending(dpy_b) > 0) {
            XEvent ev;
            XNextEvent(dpy_b, &ev);
            if (ev.type == SelectionNotify) {
                Atom type = None;
                int format = 0;
                unsigned long n = 0, after = 0;
                unsigned char *data = nullptr;
                XGetWindowProperty(dpy_b, win_b, prop, 0, 0, False,
                                   AnyPropertyType, &type, &format,
                                   &n, &after, &data);
                if (data) XFree(data);
                check(type == incr,
                      "serve side announces INCR for 40KiB");
                receiving_incr = type == incr;
                XDeleteProperty(dpy_b, win_b, prop);
                XFlush(dpy_b);
            } else if (ev.type == PropertyNotify && receiving_incr &&
                       ev.xproperty.state == PropertyNewValue) {
                Atom type = None;
                int format = 0;
                unsigned long n = 0, after = 0;
                unsigned char *data = nullptr;
                XGetWindowProperty(dpy_b, win_b, prop, 0, 1 << 20,
                                   False, AnyPropertyType, &type,
                                   &format, &n, &after, &data);
                std::string chunk;
                if (data) {
                    chunk.assign((const char *)data, n);
                    XFree(data);
                }
                XDeleteProperty(dpy_b, win_b, prop);
                XFlush(dpy_b);
                if (chunk.empty())
                    done = true;
                else
                    received += chunk;
            }
        }
        usleep(5000);
    }
    printf("     served INCR bytes=%zu expected=%zu\n",
           received.size(), big.size());
    check(done && received == big,
          "INCR serve reassembles byte-exact");

    // Direction 2: raw client (B) serves INCR, Clipboard (A)
    // receives via request_paste.
    // B takes ownership; A requests.
    XSetSelectionOwner(dpy_b, clipboard, win_b, CurrentTime);
    XFlush(dpy_b);
    usleep(100000);
    while (XPending(dpy_a) > 0) {
        XEvent ev;
        XNextEvent(dpy_a, &ev);
        clip.handle_event(ev);
    }
    check(!clip.owns_clipboard(),
          "SelectionClear tracked (ownership lost)");
    std::string pasted;
    bool paste_ok = false;
    bool paste_done = false;
    clip.on_paste = [&](bool ok, const std::string &text) {
        paste_ok = ok;
        pasted = text;
        paste_done = true;
    };
    clip.request_paste(0);
    size_t send_offset = 0;
    bool sending = false;
    Atom send_prop = None;
    for (int iter = 0; iter < 1000 && !paste_done; iter++) {
        while (XPending(dpy_b) > 0) {
            XEvent ev;
            XNextEvent(dpy_b, &ev);
            if (ev.type == SelectionRequest) {
                auto &req = ev.xselectionrequest;
                long lower = (long)big.size();
                XSelectInput(dpy_b, req.requestor,
                             PropertyChangeMask);
                XChangeProperty(dpy_b, req.requestor, req.property,
                                incr, 32, PropModeReplace,
                                (const unsigned char *)&lower, 1);
                XSelectionEvent notify{};
                notify.type = SelectionNotify;
                notify.display = dpy_b;
                notify.requestor = req.requestor;
                notify.selection = req.selection;
                notify.target = req.target;
                notify.property = req.property;
                notify.time = req.time;
                XSendEvent(dpy_b, req.requestor, False, 0,
                           (XEvent *)&notify);
                XFlush(dpy_b);
                sending = true;
                send_prop = req.property;
                send_offset = 0;
            } else if (ev.type == PropertyNotify && sending &&
                       ev.xproperty.state == PropertyDelete &&
                       ev.xproperty.atom == send_prop) {
                size_t chunk = 0;
                if (send_offset < big.size()) {
                    chunk = big.size() - send_offset;
                    if (chunk > 32 * 1024) chunk = 32 * 1024;
                }
                XChangeProperty(
                    dpy_b, ev.xproperty.window, send_prop, utf8, 8,
                    PropModeReplace,
                    (const unsigned char *)big.data() + send_offset,
                    (int)chunk);
                XFlush(dpy_b);
                send_offset += chunk;
                if (chunk == 0) sending = false;
            }
        }
        while (XPending(dpy_a) > 0) {
            XEvent ev;
            XNextEvent(dpy_a, &ev);
            clip.handle_event(ev);
        }
        usleep(5000);
    }
    printf("     received INCR bytes=%zu expected=%zu\n",
           pasted.size(), big.size());
    check(paste_done && paste_ok && pasted == big,
          "INCR receive reassembles byte-exact");

    printf(failures ? "CLIPBOARD INCR FAIL (%d)\n"
                    : "CLIPBOARD INCR OK\n",
           failures);
    XCloseDisplay(dpy_a);
    XCloseDisplay(dpy_b);
    return failures ? 1 : 0;
}
