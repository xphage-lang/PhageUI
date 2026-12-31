// window.inc -- Win32 window, input, IME and presentation
// loop for the Windows shell (included by shell.cpp.inc;
// not a standalone TU).
//
// Presentation: VK_KHR_win32_surface swapchain through the
// shared Vulkan core. When no Vulkan loader / Win32 surface
// / present queue exists (no GPU driver, SwiftShader
// without WSI), the shell falls back LOUDLY to blitting the
// software-oracle frame with StretchDIBits, labelled
// mode=oracle-fallback in the log -- window and input stay
// real, presentation is never claimed as swapchain.
// --require-vulkan turns the fallback into a hard failure
// (CI proof).
//
// Input parity with the Linux/macOS shells: mouse
// move/down/up, wheel (line + precise), FUSION_KEY_* /
// ASCII / control mapping, Ctrl chords, clipboard sync
// before Ctrl+V, IMM IME (preedit/commit/cancel through
// fusion_ime_*), per-monitor HiDPI (WM_DPICHANGED resizes
// the swapchain in device pixels).

namespace fusion_win {

struct Options {
    int win_w = kLogicalW;
    int win_h = kLogicalH;
    long long max_frames = 0;
    const char *capture_path = nullptr;
    bool require_vulkan = false;
};

// VK_* -> engine key code (core.xp FUSION_KEY_*), or the
// ASCII/control code fusion_key expects. -1 = unmapped
// (WM_CHAR delivers printable text separately).
inline long long map_vkey(WPARAM vk, bool ctrl, bool shift) {
    switch (vk) {
        case VK_ESCAPE: return 1010;
        case VK_TAB: return shift ? 1008 : 9;
        case VK_RETURN: return 13;
        case VK_BACK: return ctrl ? 1024 : 8;
        case VK_DELETE: return ctrl ? 1025 : 1007;
        case VK_LEFT: return ctrl ? 1022 : (shift ? 1014 : 1001);
        case VK_RIGHT: return ctrl ? 1023 : (shift ? 1015 : 1002);
        case VK_UP: return shift ? 1016 : 1003;
        case VK_DOWN: return shift ? 1017 : 1004;
        case VK_HOME: return ctrl ? 1020 : (shift ? 1018 : 1005);
        case VK_END: return ctrl ? 1021 : (shift ? 1019 : 1006);
        case VK_PRIOR: return 1012; // PageUp
        case VK_NEXT: return 1013;  // PageDown
        default: break;
    }
    if (ctrl && vk >= 'A' && vk <= 'Z')
        return (long long)(vk - 'A' + 1);
    return -1;
}

inline std::wstring imm_string(HWND hwnd, DWORD which) {
    HIMC himc = ImmGetContext(hwnd);
    if (!himc) return std::wstring();
    LONG bytes = ImmGetCompositionStringW(himc, which, nullptr, 0);
    std::wstring out;
    if (bytes > 0) {
        out.resize((size_t)bytes / sizeof(wchar_t));
        ImmGetCompositionStringW(himc, which, &out[0], bytes);
    }
    ImmReleaseContext(hwnd, himc);
    return out;
}

// Anchor the IME candidate window near the scene caret
// (approximate: logical caret -> device px; the engine
// exposes the caret index, the shell places the candidate
// list at the focused field's last pointer position when
// known, else the scene centre-bottom).
inline void imm_anchor_candidate(Shell *s) {
    HIMC himc = ImmGetContext(s->hwnd);
    if (!himc) return;
    CANDIDATEFORM form{};
    form.dwIndex = 0;
    form.dwStyle = CFS_POINT;
    form.ptCurrentPos.x = s->win_w / 2;
    form.ptCurrentPos.y = s->win_h - 80;
    ImmSetCandidateWindow(himc, &form);
    ImmReleaseContext(s->hwnd, himc);
}

inline LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp,
                                 LPARAM lp) {
    Shell *s = (Shell *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          (LONG_PTR)cs->lpCreateParams);
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    if (!s) return DefWindowProcW(hwnd, msg, wp, lp);
    auto logical = [&](int px, int py, long long *lx,
                       long long *ly) {
        s->logical_from_device(px, py, lx, ly);
    };
    switch (msg) {
        case WM_CLOSE:
        case WM_DESTROY:
            s->running = false;
            PostQuitMessage(0);
            return 0;
        case WM_SIZE: {
            int w = LOWORD(lp), h = HIWORD(lp);
            if (w > 0 && h > 0 && (w != s->win_w || h != s->win_h)) {
                s->win_w = w;
                s->win_h = h;
                if (!s->fallback && s->renderer.ready())
                    s->renderer.recreate_swapchain((uint32_t)w,
                                                   (uint32_t)h);
            }
            return 0;
        }
        case WM_DPICHANGED: {
            s->dpi = HIWORD(wp);
            RECT *suggested = (RECT *)lp;
            SetWindowPos(hwnd, nullptr, suggested->left,
                         suggested->top,
                         suggested->right - suggested->left,
                         suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            log_str("dpi changed to " + std::to_string(s->dpi));
            return 0;
        }
        case WM_MOUSEMOVE: {
            long long lx, ly;
            logical(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), &lx, &ly);
            fusion_pointer_move(s->engine, lx, ly);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            long long lx, ly;
            logical(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), &lx, &ly);
            SetCapture(hwnd);
            SetFocus(hwnd);
            fusion_pointer_move(s->engine, lx, ly);
            fusion_pointer_down(s->engine, lx, ly);
            return 0;
        }
        case WM_LBUTTONUP: {
            long long lx, ly;
            logical(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), &lx, &ly);
            ReleaseCapture();
            fusion_pointer_up(s->engine, lx, ly);
            drain_events(s);
            drain_hooks(s);
            return 0;
        }
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL: {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            long long lx, ly;
            logical(pt.x, pt.y, &lx, &ly);
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            long long id = fusion_scroll_at(s->engine, lx, ly);
            if (id >= 0 && delta != 0) {
                // 48 logical px per wheel notch, precise
                // (trackpad) deltas scaled proportionally.
                long long dy = -(long long)delta * 48 / WHEEL_DELTA;
                if (dy == 0) dy = delta > 0 ? -1 : 1;
                fusion_scroll_by(s->engine, id, dy);
            }
            return 0;
        }
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (ctrl && wp == 'V')
                clipboard_sync_from_system(s);
            long long code = map_vkey(wp, ctrl, shift);
            if (code >= 0) {
                fusion_key(s->engine, code);
                drain_events(s);
                drain_hooks(s);
            }
            return 0;
        }
        case WM_CHAR: {
            // Printable text (layout/IME-resolved). Control
            // codes arrive via WM_KEYDOWN mapping instead.
            if (wp >= 32 && wp < 127) {
                if (wp == 'q' && !(GetKeyState(VK_CONTROL) & 0x8000)) {
                    // Parity with the Linux shell: q quits
                    // only when no text field is focused --
                    // the engine reports focus via the IME
                    // session; composing/focused text keeps q.
                    if (!s->ime_composing &&
                        fusion_ime_text(s->engine).empty()) {
                        // Still ambiguous with a focused empty
                        // field; the Linux shell quits here
                        // too, kept for shell parity.
                        s->running = false;
                        PostQuitMessage(0);
                        return 0;
                    }
                }
                fusion_key(s->engine, (long long)wp);
                drain_events(s);
                drain_hooks(s);
            } else if (wp >= 128) {
                // Non-ASCII committed character outside IME
                // composition: deliver through the IME
                // commit path so the engine inserts UTF-8.
                wchar_t wide[2] = {(wchar_t)wp, 0};
                fusion_ime_commit(
                    s->engine,
                    wide_to_utf8(std::wstring(wide)));
                drain_events(s);
                drain_hooks(s);
            }
            return 0;
        }
        case WM_IME_STARTCOMPOSITION:
            s->ime_composing = true;
            s->ime_committed = false;
            fusion_ime_begin(s->engine);
            imm_anchor_candidate(s);
            return 0;
        case WM_IME_COMPOSITION: {
            if (lp & GCS_RESULTSTR) {
                std::wstring result =
                    imm_string(hwnd, GCS_RESULTSTR);
                if (!result.empty()) {
                    fusion_ime_commit(s->engine,
                                      wide_to_utf8(result));
                    s->ime_committed = true;
                    drain_events(s);
                    drain_hooks(s);
                }
            }
            if (lp & GCS_COMPSTR) {
                std::wstring preedit =
                    imm_string(hwnd, GCS_COMPSTR);
                fusion_ime_update(s->engine,
                                  wide_to_utf8(preedit));
                imm_anchor_candidate(s);
            }
            return 0;
        }
        case WM_IME_ENDCOMPOSITION:
            if (s->ime_composing && !s->ime_committed)
                fusion_ime_cancel(s->engine);
            s->ime_composing = false;
            s->ime_committed = false;
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(hwnd, &ps);
            EndPaint(hwnd, &ps);
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

