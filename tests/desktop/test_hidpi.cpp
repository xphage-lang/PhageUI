// test_hidpi.cpp -- HiDPI scale conversion + dead-key compose
// unit tests (pure parts; the X queries run under Xvfb in
// run_desktop.sh).
#include <math.h>
#include <stdio.h>

#include "backends/desktop/linux/hidpi.hpp"
#include "backends/desktop/linux/x11_ime.hpp"

static int failures = 0;
static void check(bool ok, const char *name) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok) failures++;
}
static bool near(double a, double b) { return fabs(a - b) < 0.001; }

int main() {
    using namespace fusion_hidpi;
    check(near(scale_from_dpi(96), 1.0), "96dpi = scale 1");
    check(near(scale_from_dpi(192), 2.0), "192dpi = scale 2");
    check(near(scale_from_dpi(144), 1.5), "144dpi = scale 1.5");
    check(near(scale_from_dpi(0), 1.0), "0dpi falls back to 1");
    check(near(scale_from_dpi(9600), 4.0), "absurd dpi clamped");
    check(near(parse_xft_dpi("192"), 192), "parse Xft.dpi int");
    check(near(parse_xft_dpi("144.0"), 144), "parse Xft.dpi float");
    check(parse_xft_dpi("junk") < 0, "parse Xft.dpi junk refused");
    check(parse_xft_dpi(nullptr) < 0, "parse Xft.dpi null refused");
    check(parse_xft_dpi("-5") < 0, "parse Xft.dpi negative refused");
    // 3840px across 508mm (27" 4K-ish) ~= 192dpi.
    check(near(scale_from_output(3840, 508), 2.0),
          "XRANDR output geometry scale");
    check(scale_from_output(1920, 0) < 0,
          "XRANDR 0mm output unusable");
    check(near(clamp_scale(0.1), 0.5), "scale floor clamp");

    // Dead-key compose fallback state machine.
    fusion_x11::Compose compose;
    std::string out;
    check(compose.feed(XK_a, &out) == -1,
          "plain letter not compose input");
    check(compose.feed(XK_dead_acute, &out) == 0,
          "dead acute swallowed as preedit");
    check(std::string(compose.preedit()) == "\xc2\xb4",
          "preedit shows accent");
    check(compose.feed(XK_e, &out) == 1 && out == "\xc3\xa9",
          "dead acute + e = é");
    check(compose.feed(XK_dead_diaeresis, &out) == 0 &&
              compose.feed(XK_u, &out) == 1 && out == "\xc3\xbc",
          "dead diaeresis + u = ü");
    check(compose.feed(XK_dead_tilde, &out) == 0 &&
              compose.feed(XK_n, &out) == 1 && out == "\xc3\xb1",
          "dead tilde + n = ñ");
    check(compose.feed(XK_dead_acute, &out) == 0 &&
              compose.feed(XK_space, &out) == 1 &&
              out == "\xc2\xb4",
          "dead + space = accent itself");
    check(compose.feed(XK_dead_acute, &out) == 0 &&
              compose.feed(XK_Escape, &out) == 0 &&
              compose.pending == NoSymbol,
          "dead + Escape cancels");
    check(compose.feed(XK_dead_cedilla, &out) == 0 &&
              compose.feed(XK_c, &out) == 1 && out == "\xc3\xa7",
          "dead cedilla + c = ç");

    printf(failures ? "HIDPI/COMPOSE FAIL (%d)\n"
                    : "HIDPI/COMPOSE OK\n",
           failures);
    return failures ? 1 : 0;
}
