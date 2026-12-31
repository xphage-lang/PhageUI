// shell.cpp.inc -- Fusion desktop shell, Windows/Win32.
//
// Appended to the generated engine TU by build.sh /
// build.ps1 (the same TU shape as the Android/Linux/macOS
// shells: XPhage engine C++ with its main renamed, then
// this file). The scene is examples/widgets.xp
// (build_Widgets/absorb_event/update_Widgets); the shell
// owns only the window, input forwarding, clipboard/IME
// bridges and presentation -- no widget logic in C++.
//
// Presentation: Win32 window + VK_KHR_win32_surface through
// the shared Vulkan core (backends/vulkan/fusion_vulkan.hpp,
// vulkan-1.dll LoadLibrary()ed at runtime -- no link-time
// Vulkan dependency) and the portable DL vertex builder
// (backends/common/fusion_dl_vertex.hpp). Shaped text
// (DL kind 6) is DirectWrite + Direct2D/WIC rasterisation
// into the packed atlas (text_atlas.inc), the Windows
// counterpart of Android Paint / macOS CoreText.
//
// Modes:
//   (default)          window, run until closed / q
//   --frames N         present N frames then exit 0 (CI)
//   --capture f.ppm    after --frames, PPM of the scene
//                      (Vulkan offscreen readback, labelled;
//                      oracle frame in fallback mode)
//   --offscreen f.ppm  no window: one frame to an offscreen
//                      Vulkan image, read back, PPM
//   --text-test f.ppm  no window/GPU: DirectWrite measure +
//                      rasterise a Bengali/emoji cluster,
//                      PPM (shaper proof)
//   --width/--height   client size in device px (logical
//                      scene stays 420x760, uniform scale)
//   --require-vulkan   fail (exit 3) instead of falling
//                      back to the software-oracle blit
//
// Honest limits: no DirectX 12 backend (Vulkan over the
// shared core is the Windows GPU path; D3D12 would be a
// second renderer for the same DL), no touch/pen pointer
// unification yet (mouse + keyboard + IME), no
// accessibility (UI Automation) tree yet -- the semantics
// snapshot exists in-engine, the UIA provider does not.
// Android remains the product focus; this is the desktop
// proof slice, not a release -- the Fusion release hold
// stands.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <imm.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <map>
#include <set>
#include <string>
#include <vector>

#define VK_USE_PLATFORM_WIN32_KHR
#include "backends/vulkan/fusion_vulkan.hpp"
#include "backends/common/fusion_dl_vertex.hpp"

static_assert(sizeof(fusion_dl::Vertex) == sizeof(fusion_vk::Vertex),
              "DL vertex layouts must match");
static_assert(offsetof(fusion_dl::Vertex, u0) ==
                  offsetof(fusion_vk::Vertex, u0),
              "DL vertex layouts must match");

#include "backends/desktop/windows/text_atlas.inc"
#include "backends/desktop/windows/shell_state.inc"
#include "backends/desktop/windows/window.inc"