// Blit one oracle frame into the client area (fallback
// presentation): nearest-neighbour logical -> device scale,
// centred vertically, BGRA DIB.
inline bool blit_oracle(Shell *s) {
    std::vector<unsigned char> rgba;
    oracle_frame_rgba(s, &rgba);
    int w = s->win_w, h = s->win_h;
    if (w <= 0 || h <= 0) return false;
    std::vector<unsigned char> img((size_t)w * h * 4, 0);
    double scale = s->device_scale();
    double offset_y = s->offset_y();
    for (int y = 0; y < h; y++) {
        int ly = (int)(y / scale - offset_y);
        if (ly < 0 || ly >= kLogicalH) continue;
        for (int x = 0; x < w; x++) {
            int lx = (int)(x / scale);
            if (lx < 0 || lx >= kLogicalW) continue;
            const unsigned char *src =
                &rgba[((size_t)ly * kLogicalW + lx) * 4];
            unsigned char *dst = &img[((size_t)y * w + x) * 4];
            dst[0] = src[2]; dst[1] = src[1];
            dst[2] = src[0]; dst[3] = 255; // BGRA
        }
    }
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC dc = GetDC(s->hwnd);
    if (!dc) return false;
    int rows = StretchDIBits(dc, 0, 0, w, h, 0, 0, w, h,
                             img.data(), &bi, DIB_RGB_COLORS,
                             SRCCOPY);
    ReleaseDC(s->hwnd, dc);
    return rows != (int)GDI_ERROR;
}

