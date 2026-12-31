# PhageUI web demo (WebAssembly)

The declarative [`../widgets.xui`](../widgets.xui) screen and the
PhageUI engine, compiled by XPhage itself to a `wasm32-wasi`
module and run in the browser. No JavaScript UI: the JS shell
only hosts the module (a minimal WASI shim over an in-memory
filesystem), presents the frame, and forwards pointer, keyboard,
IME composition and clipboard events to the exported `web_*`
pulses. Taps emit actions, absorb handlers mutate flux, and the
compiler's flux observer re-renders the bound `Vision` nodes.

Two presentation backends, selectable in the page:

- **WebGPU display list** (default attempt,
  `?backend=webgpu`): the engine writes its DL v2 display list
  (`frame.dl` + `atlas.bin` + image assets) and
  [`fusion_webgpu.js`](../../backends/webgpu/README.md) draws
  it on a canvas — same DL, vertices and shader semantics as
  the Android/desktop GPU shells, shaped text via the browser
  text stack. A lost device is named in the status line and
  drops to the software frame; it never silently no-ops.
- **Software rasteriser** (`?backend=software`): the engine's
  own PNG frame (`frame.png`), shown via a Blob URL — the
  golden-oracle pixels, and the loud fallback whenever WebGPU
  is unavailable (no adapter, shader error, device lost, or a
  `.wasm` built before the `web_render_dl` export existed; the
  status line names the reason).

## Build

```sh
export XPHAGE=/path/to/xphage
export XPHAGE_WASI_SDK=/path/to/wasi-sdk
export XPHAGE_HOME=/path/to/xphage-tree   # xprt/libxprt-wasm32.a
                                          # (make xprt-wasm there)
sh build.sh                               # LLVM backend -> wasm
FUSION_WEB_TRANSPILER=1 sh build.sh       # transpiler C++ -> wasi clang++
python3 -m http.server 8000   # then open http://localhost:8000
```

The committed `fusion_web.wasm` (1.17 MB, stripped) was built
with the **transpiler path** on 2026-12-31: the LLVM backend's
forced-O2 wasm pipeline OOMs on the full engine on a 6 GiB host
(compiler killed at the cgroup limit, measured repeatedly), so
claiming an LLVM-built module would be false. Both paths compile
the identical sources and export surface; the LLVM path remains
the default for hosts with the memory. The transpiler module is
a reactor (`_initialize` + `web_boot`) because wasi-libc
`exit()` after `main` runs C++ static destructors and would
destroy the global engine before the first pulse; `index.html`
boots either shape. `build.sh` also refreshes the
`fusion_webgpu.js` / `fusion_dl.wgsl` copies in this directory
from the canonical `backends/webgpu/` files (diff-checked in
tests), so the demo directory stays self-contained. Serve over
HTTP — browsers will not `fetch()` a `.wasm` from `file://`.

## How it works

- `web_main.xp0` holds the engine state in a `flux app: PhageUI`,
  builds the lowered screen in `main()`, renders `frame.png`
  (software), `frame.dl`/`atlas.bin`/`images.txt` (WebGPU), and
  exports the shell bridge: `web_pointer`, `web_key`,
  `web_ime_begin/update/commit/cancel/set_text`,
  `web_clipboard_sync`, `web_metrics_provide`, `web_state`
  (plus `web_render`/`web_render_dl`). XPhage `int` is i64, so
  JS calls them with `BigInt` arguments.
- Strings cross as bytes: JS stages UTF-8 with
  `web_text_clear`/`web_text_push` (one byte per call, no
  pointer-ABI assumptions), then calls the consuming pulse.
  Engine state returns in `state.txt` (focus + field rect,
  field text/caret, clipboard sequence + text, drained hooks,
  metrics counters; strings hex-encoded) and pending measure
  requests in `metrics_req.txt`.
- **Keyboard/IME:** a hidden `<textarea>` anchored over the
  focused field is the browser IME editor (candidate window
  lands on the field). Composition events drive
  `fusion_ime_begin/update/commit/cancel`; plain text arrives
  as `insertText` commits; editing keys and Ctrl chords map to
  `fusion_key` codes; undecomposable deletes sync whole text +
  caret (`fusion_ime_set_text`, the Android bridge shape).
- **Clipboard:** engine copy/cut bumps `clipboard_seq`; the
  shell writes the system clipboard once per change. Paste
  syncs the system text into the engine
  (`fusion_clipboard_sync`, no echo hook) then sends Ctrl+V.
  Permission denial is named in the status line, never silent.
- **Text metrics:** after every pulse the shell drains
  `metrics_req.txt`, measures each shaped cluster with Canvas2D
  (the same font string the WebGPU rasteriser uses), answers
  `web_metrics_provide`, and re-renders so layout/caret use
  measured advances — the `docs/dl-spec.md` queue contract, the
  same shape as the Android Paint drain.
- `wasi_shim.js` implements the 14 WASI imports the module
  uses (empty environment); the frame/state files live in its
  in-memory filesystem.

## Proof (honest levels)

`tests/webgpu/run_demo.py --require` (wired into
`tests/run_tests.sh`) serves this directory and drives Chromium
(SwiftShader Vulkan, headed under Xvfb when available) through
the real page: 14 checks, all passing 2026-12-31 — WebGPU DL
path live (204 commands, not the software fallback), pointer
tap focuses the name field, keyboard typing, IME
begin/preedit/commit of Bangla, Canvas2D metrics answered into
the engine cache (2 cached, 0 pending), Ctrl+A/Ctrl+C reaching
the system clipboard, paste-event sync, offscreen WebGPU frame
readback with 1062 sampled distinct colours, frame changed
after input. Screenshots: `fusion-web-initial.png`,
`fusion-web-typed.png`, `fusion-web-webgpu-frame.png` in the
screenshot dir.

Honest limits: SwiftShader is a software WebGPU implementation
— **real-GPU browser presentation is still unproven**, and
headless Chromium screenshots do not composite the WebGPU
canvas (blank/white capture; the frame PNG above is offscreen
readback through the same pipeline). Headless/ANGLE canvas
presentation also destroys the device on this host (named
fallback in the page; headed Vulkan SwiftShader survives).
Each input event re-renders a full frame. Registered asset
fonts (`font_id > 0`) measure/rasterise with the system
fallback — FontFace loading is not wired, and the page says so
when it happens. The LLVM-built module is unproven on this host
(memory, above); the transpiler-built module is what ran.