namespace {

// No-window Vulkan offscreen render (headless runner; needs
// only a Vulkan ICD -- SwiftShader counts, labelled by
// device name in the log).
int run_offscreen(fusion_win::Shell *s, const char *ppm_path) {
    using namespace fusion_win;
    if (!s->renderer.init_instance({}) ||
        !s->renderer.init_device(VK_NULL_HANDLE)) {
        printf("windows: OFFSCREEN-SKIP no Vulkan device: %s\n",
               s->renderer.last_error.c_str());
        return 3;
    }
    log_str("device " + s->renderer.device_name);
    if (!upload_atlas(s) ||
        !s->renderer.create_offscreen(kLogicalW, kLogicalH,
                                      VK_FORMAT_R8G8B8A8_UNORM)) {
        log_str("offscreen setup failed: " +
                s->renderer.last_error);
        return 1;
    }
    s->win_w = kLogicalW;
    s->win_h = kLogicalH;
    std::vector<fusion_dl::Vertex> verts;
    std::vector<fusion_vk::Segment> segments;
    std::string error;
    if (!build_frame(s, &verts, &segments, &error)) {
        log_str("frame build failed: " + error);
        return 1;
    }
    fusion_vk::PushConstants push{(float)kLogicalW, (float)kLogicalH,
                                  1.0f, 0.0f, (float)kLogicalH, 0.0f};
    if (!s->renderer.render_offscreen(
            reinterpret_cast<const fusion_vk::Vertex *>(verts.data()),
            (uint32_t)verts.size(), segments, push,
            0.05f, 0.05f, 0.10f)) {
        log_str("offscreen render failed: " +
                s->renderer.last_error);
        return 1;
    }
    std::vector<unsigned char> rgba;
    if (!s->renderer.readback_offscreen(&rgba)) {
        log_str("offscreen readback failed: " +
                s->renderer.last_error);
        return 1;
    }
    if (!write_ppm(ppm_path, rgba, kLogicalW, kLogicalH)) {
        log_str(std::string("cannot write ") + ppm_path);
        return 1;
    }
    printf("windows: OFFSCREEN-OK %s dl_cmds=%lld "
           "shaped_cmds=%lld on %s\n",
           ppm_path, s->dl_cmds, s->shaped_cmds,
           s->renderer.device_name.c_str());
    return 0;
}

// DirectWrite shaper proof without a GPU: measure +
// rasterise a Bengali + emoji cluster (font fallback must
// reach a Bengali face and Segoe UI Emoji) and write the
// bitmap as a PPM over a dark background. Fails loudly
// when the cluster measures/rasterises empty.
int run_text_test(fusion_win::Shell *s, const char *ppm_path) {
    using namespace fusion_win;
    const std::string cluster =
        "\xE0\xA6\xAC\xE0\xA6\xBE\xE0\xA6\x82\xE0\xA6\xB2\xE0\xA6\xBE"
        " Fusion \xF0\x9F\x8E\xA8"; // Bengali + palette emoji
    ClusterMetrics m;
    std::string error;
    if (!measure_cluster(&s->text_engine, &s->fonts, 0, "", "",
                         cluster, 2000, 700, 0, 2.0, &m, &error)) {
        log_str("text-test measure failed: " + error);
        return 1;
    }
    int pad_x = 8, pad_y = 12;
    int w = (int)(m.adv_px + 0.999f) + pad_x * 2;
    int h = (int)(m.ascent_px + m.descent_px + 0.999f) + pad_y * 2;
    std::vector<unsigned char> rgba;
    if (!raster_cluster(&s->text_engine, &s->fonts, 0, "", "",
                        cluster, 2000, 700, 0, 2.0, w, h, pad_x,
                        pad_y, &rgba, &error)) {
        log_str("text-test rasterise failed: " + error);
        return 1;
    }
    long long painted = 0;
    std::vector<unsigned char> out(rgba.size());
    for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
        unsigned int a = rgba[i + 3];
        if (a > 0) painted++;
        // Composite premultiplied text over #12121E.
        out[i + 0] = (unsigned char)(rgba[i + 0] +
                                     0x12 * (255 - a) / 255);
        out[i + 1] = (unsigned char)(rgba[i + 1] +
                                     0x12 * (255 - a) / 255);
        out[i + 2] = (unsigned char)(rgba[i + 2] +
                                     0x1E * (255 - a) / 255);
        out[i + 3] = 255;
    }
    if (painted == 0) {
        log_line("text-test rasterised an empty cluster "
                 "(DirectWrite fallback missing?)");
        return 1;
    }
    if (!write_ppm(ppm_path, out, w, h)) {
        log_str(std::string("cannot write ") + ppm_path);
        return 1;
    }
    printf("windows: TEXT-TEST-OK %s %dx%d adv=%.1f "
           "ascent=%.1f descent=%.1f painted=%lld\n",
           ppm_path, w, h, m.adv_px, m.ascent_px, m.descent_px,
           painted);
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    using namespace fusion_win;
    Options opt;
    const char *offscreen_path = nullptr;
    const char *text_test_path = nullptr;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc)
            opt.max_frames = atoll(argv[++i]);
        else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc)
            opt.win_w = atoi(argv[++i]);
        else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc)
            opt.win_h = atoi(argv[++i]);
        else if (strcmp(argv[i], "--offscreen") == 0 && i + 1 < argc)
            offscreen_path = argv[++i];
        else if (strcmp(argv[i], "--capture") == 0 && i + 1 < argc)
            opt.capture_path = argv[++i];
        else if (strcmp(argv[i], "--text-test") == 0 && i + 1 < argc)
            text_test_path = argv[++i];
        else if (strcmp(argv[i], "--require-vulkan") == 0)
            opt.require_vulkan = true;
        else {
            printf("usage: fusion-desktop [--width N] "
                   "[--height N] [--frames N] "
                   "[--capture out.ppm] [--require-vulkan] "
                   "[--offscreen out.ppm] "
                   "[--text-test out.ppm]\n");
            return 2;
        }
    }
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hr)) {
        printf("windows: CoInitializeEx failed (0x%08lx)\n",
               (unsigned long)hr);
        return 1;
    }
    int rc;
    {
        Shell shell;
        shell.renderer.log_fn = log_line;
        fusion_set_root(shell.engine, build_Widgets(shell.engine));
        if (text_test_path)
            rc = run_text_test(&shell, text_test_path);
        else if (offscreen_path)
            rc = run_offscreen(&shell, offscreen_path);
        else
            rc = run_window(&shell, opt);
        renderer_teardown(&shell);
    }
    CoUninitialize();
    return rc;
}
