#!/bin/sh
# Fusion desktop shell checks (Linux X11 + Wayland + Vulkan):
#  1. DL vertex builder unit test (shared expectations with
#     the WebGPU JS builder);
#  2. shaped-text rasteriser unit test (HarfBuzz/FreeType/
#     fontconfig: Bengali conjuncts, colour emoji, atlas);
#  3. HiDPI scale conversion + dead-key compose unit test;
#  4. build the X11 shell (widgets + shaped scenes) and the
#     Wayland shell (wayland-scanner xdg-shell generation);
#  5. offscreen renders + exact pixel/ink checks (needs a
#     Vulkan ICD; SwiftShader from a local Chromium counts,
#     named in the output; absence is a loud DESKTOP-SKIP,
#     --require makes it fail);
#  6. X11 window under Xvfb, 30 presented frames + capture,
#     capture pixel-identical to the offscreen render at
#     scale 1 (swapchain on a real GPU, labelled
#     blit-fallback when the ICD has no Xlib surface);
#  7. X11 clipboard/IME round-trip under Xvfb (own driver,
#     no xclip): INCR receive, Bangla UTF-8 paste+copy,
#     dead-key compose; INCR serve/receive protocol unit;
#     HiDPI Xft.dpi=192 reporting (scale 2 window + dump);
#  8. Wayland protocol proof against the test compositor
#     (xdg-shell configure/ack, wl_shm buffer pixels verified,
#     output scale 2, keyboard/pointer/wheel, q quits).
set -eu
cd "$(dirname "$0")/../.."
ROOT=$(pwd)
REQUIRE=""
[ "${1:-}" = "--require" ] && REQUIRE="--require"
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
export WORK ROOT

skip_or_fail() {
    echo "DESKTOP-SKIP $1"
    [ -n "$REQUIRE" ] && exit 2
    exit 0
}

echo "== dl vertex builder =="
g++ -O2 -std=c++17 -Wall -Wextra \
    tests/desktop/test_dl_vertex.cpp -o "$WORK/test_dl_vertex"
"$WORK/test_dl_vertex"

if [ ! -e /usr/include/X11/Xlib.h ]; then
    skip_or_fail "no X11 headers on this host"
fi
NDK="${ANDROID_NDK:-$HOME/workspace/tools/android/sdk/ndk/27.2.12479018}"
if [ ! -e /usr/include/vulkan/vulkan.h ] && \
   [ ! -e "$NDK/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/include/vulkan/vulkan.h" ]; then
    skip_or_fail "no Vulkan headers (system or NDK sysroot)"
fi
XPHAGE_REPO="${XPHAGE_REPO:-$HOME/workspace/xphage_analysis/X-Phage}"
# Same xprt discovery as backends/desktop/linux/build.sh:
# sibling checkout, $XPHAGE_HOME, setup-xphage toolchain tree
# (~/.xphage/toolchains/* -- the CI path), next to compiler.
XPRT_FOUND=""
BIN_DIR=$(dirname -- "$(command -v "${XPHAGE:-xphage}" 2>/dev/null \
    || echo "${XPHAGE:-xphage}")")
for cand in \
    "$XPHAGE_REPO/xprt/xprt.c" \
    "${XPHAGE_HOME:-/nonexistent}/xprt/xprt.c" \
    "$HOME"/.xphage/toolchains/*/xprt/xprt.c \
    "$HOME"/.xphage/toolchains/*/src/xprt/xprt.c \
    "$BIN_DIR/../xprt/xprt.c" \
    "${XPHAGE_HOME:-/nonexistent}/xprt/libxprt.a" \
    "$HOME"/.xphage/toolchains/*/xprt/libxprt.a \
    "$HOME"/.xphage/toolchains/*/src/xprt/libxprt.a \
    "$BIN_DIR/../xprt/libxprt.a"; do
    if [ -e "$cand" ]; then XPRT_FOUND=$cand; break; fi
done
if [ -z "$XPRT_FOUND" ]; then
    skip_or_fail "no xprt runtime (sibling checkout, \$XPHAGE_HOME or ~/.xphage/toolchains)"
fi
echo "xprt: $XPRT_FOUND"
if ! pkg-config --exists harfbuzz freetype2 fontconfig; then
    skip_or_fail "no harfbuzz/freetype2/fontconfig dev packages"
