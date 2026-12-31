// app.inc -- macOS shell application entry (included by
// shell.mm.inc; not a standalone TU).
//
// Modes (mirroring the Linux shell):
//   (default)          window until closed / Cmd+Q
//   --frames N         present N frames then exit 0 (CI proof)
//   --capture f.ppm    after --frames, write a PPM of the
//                      scene (Vulkan offscreen readback of
//                      the same DL, or the oracle frame in
//                      fallback; labelled in the log -- a
//                      CAMetalLayer drawable is not reliably
//                      capturable via cacheDisplay)
//   --offscreen f.ppm  no window: one frame to an offscreen
//                      Vulkan image, read back, PPM
//   --text-test f.ppm  no window/GPU: CoreText measure +
//                      rasterise a Bengali/emoji cluster,
//                      PPM + ink/colour counts (CI proof
//                      that shaping works headless)
//   --width/--height   window size in points (logical scene
//                      stays 420x760, uniform fit scale)
//   --require-vulkan   fail (exit 3) instead of falling back
//                      when MoltenVK presentation is
//                      unavailable (CI uses this so the
//                      fallback cannot mask a broken driver)
//
// Loud fallback: when MoltenVK / VK_EXT_metal_surface / a
// present queue / the swapchain is unavailable, the named
// error is logged and the window switches to the engine's
// software-oracle frame blitted in drawRect, labelled
// mode=oracle-fallback -- window, input, clipboard and IME
// stay real, presentation is never claimed as swapchain and
// never a silent black window.

