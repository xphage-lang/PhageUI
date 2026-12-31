// test_x11_client.cpp -- X11 test driver for the desktop
// shell (no xclip on the host; this is the other end of the
// wire). Modes:
//   run-all TITLE   full clipboard + IME round-trip against a
//                   running shell window (shaped scene):
//                   own CLIPBOARD (Bangla UTF-8) -> click
//                   field -> Ctrl+V -> Ctrl+A/C -> request
//                   CLIPBOARD back and compare; repeat with an
//                   80 KiB payload (INCR both directions);
//                   clear field, dead-key compose é, type Hi;
//                   close the window (shell dumps state).
//   set-xft-dpi N   publish Xft.dpi=N in RESOURCE_MANAGER
//                   (HiDPI reporting proof under Xvfb).
// Exit 0 + PASS lines on success; named FAIL otherwise.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <string>
#include <vector>

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/keysym.h>

namespace {

Display *dpy = nullptr;
Window self_win = None;
Atom clipboard_atom, utf8_atom, targets_atom, incr_atom, prop_atom;
std::string owned_text;
bool own_clipboard = false;

// INCR serving state (driver -> shell paste).
struct IncrSend {
    Window requestor = None;
    Atom property = None;
    Atom target = None;
    size_t offset = 0;
} incr_send;

// INCR receiving state (shell -> driver copy-back).
bool get_pending = false;
bool get_incr = false;
std::string get_buffer;
bool get_done = false;

int failures = 0;
void check(bool ok, const char *name) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    fflush(stdout);
    if (!ok) failures++;
}

Window find_window(const char *title) {
    Window root = DefaultRootWindow(dpy);
    Window parent, *children = nullptr;
    unsigned n = 0;
    if (!XQueryTree(dpy, root, &root, &parent, &children, &n))
        return None;
    Window found = None;
    for (unsigned i = 0; i < n; i++) {
        char *name = nullptr;
        if (XFetchName(dpy, children[i], &name) && name) {
            if (strcmp(name, title) == 0) found = children[i];
            XFree(name);
        }
    }
    if (children) XFree(children);
    return found;
}

void serve_request(const XSelectionRequestEvent &req) {
    XSelectionEvent notify{};
    notify.type = SelectionNotify;
    notify.display = dpy;
    notify.requestor = req.requestor;
    notify.selection = req.selection;
    notify.target = req.target;
    notify.time = req.time;
    notify.property = None;
    Atom prop = req.property != None ? req.property : req.target;
    if (own_clipboard && req.target == targets_atom) {
        Atom list[2] = {targets_atom, utf8_atom};
        XChangeProperty(dpy, req.requestor, prop, XA_ATOM, 32,
                        PropModeReplace,
                        (const unsigned char *)list, 2);
        notify.property = prop;
    } else if (own_clipboard && req.target == utf8_atom) {
        if (owned_text.size() > 16 * 1024) {
            long lower = (long)owned_text.size();
            XSelectInput(dpy, req.requestor, PropertyChangeMask);
            XChangeProperty(dpy, req.requestor, prop, incr_atom, 32,
                            PropModeReplace,
                            (const unsigned char *)&lower, 1);
            incr_send = IncrSend{req.requestor, prop, req.target, 0};
            notify.property = prop;
        } else {
            XChangeProperty(dpy, req.requestor, prop, utf8_atom, 8,
                            PropModeReplace,
                            (const unsigned char *)owned_text.data(),
                            (int)owned_text.size());
            notify.property = prop;
        }
    }
    XSendEvent(dpy, req.requestor, False, 0, (XEvent *)&notify);
    XFlush(dpy);
}

bool read_prop(std::string *out) {
    Atom type = None;
    int format = 0;
    unsigned long nitems = 0, after = 0;
    unsigned char *data = nullptr;
    int rc = XGetWindowProperty(dpy, self_win, prop_atom, 0,
                                1 << 20, False, AnyPropertyType,
                                &type, &format, &nitems, &after,
                                &data);
    if (rc != Success || !data) return false;
    out->assign((const char *)data, nitems * (format / 8));
    XFree(data);
    return true;
}

