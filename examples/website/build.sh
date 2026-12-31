#!/bin/sh
# Build the XPhage website: website_scene.xp + engine +
# web_main.xp0 -> fusion_web.wasm, next to index.html.
# Needs: xphage ($XPHAGE), wasi-sdk ($XPHAGE_WASI_SDK) and the
# wasm32 runtime archive (make xprt-wasm in the compiler tree,
# or the wasm32-wasi release archive as $XPHAGE_HOME).
#
# Two compiler paths, same sources and exports:
#   default             LLVM backend straight to wasm32-wasi.
#                       The wasm target forces the O2 pipeline;
#                       on a 6 GiB host that pipeline OOMs on
#                       the full engine (measured 2026-12-31,
#                       compiler killed at the cgroup limit).
#   FUSION_WEB_TRANSPILER=1
#                       XPhage transpiler backend emits C++,
#                       wasi-sdk clang++ compiles it to the
#                       same wasm32-wasi module. This is the
#                       path the committed fusion_web.wasm was
#                       built with; the README states it plainly
#                       instead of claiming the LLVM path ran.
set -eu
DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$DIR/../.." && pwd)
XPHAGE="${XPHAGE:-xphage}"
EXPORTS="web_resize web_pointer web_render web_render_dl web_key web_text_clear web_text_push web_ime_begin web_ime_update web_ime_commit web_ime_cancel web_ime_set_text web_clipboard_sync web_metrics_provide web_state"
# Canonical engine module list (src/MODULES.md order).
MODULES="$ROOT/src/aeoncorex/fusion/fusion.xp $ROOT/src/aeoncorex/fusion/font/font.xp $ROOT/src/aeoncorex/fusion/core/core.xp $ROOT/src/aeoncorex/fusion/widgets/widgets.xp $ROOT/src/aeoncorex/fusion/text/text.xp $ROOT/src/aeoncorex/fusion/layout/layout.xp $ROOT/src/aeoncorex/fusion/input/input.xp $ROOT/src/aeoncorex/fusion/animation/animation.xp $ROOT/src/aeoncorex/fusion/render/render.xp $ROOT/src/aeoncorex/fusion/resource/resource.xp $ROOT/src/aeoncorex/fusion/kit/kit.xp $ROOT/src/aeoncorex/fusion/semantics/semantics.xp $ROOT/src/aeoncorex/fusion/actions/actions.xp $ROOT/src/aeoncorex/fusion/editor/editor.xp $ROOT/src/aeoncorex/fusion/audit/audit.xp $ROOT/src/aeoncorex/fusion/testing/testing.xp"
cd "$DIR"
if [ "${FUSION_WEB_TRANSPILER:-0}" = "1" ]; then
    : "${XPHAGE_WASI_SDK:?set XPHAGE_WASI_SDK to the wasi-sdk install dir}"
    : "${XPHAGE_HOME:?set XPHAGE_HOME to the compiler tree holding xprt/libxprt-wasm32.a}"
    WORK=$(mktemp -d)
    trap 'rm -rf "$WORK"' EXIT
    # Entry first: the transpiler emits a.out_gen.cpp in the cwd.
    (cd "$WORK" && "$XPHAGE" --emit=cpp \
        "$DIR/web_main.xp0" "$DIR/website_scene.xp" $MODULES)
    test -s "$WORK/a.out_gen.cpp"
    # The transpiler wraps flux globals in Flux<T>, which only
    # converts to const T& -- but the engine pulses take
    # mut_ref Fusion, so `app` (and the byte-staging `inbuf`)
    # cannot bind. Neither global is a bound Vision value (the
    # reactive flux values live in widgets.xui), so unwrapping
    # exactly these two declarations is semantics-preserving.
    # Checked: if the generated shape changes, fail loudly
    # instead of sed-ing blind.
    for pat in 'Flux<Fusion> app' 'Flux<std::string> inbuf'; do
        grep -q "$pat" "$WORK/a.out_gen.cpp" || {
            echo "build.sh: generated C++ lacks '$pat'; transpiler shape changed" >&2
            exit 1
        }
    done
    sed -i 's/Flux<Fusion> app/Fusion app/g; s/Flux<std::string> inbuf/std::string inbuf/g; s/\bapp\.value\b/app/g; s/\binbuf\.value\b/inbuf/g' \
        "$WORK/a.out_gen.cpp"
    # C++ name mangling hides the pulses from wasm-ld --export;
    # export_name wrappers give the module the exact export
    # surface the LLVM path's --export=<pulse> produces. Every
    # web_* pulse is long long in/out (XPhage int), so one
    # signature table covers all of them.
    cat > "$WORK/exports.cpp" <<'EOF'
long long web_resize(long long);
long long web_pointer(long long, long long, long long);
long long web_render();
long long web_render_dl();
long long web_key(long long);
long long web_text_clear();
long long web_text_push(long long);
long long web_ime_begin();
long long web_ime_update();
long long web_ime_commit();
long long web_ime_cancel();
long long web_ime_set_text(long long);
long long web_clipboard_sync();
long long web_metrics_provide(long long, long long, long long,
                              long long, long long, long long,
                              long long);