namespace fusion_mac {

struct Options {
    int win_w = kLogicalW, win_h = kLogicalH;
    long long max_frames = 0;
    const char *offscreen_path = nullptr;
    const char *capture_path = nullptr;
    const char *text_test_path = nullptr;
    bool require_vulkan = false;
};

// Instance for offscreen rendering: no surface extensions,
// but portability enumeration still applies (the loader
// hides MoltenVK's device without it).
inline bool init_offscreen_instance(Shell *s, std::string *error) {
    std::vector<std::string> available;
    if (!s->renderer.probe_instance_extensions(&available)) {
        *error = s->renderer.last_error;
        return false;
    }
    auto has = [&](const char *name) {
        for (const std::string &e : available)
            if (e == name) return true;
        return false;
    };
    std::vector<const char *> exts;
    VkInstanceCreateFlags flags = 0;
    if (has(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME)) {
        exts.push_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
        flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
    }
    if (has(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME))
        exts.push_back(
            VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME);
    if (!s->renderer.init_instance(exts, flags)) {
        *error = s->renderer.last_error;
        return false;
    }
    return true;
}

inline int run_offscreen(Shell *s, const char *ppm_path) {
    std::string error;
    if (!init_offscreen_instance(s, &error) ||
        !s->renderer.init_device(VK_NULL_HANDLE)) {
        log_str("OFFSCREEN-SKIP no Vulkan device: " +
                (error.empty() ? s->renderer.last_error : error));
        return 3;
    }
    log_str("device " + s->renderer.device_name);
    if (!upload_atlas(s) ||
        !s->renderer.create_offscreen(kLogicalW, kLogicalH,
                                      VK_FORMAT_R8G8B8A8_UNORM)) {
        log_str("offscreen setup failed: " + s->renderer.last_error);
        return 1;
    }
    std::vector<fusion_dl::Vertex> verts;
    std::vector<fusion_vk::Segment> segments;
    if (!build_frame(s, &verts, &segments, &error)) {
        log_str("frame build failed: " + error);
        return 1;
    }
    drain_hooks(s);
    fusion_vk::PushConstants push{(float)kLogicalW, (float)kLogicalH,
                                  1.0f, 0.0f, (float)kLogicalH, 0.0f};
    if (!s->renderer.render_offscreen(
            reinterpret_cast<const fusion_vk::Vertex *>(verts.data()),
            (uint32_t)verts.size(), segments, push,
            0.05f, 0.05f, 0.10f)) {
        log_str("offscreen render failed: " + s->renderer.last_error);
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
    printf("macos: OFFSCREEN-OK %s dl_cmds=%lld shaped_cmds=%lld "
           "on %s\n",
           ppm_path, s->dl_cmds, s->shaped_cmds,
           s->renderer.device_name.c_str());
    fflush(stdout);
    return 0;
}

// CoreText proof without a window or GPU: shape + rasterise
// a Bengali cluster and a colour emoji at 2x, composite the
// premultiplied bitmap over a dark background into a PPM,
// and count ink / saturated-colour pixels. Exit 1 when the
// cluster paints nothing or the emoji loses its colour.
inline int run_text_test(Shell *s, const char *ppm_path) {
    const std::string cluster = "বাংলা 😀 Ag";
    const int milli = 1000, weight = 400, family = 0;
    const double scale = 2.0;
    ClusterMetrics m;
    std::string error;
    if (!measure_cluster(&s->fonts, 0, "", cluster, milli, weight,
                         family, scale, &m, &error)) {
        log_str("TEXT-TEST-FAIL measure: " + error);
        return 1;
    }
    int pad_x = (int)(4.0 * scale) + 2;
    int pad_y = (int)(6.0 * scale) + 2;
    int w = (int)(m.adv_px + 0.999f) + pad_x * 2;
    int h = (int)(m.ascent_px + m.descent_px + 0.999f) + pad_y * 2;
    std::vector<unsigned char> rgba;
    if (!raster_cluster(&s->fonts, 0, "", cluster, milli, weight,
                        family, scale, w, h, pad_x, pad_y, m.ascent_px,
                        &rgba, &error)) {
        log_str("TEXT-TEST-FAIL raster: " + error);
        return 1;
    }
    long long ink = 0, coloured = 0;
    std::vector<unsigned char> out(rgba.size());
    for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
        unsigned char a = rgba[i + 3];
        if (a > 16) ink++;
        int r = rgba[i], g = rgba[i + 1], b = rgba[i + 2];
        int mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
        int mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
        if (a > 16 && mx - mn > 40) coloured++;
        // Composite premultiplied over #12121E.
        out[i] = (unsigned char)(r + 0x12 * (255 - a) / 255);
        out[i + 1] = (unsigned char)(g + 0x12 * (255 - a) / 255);
        out[i + 2] = (unsigned char)(b + 0x1E * (255 - a) / 255);
        out[i + 3] = 255;
    }
    if (!write_ppm(ppm_path, out, w, h)) {
        log_str(std::string("cannot write ") + ppm_path);
        return 1;
    }
    printf("macos: TEXT-TEST %s cluster_bytes=%zu adv=%.1f "
           "ascent=%.1f descent=%.1f bitmap=%dx%d ink=%lld "
           "coloured=%lld\n",
           ppm_path, cluster.size(), m.adv_px, m.ascent_px,
           m.descent_px, w, h, ink, coloured);
    fflush(stdout);
    if (ink == 0) {
        log_line("TEXT-TEST-FAIL shaped cluster painted nothing");
        return 1;
    }
    if (coloured == 0) {
        log_line("TEXT-TEST-FAIL colour emoji lost its colour "
                 "(no saturated pixels)");
        return 1;
    }
    log_line("TEXT-TEST-OK");
    return 0;
}

} // namespace fusion_mac

@interface FusionMacDelegate : NSObject <NSApplicationDelegate> {
  @public
    fusion_mac::Shell *_shell;
    fusion_mac::Options _options;
    NSWindow *_window;
    FusionMacView *_view;
    NSTimer *_timer;
    int _exitCode;
    BOOL _finished;
}
@end

@implementation FusionMacDelegate

- (void)installMenu {
    NSMenu *menubar = [[NSMenu alloc] init];
    NSMenuItem *appItem = [[NSMenuItem alloc] init];
    [menubar addItem:appItem];
    NSMenu *appMenu = [[NSMenu alloc] init];
    [appMenu addItemWithTitle:@"Quit Fusion UI"
                       action:@selector(terminate:)
                keyEquivalent:@"q"];
    appItem.submenu = appMenu;
    NSMenuItem *editItem = [[NSMenuItem alloc] init];
    editItem.title = @"Edit";
    [menubar addItem:editItem];
    NSMenu *editMenu = [[NSMenu alloc] initWithTitle:@"Edit"];
    [editMenu addItemWithTitle:@"Cut"
                        action:@selector(cut:)
                 keyEquivalent:@"x"];
    [editMenu addItemWithTitle:@"Copy"
                        action:@selector(copy:)
                 keyEquivalent:@"c"];
    [editMenu addItemWithTitle:@"Paste"
                        action:@selector(paste:)
                 keyEquivalent:@"v"];
    [editMenu addItemWithTitle:@"Select All"
                        action:@selector(selectAll:)
                 keyEquivalent:@"a"];
    editItem.submenu = editMenu;
    NSApp.mainMenu = menubar;
}

