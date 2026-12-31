# Changelog

All notable changes to PhageUI. PhageUI is in internal
development: there is no PhageUI release yet, and none is cut
from this changelog until a stable version builds real Android
and web apps.

## [Unreleased]

### Fixed (Linux CI after PhageUI rename, 2026-12-31)

- Wayland test compositor now expects the renamed
  "PhageUI (desktop shell)" window title (it still checked
  for "Fusion", failing the `linux-shell` desktop proof),
  and the counter golden screenshot was regenerated for the
  renamed "PhageUI Stage 1" hint text.

### Changed (renamed to PhageUI, 2026-12-31)

- The framework is now named **PhageUI** (repository renamed
  from `fusion-ui` to `PhageUI`, package name `phageui`).
  Code identifiers (`fusion_*` pulses, the `Fusion` forge,
  `.xui`, `flux`) are unchanged for compatibility.

### Fixed (Linux CI build, 2026-12-31)

- Linux desktop build + desktop proof now discover the xprt
  runtime in the setup-xphage installed toolchain tree
  (`~/.xphage/toolchains/*/xprt`, `src/xprt` variant, next to
  the compiler; `libxprt.a` accepted) -- the same discovery
  as the macOS/Windows shells. CI has no sibling checkout and
  setup-xphage does not export `XPHAGE_HOME`, so the
  `linux-shell` job previously failed its `--require` gate
  with "no xprt.c" (exit 2). Lavapipe ICD lookup also accepts
  Ubuntu's `lvp_icd.x86_64.json` name, and a missing lavapipe
  ICD now fails `--require` instead of silently skipping the
  swapchain proof.

### Added (high-level animation, colour/design, gradients, 2026-12-31)

- Animation: ease-in / ease-out-back / ease-out-bounce,
  `fusion_strand_ex` (delay, repeat incl. infinite, yoyo
  ping-pong), `fusion_keyframes` chained tracks, and presets
  `fusion_fade_in/out`, `fusion_slide_in`, `fusion_pop_in`,
  `fusion_drop_in`, `fusion_heartbeat`, `fusion_stagger_in`
  -- all on the deterministic injected clock.
