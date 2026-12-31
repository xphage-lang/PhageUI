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
# Installed-toolchain layout (setup-xphage CI): xprt.c ships in
# $XPHAGE_HOME when there is no sibling checkout.
if [ ! -e "$XPHAGE_REPO/xprt/xprt.c" ] && [ -n "${XPHAGE_HOME:-}" ] && \
   [ -e "$XPHAGE_HOME/xprt/xprt.c" ]; then
    XPHAGE_REPO="$XPHAGE_HOME"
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

cc -O2 -c "$XPHAGE_REPO/xprt/xprt.c" -o "$WORK/xprt.o" 2>/dev/null
# shellcheck disable=SC2086
g++ -O2 -std=c++17 -Wall -Wextra $VK_INC $TEXT_CFLAGS \
    ${FUSION_EXTRA_CXXFLAGS:-} -I"$ROOT" \
    "$WORK/fusion_desktop.cpp" "$WORK/xprt.o" \
    -o "$OUT" -lX11 $TEXT_LIBS ${FUSION_EXTRA_LIBS:-} \
    -ldl -lm -lpthread
echo "built $OUT"
