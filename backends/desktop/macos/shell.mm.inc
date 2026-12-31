// shell.mm.inc -- Fusion desktop shell, macOS/AppKit.
//
// Appended to the generated engine TU by build.sh (the same
// TU shape as the Android/Linux shells: XPhage engine C++
// with its main renamed, then this file, compiled as
// Objective-C++). The scene is examples/widgets.xp
// (build_Widgets/absorb_event/update_Widgets); the shell
// owns only the window, input forwarding, clipboard/IME
// bridges and presentation -- no widget logic in
// Objective-C++.
//
// Presentation: AppKit window whose view is layer-backed by
// a CAMetalLayer, presented through MoltenVK
// (VK_EXT_metal_surface + portability enumeration/subset)
// over the shared Vulkan core
// (backends/vulkan/fusion_vulkan.hpp) and the portable DL
// vertex builder (backends/common/fusion_dl_vertex.hpp).
// Vulkan is dlopen()ed by the core, so the link line is
// frameworks only: AppKit, Metal, QuartzCore, CoreText.
// Swapchain is sized in device pixels
// (points * backingScaleFactor, HiDPI) and recreated on
// resize / backing change / out-of-date.
//
// Shaped text (DL kind 6) is CoreText-shaped into the packed
// premultiplied RGBA atlas (Android contract, colour emoji
// kept), with batched metrics provided back to the engine.
// Clipboard is NSPasteboard through the fusion_clipboard_*
// hook contract; IME is NSTextInputClient through
// fusion_ime_*.
//
// Loud fallback: no MoltenVK / no metal surface / no present
// queue / swapchain failure logs the named error and the
// window blits the engine software-oracle frame instead,
// labelled mode=oracle-fallback -- never a silent black
// window, never claimed as swapchain. --require-vulkan
// turns the fallback into a hard failure for CI.
//
// Modules (included in order, one TU):
//   text_atlas.inc   CoreText shaping + packed atlas
//   shell_state.inc  shell state, frame build, clipboard,
//                    hooks, metrics, instance probing
//   view.inc         FusionMacView (input, IME, fallback
//                    drawing, HiDPI geometry)
//   app.inc          delegate, modes, main
//
// Proof levels and honest limits live in README.md next to
// this file. No Fusion release is implied by this shell.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <map>
#include <set>
#include <string>
#include <vector>

#import <AppKit/AppKit.h>
#import <CoreText/CoreText.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>

#define VK_USE_PLATFORM_METAL_EXT
#include "backends/vulkan/fusion_vulkan.hpp"
#include "backends/common/fusion_dl_vertex.hpp"

static_assert(sizeof(fusion_dl::Vertex) == sizeof(fusion_vk::Vertex),
              "DL vertex layouts must match");
static_assert(offsetof(fusion_dl::Vertex, u0) ==
                  offsetof(fusion_vk::Vertex, u0),
              "DL vertex layouts must match");

#include "backends/desktop/macos/text_atlas.inc"
#include "backends/desktop/macos/shell_state.inc"
#include "backends/desktop/macos/view.inc"
#include "backends/desktop/macos/app.inc"
