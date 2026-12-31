# PhageUI desktop shell — macOS

AppKit window shell consuming the same PhageUI display list
(DL v2, kinds 0–6) as Android GLES3/Vulkan, WebGPU and the
Linux desktop shell. Android remains the product focus;
this is the macOS desktop proof slice, not a release — the
PhageUI release hold stands.

## Layout

```
shell.mm.inc     entry: includes + module list (appended TU)
text_atlas.inc   CoreText shaping + packed RGBA atlas
shell_state.inc  shell state, frame build, clipboard/hooks,
                 metrics drain, MoltenVK instance probing
view.inc         FusionMacView: input, NSTextInputClient
                 IME, HiDPI geometry, fallback drawing
app.inc          delegate, run modes, main
build.sh         build -> fusion-desktop binary
```

## Design

- **Scene is XPhage.** `examples/widgets.xp`
  (`build_Widgets`/`absorb_event`/`update_Widgets`) + the
  canonical engine modules (`src/MODULES.md`), generated to
  C++ by the XPhage compiler with its `main` renamed, shell
  appended — the same TU shape as the Android/Linux shells.
  No widget logic in Objective-C++.
- **Presentation is the shared Vulkan core over MoltenVK.**
  The view is layer-backed by a `CAMetalLayer`;
  `VK_EXT_metal_surface` turns it into a `VkSurfaceKHR`.
  Instance extensions are probed first and only what exists
  is enabled: `VK_KHR_surface` + `VK_EXT_metal_surface`
  (required), `VK_KHR_portability_enumeration` with
  `VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR` (how
  the loader reveals MoltenVK's portability-subset device),
  and `VK_KHR_get_physical_device_properties2` (the
  subset's instance dependency). The core enables
  `VK_KHR_portability_subset` at device creation when the
  device exposes it. Direct `libMoltenVK.dylib` without the
  loader also works (the core's dlopen search covers the
  Vulkan SDK / Homebrew locations and `$FUSION_VULKAN_LIB`).
  No SDL/GLFW; Vulkan is `dlopen()`ed, so the link line is
  frameworks only (AppKit, Metal, QuartzCore, CoreText).
- **HiDPI.** The swapchain is sized in device pixels
  (points × `backingScaleFactor`, kept in sync with
  `CAMetalLayer.contentsScale`/`drawableSize` on resize and
  `viewDidChangeBackingProperties`), recreated on resize /
  backing change / out-of-date. The logical scene stays
  420×760, uniformly fit-scaled and centred vertically (the
  Linux shell's mapping); shaped text rasterises at the
  device scale so it stays crisp on Retina.
- **Shaped text (kind 6) is CoreText.** Clusters shape and
  rasterise at natural size into the packed dynamic atlas
  (2048×1024 premultiplied RGBA, shelf packing, free-rect
  reuse, LRU eviction, 1024-entry budget — the Android
  contract), bound once per frame. Monochrome clusters
  rasterise white and the shader tints them; colour emoji
  keep their saturated RGB (CoreText fallback reaches Apple
  Color Emoji). Batched measure requests are answered with
  CoreText metrics (`fusion_text_metrics_provide`, logical
  milli-px). Registered asset fonts
  (`fusion_font_register`) load through
  `CTFontManagerCreateFontDescriptorsFromURL`; a failed
  load is logged by name and shaping falls back to the
  system font. Glyphs are never squeezed to fit the DL rect.
- **Input** mirrors the Linux mapping: mouse move/down/up
  into the engine pointer pulses, wheel (precise trackpad
  deltas and line notches) into
  `fusion_scroll_at`/`fusion_scroll_by`, keys into
  `FUSION_KEY_*`/ASCII/control codes (Tab/Shift-Tab, arrows
  with Shift/Ctrl/Option/Cmd variants, Home/End/
  PageUp/PageDown, Ctrl-letter chords; Cmd-letter is the
  macOS spelling of the copy/cut/paste/select-all/undo
  chords, Cmd+Q quits, Escape goes to the engine).
- **Clipboard** is `NSPasteboard` through the engine hook
  contract: copy/cut hooks write the general pasteboard,
  paste syncs it into the engine
  (`fusion_clipboard_sync`) before the Ctrl+V code, and the
  toolbar `clipboard-paste` hook does the same. Unhandled
  hook kinds (haptic/share/notify/store) are logged once,
  never silent.
- **IME** is `NSTextInputClient`: marked text drives
  `fusion_ime_begin`/`fusion_ime_update` (preedit),
  `insertText` commits via `fusion_ime_commit` (plain ASCII
  takes the `fusion_key` path), unmark commits, cancel
  clears; selected/marked ranges are UTF-16 offsets into
  the focused field, and the candidate window anchors to
  the field's screen rect.
- **Loud fallback.** When MoltenVK / `VK_EXT_metal_surface`
  / a present queue / the swapchain is unavailable, the
  named error is logged and the window blits the engine's
  software-oracle frame in `drawRect`, labelled
  `mode=oracle-fallback` — window, input, clipboard and IME
  stay real, presentation is never claimed as swapchain,
  and shaped text paints as oracle tofu in that mode
  (stated in the log). `--require-vulkan` turns the
  fallback into a hard failure (exit 3); CI uses it so the
  fallback cannot mask a broken driver.

## Build / run

```sh
brew install vulkan-headers molten-vk vulkan-loader
sh backends/desktop/macos/build.sh        # -> macos/fusion-desktop
backends/desktop/macos/fusion-desktop     # window (Cmd+Q quits)
backends/desktop/macos/fusion-desktop --offscreen /tmp/out.ppm
backends/desktop/macos/fusion-desktop --text-test /tmp/text.ppm
backends/desktop/macos/fusion-desktop --frames 30 --require-vulkan \
    --capture /tmp/capture.ppm            # CI proof shape
```

Modes: `--frames N` presents N frames then exits 0;
`--capture` writes a PPM of the scene after `--frames`
(Vulkan offscreen readback of the same DL, labelled in the
log — a `CAMetalLayer` drawable is not reliably capturable
via `cacheDisplay`); `--offscreen` is the headless runner
(no window, Vulkan readback to PPM); `--text-test` shapes +
rasterises a Bengali/emoji cluster with CoreText only (no
window/GPU) and fails if it paints nothing or the emoji
loses its colour. `--width/--height` set the window size
in points.

## Proof (honest levels)

- The full TU (generated engine + this shell) is
  syntax-checked clean with clang Objective-C++/ARC against
  a stub SDK on the Linux development host (generated-engine
  warnings pre-exist; no shell warnings). That catches
  internal and C++ errors; it does **not** prove the real
  macOS SDK accepts the code.
- The `macos-shell` CI job (`.github/workflows/ci.yml`,
  macOS arm64 runner, Homebrew MoltenVK) is green
  (2026-12-31): real-SDK compile + link, `--text-test`
  CoreText Bengali/emoji cluster at 2× (advance 161.1px,
  182×66 bitmap, 1826 ink pixels, 646 saturated-colour
  emoji pixels), `--offscreen` on the runner's Apple
  Paravirtual device (204 DL commands, 420×760, 1855
  distinct colours, app-bar corner exact), and
  `--frames 30 --require-vulkan --capture` presenting 30
  swapchain frames (`mode=swapchain`, portability subset
  enabled) with the capture pixel-identical to the
  offscreen render. The runner window was height-clamped
  by its display (420×653 drawable, backing 1.0), so Retina
  backing > 1 is not covered by this proof.
- **Not yet proven:** interactive use on a real Mac
  (Retina backing changes across displays, IME composition
  feel with a real input method, clipboard round-trip with
  other apps, trackpad scroll feel), a `.app` bundle /
  signing / notarisation, and presentation on Intel Macs
  (the XPhage toolchain ships macOS arm64 only). No PhageUI
  release is implied.