// Switch to the labelled oracle fallback (or fail hard when
// --require-vulkan). Returns NO when the app must exit.
- (BOOL)engageFallback:(const std::string &)reason {
    using namespace fusion_mac;
    if (_options.require_vulkan) {
        log_str("VULKAN-REQUIRED-FAIL " + reason);
        _exitCode = 3;
        return NO;
    }
    log_str("Vulkan presentation unavailable (" + reason +
            "); falling back to software-oracle blit "
            "(presentation is NOT swapchain in this mode; "
            "shaped text paints as oracle tofu)");
    renderer_teardown(_shell);
    _shell->fallback = true;
    _shell->fallback_reason = reason;
    [_view switchToFallbackDrawing];
    return YES;
}

- (BOOL)setupVulkan {
    using namespace fusion_mac;
    InstanceSetup setup;
    std::string error;
    if (!probe_instance(_shell, &setup, &error))
        return [self engageFallback:error];
    if (!_shell->renderer.init_instance(setup.extensions, setup.flags))
        return [self engageFallback:_shell->renderer.last_error];
    VkSurfaceKHR surface =
        _shell->renderer.create_metal_surface([_view metalLayer]);
    if (surface == VK_NULL_HANDLE)
        return [self engageFallback:_shell->renderer.last_error];
    if (!_shell->renderer.init_device(surface))
        return [self engageFallback:_shell->renderer.last_error];
    [_view syncGeometry];
    uint32_t dw = (uint32_t)(_shell->win_w_pt * _shell->backing + 0.5);
    uint32_t dh = (uint32_t)(_shell->win_h_pt * _shell->backing + 0.5);
    if (!upload_atlas(_shell) ||
        !_shell->renderer.create_swapchain(surface, dw, dh))
        return [self engageFallback:_shell->renderer.last_error];
    _view->_needsRecreate = NO;
    log_str("device " + _shell->renderer.device_name +
            " mode=swapchain drawable=" + std::to_string(dw) + "x" +
            std::to_string(dh) + " backing=" +
            std::to_string(_shell->backing));
    return YES;
}

- (void)applicationDidFinishLaunching:(NSNotification *)note {
    (void)note;
    using namespace fusion_mac;
    [self installMenu];
    // Probe before creating the view: no MoltenVK means a
    // plain fallback view from the start, no metal layer.
    InstanceSetup probe;
    std::string probe_error;
    BOOL metal = probe_instance(_shell, &probe, &probe_error);
    if (!metal && _options.require_vulkan) {
        log_str("VULKAN-REQUIRED-FAIL " + probe_error);
        _exitCode = 3;
        [self finish];
        return;
    }
    NSRect frame = NSMakeRect(0, 0, _options.win_w, _options.win_h);
    _view = [[FusionMacView alloc] initWithFrame:frame
                                           shell:_shell
                                   useMetalLayer:metal];
    NSWindowStyleMask style = NSWindowStyleMaskTitled |
                              NSWindowStyleMaskClosable |
                              NSWindowStyleMaskMiniaturizable |
                              NSWindowStyleMaskResizable;
    _window = [[NSWindow alloc] initWithContentRect:frame
                                          styleMask:style
                                            backing:NSBackingStoreBuffered
                                              defer:NO];
    _window.title = @"Fusion UI (macOS shell)";
    _window.contentView = _view;
    _window.minSize = NSMakeSize(210, 380);
    [_window center];
    [_window makeKeyAndOrderFront:nil];
    [_window makeFirstResponder:_view];
    [NSApp activateIgnoringOtherApps:YES];
    [_view syncGeometry];

    if (metal) {
        if (![self setupVulkan]) {
            [self finish];
            return;
        }
    } else {
        _shell->fallback = true;
        _shell->fallback_reason = probe_error;
        log_str("Vulkan presentation unavailable (" + probe_error +
                "); falling back to software-oracle blit "
                "(presentation is NOT swapchain in this mode; "
                "shaped text paints as oracle tofu)");
        [_view setNeedsDisplay:YES];
    }
    log_str(std::string("mode=") +
            (_shell->fallback ? "oracle-fallback" : "swapchain"));
    _timer = [NSTimer timerWithTimeInterval:0.008
                                     target:self
                                   selector:@selector(tick:)
                                   userInfo:nil
                                    repeats:YES];
    [[NSRunLoop mainRunLoop] addTimer:_timer
                              forMode:NSRunLoopCommonModes];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:
    (NSApplication *)app {
    (void)app;
    return YES;
}

- (void)finish {
    if (_finished) return;
    _finished = YES;
    [_timer invalidate];
    [NSApp stop:nil];
    // Wake the run loop so stop: takes effect immediately.
    NSEvent *wake = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                       location:NSZeroPoint
                                  modifierFlags:0
                                      timestamp:0
                                   windowNumber:0
                                        context:nil
                                        subtype:0
                                          data1:0
                                          data2:0];
    [NSApp postEvent:wake atStart:YES];
}