fi

echo "== shaped text rasteriser =="
# shellcheck disable=SC2046
g++ -O2 -std=c++17 -Wall -Wextra -I"$ROOT" \
    tests/desktop/test_text_shaper.cpp -o "$WORK/test_text_shaper" \
    $(pkg-config --cflags --libs harfbuzz freetype2 fontconfig)
"$WORK/test_text_shaper"

echo "== hidpi + compose =="
g++ -O2 -std=c++17 -Wall -Wextra -I"$ROOT" \
    tests/desktop/test_hidpi.cpp -o "$WORK/test_hidpi" -lX11 -ldl
"$WORK/test_hidpi"

echo "== desktop shell builds =="
sh backends/desktop/linux/build.sh "$WORK/fusion-desktop" >/dev/null
echo "x11 widgets build ok"
FUSION_SCENE="$ROOT/tests/desktop/shaped_scene.xp" \
    sh backends/desktop/linux/build.sh "$WORK/fusion-shaped" >/dev/null
echo "x11 shaped build ok"
WAYLAND_OK=""
if command -v wayland-scanner >/dev/null && \
   pkg-config --exists wayland-client wayland-server xkbcommon; then
    sh backends/desktop/linux/build_wayland.sh \
        "$WORK/fusion-wayland" >/dev/null
    echo "wayland build ok"
    WAYLAND_OK=1
else
    echo "wayland skip: wayland-scanner/client/server/xkbcommon" \
         "unavailable"
    [ -n "$REQUIRE" ] && exit 2
fi