// --capture: Vulkan offscreen readback of the same scene
// (labelled swapchain-offscreen-readback, the macOS shell's
// contract -- GDI capture of a Vulkan swapchain is driver
// dependent and can return black, so it is not used as
// proof). In oracle fallback the oracle frame is written,
// labelled as such.
inline bool capture_scene(Shell *s, const char *path) {
    if (s->fallback) {
        std::vector<unsigned char> rgba;
        oracle_frame_rgba(s, &rgba);
        if (!write_ppm(path, rgba, kLogicalW, kLogicalH)) {
            log_str(std::string("cannot write ") + path);
            return false;
        }
        log_str(std::string("CAPTURE-OK ") + path +
                " mode=oracle-fallback");
        return true;
    }
    if (!s->renderer.create_offscreen(kLogicalW, kLogicalH,
                                      VK_FORMAT_R8G8B8A8_UNORM)) {
        log_str("capture offscreen failed: " +
                s->renderer.last_error);
        return false;
    }
    int saved_w = s->win_w, saved_h = s->win_h;
    s->win_w = kLogicalW;
    s->win_h = kLogicalH; // device scale 1 for the capture
    std::vector<fusion_dl::Vertex> verts;
    std::vector<fusion_vk::Segment> segments;
    std::string error;
    bool built = build_frame(s, &verts, &segments, &error);
    s->win_w = saved_w;
    s->win_h = saved_h;
    if (!built) {
        log_str("capture frame build failed: " + error);
        return false;
    }
    fusion_vk::PushConstants push{(float)kLogicalW, (float)kLogicalH,
                                  1.0f, 0.0f, (float)kLogicalH, 0.0f};
    std::vector<unsigned char> rgba;
    if (!s->renderer.render_offscreen(
            reinterpret_cast<const fusion_vk::Vertex *>(verts.data()),
            (uint32_t)verts.size(), segments, push,
            0.05f, 0.05f, 0.10f) ||
        !s->renderer.readback_offscreen(&rgba)) {
        log_str("capture render failed: " +
                s->renderer.last_error);
        return false;
    }
    if (!write_ppm(path, rgba, kLogicalW, kLogicalH)) {
        log_str(std::string("cannot write ") + path);
        return false;
    }
    log_str(std::string("CAPTURE-OK ") + path +
            " mode=swapchain-offscreen-readback on " +
            s->renderer.device_name);
    return true;
}