- (void)captureScene {
    using namespace fusion_mac;
    const char *path = _options.capture_path;
    if (!path) return;
    if (_shell->fallback) {
        std::vector<unsigned char> rgba;
        oracle_frame_rgba(_shell, &rgba);
        if (write_ppm(path, rgba, kLogicalW, kLogicalH))
            log_str(std::string("CAPTURE-OK ") + path +
                    " mode=oracle-fallback");
        else
            log_str(std::string("cannot write ") + path);
        return;
    }
    std::string error;
    if (!_shell->renderer.create_offscreen(kLogicalW, kLogicalH,
                                           VK_FORMAT_R8G8B8A8_UNORM)) {
        log_str("capture offscreen failed: " +
                _shell->renderer.last_error);
        return;
    }
    // Capture at logical scale 1 regardless of window size.
    double saved_w = _shell->win_w_pt, saved_h = _shell->win_h_pt;
    double saved_backing = _shell->backing;
    _shell->win_w_pt = kLogicalW;
    _shell->win_h_pt = kLogicalH;
    _shell->backing = 1.0;
    std::vector<fusion_dl::Vertex> verts;
    std::vector<fusion_vk::Segment> segments;
    bool ok = build_frame(_shell, &verts, &segments, &error);
    _shell->win_w_pt = saved_w;
    _shell->win_h_pt = saved_h;
    _shell->backing = saved_backing;
    if (!ok) {
        log_str("capture frame build failed: " + error);
        return;
    }
    fusion_vk::PushConstants push{(float)kLogicalW, (float)kLogicalH,
                                  1.0f, 0.0f, (float)kLogicalH, 0.0f};
    std::vector<unsigned char> rgba;
    if (!_shell->renderer.render_offscreen(
            reinterpret_cast<const fusion_vk::Vertex *>(verts.data()),
            (uint32_t)verts.size(), segments, push,
            0.05f, 0.05f, 0.10f) ||
        !_shell->renderer.readback_offscreen(&rgba)) {
        log_str("capture render failed: " +
                _shell->renderer.last_error);
        return;
    }
    if (write_ppm(path, rgba, kLogicalW, kLogicalH))
        log_str(std::string("CAPTURE-OK ") + path +
                " mode=swapchain-offscreen-readback on " +
                _shell->renderer.device_name);
    else
        log_str(std::string("cannot write ") + path);
}