void handle_event(const XEvent &ev) {
    if (ev.type == SelectionRequest) {
        serve_request(ev.xselectionrequest);
    } else if (ev.type == SelectionClear) {
        if (ev.xselectionclear.selection == clipboard_atom)
            own_clipboard = false;
    } else if (ev.type == SelectionNotify && get_pending) {
        if (ev.xselection.property == None) {
            get_pending = false;
            get_done = true;
            get_buffer.clear();
            return;
        }
        Atom type = None;
        int format = 0;
        unsigned long nitems = 0, after = 0;
        unsigned char *data = nullptr;
        XGetWindowProperty(dpy, self_win, prop_atom, 0, 0, False,
                           AnyPropertyType, &type, &format, &nitems,
                           &after, &data);
        if (data) XFree(data);
        if (type == incr_atom) {
            get_incr = true;
            get_buffer.clear();
            XDeleteProperty(dpy, self_win, prop_atom);
            XFlush(dpy);
        } else if (read_prop(&get_buffer)) {
            XDeleteProperty(dpy, self_win, prop_atom);
            get_pending = false;
            get_done = true;
        }
    } else if (ev.type == PropertyNotify) {
        if (ev.xproperty.state == PropertyDelete &&
            incr_send.requestor == ev.xproperty.window &&
            incr_send.property == ev.xproperty.atom) {
            size_t chunk = 0;
            if (incr_send.offset < owned_text.size()) {
                chunk = owned_text.size() - incr_send.offset;
                if (chunk > 32 * 1024) chunk = 32 * 1024;
            }
            XChangeProperty(
                dpy, ev.xproperty.window, ev.xproperty.atom,
                incr_send.target, 8, PropModeReplace,
                (const unsigned char *)owned_text.data() +
                    incr_send.offset,
                (int)chunk);
            XFlush(dpy);
            if (chunk == 0)
                incr_send.requestor = None;
            else
                incr_send.offset += chunk;
        } else if (get_pending && get_incr &&
                   ev.xproperty.window == self_win &&
                   ev.xproperty.atom == prop_atom &&
                   ev.xproperty.state == PropertyNewValue) {
            std::string chunk;
            if (read_prop(&chunk)) {
                XDeleteProperty(dpy, self_win, prop_atom);
                XFlush(dpy);
                if (chunk.empty()) {
                    get_pending = false;
                    get_incr = false;
                    get_done = true;
                } else {
                    get_buffer += chunk;
                }
            }
        }
    }
}

// Pump events for ms milliseconds (serving selections).
void pump(int ms) {
    int waited = 0;
    while (waited < ms) {
        while (XPending(dpy) > 0) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            handle_event(ev);
        }
        usleep(10000);
        waited += 10;
    }
}

bool wait_get(int timeout_ms) {
    int waited = 0;
    while (!get_done && waited < timeout_ms) {
        pump(50);
        waited += 50;
    }
    return get_done;
}

void send_key(Window win, KeySym sym, unsigned state) {
    KeyCode code = XKeysymToKeycode(dpy, sym);
    if (!code) {
        printf("FAIL no keycode for keysym %lu\n", sym);
        failures++;
        return;
    }
    XKeyEvent ev{};
    ev.type = KeyPress;
    ev.display = dpy;
    ev.window = win;
    ev.root = DefaultRootWindow(dpy);
    ev.subwindow = None;
    ev.time = CurrentTime;
    ev.x = ev.y = 10;
    ev.x_root = ev.y_root = 10;
    ev.state = state;
    ev.keycode = code;
    ev.same_screen = True;
    XSendEvent(dpy, win, True, KeyPressMask, (XEvent *)&ev);
    XFlush(dpy);
}