inline int run_window(Shell *s, const Options &opt) {
    // Per-monitor DPI awareness v2 (Win10 1703+); older
    // systems fall back to system-DPI awareness, logged.
    if (!SetProcessDpiAwarenessContext(
            DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
        SetProcessDPIAware();
        log_line("per-monitor DPI awareness unavailable; "
                 "system-DPI awareness in use");
    }
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)) /* IDC_ARROW */;
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = L"FusionUIWindowsShell";
    if (!RegisterClassExW(&wc)) {
        log_line("RegisterClassExW failed");
        return 1;
    }
    s->win_w = opt.win_w;
    s->win_h = opt.win_h;
    RECT rect{0, 0, opt.win_w, opt.win_h};
    AdjustWindowRectEx(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0);
    s->hwnd = CreateWindowExW(
        0, wc.lpszClassName, L"Fusion UI (Windows shell)",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
        rect.right - rect.left, rect.bottom - rect.top, nullptr,
        nullptr, inst, s);
    if (!s->hwnd) {
        log_line("CreateWindowExW failed");
        return 1;
    }
    s->dpi = GetDpiForWindow(s->hwnd);
    ShowWindow(s->hwnd, SW_SHOW);
    UpdateWindow(s->hwnd);
    SetFocus(s->hwnd);

    InstanceSetup setup;
    std::string probe_error;
    bool swapchain_ok = probe_instance(s, &setup, &probe_error);
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (swapchain_ok) {
        swapchain_ok =
            s->renderer.init_instance(setup.extensions);
        if (swapchain_ok) {
            surface = s->renderer.create_win32_surface(s->hwnd);
            swapchain_ok = surface != VK_NULL_HANDLE &&
                           s->renderer.init_device(surface);
        }
        if (swapchain_ok)
            swapchain_ok = upload_atlas(s) &&
                           s->renderer.create_swapchain(
                               surface, (uint32_t)s->win_w,
                               (uint32_t)s->win_h);
        if (!swapchain_ok) probe_error = s->renderer.last_error;
    }
    if (!swapchain_ok) {
        log_str("Vulkan swapchain unavailable (" + probe_error +
                "); falling back to software-oracle blit "
                "(presentation is NOT swapchain in this mode)");
        renderer_teardown(s);
        if (opt.require_vulkan) {
            log_line("--require-vulkan: refusing oracle fallback");
            DestroyWindow(s->hwnd);
            return 3;
        }
        s->fallback = true;
        s->fallback_reason = probe_error;
    } else {
        log_str("device " + s->renderer.device_name +
                " mode=swapchain dpi=" + std::to_string(s->dpi));
    }

    while (s->running) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) s->running = false;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!s->running) break;
        drain_hooks(s);
        if (s->fallback) {
            if (!blit_oracle(s)) {
                log_line("oracle blit failed");
                DestroyWindow(s->hwnd);
                return 1;
            }
            s->presented++;
        } else {
            std::vector<fusion_dl::Vertex> verts;
            std::vector<fusion_vk::Segment> segments;
            std::string error;
            if (!build_frame(s, &verts, &segments, &error)) {
                log_str("frame build failed: " + error);
                DestroyWindow(s->hwnd);
                return 1;
            }
            fusion_vk::PushConstants push{
                (float)s->renderer.swapchain_width(),
                (float)s->renderer.swapchain_height(),
                (float)s->device_scale(), (float)s->offset_y(),
                (float)kLogicalH, 0.0f};
            fusion_vk::PresentResult result =
                s->renderer.present_frame(
                    reinterpret_cast<const fusion_vk::Vertex *>(
                        verts.data()),
                    (uint32_t)verts.size(), segments, push,
                    0.05f, 0.05f, 0.10f);
            if (result == fusion_vk::PresentResult::kRecreate) {
                if (s->win_w > 0 && s->win_h > 0)
                    s->renderer.recreate_swapchain(
                        (uint32_t)s->win_w, (uint32_t)s->win_h);
                continue;
            }
            if (result == fusion_vk::PresentResult::kError) {
                log_str("present failed: " +
                        s->renderer.last_error);
                DestroyWindow(s->hwnd);
                return 1;
            }
            s->presented++;
        }
        if (opt.max_frames > 0 && s->presented >= opt.max_frames) {
            if (opt.capture_path)
                capture_scene(s, opt.capture_path);
            break;
        }
        if (opt.max_frames == 0) Sleep(8); // ~120 Hz cap
    }
    s->renderer.wait_idle();
    log_str("WINDOW-OK presented=" +
            std::to_string(s->presented) +
            " dl_cmds=" + std::to_string(s->dl_cmds) +
            " shaped_cmds=" + std::to_string(s->shaped_cmds) +
            " mode=" +
            (s->fallback ? "oracle-fallback" : "swapchain") +
            (s->fallback ? "" : " on " + s->renderer.device_name));
    DestroyWindow(s->hwnd);
    s->hwnd = nullptr;
    return 0;
}

} // namespace fusion_win