- (void)tick:(NSTimer *)timer {
    (void)timer;
    using namespace fusion_mac;
    if (_finished) return;
    if (_options.max_frames > 0 &&
        _shell->presented >= _options.max_frames) {
        [self captureScene];
        printf("macos: WINDOW-OK presented=%lld dl_cmds=%lld "
               "shaped_cmds=%lld mode=%s on %s\n",
               _shell->presented, _shell->dl_cmds, _shell->shaped_cmds,
               _shell->fallback ? "oracle-fallback" : "swapchain",
               _shell->fallback ? "software-oracle"
                                : _shell->renderer.device_name.c_str());
        fflush(stdout);
        _exitCode = 0;
        [self finish];
        return;
    }
    drain_hooks(_shell);
    if (_shell->fallback) {
        [_view setNeedsDisplay:YES];
        return;
    }
    if (_view->_needsRecreate) {
        uint32_t dw =
            (uint32_t)(_shell->win_w_pt * _shell->backing + 0.5);
        uint32_t dh =
            (uint32_t)(_shell->win_h_pt * _shell->backing + 0.5);
        if (dw > 0 && dh > 0) {
            if (!_shell->renderer.recreate_swapchain(dw, dh)) {
                if (![self engageFallback:_shell->renderer
                                              .last_error])
                    [self finish];
                return;
            }
            log_str("swapchain recreated " + std::to_string(dw) + "x" +
                    std::to_string(dh) + " backing=" +
                    std::to_string(_shell->backing));
        }
        _view->_needsRecreate = NO;
    }
    std::vector<fusion_dl::Vertex> verts;
    std::vector<fusion_vk::Segment> segments;
    std::string error;
    if (!build_frame(_shell, &verts, &segments, &error)) {
        log_str("frame build failed: " + error);
        _exitCode = 1;
        [self finish];
        return;
    }
    drain_hooks(_shell);
    fusion_vk::PushConstants push{
        (float)_shell->renderer.swapchain_width(),
        (float)_shell->renderer.swapchain_height(),
        (float)_shell->device_scale(), (float)_shell->offset_y(),
        (float)kLogicalH, 0.0f};
    fusion_vk::PresentResult result = _shell->renderer.present_frame(
        reinterpret_cast<const fusion_vk::Vertex *>(verts.data()),
        (uint32_t)verts.size(), segments, push, 0.05f, 0.05f, 0.10f);
    if (result == fusion_vk::PresentResult::kRecreate) {
        _view->_needsRecreate = YES;
        return;
    }
    if (result == fusion_vk::PresentResult::kError) {
        if (![self engageFallback:_shell->renderer.last_error])
            [self finish];
        return;
    }
    _shell->presented++;
}

@end

int main(int argc, char **argv) {
    using namespace fusion_mac;
    Options options;
    if (const char *env = getenv("FUSION_REQUIRE_VULKAN"))
        if (*env && strcmp(env, "0") != 0) options.require_vulkan = true;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc)
            options.max_frames = atoll(argv[++i]);
        else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc)
            options.win_w = atoi(argv[++i]);
        else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc)
            options.win_h = atoi(argv[++i]);
        else if (strcmp(argv[i], "--offscreen") == 0 && i + 1 < argc)
            options.offscreen_path = argv[++i];
        else if (strcmp(argv[i], "--capture") == 0 && i + 1 < argc)
            options.capture_path = argv[++i];
        else if (strcmp(argv[i], "--text-test") == 0 && i + 1 < argc)
            options.text_test_path = argv[++i];
        else if (strcmp(argv[i], "--require-vulkan") == 0)
            options.require_vulkan = true;
        else {
            printf("usage: fusion-desktop [--width N] [--height N] "
                   "[--frames N] [--capture out.ppm] "
                   "[--offscreen out.ppm] [--text-test out.ppm] "
                   "[--require-vulkan]\n");
            return 2;
        }
    }
    if (options.win_w <= 0) options.win_w = kLogicalW;
    if (options.win_h <= 0) options.win_h = kLogicalH;

    @autoreleasepool {
        Shell shell;
        shell.renderer.log_fn = log_line;
        shell.win_w_pt = options.win_w;
        shell.win_h_pt = options.win_h;
        fusion_set_root(shell.engine, build_Widgets(shell.engine));
        int rc = 0;
        if (options.text_test_path) {
            rc = run_text_test(&shell, options.text_test_path);
        } else if (options.offscreen_path) {
            rc = run_offscreen(&shell, options.offscreen_path);
        } else {
            NSApplication *app = [NSApplication sharedApplication];
            [app setActivationPolicy:NSApplicationActivationPolicyRegular];
            FusionMacDelegate *delegate =
                [[FusionMacDelegate alloc] init];
            delegate->_shell = &shell;
            delegate->_options = options;
            app.delegate = delegate;
            [app run];
            rc = delegate->_exitCode;
            // Keep the delegate (and its window/view) alive
            // until the shell is torn down below.
            (void)delegate;
        }
        renderer_teardown(&shell);
        return rc;
    }
}