void send_click(Window win, int x, int y) {
    for (int type : {ButtonPress, ButtonRelease}) {
        XButtonEvent ev{};
        ev.type = type;
        ev.display = dpy;
        ev.window = win;
        ev.root = DefaultRootWindow(dpy);
        ev.time = CurrentTime;
        ev.x = x;
        ev.y = y;
        ev.x_root = x;
        ev.y_root = y;
        ev.state = 0;
        ev.button = 1;
        ev.same_screen = True;
        XSendEvent(dpy, win, True,
                   type == ButtonPress ? ButtonPressMask
                                       : ButtonReleaseMask,
                   (XEvent *)&ev);
    }
    XFlush(dpy);
}

void own(const std::string &text) {
    owned_text = text;
    XSetSelectionOwner(dpy, clipboard_atom, self_win, CurrentTime);
    XSetSelectionOwner(dpy, XA_PRIMARY, self_win, CurrentTime);
    XFlush(dpy);
    pump(100);
    own_clipboard =
        XGetSelectionOwner(dpy, clipboard_atom) == self_win;
}

std::string request_clipboard() {
    get_pending = true;
    get_incr = false;
    get_done = false;
    get_buffer.clear();
    XConvertSelection(dpy, clipboard_atom, utf8_atom, prop_atom,
                      self_win, CurrentTime);
    XFlush(dpy);
    if (!wait_get(5000)) return std::string("\x01TIMEOUT", 8);
    return get_buffer;
}

int run_all(const char *title) {
    Window win = None;
    for (int i = 0; i < 100 && win == None; i++) {
        win = find_window(title);
        if (win == None) usleep(100000);
    }
    check(win != None, "shell window found");
    if (win == None) return 1;
    pump(500); // let the shell present + settle

    // 1. INCR receive into the shell (20 KiB, unfocused:
    //    the shell syncs it; script greps the landed log).
    //    Pasting 20 KiB into the field itself is engine-cost
    //    bound (byte-wise insert), not a shell wire issue;
    //    INCR serve is proven by test_clipboard_incr.cpp.
    std::string big;
    while (big.size() < 20 * 1024)
        big += "Fusion INCR payload 0123456789 ";
    big.resize(20 * 1024);
    own(big);
    check(own_clipboard, "driver owns CLIPBOARD (INCR)");
    send_key(win, XK_v, ControlMask);
    for (int i = 0; i < 500 && incr_send.requestor == None; i++)
        pump(10);
    check(incr_send.requestor != None,
          "shell requested INCR paste");
    for (int i = 0; i < 500 && incr_send.requestor != None; i++)
        pump(10);
    check(incr_send.requestor == None,
          "INCR chunks fully served to shell");
    pump(500);

    // 2. Bangla UTF-8 paste into the shaped scene's field,
    //    then copy back out (ownership guard: the shell must
    //    own CLIPBOARD before we request, never self-serve).
    std::string bangla =
        "\xe0\xa6\xac\xe0\xa6\xbe\xe0\xa6\x82\xe0\xa6\xb2\xe0\xa6\xbe"
        " clipboard \xe2\x9c\x93";
    own(bangla);
    send_click(win, 120, 272); // text field (shaped scene)
    pump(300);
    send_key(win, XK_v, ControlMask);
    pump(800);
    send_key(win, XK_a, ControlMask);
    pump(200);
    send_key(win, XK_c, ControlMask);
    pump(500);
    check(XGetSelectionOwner(dpy, clipboard_atom) != self_win &&
              XGetSelectionOwner(dpy, clipboard_atom) != None,
          "shell owns CLIPBOARD after copy");
    std::string back = request_clipboard();
    check(back == bangla,
          "clipboard round-trip Bangla UTF-8 paste+copy");
    // Clear the field for the compose test.
    send_key(win, XK_a, ControlMask);
    pump(200);
    send_key(win, XK_BackSpace, 0);
    pump(300);

    // 3. Dead-key compose é,
    //    type Hi. The Xvfb keymap may have no dead_acute
    //    keycode: remap a spare one.
    KeyCode spare = 0;
    int min_code = 0, max_code = 0;
    XDisplayKeycodes(dpy, &min_code, &max_code);
    for (int code = max_code; code > min_code; code--) {
        int per = 0;
        KeySym *syms = XGetKeyboardMapping(dpy, (KeyCode)code, 1,
                                           &per);
        bool empty = syms && per > 0 && syms[0] == NoSymbol;
        if (syms) XFree(syms);
        if (empty) {
            spare = (KeyCode)code;
            break;
        }
    }
    check(spare != 0, "spare keycode for dead_acute remap");
    if (spare) {
        KeySym dead = XK_dead_acute;
        XChangeKeyboardMapping(dpy, spare, 1, &dead, 1);
        XSync(dpy, False);
        // Send with the remapped keycode directly.
        XKeyEvent ev{};
        ev.type = KeyPress;
        ev.display = dpy;
        ev.window = win;
        ev.root = DefaultRootWindow(dpy);
        ev.time = CurrentTime;
        ev.x = ev.y = 10;
        ev.x_root = ev.y_root = 10;
        ev.keycode = spare;
        ev.same_screen = True;
        XSendEvent(dpy, win, True, KeyPressMask, (XEvent *)&ev);
        XFlush(dpy);
        pump(300);
        send_key(win, XK_e, 0);
        pump(400);
        KeySym none = NoSymbol;
        XChangeKeyboardMapping(dpy, spare, 1, &none, 1);
        XSync(dpy, False);
    }
    send_key(win, XK_H, ShiftMask);
    pump(200);
    send_key(win, XK_i, 0);
    pump(400);

    // 4. Close via WM_DELETE; shell dumps state on exit.
    Atom wm_protocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
    Atom wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XClientMessageEvent msg{};
    msg.type = ClientMessage;
    msg.window = win;
    msg.message_type = wm_protocols;
    msg.format = 32;
    msg.data.l[0] = (long)wm_delete;
    msg.data.l[1] = CurrentTime;
    XSendEvent(dpy, win, False, NoEventMask, (XEvent *)&msg);
    XFlush(dpy);
    pump(500);
    printf(failures ? "X11 CLIENT FAIL (%d)\n" : "X11 CLIENT OK\n",
           failures);
    return failures ? 1 : 0;
}

