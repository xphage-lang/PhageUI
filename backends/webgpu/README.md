# PhageUI WebGPU backend

WebGPU presentation for the PhageUI display list
(`docs/dl-spec.md` v2, kinds 0–6: rect, gradient, SDF glyph,
scroll fade, SDF shadow, decoded image, shaped cluster with
colour emoji), selectable in the web demo with the software
rasteriser retained as the loud fallback. No copied code; the
WGSL is a port of PhageUI's own GLES3 shell shader (the same
port the Vulkan backend made to GLSL/SPIR-V).

## Layout

```
fusion_dl.wgsl      WGSL shader, all DL kinds 0-6
fusion_webgpu.js    renderer: DL parse, vertex builder,
                    segmented draws, shaped-text atlas,
                    canvas + offscreen/readback paths
../../examples/web/ demo integration (?backend=webgpu|software)
../../tests/webgpu/ node unit checks + headless Chromium proof
```

The demo directory carries copies of the two backend files so
it stays self-contained when served alone; `examples/web/build.sh`
refreshes them and `tests/webgpu/test_webgpu.mjs` diff-checks
them against these canonical files.

## Design

- **Same display list, same vertices.** 32-float vertex layout
  identical to GLES/Vulkan/desktop; the JS builder mirrors
  `backends/common/fusion_dl_vertex.hpp` field-for-field and
  both are unit-tested against one expectation. Segmented
  draws split only where the kind-5 image seed changes;
  painter order is exact.
- **DL interchange.** The WASM engine entry
  (`examples/web/web_main.xp0` `web_render_dl`) writes
  `frame.dl` (text, format documented in `parseDl`),
  `atlas.bin` (640×1152 SDF bytes) and `images.txt` +
  per-seed RGBA assets into the WASI shim filesystem beside
  the software `frame.png`. A `.wasm` built before
  `web_render_dl` existed is detected by export check and the
  page falls back to `frame.png` with the reason in the
  status line — the single-file software demo keeps working.
- **Shaped text.** The browser text stack shapes/rasterises
  kind-6 clusters (Canvas2D; HarfBuzz in Chromium) into one
  packed premultiplied RGBA atlas (2048×1024, shelf packing,
  evict-all retry, loud overflow) bound once per frame.
  Monochrome clusters take the DL colour, saturated
  colour-emoji RGB is kept — the Android contract. HarfBuzz
  is not embedded in the engine; the browser is the platform
  shell, as Android Paint is on the phone.
- **Loud failures.** No `navigator.gpu`, null adapter, WGSL
  compile error (compilation info checked), DL version/kind
  mismatch and atlas overflow all throw named
  `FusionWebGpuError`s; the demo names the reason and shows
  the software frame. Never a silent black canvas.
- **WGSL uniform control flow.** All three textures are
  sampled and `fwidth` is evaluated before the per-kind
  branch/discard, as WGSL requires; pixels match the GLSL
  original.

## Proof (honest levels)

- Node unit checks (`tests/webgpu/test_webgpu.mjs`, 33
  checks): DL parse (incl. hex cluster text), vertex builder
  vs the C++ expectation, segmentation, text-style seed
  decoding, loud errors, WGSL contract, demo-copy sync.
- Headless Chromium (`tests/webgpu/run_headless.py`,
  `--enable-unsafe-webgpu --use-angle=swiftshader`):
  synthetic scene with every kind 0–6 rendered offscreen and
  read back exact-pixel (rect/glyph/image/shadow/gradient/
  fade; shaped Bangla+emoji cluster ink present).
- **Rebuilt wasm in the real demo page**
  (`tests/webgpu/run_demo.py --require`, 14 checks, passing
  2026-12-31): the committed `fusion_web.wasm` (transpiler
  path — the LLVM O2 wasm pipeline OOMs on the full engine
  on a 6 GiB host; see `examples/web/README.md`) boots onto
  this WebGPU DL path (204 commands, status line names it,
  device alive), pointer tap focuses a text field, keyboard
  + IME composition type ASCII and Bangla, Canvas2D metrics
  answers land in the engine cache (queue contract wired,
  2 cached / 0 pending), Ctrl+C reaches the system
  clipboard, paste syncs back, and the offscreen readback
  frame shows the full scene (1062 sampled distinct
  colours). Shaped-cluster upload uses
  `getImageData` + `writeTexture` (premultiplied by hand):
  `copyExternalImageToTexture` failed on headless Chromium
  + SwiftShader after the first cluster and dropped the
  demo to software mid-typing (measured).
- **Not yet proven:** real-GPU browser presentation
  (SwiftShader is software WebGPU; headed-under-Xvfb Vulkan
  SwiftShader presented and survived, headless/ANGLE
  presentation destroys the device on this host and the
  page now names that and falls back loudly instead of
  claiming WebGPU), an LLVM-backend-built module on this
  host (memory), and registered asset fonts on web
  (system fallback, named in the page). No PhageUI release
  is implied — the release hold stands.
