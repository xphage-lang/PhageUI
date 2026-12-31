# PhageUI desktop shell — Windows (Win32 + Vulkan)

Native Win32 window shell consuming the same PhageUI
display list (DL v2, kinds 0–6) as Android GLES3/Vulkan,
Linux/X11, macOS/AppKit and WebGPU. Android remains the
product focus; this is the desktop proof slice, not a
release — the PhageUI release hold stands.

## Layout

```
shell.cpp.inc    entry point + modes (appended to the
                 generated engine TU, like every shell)
window.inc       Win32 window, input, IMM IME, HiDPI,
                 swapchain present loop, oracle blit,
                 capture (offscreen readback, labelled)
shell_state.inc  shell state, frame building, clipboard
                 (CF_UNICODETEXT), platform hooks,
                 Vulkan instance probing
text_atlas.inc   DirectWrite shaping + Direct2D/WIC
                 rasterisation into the packed shaped
                 atlas (kind 6), registered asset fonts
build.sh         MinGW-w64 build (cross from Linux/macOS,
                 or native MSYS2/MinGW)
build.ps1        native MinGW-w64 build (PowerShell)
../common/       portable DL -> vertex builder (shared)
../vulkan/       Vulkan renderer core (shared)
```

## Design

- **Scene is XPhage.** `examples/widgets.xp` + the
  canonical engine modules, generated to C++ by the XPhage
  compiler with its `main` renamed, shell appended — the
  same TU shape as the Android/Linux/macOS shells. No
  widget logic in C++.
- **Presentation is the shared Vulkan core** with a
  `VK_KHR_win32_surface` swapchain. `vulkan-1.dll` is
  `LoadLibrary()`ed at runtime (GPU-driver / LunarG SDK
  loader), so there is no link-time Vulkan dependency and
  a machine without a Vulkan driver fails loudly with a
  named error, never at process load. No DirectX 12
  backend: Vulkan over the shared core is the Windows GPU
  path; D3D12 would be a second renderer for the same DL.
- **Shaped text is DirectWrite** (Segoe UI / Consolas,
  font fallback to Bengali/CJK/Segoe UI Emoji) rasterised
  through Direct2D into a WIC bitmap and packed into the
  same 2048×1024 premultiplied atlas Android/macOS use.
  Batched metrics go through `fusion_text_metrics_provide`;
  registered asset fonts load via `AddFontResourceEx`
  (FR_PRIVATE) with loud system-font fallback.
- **Input:** mouse move/down/up, wheel (notch + precise
  trackpad deltas), `FUSION_KEY_*`/ASCII/control mapping,
  Ctrl chords, clipboard sync before Ctrl+V
  (`CF_UNICODETEXT` through the `fusion_clipboard_*` hook
  contract), IMM IME preedit/commit/cancel through
  `fusion_ime_*`, per-monitor DPI awareness v2
  (`WM_DPICHANGED` recreates the swapchain in device
  pixels; shaped text rasterises at device scale).
- **Loud fallback:** no Vulkan loader / Win32 surface /
  present queue logs the named error and blits the
  software-oracle frame with `StretchDIBits`, labelled
  `mode=oracle-fallback` — window and input stay real,
  presentation is never claimed as swapchain.
  `--require-vulkan` makes it a hard failure for CI.

## Build / run

```sh
# Cross-build from Linux/macOS (MinGW-w64):
sh backends/desktop/windows/build.sh
# -> backends/desktop/windows/fusion-desktop.exe
```

```powershell
# Native MinGW-w64 build (MSVC cannot compile the
# generated TU's GNU __asm__ aliases):
powershell -ExecutionPolicy Bypass -File `
  backends\desktop\windows\build.ps1
```

```bat
fusion-desktop.exe                      :: window (q quits)
fusion-desktop.exe --offscreen out.ppm  :: headless Vulkan
fusion-desktop.exe --text-test out.ppm  :: DirectWrite proof
fusion-desktop.exe --frames 30 --require-vulkan --capture out.ppm
```

The build statically links libgcc/libstdc++, so the
`.exe` needs only
stock Windows system DLLs (user32/gdi32/imm32/d2d1/
dwrite/ole32/ws2_32) plus a Vulkan-capable GPU driver for
the swapchain path.

## Proof (honest levels)

- Cross-compiled from Linux with MinGW-w64 (GCC 13):
  PE32+ x86-64 executable, imports are system DLLs only
  (verified with objdump), no link-time Vulkan.
- The `windows-shell` CI job builds natively with
  MinGW-w64 on
  a Windows runner and runs `--text-test` (DirectWrite
  Bengali/emoji), `--offscreen` and a 30-frame
  `--require-vulkan` window presentation over SwiftShader,
  with pixel checks against the offscreen render.
- **Not yet:** real-GPU swapchain presentation on physical
  Windows hardware (CI SwiftShader is a CPU Vulkan
  implementation — presentation plumbing is proven, GPU
  driver behaviour is not), touch/pen pointer unification,
  UI Automation accessibility provider (the in-engine
  semantics snapshot exists; the UIA bridge does not),
  DirectX 12 backend (deliberately not planned while the
  Vulkan core covers Windows).