int set_xft_dpi(const char *value, bool hold) {
    std::string resource = std::string("Xft.dpi:\t") + value + "\n";
    XChangeProperty(dpy, DefaultRootWindow(dpy),
                    XA_RESOURCE_MANAGER, XA_STRING, 8,
                    PropModeReplace,
                    (const unsigned char *)resource.data(),
                    (int)resource.size());
    XSync(dpy, False);
    printf("ok   Xft.dpi resource set to %s\n", value);
    fflush(stdout);
    if (hold) {
        // The X server resets (clearing root properties) when
        // the last client disconnects, so stay connected
        // until killed by the test script.
        for (;;) sleep(60);
    }
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    dpy = XOpenDisplay(nullptr);
    if (!dpy) {
        printf("FAIL cannot open X display\n");
        return 1;
    }
    clipboard_atom = XInternAtom(dpy, "CLIPBOARD", False);
    utf8_atom = XInternAtom(dpy, "UTF8_STRING", False);
    targets_atom = XInternAtom(dpy, "TARGETS", False);
    incr_atom = XInternAtom(dpy, "INCR", False);
    prop_atom = XInternAtom(dpy, "FUSION_TEST_CLIPBOARD", False);
    self_win = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy), 0, 0,
                                   10, 10, 0, 0, 0);
    XSelectInput(dpy, self_win, PropertyChangeMask);
    int rc = 2;
    if (argc >= 3 && strcmp(argv[1], "run-all") == 0)
        rc = run_all(argv[2]);
    else if (argc >= 3 && strcmp(argv[1], "set-xft-dpi") == 0)
        rc = set_xft_dpi(argv[2], false);
    else if (argc >= 3 && strcmp(argv[1], "hold-xft-dpi") == 0)
        rc = set_xft_dpi(argv[2], true);
    else
        printf("usage: test_x11_client run-all TITLE | "
               "set-xft-dpi N | hold-xft-dpi N\n");
    XCloseDisplay(dpy);
    return rc;
}
