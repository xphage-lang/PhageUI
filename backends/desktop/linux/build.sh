#!/bin/sh
# Build the Fusion desktop shell (Linux/X11 + Vulkan).
#
#   sh backends/desktop/linux/build.sh [output-binary]
#
# Needs: XPhage compiler ($XPHAGE, else the sibling checkout
# build, else xphage on PATH), its xprt runtime source
# ($XPHAGE_REPO, default the sibling checkout), a C++17
# compiler, Xlib headers/lib, HarfBuzz + FreeType + fontconfig
# (shaped text, via pkg-config), and Vulkan headers (system,
# or the Android NDK sysroot copy used headers-only like
# tests/vulkan/run_vulkan_host.sh). Vulkan itself is dlopen()ed
# at runtime -- no link-time libvulkan dependency.
#
# Overrides (used by build_wayland.sh and the desktop tests):
#   FUSION_SCENE       scene .xp (default examples/widgets.xp;
#                      must provide build_Widgets/absorb_event/
#                      update_Widgets)
#   FUSION_SHELL_INC   shell TU appended (default shell.cpp.inc)
#   FUSION_EXTRA_CXXFLAGS / FUSION_EXTRA_LIBS  extra flags
set -eu
DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$DIR/../../.." && pwd)
OUT="${1:-$ROOT/backends/desktop/linux/fusion-desktop}"
SCENE="${FUSION_SCENE:-$ROOT/examples/widgets.xp}"
SHELL_INC="${FUSION_SHELL_INC:-$DIR/shell.cpp.inc}"
if [ -n "${XPHAGE:-}" ]; then
    BIN=$XPHAGE
elif [ -x "$HOME/workspace/xphage_analysis/X-Phage/build/xphage" ]; then
    BIN=$HOME/workspace/xphage_analysis/X-Phage/build/xphage
else
    BIN=xphage
fi
XPHAGE_REPO="${XPHAGE_REPO:-$HOME/workspace/xphage_analysis/X-Phage}"
# xprt runtime: source (xprt.c) preferred so the archive arch
# can never mismatch; installed libxprt.a accepted. Search the
# sibling checkout, $XPHAGE_HOME, the setup-xphage installed
# toolchain tree (~/.xphage/toolchains/*) and next to the
# compiler -- the same discovery as the macOS/Windows shells.
# (CI has no sibling checkout and setup-xphage does not export
# XPHAGE_HOME, so the toolchain tree is the CI path.)
XPRT_C=""
XPRT_A=""
BIN_DIR=$(dirname -- "$(command -v "$BIN" 2>/dev/null || echo "$BIN")")
for cand in \
    "$XPHAGE_REPO/xprt/xprt.c" \
    "${XPHAGE_HOME:-/nonexistent}/xprt/xprt.c" \
    "$HOME"/.xphage/toolchains/*/xprt/xprt.c \
    "$HOME"/.xphage/toolchains/*/src/xprt/xprt.c \
    "$BIN_DIR/../xprt/xprt.c"; do
    if [ -e "$cand" ]; then XPRT_C=$cand; break; fi
done
if [ -z "$XPRT_C" ]; then
    for cand in \
        "${XPHAGE_HOME:-/nonexistent}/xprt/libxprt.a" \
        "$HOME"/.xphage/toolchains/*/xprt/libxprt.a \
        "$HOME"/.xphage/toolchains/*/src/xprt/libxprt.a \
        "$BIN_DIR/../xprt/libxprt.a"; do
        if [ -e "$cand" ]; then XPRT_A=$cand; break; fi
    done
fi
if [ -z "$XPRT_C" ] && [ -z "$XPRT_A" ]; then
    echo "desktop build: no xprt runtime found (looked for" >&2
    echo "  xprt.c / libxprt.a under \$XPHAGE_REPO, \$XPHAGE_HOME," >&2
    echo "  ~/.xphage/toolchains/*/xprt and next to the compiler)" >&2
    exit 1
fi
NDK="${ANDROID_NDK:-$HOME/workspace/tools/android/sdk/ndk/27.2.12479018}"
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

if ! pkg-config --exists harfbuzz freetype2 fontconfig; then
    echo "desktop build: harfbuzz/freetype2/fontconfig dev" \
         "packages required (shaped text)" >&2
    exit 1
fi
TEXT_CFLAGS=$(pkg-config --cflags harfbuzz freetype2 fontconfig)
TEXT_LIBS=$(pkg-config --libs harfbuzz freetype2 fontconfig)

# Engine TU: scene entry + canonical engine list
# (src/MODULES.md), generated main renamed, shell appended --
# the same TU shape as the Android shell build.
(cd "$WORK" && "$BIN" --emit=cpp \
    "$SCENE" \
    "$ROOT/src/aeoncorex/fusion/fusion.xp" \
    "$ROOT/src/aeoncorex/fusion/font/font.xp" \
    "$ROOT/src/aeoncorex/fusion/core/core.xp" \
    "$ROOT/src/aeoncorex/fusion/widgets/widgets.xp" \
    "$ROOT/src/aeoncorex/fusion/text/text.xp" \
    "$ROOT/src/aeoncorex/fusion/layout/layout.xp" \
    "$ROOT/src/aeoncorex/fusion/input/input.xp" \
    "$ROOT/src/aeoncorex/fusion/animation/animation.xp" \
    "$ROOT/src/aeoncorex/fusion/render/render.xp" \
    "$ROOT/src/aeoncorex/fusion/resource/resource.xp" \
    "$ROOT/src/aeoncorex/fusion/kit/kit.xp" \
    "$ROOT/src/aeoncorex/fusion/semantics/semantics.xp" \
    "$ROOT/src/aeoncorex/fusion/actions/actions.xp" \
    "$ROOT/src/aeoncorex/fusion/editor/editor.xp" \
    "$ROOT/src/aeoncorex/fusion/audit/audit.xp" \
    "$ROOT/src/aeoncorex/fusion/testing/testing.xp" >/dev/null)
sed 's/^int main(/int xp_unused_main(/' "$WORK/a.out_gen.cpp" \
    > "$WORK/fusion_desktop.cpp"
cat "$SHELL_INC" >> "$WORK/fusion_desktop.cpp"

VK_INC=""
if [ ! -e /usr/include/vulkan/vulkan.h ]; then
    SYSROOT="$NDK/toolchains/llvm/prebuilt/linux-x86_64/sysroot"
    if [ ! -e "$SYSROOT/usr/include/vulkan/vulkan.h" ]; then
        echo "desktop build: no Vulkan headers (system or NDK sysroot)" >&2
        exit 1
    fi
    mkdir -p "$WORK/vkinc"
    ln -s "$SYSROOT/usr/include/vulkan" "$WORK/vkinc/vulkan"
    ln -s "$SYSROOT/usr/include/vk_video" "$WORK/vkinc/vk_video"
    VK_INC="-I$WORK/vkinc"
fi

if [ -n "$XPRT_C" ]; then
    cc -O2 -w -c "$XPRT_C" -o "$WORK/xprt.o"
    XPRT_OBJ="$WORK/xprt.o"
else
    XPRT_OBJ="$XPRT_A"
fi
# shellcheck disable=SC2086
g++ -O2 -std=c++17 -Wall -Wextra $VK_INC $TEXT_CFLAGS \
    ${FUSION_EXTRA_CXXFLAGS:-} -I"$ROOT" \
    "$WORK/fusion_desktop.cpp" "$XPRT_OBJ" \
    -o "$OUT" -lX11 $TEXT_LIBS ${FUSION_EXTRA_LIBS:-} \
    -ldl -lm -lpthread
echo "built $OUT"
