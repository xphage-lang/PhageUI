#!/bin/sh
# Build the Fusion desktop shell (macOS/AppKit + MoltenVK).
#
#   sh backends/desktop/macos/build.sh [output-binary]
#
# Needs: macOS with Xcode Command Line Tools (clang++,
# AppKit/Metal/QuartzCore/CoreText frameworks), the XPhage
# compiler ($XPHAGE, else xphage on PATH) with its xprt
# runtime ($XPHAGE_REPO/xprt/xprt.c from a source checkout,
# $XPHAGE_HOME, or the installed toolchain tree under
# ~/.xphage -- xprt.c preferred, libxprt.a accepted), and
# Vulkan headers (headers only: Vulkan itself is dlopen()ed
# at runtime, so there is no link-time libvulkan dependency).
# Header search: $VULKAN_SDK/include, Homebrew
# (brew install vulkan-headers molten-vk vulkan-loader),
# /opt/homebrew/include, /usr/local/include.
#
# The output is a plain executable (no .app bundle yet):
#   backends/desktop/macos/fusion-desktop
#   backends/desktop/macos/fusion-desktop --offscreen /tmp/out.ppm
#   backends/desktop/macos/fusion-desktop --text-test /tmp/text.ppm
set -eu
DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$DIR/../../.." && pwd)
OUT="${1:-$ROOT/backends/desktop/macos/fusion-desktop}"

if [ "$(uname -s)" != "Darwin" ]; then
    echo "macos build: this shell builds on macOS only" >&2
    echo "  (AppKit/CAMetalLayer/CoreText have no Linux SDK;" >&2
    echo "   CI compiles it on a macOS runner)" >&2
    exit 1
fi

if [ -n "${XPHAGE:-}" ]; then
    BIN=$XPHAGE
elif [ -x "$HOME/workspace/xphage_analysis/X-Phage/build/xphage" ]; then
    BIN=$HOME/workspace/xphage_analysis/X-Phage/build/xphage
else
    BIN=xphage
fi
command -v "$BIN" >/dev/null 2>&1 || {
    echo "macos build: XPhage compiler not found (\$XPHAGE or PATH)" >&2
    exit 1
}

# xprt runtime: source (xprt.c) preferred so the archive
# arch can never mismatch; installed libxprt.a accepted.
XPRT_C=""
XPRT_A=""
for cand in \
    "${XPHAGE_REPO:-$HOME/workspace/xphage_analysis/X-Phage}/xprt/xprt.c" \
    "${XPHAGE_HOME:-/nonexistent}/xprt/xprt.c" \
    "$HOME"/.xphage/toolchains/*/xprt/xprt.c \
    "$HOME"/.xphage/toolchains/*/src/xprt/xprt.c \
    "$(dirname -- "$(command -v "$BIN")")/../xprt/xprt.c"; do
    if [ -e "$cand" ]; then XPRT_C=$cand; break; fi
done
if [ -z "$XPRT_C" ]; then
    for cand in \
        "${XPHAGE_HOME:-/nonexistent}/xprt/libxprt.a" \
        "$HOME"/.xphage/toolchains/*/xprt/libxprt.a \
        "$HOME"/.xphage/toolchains/*/src/xprt/libxprt.a \
        "$(dirname -- "$(command -v "$BIN")")/../xprt/libxprt.a"; do
        if [ -e "$cand" ]; then XPRT_A=$cand; break; fi
    done
fi
if [ -z "$XPRT_C" ] && [ -z "$XPRT_A" ]; then
    echo "macos build: no xprt runtime found (looked for xprt.c /" >&2
    echo "  libxprt.a under \$XPHAGE_REPO, \$XPHAGE_HOME," >&2
    echo "  ~/.xphage/toolchains/*/xprt and next to the compiler)" >&2
    exit 1
fi

# Vulkan headers (compile-time only).
VK_INC=""
for cand in \
    "${VULKAN_SDK:-/nonexistent}/include" \
    "$(brew --prefix vulkan-headers 2>/dev/null || echo /nonexistent)/include" \
    /opt/homebrew/include \
    /usr/local/include; do
    if [ -e "$cand/vulkan/vulkan.h" ]; then VK_INC=$cand; break; fi
done
if [ -z "$VK_INC" ]; then
    echo "macos build: no Vulkan headers found" >&2
    echo "  brew install vulkan-headers molten-vk vulkan-loader" >&2
    echo "  (or set VULKAN_SDK to a LunarG SDK install)" >&2
    exit 1
fi

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

# Engine TU: widgets scene entry + canonical engine list
# (src/MODULES.md), generated main renamed, shell appended --
# the same TU shape as the Android/Linux shell builds.
(cd "$WORK" && "$BIN" --emit=cpp \
    "$ROOT/examples/widgets.xp" \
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
    > "$WORK/fusion_desktop.mm"
cat "$DIR/shell.mm.inc" >> "$WORK/fusion_desktop.mm"

XPRT_OBJ=""
if [ -n "$XPRT_C" ]; then
    cc -O2 -mmacosx-version-min=11.0 -c "$XPRT_C" -o "$WORK/xprt.o"
    XPRT_OBJ="$WORK/xprt.o"
else
    XPRT_OBJ="$XPRT_A"
fi

# Objective-C++ with ARC; frameworks only at link time
# (Vulkan/MoltenVK is dlopen()ed by the shared core).
# Compile then link separately: -x objective-c++ would
# otherwise apply to libxprt.a and parse the archive as
# source.
clang++ -O2 -std=c++17 -Wall -Wextra \
    -x objective-c++ -fobjc-arc \
    -mmacosx-version-min=11.0 \
    -I"$VK_INC" -I"$ROOT" \
    -c "$WORK/fusion_desktop.mm" -o "$WORK/fusion_desktop.o"
clang++ -mmacosx-version-min=11.0 \
    "$WORK/fusion_desktop.o" "$XPRT_OBJ" \
    -o "$OUT" \
    -framework AppKit -framework Metal \
    -framework QuartzCore -framework CoreText -framework Foundation
echo "built $OUT"