if [ -z "${VK_ICD_FILENAMES:-}" ]; then
    for icd in "$HOME"/workspace/tools/browsers/*/*/chrome-linux64/vk_swiftshader_icd.json \
               /usr/share/vulkan/icd.d/*lvp*.json; do
        if [ -e "$icd" ]; then
            VK_ICD_FILENAMES="$icd"
            export VK_ICD_FILENAMES
            echo "vk icd: $icd"
            break
        fi
    done
fi

echo "== desktop offscreen (widgets) =="
set +e
"$WORK/fusion-desktop" --offscreen "$WORK/offscreen.ppm"
rc=$?
set -e
if [ "$rc" -eq 3 ]; then
    skip_or_fail "no Vulkan device on this host"
fi
[ "$rc" -eq 0 ]

echo "== desktop offscreen (shaped Bangla + emoji) =="
"$WORK/fusion-shaped" --offscreen "$WORK/shaped.ppm" \
    --dump-state "$WORK/shaped.dump"
grep -q "^shaped_cmds=[1-9]" "$WORK/shaped.dump"
grep -q "^metrics_pending=0" "$WORK/shaped.dump"
grep -q "^atlas_entries=[1-9]" "$WORK/shaped.dump"
echo "shaped dump ok"

if command -v xvfb-run >/dev/null; then
    echo "== desktop window (Xvfb) =="
    timeout 60 xvfb-run -a -s "-screen 0 800x900x24" \
        "$WORK/fusion-desktop" --frames 30 \
        --capture "$WORK/window.ppm"

    # Ubuntu ships lvp_icd.x86_64.json, other distros lvp_icd.json.
    LVP_ICD=""
    for icd in /usr/share/vulkan/icd.d/lvp_icd.json \
               /usr/share/vulkan/icd.d/lvp_icd.*.json; do
        if [ -e "$icd" ]; then LVP_ICD=$icd; break; fi
    done
    if [ -n "$LVP_ICD" ]; then
        echo "== X11 swapchain on lavapipe (Xvfb) =="
        VK_ICD_FILENAMES="$LVP_ICD" \
            "$WORK/fusion-desktop" --offscreen \
            "$WORK/lvp-offscreen.ppm" >/dev/null
        VK_ICD_FILENAMES="$LVP_ICD" \
            timeout 90 xvfb-run -a -s "-screen 0 800x900x24" \
            "$WORK/fusion-desktop" --frames 10 \
            --capture "$WORK/lvp-window.ppm" \
            > "$WORK/lvp-window.log" 2>&1
        grep -q "mode=swapchain" "$WORK/lvp-window.log"
        echo "lavapipe swapchain presented"
    elif [ -n "$REQUIRE" ]; then
        echo "DESKTOP-SKIP no lavapipe ICD (mesa-vulkan-drivers)"
        exit 2
    fi

    echo "== clipboard INCR protocol (Xvfb) =="
    g++ -O2 -std=c++17 -Wall -Wextra -I"$ROOT" \
        tests/desktop/test_clipboard_incr.cpp \
        -o "$WORK/test_clipboard_incr" -lX11
    timeout 60 xvfb-run -a -s "-screen 0 800x900x24" \
        "$WORK/test_clipboard_incr"

    echo "== clipboard + IME round-trip (Xvfb) =="
    g++ -O2 -std=c++17 -Wall -Wextra \
        tests/desktop/test_x11_client.cpp \
        -o "$WORK/test_x11_client" -lX11
    timeout 90 xvfb-run -a -s "-screen 0 900x1000x24" sh -c '
        "$WORK/fusion-shaped" --dump-state "$WORK/x11.dump" \
            > "$WORK/x11-shell.log" 2>&1 &
        shell_pid=$!
        "$WORK/test_x11_client" run-all "Fusion UI (desktop shell)"
        wait $shell_pid
    '
    grep -q "clipboard paste landed (20480 bytes)" \
        "$WORK/x11-shell.log"
    grep -q "^ime_text=éHi" "$WORK/x11.dump"
    grep -q "^clipboard_text=বাংলা clipboard" "$WORK/x11.dump"
    echo "clipboard/ime dump ok"

    echo "== HiDPI Xft.dpi reporting (Xvfb) =="
    timeout 60 xvfb-run -a -s "-screen 0 1200x1700x24" sh -c '
        "$WORK/test_x11_client" hold-xft-dpi 192 &
        holder=$!
        sleep 1
        "$WORK/fusion-desktop" --frames 5 \
            --capture "$WORK/hidpi.ppm" \
            --dump-state "$WORK/hidpi.dump"
        rc=$?
        kill $holder
        exit $rc
    '
    grep -q "^display_scale=2.000" "$WORK/hidpi.dump"
    grep -q "^raster_scale=2.000" "$WORK/hidpi.dump"
    echo "hidpi dump ok"
else
    echo "window/clipboard/hidpi skip: xvfb-run unavailable"
    [ -n "$REQUIRE" ] && exit 2
fi

if [ -n "$WAYLAND_OK" ]; then
    echo "== wayland protocol (test compositor) =="
    GEN="$WORK/wlgen"
    mkdir -p "$GEN" "$WORK/run"
    chmod 700 "$WORK/run"
    XML="backends/desktop/linux/xdg-shell.xml"
    if [ -e /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml ]; then
        XML=/usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml
    fi
    wayland-scanner server-header "$XML" \
        "$GEN/xdg-shell-server-protocol.h"
    wayland-scanner private-code "$XML" "$GEN/xdg-shell-protocol.c"
    # Protocol code is C: compile it as C (as C++ the const
    # interface structs would get internal linkage).
    # shellcheck disable=SC2046
    cc -O2 -c "$GEN/xdg-shell-protocol.c" \
        -o "$GEN/xdg-shell-protocol.o" \
        $(pkg-config --cflags wayland-server)
    # shellcheck disable=SC2046
    g++ -O2 -std=c++17 -Wall -Wextra -I"$GEN" \
        tests/desktop/test_wayland_compositor.cpp \
        "$GEN/xdg-shell-protocol.o" \
        -o "$WORK/test_wayland_compositor" \
        $(pkg-config --cflags --libs wayland-server xkbcommon)
    XDG_RUNTIME_DIR="$WORK/run" \
        "$WORK/test_wayland_compositor" fusion-test-wl \
        > "$WORK/compositor.log" 2>&1 &
    comp_pid=$!
    # Wait for the socket, then run the client (q quits it).
    i=0
    while [ ! -S "$WORK/run/fusion-test-wl" ] && [ $i -lt 50 ]; do
        sleep 0.2
        i=$((i + 1))
    done
    set +e
    XDG_RUNTIME_DIR="$WORK/run" WAYLAND_DISPLAY=fusion-test-wl \
        timeout 60 "$WORK/fusion-wayland" \
        --dump-state "$WORK/wayland.dump" \
        > "$WORK/wayland-client.log" 2>&1
    client_rc=$?
    set -e
    wait $comp_pid
    cat "$WORK/compositor.log"
    cat "$WORK/wayland-client.log"
    [ "$client_rc" -eq 0 ]
    grep -q "^mode=wayland-" "$WORK/wayland.dump"
    grep -q "^display_scale=2.000" "$WORK/wayland.dump"
    grep -q "^keys_received=[1-9]" "$WORK/wayland.dump"
    grep -q "^pointer_events=[1-9]" "$WORK/wayland.dump"
    echo "wayland dump ok"
fi

python3 - "$WORK" <<'PYEOF'
import pathlib, sys
work = pathlib.Path(sys.argv[1])
def read_ppm(name):
    data = (work / name).read_bytes()
    head, px = data.split(b"255\n", 1)
    dims = head.split()
    assert dims[0] == b"P6", (name, head)
    return int(dims[1]), int(dims[2]), px
w, h, px = read_ppm("offscreen.ppm")
assert (w, h) == (420, 760), (w, h)
colors = {}
for i in range(0, len(px), 3):
    c = tuple(px[i:i+3])
    colors[c] = colors.get(c, 0) + 1
print(f"offscreen {w}x{h} distinct={len(colors)} "
      f"corner={tuple(px[0:3])}")
assert tuple(px[0:3]) == (108, 99, 255), "app-bar primary corner"
assert len(colors) > 100, "rich scene colours"
win = work / "window.ppm"
if win.exists():
    ww, wh, wpx = read_ppm("window.ppm")
    assert (ww, wh) == (420, 760), (ww, wh)
    diff = sum(1 for i in range(0, len(px), 3)
               if wpx[i:i+3] != px[i:i+3])
    print(f"window capture {ww}x{wh} pixels differing from "
          f"offscreen: {diff}")
    assert diff == 0, "window capture must match offscreen at scale 1"
# Shaped scene: exact ink expectations (Bangla conjuncts +
# Devanagari paint white/tinted ink; emoji keep saturated RGB).
sw, sh, spx = read_ppm("shaped.ppm")
assert (sw, sh) == (420, 760), (sw, sh)
ink = sat = 0
for i in range(0, len(spx), 3):
    r, g, b = spx[i], spx[i+1], spx[i+2]
    if r + g + b > 300:
        ink += 1
    if max(r, g, b) - min(r, g, b) > 60 and r + g + b > 150:
        sat += 1
print(f"shaped ink={ink} saturated={sat}")
assert ink > 4000, "shaped text ink present (Bangla/emoji labels)"
assert sat > 1500, "colour emoji saturated pixels present"
# Lavapipe swapchain capture matches its offscreen render.
lvp_win = work / "lvp-window.ppm"
if lvp_win.exists():
    _, _, lpx = read_ppm("lvp-window.ppm")
    _, _, lox = read_ppm("lvp-offscreen.ppm")
    diff = sum(1 for i in range(0, len(lpx), 3)
               if lpx[i:i+3] != lox[i:i+3])
    print(f"lavapipe swapchain capture differing pixels: {diff}")
    assert diff == 0, "swapchain capture must match offscreen"
# HiDPI capture is the scale-2 window.
hidpi = work / "hidpi.ppm"
if hidpi.exists():
    hw, hh, _ = read_ppm("hidpi.ppm")
    print(f"hidpi capture {hw}x{hh}")
    assert (hw, hh) == (840, 1520), (hw, hh)
print("DESKTOP PIXELS OK")
PYEOF

if [ -n "${FUSION_DESKTOP_SCREENSHOT_DIR:-}" ]; then
    mkdir -p "$FUSION_DESKTOP_SCREENSHOT_DIR"
    cp "$WORK/shaped.ppm" "$WORK/offscreen.ppm" \
        "$FUSION_DESKTOP_SCREENSHOT_DIR/" 2>/dev/null || true
    cp "$WORK/window.ppm" "$FUSION_DESKTOP_SCREENSHOT_DIR/" \
        2>/dev/null || true
    echo "screenshots copied to $FUSION_DESKTOP_SCREENSHOT_DIR"
fi
echo "DESKTOP CHECKS DONE"
