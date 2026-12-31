#!/bin/sh
# Build the Fusion desktop shell (Windows/Win32 + Vulkan).
#
#   sh backends/desktop/windows/build.sh [output-exe]
#
# Cross-builds from Linux/macOS with MinGW-w64
# (x86_64-w64-mingw32-g++), or builds natively on Windows
# under MSYS2/MinGW (g++). For a native MSVC build use
# build.ps1 instead. Needs: the XPhage compiler ($XPHAGE,
# else the sibling checkout build, else xphage on PATH),
# its xprt runtime source ($XPHAGE_REPO / $XPHAGE_HOME /
# ~/.xphage toolchains), and Vulkan headers (headers only:
# vulkan-1.dll is LoadLibrary()ed at runtime, so there is
# no link-time Vulkan dependency). Header search:
# $VULKAN_SDK/include, /usr/include, the Android NDK sysroot
# copy (headers-only, like the Linux shell build).
set -eu
DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$DIR/../../.." && pwd)
OUT="${1:-$ROOT/backends/desktop/windows/fusion-desktop.exe}"

if [ -n "${XPHAGE:-}" ]; then
    BIN=$XPHAGE
elif [ -x "$HOME/workspace/xphage_analysis/X-Phage/build/xphage" ]; then
    BIN=$HOME/workspace/xphage_analysis/X-Phage/build/xphage
else
    BIN=xphage
fi
command -v "$BIN" >/dev/null 2>&1 || {
    echo "windows build: XPhage compiler not found (\$XPHAGE or PATH)" >&2
    exit 1
}

# C++ compiler: MinGW-w64 cross when available, else g++
# (native MSYS2/MinGW on Windows).
if [ -n "${CXX:-}" ]; then
    CXXBIN=$CXX
elif command -v x86_64-w64-mingw32-g++ >/dev/null 2>&1; then
    CXXBIN=x86_64-w64-mingw32-g++
elif command -v g++ >/dev/null 2>&1; then
    CXXBIN=g++
else
    echo "windows build: no MinGW-w64 compiler found" >&2
    echo "  install mingw-w64 (apt/brew) or use build.ps1 (MSVC)" >&2
    exit 1
fi
case "$CXXBIN" in
    *mingw*) CCBIN=$(echo "$CXXBIN" | sed 's/g++$/gcc/') ;;
    *) CCBIN=cc ;;
esac

# xprt runtime source (xprt.c preferred: arch can never
# mismatch; the runtime is Win32-aware, Winsock2-backed).
XPRT_C=""
for cand in \
    "${XPHAGE_REPO:-$HOME/workspace/xphage_analysis/X-Phage}/xprt/xprt.c" \
    "${XPHAGE_HOME:-/nonexistent}/xprt/xprt.c" \
    "$HOME"/.xphage/toolchains/*/xprt/xprt.c \
    "$HOME"/.xphage/toolchains/*/src/xprt/xprt.c \
    "$(dirname -- "$(command -v "$BIN")")/../xprt/xprt.c"; do
    if [ -e "$cand" ]; then XPRT_C=$cand; break; fi
done
XPRT_A=""
if [ -z "$XPRT_C" ]; then
    # Installed Windows toolchain ships libxprt.a only.
    for cand in \
        "${XPHAGE_HOME:-/nonexistent}/xprt/libxprt.a" \
        "$HOME"/.xphage/toolchains/*/xprt/libxprt.a \
        "$HOME"/.xphage/toolchains/*/src/xprt/libxprt.a; do
        if [ -e "$cand" ]; then XPRT_A=$cand; break; fi
    done
fi
if [ -z "$XPRT_C" ] && [ -z "$XPRT_A" ]; then
    echo "windows build: no xprt.c or libxprt.a found" >&2
    echo "  (looked under \$XPHAGE_REPO, \$XPHAGE_HOME," >&2
    echo "   ~/.xphage/toolchains and next to the compiler)" >&2
    exit 1
fi
# MSYS2: VULKAN_SDK arrives as a Windows path.
if [ -n "${VULKAN_SDK:-}" ] && command -v cygpath >/dev/null 2>&1; then
    VULKAN_SDK=$(cygpath -u "$VULKAN_SDK")
fi

# Vulkan headers (compile-time only).
NDK="${ANDROID_NDK:-$HOME/workspace/tools/android/sdk/ndk/27.2.12479018}"
VK_INC=""
for cand in \
    "${VULKAN_SDK:-/nonexistent}/include" \
    /usr/include \
    /usr/x86_64-w64-mingw32/include \
    "$NDK/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/include"; do
    if [ -e "$cand/vulkan/vulkan.h" ]; then VK_INC=$cand; break; fi
done
if [ -z "$VK_INC" ]; then
    echo "windows build: no Vulkan headers found" >&2
    echo "  set VULKAN_SDK (LunarG SDK) or install vulkan-headers" >&2
    exit 1
fi

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

# Isolate the Vulkan headers: putting a host /usr/include on
# a MinGW compile line drags glibc headers into the Windows
# TU. Symlink (or copy) only vulkan/ + vk_video/.
mkdir -p "$WORK/vkinc"
ln -s "$VK_INC/vulkan" "$WORK/vkinc/vulkan" 2>/dev/null || \
    cp -r "$VK_INC/vulkan" "$WORK/vkinc/vulkan"
if [ -e "$VK_INC/vk_video" ]; then
    ln -s "$VK_INC/vk_video" "$WORK/vkinc/vk_video" 2>/dev/null || \
        cp -r "$VK_INC/vk_video" "$WORK/vkinc/vk_video"
fi
VK_INC="$WORK/vkinc"

# Engine TU: widgets scene entry + canonical engine list
# (src/MODULES.md), generated main renamed, shell appended
# -- the same TU shape as the Android/Linux/macOS builds.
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
    > "$WORK/fusion_desktop.cpp"
cat "$DIR/shell.cpp.inc" >> "$WORK/fusion_desktop.cpp"

if [ -n "$XPRT_C" ]; then
    "$CCBIN" -O2 -c "$XPRT_C" -o "$WORK/xprt.o"
    XPRT_OBJ="$WORK/xprt.o"
else
    XPRT_OBJ="$XPRT_A"
fi
# Static libgcc/libstdc++ so the .exe runs on a stock
# Windows machine (no MinGW DLLs next to it); system DLLs
# only (user32/gdi32/imm32/d2d1/dwrite/windowscodecs/ole32
# + ws2_32 for the xprt net primitives). Vulkan is
# LoadLibrary()ed -- deliberately not linked.
"$CXXBIN" -O2 -std=c++17 -Wall -Wextra \
    -I"$VK_INC" -I"$ROOT" \
    "$WORK/fusion_desktop.cpp" "$XPRT_OBJ" \
    -o "$OUT" \
    -static-libgcc -static-libstdc++ \
    -luser32 -lgdi32 -limm32 -ld2d1 -ldwrite \
    -lwindowscodecs -lole32 -lws2_32 -lucrt -lm
echo "built $OUT"
