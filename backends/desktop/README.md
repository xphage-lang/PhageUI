# PhageUI desktop shell

Native window shells consuming the same PhageUI display
list (DL v2, kinds 0–6) as Android GLES3/Vulkan and
WebGPU: Linux (X11 + Wayland runners sharing one core),
macOS/AppKit and Windows/Win32. Android remains the
product focus; this is the desktop proof slice, not a
release — the PhageUI release hold stands.

## Layout

```
linux/shell_core.hpp      shared core: engine frame -> DL
                          vertices/segments, shaped-text
                          atlas + metrics feedback, hooks,
                          offscreen runner, --dump-state
linux/shell.cpp.inc       X11 runner (window/input/present)
linux/wayland_shell.cpp.inc
                          Wayland runner (xdg-shell toplevel,
                          xkbcommon keyboard, pointer/wheel,
                          wl_output scale)
linux/text_shaper.hpp     HarfBuzz shaping + FreeType
                          rasterise + fontconfig discovery,
                          packed RGBA atlas (kind 6)
linux/x11_clipboard.hpp   X11 selections (CLIPBOARD + PRIMARY,
                          UTF8_STRING, INCR both directions)
linux/x11_ime.hpp         XIM preedit callbacks + dead-key
                          compose fallback
linux/hidpi.hpp           display scale: Xft.dpi, else XRANDR
                          output geometry (dlopen libXrandr)
linux/xdg-shell.xml       vendored wire-compatible xdg-shell
                          subset (used only when the
                          wayland-protocols package is absent;
                          build_wayland.sh prefers the system
                          protocol file when installed)
linux/build.sh            X11 build -> fusion-desktop
linux/build_wayland.sh    Wayland build (wayland-scanner
                          generation) -> fusion-desktop-wayland
macos/                    AppKit + CAMetalLayer shell over
                          MoltenVK (VK_EXT_metal_surface),
                          CoreText shaped text, NSPasteboard
                          clipboard, NSTextInputClient IME,
                          HiDPI; see macos/README.md
windows/                  Win32 shell over VK_KHR_win32_surface,
                          DirectWrite shaped text, CF_UNICODETEXT
                          clipboard, IMM IME, per-monitor HiDPI;
                          see windows/README.md
../common/                portable DL -> vertex builder (shared)
../vulkan/                Vulkan renderer core (shared)
../../tests/desktop/      unit + offscreen/window/clipboard/
                          IME/HiDPI/Wayland protocol checks
```

## Design

- **Scene is XPhage.** `examples/widgets.xp`
  (`build_Widgets`/`absorb_event`/`update_Widgets`) + the
  canonical engine modules, generated to C++ by the XPhage
  compiler with its `main` renamed, runner appended — the
  same TU shape as the Android shell. No widget logic in C++.
- **Presentation is the shared Vulkan core** with an Xlib
  surface (`VK_KHR_xlib_surface`) or Wayland surface
  (`VK_KHR_wayland_surface`), dynamically resolved like the
  Android surface, the portable vertex builder in
  `../common/fusion_dl_vertex.hpp`, SDF glyph atlas, packed
  shaped-text atlas, per-seed decoded-image textures with
  segmented draws, swapchain recreate on resize/out-of-date.
  No SDL/GLFW.
- **Shaped text (kind 6)** follows the Android contract
  (docs/dl-spec.md): HarfBuzz shapes each cluster, FreeType
  rasterises into one packed premultiplied RGBA atlas
  (2048×1024, shelf packing, free-rect reuse, LRU eviction,
  1024-entry budget), monochrome glyphs white for shader
  tint, colour emoji keep saturated RGB (fontconfig
  colour-font preference, CBDT strike downscale). Font
  discovery is fontconfig (family + weight + cluster
  charset, per-codepoint fallback, registered asset fonts);
  no font is a loud log, never silent tofu. Measured
  advances feed back via `fusion_text_metrics_provide`.
- **Clipboard (X11):** engine copy/cut (seq bump) owns
  CLIPBOARD + PRIMARY; Ctrl+V / paste hook / middle-click
  (PRIMARY) requests UTF8_STRING, syncs the engine, then
  pastes; TARGETS/UTF8_STRING/TEXT/STRING served, INCR
  streamed both directions past 16 KiB, SelectionClear
  tracked. **IME (X11):** XIM with preedit callbacks into
  `fusion_ime_begin/update/commit/cancel`; dead-key compose
  fallback when no IM is available. **HiDPI:** Xft.dpi else
  XRANDR output scale drives initial window size, shaped
  raster scale and presentation scale (engine logical space
  stays 420×760; there is no engine display-scale API yet).
- **Input:** pointer move/down/up, wheel scroll, keys mapped
  to engine `FUSION_KEY_*`/ASCII/control codes (Tab/
  Shift-Tab, arrows with Shift/Ctrl variants, Home/End/
  PageUp/PageDown, Ctrl-letter chords), printable/IME text
  committed through the IME contract, `q` quits when no
  field is focused, Escape goes to the engine.