- Colour/design: `fusion_rgba`, channel getters,
  `fusion_color_alpha` (#RRGGBBAA), `fusion_color_mix`,
  lighten/darken, `fusion_hsl`, WCAG luminance/contrast and
  `fusion_color_on` readable-text helper; named theme presets
  `fusion_theme_preset` (ocean/forest/sunset/midnight).
- Gradients: `weave_gradient` per-node vertical/horizontal/
  diagonal background (rounded corners, trigger inner fill),
  software-exact; display list emits color/color2/seed=dir
  for shells that shade it (others paint the solid from-colour).
  Example: `examples/gradient_demo.xp`.
- Tests 902 -> 947 unit checks.

### Added (desktop Linux GPU backend completion, 2026-12-31)

- Shaped text on desktop (DL kind 6): HarfBuzz shaping +
  FreeType rasterise + fontconfig discovery into the packed
  premultiplied RGBA atlas (Android contract), colour emoji
  saturated RGB, metrics feedback via
  `fusion_text_metrics_provide`; shared shell core
  (`shell_core.hpp`) for the X11 and Wayland runners.
- X11 clipboard (CLIPBOARD + PRIMARY, UTF8_STRING, INCR both
  directions) wired to `fusion_clipboard_*`; XIM input
  method with preedit callbacks and dead-key compose
  fallback wired to `fusion_ime_*`; HiDPI display scale
  from Xft.dpi / XRANDR driving window + raster scale.
- Wayland shell: xdg-shell toplevel (wayland-scanner
  generation; vendored wire-compatible protocol subset when
  wayland-protocols is absent), `VK_KHR_wayland_surface`
  swapchain with loud wl_shm fallback, xkbcommon keyboard,
  pointer/wheel, wl_output scale. Protocol-proven against
  the repo test compositor (loader-WSI swapchain presented,
  pixels verified); X11 swapchain presented on lavapipe
  under Xvfb, capture pixel-identical to offscreen.
  Real-compositor + real-GPU presentation not yet proven
  (host ICDs are SwiftShader/lavapipe only). Wayland clipboard/IME not yet
  wired (loud log, engine-internal clipboard).
- Desktop checks extended (`tests/desktop/run_desktop.sh`):
  shaper/HiDPI/compose units, shaped Bangla+emoji offscreen
  ink checks, Xvfb clipboard/IME round-trip + INCR protocol
  unit, Xft.dpi scale-2 window, Wayland protocol proof;
  Xvfb window capture remains pixel-identical to offscreen.

### Added (Windows desktop shell, 2026-12-31)

- Windows shell (`backends/desktop/windows/`): Win32
  window presented through `VK_KHR_win32_surface` over the
  shared Vulkan core and portable DL vertex builder
  (`vulkan-1.dll` LoadLibrary()ed at runtime, no link-time
  Vulkan dependency). Swapchain in device pixels
  (per-monitor DPI awareness v2), recreated on resize /
  DPI change / out-of-date. Modular C++ (`shell.cpp.inc` +
  window / shell-state / text-atlas modules), appended to
  the generated engine TU like the Android/Linux/macOS
  shells; no widget logic outside XPhage. Builds cross
  from Linux/macOS and natively on Windows with MinGW-w64
  (`build.sh` / `build.ps1`, static libgcc/libstdc++; MSVC
  cannot compile the generated TU's GNU `__asm__` aliases)
  -- stock Windows system DLLs only.
- DirectWrite shaped text (DL kind 6) rasterised through
  Direct2D/WIC into the packed premultiplied RGBA atlas
  (Android contract, colour emoji kept), batched metrics
  via `fusion_text_metrics_provide`, registered asset
  fonts via `AddFontResourceEx` (FR_PRIVATE) with loud
  system-font fallback.
- Input parity with the Linux/macOS shells (mouse, wheel
  notch + precise, `FUSION_KEY_*`/ASCII/control mapping,
  Ctrl chords), `CF_UNICODETEXT` clipboard through the
  `fusion_clipboard_*` hook contract, and IMM IME through
  `fusion_ime_*` (preedit, commit, cancel, candidate
  anchor).
- Loud fallback: no Vulkan loader / Win32 surface /
  present queue logs the named error and blits the
  software-oracle frame, labelled `mode=oracle-fallback`;
  `--require-vulkan` makes it a hard failure for CI.
  Modes: window, `--frames`, `--capture` (offscreen
  readback, labelled), `--offscreen`, `--text-test`
  (DirectWrite Bengali/emoji proof, no GPU).
- Shared Vulkan core: Windows dynamic loading
  (LoadLibrary/GetProcAddress, `vulkan-1.dll`) and
  `create_win32_surface`, same dynamic-resolution
  contract as the Android/Xlib/Metal surfaces.
- CI: `windows-shell` job (MinGW-w64 build on a Windows
  runner, DirectWrite text test, SwiftShader offscreen +
  30-frame `--require-vulkan` window presentation, pixel
  checks). SwiftShader is CPU Vulkan: presentation
  plumbing proof, not real-GPU proof.
### Added (responsive website + content-height stage sizing, 2026-12-31)

- `examples/website/`: the XPhage landing page is now a real
  responsive PhageUI scene. Below 1200 logical px it renders a
  single stacked column (simplified nav, stacked hero/CTAs,
  full-width code window and feature cards, 2x2 stats)
  instead of the fixed 1440x900 desktop stage shrunk to phone
  width. The browser shell exports `web_resize`: boot and
  window-resize rebuild the scene at the viewport width with
  the stage height fitted to the content, so phones scroll a
  readable page. Layout audit clean at 360/390/412/768/1024/
  1440 px (320 px stats captions and 1280 px feature-card
  text still report small overflows).
- Engine: `fusion_content_height(e)` — lowest mounted bottom
  edge below the root after a layout pass, for hosts that
  present a scene inside a scrolling page. Tests +2 (947 -> 949 with the
  animation chunk).
- Web shell hardening from the phone proof: `touch-action:
  pan-y` (page scrolls, scroll takeover is pointer-cancel,
  never an activation), canvas backing store capped at
  4096 px per side, inline SVG favicon (no 404), and a
  post-frame device-lost re-check so a WebGPU device destroyed
  after presenting (headless SwiftShader, measured) falls back
  to the software rasteriser loudly instead of a blank canvas.
- Proof: headless Chromium at 390x844 (both backends) and
  1440x1020; phone stage 399x1764 logical, scrollable,
  readable type; desktop stage fitted to 1440x870.

### Added (PhageUI web backend complete: rebuilt wasm, IME, clipboard, metrics, 2026-12-31)

- Rebuilt `examples/web/fusion_web.wasm` (1.17 MB stripped)
  with the current engine and the full shell bridge exported
  (`web_pointer/key/ime_*/clipboard_sync/metrics_provide/
  state`): the WebGPU display-list path is now live in the
  browser instead of falling back on a stale module. Built
  via the XPhage transpiler backend + wasi-sdk clang++
  (`FUSION_WEB_TRANSPILER=1` in `build.sh`, reactor boot) —
  the LLVM backend's forced-O2 wasm pipeline OOMs on the
  full engine on a 6 GiB host (measured), so the LLVM path
  stays the documented default for larger hosts and is not
  claimed here.
- Browser keyboard + IME: hidden textarea anchored over the
  focused field drives `fusion_ime_begin/update/commit/
  cancel/set_text`; editing keys and Ctrl chords map to
  `fusion_key`. Clipboard both ways (engine seq -> system
  write; paste sync -> Ctrl+V) with named permission-denial
  fallback. Canvas2D text-metrics feedback wired through
  the dl-spec queue contract (`metrics_req.txt` drain +
  `web_metrics_provide` + re-render).
- WebGPU shell hardening from the proof run: shaped-cluster
  upload via `getImageData` + `writeTexture` (premultiplied
  by hand) after `copyExternalImageToTexture` failed on
  headless Chromium/SwiftShader; device-lost is named and
  falls back loudly instead of silently no-opping; adapter
  retained for the renderer lifetime.
- Proof: `tests/webgpu/run_demo.py --require` (14 checks,
  wired into `tests/run_tests.sh`) drives the real demo in
  Chromium (SwiftShader Vulkan, headed under Xvfb): WebGPU
  DL live (204 commands), tap-focus, keyboard + Bangla IME
  commit, metrics cache 2/0, system clipboard round-trip,
  offscreen frame readback. Real-GPU browser presentation
  remains unproven (SwiftShader is software WebGPU).
### Added (macOS desktop shell, 2026-12-31)

- macOS shell (`backends/desktop/macos/`): AppKit window
  layer-backed by a `CAMetalLayer`, presented through
  MoltenVK (`VK_EXT_metal_surface`, portability enumeration
  + subset) over the shared Vulkan core and portable DL
  vertex builder. Swapchain in device pixels
  (`backingScaleFactor` HiDPI), recreated on resize /
  backing change / out-of-date. Modular Objective-C++
  (`shell.mm.inc` + text-atlas / shell-state / view / app
  modules), appended to the generated engine TU like the
  Android/Linux shells; no widget logic outside XPhage.
- CoreText shaped text (DL kind 6) into the packed
  premultiplied RGBA atlas (Android contract, colour emoji
  kept), batched metrics via `fusion_text_metrics_provide`,
  registered asset fonts via CoreText font descriptors
  with loud system-font fallback.
- Input parity with the Linux shell (mouse, precise/line
  wheel, `FUSION_KEY_*`/ASCII/control mapping, Cmd chords),
  `NSPasteboard` clipboard through the `fusion_clipboard_*`
  hook contract, and `NSTextInputClient` IME through
  `fusion_ime_*` (marked-text preedit, commit, ranges,
  candidate-window anchor).
- Loud fallback: no MoltenVK / metal surface / present
  queue logs the named error and blits the software-oracle
  frame, labelled `mode=oracle-fallback`;
  `--require-vulkan` makes it a hard failure for CI.
  Modes: window, `--frames`, `--capture` (offscreen
  readback, labelled), `--offscreen`, `--text-test`
  (CoreText Bengali/emoji proof, no GPU).
- Shared Vulkan core: instance-extension probing,
  portability-enumeration instance flags,
  `VK_KHR_portability_subset` device enablement,
  `VK_EXT_metal_surface` surface creation, macOS
  loader/MoltenVK dlopen search (`$FUSION_VULKAN_LIB`
  override), and clean re-init after shutdown.
- CI gains a `macos-shell` job (macOS arm64 runner):
  real-SDK compile, Homebrew MoltenVK, `--text-test`,
  pixel-checked `--offscreen`, and 30 `--require-vulkan`
  window frames with capture matching offscreen — green
  2026-12-31 (Apple Paravirtual device, swapchain
  presentation, CoreText Bengali/emoji ink + colour
  counts). Proof levels and honest limits in
  `backends/desktop/macos/README.md`. No PhageUI release
  (hold stands).
### Added (kit virtual list, geometry-matrix testing)

- Kit virtual list (`fusion_virtual_list`, `kit.xp`): keyed
  rows (existing key updates in place), label + sub-label,
  fixed row height with the 48px touch-target floor on
  interactive rows, overscan, scroll offset and total count;
  only the visible window plus overscan materialises as
  mounted nodes (spacers keep true offsets and content
  height). `list`/`listitem` semantics with selected state,
  scroll/select/apply pulses, `fusion_virtual_sync` per-frame
  reconciliation after drag scrolling, audit-clean at top /
  deep / end. A Trigger with children now arranges them as a
  container in layout; childless Triggers are unchanged.
- Geometry-matrix testing (`FusionMatrix`, `testing.xp`):
  the same scene across phone widths (320/360/390/412),
  tablet and desktop, 1.3x/2.0x text scale, RTL, and
  dark/light/high-contrast themes, gated per case on the
  layout audit, bounds assertions and theme contrast
  (text >= 4.5, muted >= 3.0) with named failure reports.
  Deterministic injected clock, no window/GPU.
- `examples/library_app.xp`: professional library catalogue
  screen built from the kit controls (2,000-row virtual
  list), headless screenshot with a clean layout audit.
- Docs audit: stale test counts, compiler version and
  prototype/stage wording refreshed across README, SPEC,
  MODULES and examples; the canonical build list in
  `examples/widgets.xui` completed.
- Tests 849 -> 902, flux 57/57, golden screenshots
  byte-exact. No PhageUI release (hold: stable Android + web;
  phone visual proof still pending).

### Added (semantics, actions, editor core, anchored tooltip, .xui kit, 2026-12-31)

- Semantics tree (`src/aeoncorex/fusion/semantics/semantics.xp`):
  derived flat snapshot of the mounted scene (role / label /
  value / expanded / selected / checked / disabled / focused /
  bounds, depth-annotated), role/label queries, indented agent
  dump, and snapshot diff keyed by (node, generation). Explicit
  per-node `sem_role` / `sem_expanded` / `sem_selected` state in
  core; kit controls set roles (card group, accordion
  button+expanded, select combobox+expanded with the selected
  option as value, segmented tablist + tab chips+selected,
  stepper spinbutton, skeleton/spinner progressbar, tooltip).
  The TalkBack a11y tree reads the same explicit role.
- Testing by semantics (`testing.xp`): find by role / label /
  role+label, tap by label, expanded/selected/value/role
  assertions, semantics dump for failures.
- Actions + keybindings (`src/aeoncorex/fusion/actions/actions.xp`):
  named actions, key binding + rebinding, scoped bubbling
  dispatch from the focused node (innermost scope wins, global
  fallback), dispatch by name, and kit default bindings
  (segmented/stepper arrows, select Down/Enter, accordion
  Enter/Space) queueing the same events taps queue.
- Anchored tooltip (`fusion_tooltip_anchored`): new
  `FUSION_OVERLAY_TOOLTIP` overlay mode placed next to its
  anchor with placement flip + screen clamp (pure geometry in
  layout `fusion_tooltip_place`); disposed anchor falls back to
  the bottom pill; auto-expires like a toast. The bottom-pill
  `fusion_tooltip` remains for unanchored hints.
- `.xui` kit vocabulary (`tools/xui_compile.py`,
  `examples/kit.xui`): Card / Accordion / Select+Option /
  Segmented+Segment / Stepper / Skeleton / Spinner lower to
  the kit builder API, with reserved action-id spans so
  auto-assigned ids never collide with option/chip/stepper
  offsets. `tests/run_tests.sh` compiles and runs kit.xui.
- Editor core (`src/aeoncorex/fusion/editor/editor.xp`):
  multi-line buffer, 2D caret + selection, insert/newline/
  backspace/delete over selections, word motion, smart home,
  undo/redo, dirty tracking, gutter width, visible-line
  window, caret geometry. Byte columns; grapheme/bidi/IME
  remain shell-layer concerns (stated in the module header).
- Layout audit gains `unlabelled-role`: an explicit semantics
  role with no accessible name is a finding.
- Canonical build list gains semantics/actions/editor
  everywhere it is mirrored (MODULES.md, run_tests.sh,
  xui_compile.py, fusion.xp, README, examples, android/web/
  vulkan/webgpu build lists).
- Tests 766 -> 849, built and run with the latest compiler
  (v0.3.4). No PhageUI release (hold: stable Android + web;
  phone visual proof still pending).


### Added (kit controls, headless testing, layout audit, 2026-12-31)

- Kit controls (`src/aeoncorex/fusion/kit/kit.xp`), composed from
  existing node kinds so layout/paint/input/a11y/DL are
  unchanged: card, accordion (detach/re-attach body), select
  dropdown (menu overlay, action+1+index options), tooltip,
  skeleton loading bars + spinner (deterministic injected-clock
  ticks), segmented control, stepper. Same absorb-event
  contract as every widget; programmatic setters queue nothing.
- Headless test harness (`src/aeoncorex/fusion/testing/testing.xp`):
  deterministic frame (layout + software-oracle render), find by
  key/text/kind, tap/key/type through the real input path,
  injected-clock tick, visibility/text/bounds assertions and an
  audit gate. No window, no GPU, no wall clock.
- Layout auditor (`src/aeoncorex/fusion/audit/audit.xp`): pure
  read over the mounted scene reporting parent/screen overflow,
  interactive sibling overlap, zero-size, undersized touch
  targets, text overflow, off-screen interactive and
  unlabelled controls, with a one-line-per-finding report.
  Scroll/lazy descendants exempt from overflow/off-screen.
- Canonical build list gains kit/audit/testing everywhere it is
  mirrored (MODULES.md, run_tests.sh, xui_compile.py, fusion.xp,
  README, examples, android/web/vulkan/webgpu build lists).
- Tests 714 -> 766, built and run with the latest compiler
  (v0.3.4). No PhageUI release (hold: stable Android + web).

### Added (Capsid mobile v33, 2026-12-16)

- 48px minimum touch targets: undersized controls (symbol-row
  triggers painted 43x40, slider 28 high) keep their painted
  size but gain a centred 48x48 hit area + TalkBack bounds;
  exact hits win, expanded overlaps resolve to the nearest
  control, scroll/lazy/overlay ancestors clip. Audit counter
  `fusion_touch_target_undersized`. Golden byte-exact.
- Ctrl+Backspace / Ctrl+Delete word deletion (hardware
  keyboard), Bangla-word-safe via one range rebuild (no
  truncated-UTF-8 intermediate), single undo step.
- Tests 700 -> 714, flux 57/57. See
  docs/audit-2026-12-16-v33.md. No PhageUI release (hold).

### Fixed (Capsid mobile v32 audit round, 2026-12-16)

- DL-diff counter resyncs on insert/delete runs and compares
  every command field (radius/gradient/alpha/clip/affine);
  typing budget green at measured 9 (was a false 15).
- Accessibility: snapshot carries node generation + text-field
  hint; shell keys TalkBack virtual ids on (id, generation),
  advertises ACTION_SET_TEXT, reports off-screen nodes as not
  visible; disposed-node actions rejected.
- Session persistence: atomic store write (tmp+fsync+rename),
  read-to-EOF, restored scalars clamped, parse-int saturation.
- IME pan follows the keyboard animation per frame
  (WindowInsetsAnimation, API 30+).
- `.xui` `.key(...)` and `Split(...)` lower natively in the
  compiler (XPhage [Unreleased]); Capsid keys its fields.
  See docs/audit-2026-12-16.md. No PhageUI release (hold).

### Added

- Professional widget set: checkbox, radio groups, linear/
  indeterminate/ring progress, chip, avatar, badge, divider,
  search field with clear action, app bar with actions,
  tabs/bottom navigation, vector icon glyphs (search/home/
  star/heart/check/close/menu/back/plus/bell/user/settings).
- Navigation stack: push/replace/pop with retained screens,
  route params, query parsing, deep links, animated push,
  hero transition helper, back handling (overlay, then nav,
  then shell exit).
- Overlay layer: dialog, bottom sheet, menu, toast/snackbar
  with scrim, modal focus/pointer trap, Escape/back dismiss.
- Lazy virtualised list: visible-window rendering, selection,
  keyboard navigation, pull-to-refresh, long-press,
  drag-reorder.
- Theme tokens (surface/background/primary/border/text/muted/
  error/success) with light/dark switching; fractional
  typography scale with weights and letter spacing.
- Gestures: long-press, swipe direction, edge swipe-back,
  pinch (clamped 0.5x-4x).
- Text-field depth: selection with highlight, Ctrl+A/C/X/V
  clipboard, keyboard types with input filtering, password
  masking, validation error state, multiline, validators.
- Multiple decoded image assets with an id cache (low-memory
  eviction), async data states (loading/ready/error/empty),
  date/time/colour picker overlays.
- Shell state: RTL layout mirroring, safe-area insets,
  breakpoints, resize, lifecycle pause/resume/low-memory,
  haptic/share/notify/clipboard hook queue, UI state
  save/restore, typed event payloads.
- `.xui` XPhage-style vocabulary lowered natively by the
  compiler: `forge` components, `probe`/`diverge`, `repeat`,
  `BeamBar`, `NavOrbit`, `Stream`, `Veil`, `Rise`, `Fan`,
  `Tick`, `Choice`, `PulseBar`, `Tag`, `Halo`, `Beacon`,
  `Probe`, `Glyph`, `.type()`/`.theme()`/`.keyboard()` weave
  modifiers (`examples/pro.xui`).
- `xpm.toml` declares the library entry so XPM can build full
  `.xui` apps against the engine as a package.

### Verified

- 384/384 unit + 57/57 flux assertions, professional `.xui`
  compile+render, byte-exact counter golden PPM/PNG
  (`tests/run_tests.sh`).

### Known limits

- No Vulkan/Metal/D3D12/WebGPU backend yet; software oracle
  and GLES3 display-list Android proof are the verified paths.
- Bitmap text atlas (fractional sizes, weight double-strike);
  own SDF/MSDF atlas, emoji and Bangla/Arabic shaping pipeline
  are roadmap. Non-ASCII shaping on Android uses the platform.
- Platform hooks (haptics/share/notifications/clipboard sync)
  are engine-side; shells perform them. TalkBack verification
  on a real phone is pending.
