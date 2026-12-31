#!/bin/sh
# Build the Fusion desktop Wayland shell.
#
#   sh backends/desktop/linux/build_wayland.sh [output-binary]
#
# Generates xdg-shell protocol code with wayland-scanner --
# from the system wayland-protocols xdg-shell.xml when that
# package is installed, else from the vendored wire-compatible
# subset next to this script (xdg-shell.xml; see its header) --
# then builds the engine TU + wayland_shell.cpp.inc through
# build.sh. Needs wayland-client + xkbcommon dev packages.
set -eu
DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$DIR/../../.." && pwd)
OUT="${1:-$DIR/fusion-desktop-wayland}"

if ! command -v wayland-scanner >/dev/null; then
    echo "wayland build: wayland-scanner not found" >&2
    exit 1
fi
if ! pkg-config --exists wayland-client xkbcommon; then
    echo "wayland build: wayland-client/xkbcommon dev packages" \
         "required" >&2
    exit 1
fi

XML=""
for candidate in \
    /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml \
    /usr/local/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml; do
    if [ -e "$candidate" ]; then
        XML="$candidate"
        break
    fi
done
if [ -z "$XML" ]; then
    XML="$DIR/xdg-shell.xml"
    echo "wayland build: using vendored xdg-shell subset" \
         "(wayland-protocols not installed)"
else
    echo "wayland build: using system xdg-shell.xml ($XML)"
fi

GEN=$(mktemp -d)
trap 'rm -rf "$GEN"' EXIT
wayland-scanner client-header "$XML" \
    "$GEN/xdg-shell-client-protocol.h"
wayland-scanner private-code "$XML" "$GEN/xdg-shell-protocol.c"
cc -O2 -c "$GEN/xdg-shell-protocol.c" -o "$GEN/xdg-shell-protocol.o" \
    $(pkg-config --cflags wayland-client)

FUSION_SHELL_INC="$DIR/wayland_shell.cpp.inc" \
FUSION_EXTRA_CXXFLAGS="-I$GEN $(pkg-config --cflags wayland-client xkbcommon)" \
FUSION_EXTRA_LIBS="$GEN/xdg-shell-protocol.o $(pkg-config --libs wayland-client xkbcommon)" \
    sh "$DIR/build.sh" "$OUT"
echo "built $OUT (wayland)"
