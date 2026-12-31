# XPhage website (Fusion UI)

The XPhage landing page as a real Fusion UI scene — no HTML UI.
One responsive scene (`website_scene.xp`, clean professional
light theme) rendered three ways. The scene branches on the
stage width: the desktop two-column hero at 1200+ logical px,
a single stacked column below that (phone/tablet portrait),
so a phone gets a readable scrollable page instead of the
desktop stage shrunk to fit its width.

- **Native screenshot** — `website.xp` builds the scene with
  the software rasteriser and writes `xphage_website.png`
  (desktop 1440x900 by default; `./a.out <out-dir> 390 1760`
  renders the compact phone layout, with the layout audit).
- **Browser** — `web_main.xp0` + `index.html` run the identical
  scene from a `wasm32-wasi` module, presented through the
  WebGPU display-list backend with the software rasteriser as
  the loud fallback (`?backend=software` forces it), exactly
  like `examples/web/`.
- **Single file** — `pack_single_file.py` inlines the shim,
  renderer, WGSL and wasm (base64) into one HTML file that can
  be shared as a link and opened with no server.

## Build

```sh
# Native screenshot (any XPhage compiler):
$XPHAGE build examples/website/website.xp \
    examples/website/website_scene.xp <engine files>
./a.out <out-dir>

# Browser module (transpiler path, as in examples/web):
FUSION_WEB_TRANSPILER=1 XPHAGE=/path/to/xphage \
XPHAGE_WASI_SDK=/path/to/wasi-sdk \
XPHAGE_HOME=/path/to/compiler-tree \
sh examples/website/build.sh
python3 -m http.server -d examples/website 8000

# Single-file share:
python3 examples/website/pack_single_file.py xphage_website.html
```

In the browser the shell calls the exported `web_resize`
with the viewport width on boot and on window resize: the
scene rebuilds at that width and the stage height is fitted
to the content (`fusion_content_height`), so the page
scrolls at natural size. Touch uses `touch-action: pan-y` —
vertical swipes scroll the page and arrive at the engine as
pointer-cancel, taps still activate. If the WebGPU device is
lost after the first frame (measured on headless
SwiftShader), the shell falls back to the software
rasteriser and says so in the status line instead of leaving
a blank canvas labelled WebGPU.

Honest limits: this is a landing-page scene, not the production
xphage-lang.github.io site; nav/CTA actions are recorded
(`website_last_action`) but do not navigate yet. Layout is
audit-clean at 360-1440 logical px; at 320 px the stats
captions still overflow, and at 1280 px feature-card text
overflows its parent by 6 px (audit findings, not clipped
in practice).