- **Loud fallbacks:** when the Vulkan ICD has no Xlib/Wayland
  surface/swapchain (e.g. Chrome's SwiftShader), the runners
  log the named error and present the same DL offscreen +
  `XPutImage` blit (X11, `mode=blit-fallback`) or wl_shm
  buffer commit (Wayland, `mode=wayland-shm-fallback`) —
  window, input and DL rendering stay real, presentation is
  never claimed as swapchain. `--offscreen out.ppm` is the
  headless runner; `--frames N --capture out.ppm` presents N
  frames and captures; `--dump-state out.txt` writes
  auditable shell/engine state.

## Build / run

```sh
sh backends/desktop/linux/build.sh            # X11 binary
sh backends/desktop/linux/build_wayland.sh    # Wayland binary
backends/desktop/linux/fusion-desktop         # X11 window
backends/desktop/linux/fusion-desktop-wayland # Wayland window
backends/desktop/linux/fusion-desktop --offscreen /tmp/out.ppm
sh tests/desktop/run_desktop.sh               # full checks
```

Needs HarfBuzz + FreeType + fontconfig dev packages (shaped
text); the Wayland build also needs wayland-scanner,
wayland-client and xkbcommon.

## Proof (honest levels)

Verified by `tests/desktop/run_desktop.sh` on the build host
(SwiftShader ICD from a local Chromium; lavapipe also present
on the host — neither is a real GPU):

- DL vertex builder, shaped-text rasteriser (Bengali
  conjunct ক্ষ/স্ত্রী ink + advance, colour emoji saturated
  RGB, flag/ZWJ clusters, bold discovery, atlas LRU),
  HiDPI conversion and dead-key compose unit tests pass.
- Offscreen widgets scene: exact readback, app-bar primary
  corner, rich colours. Offscreen shaped scene (বাংলা ক্ষ
  স্ত্রী, bold বাংলা, 😀 🇧🇩 👩‍💻 ❤️, Devanagari): shaped
  commands paint with measured metrics (pending 0), exact
  ink + saturated-pixel checks pass.
- X11 window under Xvfb: 30 frames, capture pixel-identical
  to the offscreen render at scale 1 — in `blit-fallback`
  mode on SwiftShader (no `VK_KHR_xlib_surface`), and in
  real `swapchain` mode on lavapipe (llvmpipe software
  Vulkan), capture likewise pixel-identical. Swapchain
  presentation on a real GPU/driver is **not yet proven**.
- Clipboard under Xvfb with the repo's own X11 driver (no
  xclip on host): 20 KiB INCR receive into the shell,
  Bangla UTF-8 paste → copy round-trip byte-exact, INCR
  serve/receive protocol unit byte-exact both directions.
  Dead-key compose (dead_acute + e = é) commits through
  the IME contract; plain typing lands in the field.
- HiDPI: `Xft.dpi=192` under Xvfb reports scale 2.000,
  opens an 840×1520 window, raster scale 2. XRANDR output
  geometry is the fallback source (Xvfb reports no usable
  physical size, so that path is unit-tested conversion +
  dlopen query, not Xvfb-proven).
- Wayland: builds clean (scanner-generated xdg-shell);
  protocol proof against the repo's test compositor
  (no weston/cage on the host): registry bind, toplevel
  title/app_id, configure/ack, output scale 2 applied as
  buffer scale, wl_shm buffer 840×1520 with verified
  pixels, keyboard (xkbcommon keymap) + pointer + wheel
  delivered, `q` quits; presentation took the Vulkan
  loader WSI swapchain path (SwiftShader device, shm
  buffers committed by the loader, pixels verified). This
  proves the client protocol and swapchain presentation
  against a test compositor; a real compositor session,
  real-GPU presentation, and the wl_shm fallback path
  (not taken on this host) are **not yet proven**.
- **Not yet:** Wayland clipboard (`wl_data_device`) and IME
  (text-input protocol) — Ctrl+V there logs loudly and uses
  the engine-internal clipboard; XIM status/candidate
  window of our own (StatusNothing; external IM may show
  its own); preedit attributes/caret beyond engine preedit
  text. The macOS shell wires the same set (CoreText,
  NSPasteboard, NSTextInputClient, backingScaleFactor) —
  proof levels in `macos/README.md`; the Windows shell
  likewise (DirectWrite, CF_UNICODETEXT, IMM IME,
  per-monitor DPI) — proof levels in `windows/README.md`.
  Engine-side limits that
  surface here: large-paste insert into a text field is
  byte-wise in the engine (a 20 KiB paste is slow there,
  not in the shell wire path), and RTL text order is the
  engine's cluster layout (no bidi reordering yet).