long long web_state();
extern "C" long long web_resize_x(long long a) __attribute__((export_name("web_resize")));
extern "C" long long web_resize_x(long long a) { return web_resize(a); }
extern "C" long long web_pointer_x(long long a, long long b, long long c) __attribute__((export_name("web_pointer")));
extern "C" long long web_pointer_x(long long a, long long b, long long c) { return web_pointer(a, b, c); }
extern "C" long long web_render_x() __attribute__((export_name("web_render")));
extern "C" long long web_render_x() { return web_render(); }
extern "C" long long web_render_dl_x() __attribute__((export_name("web_render_dl")));
extern "C" long long web_render_dl_x() { return web_render_dl(); }
extern "C" long long web_key_x(long long a) __attribute__((export_name("web_key")));
extern "C" long long web_key_x(long long a) { return web_key(a); }
extern "C" long long web_text_clear_x() __attribute__((export_name("web_text_clear")));
extern "C" long long web_text_clear_x() { return web_text_clear(); }
extern "C" long long web_text_push_x(long long a) __attribute__((export_name("web_text_push")));
extern "C" long long web_text_push_x(long long a) { return web_text_push(a); }
extern "C" long long web_ime_begin_x() __attribute__((export_name("web_ime_begin")));
extern "C" long long web_ime_begin_x() { return web_ime_begin(); }
extern "C" long long web_ime_update_x() __attribute__((export_name("web_ime_update")));
extern "C" long long web_ime_update_x() { return web_ime_update(); }
extern "C" long long web_ime_commit_x() __attribute__((export_name("web_ime_commit")));
extern "C" long long web_ime_commit_x() { return web_ime_commit(); }
extern "C" long long web_ime_cancel_x() __attribute__((export_name("web_ime_cancel")));
extern "C" long long web_ime_cancel_x() { return web_ime_cancel(); }
extern "C" long long web_ime_set_text_x(long long a) __attribute__((export_name("web_ime_set_text")));
extern "C" long long web_ime_set_text_x(long long a) { return web_ime_set_text(a); }
extern "C" long long web_clipboard_sync_x() __attribute__((export_name("web_clipboard_sync")));
extern "C" long long web_clipboard_sync_x() { return web_clipboard_sync(); }
extern "C" long long web_metrics_provide_x(long long a, long long b, long long c, long long d, long long e, long long f, long long g) __attribute__((export_name("web_metrics_provide")));
extern "C" long long web_metrics_provide_x(long long a, long long b, long long c, long long d, long long e, long long f, long long g) { return web_metrics_provide(a, b, c, d, e, f, g); }
extern "C" long long web_state_x() __attribute__((export_name("web_state")));
extern "C" long long web_state_x() { return web_state(); }
// Reactor boot: _initialize (ctors) + web_boot (main) instead
// of _start, because wasi-libc exit() after main runs static
// destructors -- the global Fusion engine would be destroyed
// before the first exported pulse is ever called (measured:
// tree vecs freed, pointer-down read garbage). The LLVM path
// has no C++ destructors and keeps _start; index.html
// supports both shapes.
int main(int, char**);
extern "C" long long web_boot() __attribute__((export_name("web_boot")));
extern "C" long long web_boot() {
    static char arg[] = "fusion_web";
    static char* argv[] = { arg, nullptr };
    return main(1, argv);
}
EOF
    # -O2 wasi clang on the generated TU fits the host memory
    # the compiler's own O2 pipeline does not. Exceptions stay
    # enabled the wasi-sdk way (wasm EH) because the generated
    # code's try/catch is compiled out: wasi-sdk's libc++abi
    # ships no wasm-EH __cxa_* symbols (link-verified), and the
    # engine paths used here do not throw across pulses. The
    # 8 MiB stack is load-bearing: the default 64 KiB wasm
    # stack overflows in the recursive hit-test/layout walks
    # (pointer-down panicked Vec.get on corrupted frames while
    # the identical native build ran clean, 2026-12-31).
    "$XPHAGE_WASI_SDK/bin/clang++" --target=wasm32-wasi -O2 -mexec-model=reactor -std=c++17 \
        -fno-exceptions -Wno-parentheses-equality \
        "$WORK/a.out_gen.cpp" "$WORK/exports.cpp" "$XPHAGE_HOME/xprt/libxprt-wasm32.a" \
        -lwasi-emulated-getpid -lwasi-emulated-signal \
        -lwasi-emulated-process-clocks -lwasi-emulated-pthread -lm \
        -Wl,-z,stack-size=8388608 -o "$DIR/fusion_web.wasm"
    # Name section is most of the size; the demo needs none.
    if [ -x "$XPHAGE_WASI_SDK/bin/llvm-strip" ]; then
        "$XPHAGE_WASI_SDK/bin/llvm-strip" "$DIR/fusion_web.wasm"
    fi
else
    EXPORT_FLAGS=""
    for e in $EXPORTS; do EXPORT_FLAGS="$EXPORT_FLAGS --export=$e"; done
    "$XPHAGE" build --backend=llvm --target=wasm32-wasi \
        $EXPORT_FLAGS \
        "$DIR/website_scene.xp" \
        "$DIR/web_main.xp0" \
        $MODULES \
        -o fusion_web
fi
# Keep the demo directory self-contained: the WebGPU renderer
# + WGSL live canonically in backends/webgpu/ and are copied
# here (tests/run_tests.sh diff-checks the copies).
cp "$ROOT/backends/webgpu/fusion_webgpu.js" "$ROOT/backends/webgpu/fusion_dl.wgsl" "$DIR/"
echo "built $DIR/fusion_web.wasm"
echo "serve this directory over HTTP (file:// cannot fetch .wasm), e.g.:"
echo "  python3 -m http.server -d \"$DIR\" 8000"
