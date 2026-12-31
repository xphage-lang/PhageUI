// shell_state.inc -- Windows shell state and frame building
// (included by shell.cpp.inc; not a standalone TU).
//
// The scene is XPhage (examples/widgets.xp + the canonical
// engine modules, generated TU with main renamed, this shell
// appended -- the same TU shape as the Android/Linux/macOS
// shells). No widget logic in C++: the shell owns the
// window, input forwarding, clipboard/IME bridges and
// presentation through the shared Vulkan core
// (backends/vulkan/fusion_vulkan.hpp, VK_KHR_win32_surface)
// and the portable DL vertex builder
// (backends/common/fusion_dl_vertex.hpp).
//
// Logical scene stays 420x760 (the widgets scene), uniformly
// scaled to fit the client area and centred vertically --
// the Linux shell's mapping, with HiDPI on top: the process
// is per-monitor-DPI-aware, the swapchain is sized in device
// pixels, the push-constant scale is device px per logical
// px, and shaped text rasterises at that same device scale
// so it stays crisp at 125%/150%/200% scaling.

namespace fusion_win {

const int kLogicalW = 420;
const int kLogicalH = 760;

inline void log_line(const char *msg) {
    printf("windows: %s\n", msg);
    fflush(stdout);
}
inline void log_str(const std::string &msg) {
    printf("windows: %s\n", msg.c_str());
    fflush(stdout);
}

struct Shell {
    Fusion engine = fusion_new(kLogicalW, kLogicalH);
    fusion_vk::Renderer renderer;
    fusion_vk::Texture atlas; // SDF glyph atlas (kind 2)
    TextAtlas text_atlas;     // packed shaped atlas (kind 6)
    TextEngine text_engine;   // DirectWrite/D2D/WIC factories
    FontRegistry fonts;
    std::map<int, std::string> font_names; // hook family names
    std::map<long long, fusion_vk::Texture> image_texes;
    std::map<long long, long long> image_hashes;

    HWND hwnd = nullptr;
    int win_w = kLogicalW, win_h = kLogicalH; // device px
    UINT dpi = 96;
    bool fallback = false; // software-oracle blit, labelled
    std::string fallback_reason;
    bool running = true;
    bool ime_composing = false;
    bool ime_committed = false;
    long long presented = 0;
    long long frame = 0;
    long long dl_cmds = 0;
    long long shaped_cmds = 0;
    bool shaped_error_logged = false;
    std::set<std::string> hook_kinds_logged;
    std::set<int> font_errors_logged;

    // Device px per logical px at the current client size.
    double device_scale() const {
        double sx = (double)win_w / kLogicalW;
        double sy = (double)win_h / kLogicalH;
        return sx < sy ? sx : sy;
    }
    // Logical y offset of the centred scene (push constant).
    double offset_y() const {
        return ((double)win_h / device_scale() - kLogicalH) / 2.0;
    }
    // Client-area device px (origin top-left) -> logical.
    void logical_from_device(int px, int py, long long *lx,
                             long long *ly) const {
        double scale = device_scale();
        *lx = (long long)(px / scale);
        *ly = (long long)(py / scale - offset_y());
    }
};

inline bool upload_atlas(Shell *s) {
    const int AW = 16 * 40, AH = 4 * 6 * 48;
    std::vector<unsigned char> tex((size_t)AW * AH, 0);
    for (int face = 0; face < 4; face++)
        for (int code = 32; code <= 126; code++) {
            int gi = code - 32;
            int ox = (gi % 16) * 40, oy = (face * 6 + gi / 16) * 48;
            for (int r = 0; r < 48; r++)
                for (int c = 0; c < 40; c++)
                    tex[((size_t)oy + r) * AW + ox + c] =
                        (unsigned char)(fusion_font_sdf(
                                            s->engine.font, face, code,
                                            c, r) *
                                        17);
        }
    if (!s->renderer.upload_texture(&s->atlas, AW, AH,
                                    VK_FORMAT_R8_UNORM, tex.data()))
        return false;
    return s->text_atlas.ensure_texture(&s->renderer);
}

// Kind-5 texture for one seed, uploaded from the engine
// arena on first use / content change (Android contract).
inline const fusion_vk::Texture *image_texture(Shell *s,
                                               long long seed) {
    Fusion &e = s->engine;
    long long w = 0, h = 0, off = 0;
    const _xp_vec<long long> *pixels = nullptr;
    if (seed == -2) {
        w = e.img_w; h = e.img_h; pixels = &e.img_pixels;
    } else if (seed >= 1000) {
        long long asset = seed - 1000;
        if (asset < (long long)e.asset_w.size() &&
            e.asset_w[(size_t)asset] > 0) {
            w = e.asset_w[(size_t)asset];
            h = e.asset_h[(size_t)asset];
            off = e.asset_off[(size_t)asset];
            pixels = &e.asset_pixels;
        }
    }
    if (!pixels || w <= 0 || h <= 0 ||
        (long long)pixels->size() < off + w * h)
        return nullptr;
    long long hash = w * 1315423911LL + h + seed;
    for (long long pi = 0; pi < w * h; pi += 97)
        hash = hash * 31 + (*pixels)[(size_t)(off + pi)];
    auto it = s->image_texes.find(seed);
    if (it != s->image_texes.end() && it->second.valid() &&
        s->image_hashes[seed] == hash)
        return &it->second;
    std::vector<unsigned char> rgba((size_t)w * (size_t)h * 4);
    for (long long pi = 0; pi < w * h; pi++) {
        long long packed = (*pixels)[(size_t)(off + pi)];
        rgba[(size_t)pi * 4 + 0] = (unsigned char)((packed >> 24) & 255);
        rgba[(size_t)pi * 4 + 1] = (unsigned char)((packed >> 16) & 255);
        rgba[(size_t)pi * 4 + 2] = (unsigned char)((packed >> 8) & 255);
        rgba[(size_t)pi * 4 + 3] = (unsigned char)(packed & 255);
    }
    fusion_vk::Texture tex;
    if (!s->renderer.upload_texture(&tex, (uint32_t)w, (uint32_t)h,
                                    VK_FORMAT_R8G8B8A8_UNORM,
                                    rgba.data()))
        return nullptr;
    if (it != s->image_texes.end()) {
        s->renderer.wait_idle();
        s->renderer.destroy_texture(&it->second);
        s->renderer.invalidate_descriptor_cache();
    }
    s->image_texes[seed] = tex;
    s->image_hashes[seed] = hash;
    return &s->image_texes[seed];
}

// Drain batched shaped-text measure requests (P0-3): measure
// each cluster with DirectWrite at logical scale and provide
// milli-px metrics back; the next frame lays out with
// measured geometry. Requests are copied first because
// provide() mutates the queue.
inline void drain_measure_requests(Shell *s) {
    Fusion &e = s->engine;
    if (e.tm_req_text.empty()) return;
    struct Req {
        std::string text;
        long long milli, weight, family, font;
    };
    std::vector<Req> reqs;
    for (size_t i = 0; i < e.tm_req_text.size(); i++)
        reqs.push_back({e.tm_req_text[i], e.tm_req_milli[i],
                        e.tm_req_weight[i], e.tm_req_family[i],
                        e.tm_req_font[i]});
    for (const Req &r : reqs) {
        std::string asset = r.font > 0
                                ? fusion_font_registered_asset(e, r.font)
                                : std::string();
        std::string name;
        auto nit = s->font_names.find((int)r.font);
        if (nit != s->font_names.end()) name = nit->second;
        ClusterMetrics m;
        std::string error;
        if (!measure_cluster(&s->text_engine, &s->fonts,
                             (int)r.font, asset, name, r.text,
                             (int)r.milli, (int)r.weight,
                             (int)r.family, 1.0, &m, &error)) {
            log_str("text metrics measure failed: " + error +
                    " (cluster keeps fallback geometry)");
            continue;
        }
        if (!error.empty() &&
            !s->font_errors_logged.count((int)r.font)) {
            s->font_errors_logged.insert((int)r.font);
            log_str("WARNING " + error +
                    "; system font fallback in use");
        }
        fusion_text_metrics_provide(
            e, r.text, r.milli, r.weight, r.family, r.font,
            (long long)(m.adv_px * 1000.0f + 0.5f),
            (long long)(m.ascent_px * 1000.0f + 0.5f),
            (long long)(m.descent_px * 1000.0f + 0.5f));
    }
}

// One engine frame -> vertices + descriptor segments.
// Kind-6 commands get their packed-atlas UV rect here
// (rasterising on first use); a rasterise failure is logged
// loudly once and that cluster paints nothing -- never
// silently wrong glyphs.
inline bool build_frame(Shell *s,
                        std::vector<fusion_dl::Vertex> *verts,
                        std::vector<fusion_vk::Segment> *segments,
                        std::string *error) {
    Fusion &e = s->engine;
    s->frame++;
    update_Widgets(e);
    fusion_render_dl(e, fusion_color(std::string("#12121E", 7)));
    drain_measure_requests(s);
    size_t n = e.dl_kind.size();
    s->dl_cmds = (long long)n;
    s->shaped_cmds = 0;
    double scale = s->device_scale();
    std::vector<fusion_dl::Command> commands;
    commands.reserve(n);
    for (size_t i = 0; i < n; i++) {
        fusion_dl::Command c;
        c.kind = e.dl_kind[i];
        c.x = e.dl_x[i]; c.y = e.dl_y[i];
        c.w = e.dl_w[i]; c.h = e.dl_h[i];
        c.radius = e.dl_radius[i];
        c.color = e.dl_color[i];
        c.color2 = e.dl_color2[i];
        c.alpha = e.dl_alpha[i];
        c.seed = e.dl_seed[i];
        c.clip_x = e.dl_clip_x[i]; c.clip_y = e.dl_clip_y[i];
        c.clip_w = e.dl_clip_w[i]; c.clip_h = e.dl_clip_h[i];
        c.ma = e.dl_ma[i]; c.mb = e.dl_mb[i];
        c.mc = e.dl_mc[i]; c.md = e.dl_md[i];
        c.mtx = e.dl_mtx[i]; c.mty = e.dl_mty[i];
        if (c.kind == fusion_dl::kKindText) {
            s->shaped_cmds++;
            if (i < e.dl_text.size() && !e.dl_text[i].empty()) {
                int milli, weight, family, font_id;
                text_style(c.seed, &milli, &weight, &family,
                           &font_id);
                std::string asset =
                    font_id > 0
                        ? fusion_font_registered_asset(e, font_id)
                        : std::string();
                std::string name;
                auto nit = s->font_names.find(font_id);
                if (nit != s->font_names.end()) name = nit->second;
                std::string entry_error;
                const TextAtlas::Entry *entry = s->text_atlas.entry(
                    &s->renderer, &s->text_engine, &s->fonts,
                    font_id, asset, name, e.dl_text[i], c.seed,
                    scale, s->frame, &entry_error);
                if (entry) {
                    // Quad = advance box (w x line_h logical);
                    // pen at pad_x, baseline at
                    // pad_y+ascent, engine baseline 13/16 em
                    // below the line top (Android mapping).
                    float bx0 = (float)entry->pad_x;
                    float bx1 = entry->pad_x +
                                (float)c.w * (float)scale;
                    float baseline = entry->pad_y +
                                     entry->ascent_px;
                    float by0 = baseline -
                                13.0f * (milli / 1000.0f) *
                                    (float)scale;
                    float by1 = by0 + (float)c.h * (float)scale;
                    c.u0 = (entry->x + bx0) / TextAtlas::kW;
                    c.u1 = (entry->x + bx1) / TextAtlas::kW;
                    c.v0 = (entry->y + by0) / TextAtlas::kH;
                    c.v1 = (entry->y + by1) / TextAtlas::kH;
                } else if (!s->shaped_error_logged) {
                    s->shaped_error_logged = true;
                    log_str("WARNING shaped-text (kind 6) cluster "
                            "not rasterised: " +
                            entry_error +
                            "; it paints nothing. ASCII SDF "
                            "text is unaffected.");
                }
                if (!entry_error.empty() && entry &&
                    !s->font_errors_logged.count(font_id)) {
                    s->font_errors_logged.insert(font_id);
                    log_str("WARNING " + entry_error +
                            "; system font fallback in use");
                }
            }
        }
        commands.push_back(c);
    }
    std::vector<long long> image_seeds;
    if (!fusion_dl::build_vertices((int)FUSION_DL_VERSION, commands,
                                   verts, &image_seeds, error))
        return false;
    segments->clear();
    for (const fusion_dl::Segment &seg :
         fusion_dl::image_segments(image_seeds)) {
        const fusion_vk::Texture *image = &s->renderer.dummy();
        if (seg.image_seed != fusion_dl::kNoImageSeed) {
            const fusion_vk::Texture *tex =
                image_texture(s, seg.image_seed);
            if (tex) image = tex;
        }
        VkDescriptorSet set = s->renderer.descriptor_set(
            s->atlas, *image, s->text_atlas.texture);
        if (set == VK_NULL_HANDLE) {
            *error = s->renderer.last_error;
            return false;
        }
        segments->push_back(fusion_vk::Segment{
            (uint32_t)(seg.first_cmd * 6),
            (uint32_t)((seg.end_cmd - seg.first_cmd) * 6), set});
    }
    return true;
}

inline void drain_events(Shell *s) {
    long long ev = fusion_poll_event(s->engine);
    while (ev != -1) {
        absorb_event(s->engine, ev);
        ev = fusion_poll_event(s->engine);
    }
}

// ---- clipboard (CF_UNICODETEXT <-> fusion_clipboard_*) ---
// Engine copy/cut queues a "clipboard:<text>" hook; the
// shell writes the Win32 clipboard exactly once per hook.
// Paste syncs the clipboard into the engine
// (fusion_clipboard_sync, no echo hook) before the Ctrl+V
// code reaches fusion_key -- the Android bridge contract.
inline void clipboard_write(Shell *s, const std::string &text) {
    std::wstring wide = utf8_to_wide(text);
    if (!OpenClipboard(s->hwnd)) {
        log_line("WARNING OpenClipboard failed; system "
                 "clipboard not updated");
        return;
    }
    EmptyClipboard();
    size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        void *dst = GlobalLock(mem);
        if (dst) {
            memcpy(dst, wide.c_str(), bytes);
            GlobalUnlock(mem);
            if (!SetClipboardData(CF_UNICODETEXT, mem))
                GlobalFree(mem);
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
}

inline bool clipboard_read(Shell *s, std::string *out) {
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) return false;
    if (!OpenClipboard(s->hwnd)) return false;
    bool ok = false;
    HANDLE data = GetClipboardData(CF_UNICODETEXT);
    if (data) {
        const wchar_t *wide =
            (const wchar_t *)GlobalLock(data);
        if (wide) {
            *out = wide_to_utf8(std::wstring(wide));
            GlobalUnlock(data);
            ok = true;
        }
    }
    CloseClipboard();
    return ok;
}

inline void clipboard_sync_from_system(Shell *s) {
    std::string text;
    if (clipboard_read(s, &text))
        fusion_clipboard_sync(s->engine, text);
}

// Drain engine platform hooks (clipboard / clipboard-paste /
// font registration). Unhandled hook kinds (haptic, share,
// notify, store) are logged once each -- never silent.
inline void drain_hooks(Shell *s) {
    for (int i = 0; i < 64; i++) {
        std::string hook = fusion_poll_hook(s->engine);
        if (hook.empty()) return;
        if (hook == "clipboard-paste") {
            clipboard_sync_from_system(s);
            fusion_key(s->engine, 22); // Ctrl+V
            drain_events(s);
        } else if (hook.rfind("clipboard:", 0) == 0) {
            clipboard_write(s, hook.substr(10));
        } else if (hook.rfind("font:", 0) == 0) {
            // font:<id>|<name>|<asset>: load now so a bad
            // asset is named at registration, not at paint.
            std::string rest = hook.substr(5);
            size_t p1 = rest.find('|');
            size_t p2 = p1 == std::string::npos
                            ? std::string::npos
                            : rest.find('|', p1 + 1);
            if (p1 != std::string::npos && p2 != std::string::npos) {
                int font_id = atoi(rest.substr(0, p1).c_str());
                std::string name = rest.substr(p1 + 1, p2 - p1 - 1);
                std::string asset = rest.substr(p2 + 1);
                if (font_id > 0) {
                    s->font_names[font_id] = name;
                    std::string error;
                    if (s->fonts.family_for(font_id, name, asset,
                                            &error)
                            .empty())
                        log_str("WARNING registered font " +
                                std::to_string(font_id) +
                                " not loaded: " + error +
                                "; system font fallback in use");
                }
            } else {
                log_str("WARNING malformed font hook: " + hook);
            }
        } else {
            std::string kind = hook.substr(0, hook.find(':'));
            if (!s->hook_kinds_logged.count(kind)) {
                s->hook_kinds_logged.insert(kind);
                log_str("hook '" + kind +
                        "' not wired on Windows yet (logged "
                        "once): " + hook);
            }
        }
    }
}

// ---- Vulkan instance setup (Win32 surface) ---------------
// Probe, then enable exactly what exists: VK_KHR_surface +
// VK_KHR_win32_surface are required for presentation. A
// loader without the Win32 surface (or no loader at all --
// a machine with no Vulkan GPU driver) is a named error and
// the shell falls back loudly, never a silent black window.
struct InstanceSetup {
    std::vector<const char *> extensions;
    bool win32_surface = false;
};

inline bool probe_instance(Shell *s, InstanceSetup *out,
                           std::string *error) {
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
    if (!has(VK_KHR_SURFACE_EXTENSION_NAME) ||
        !has(VK_KHR_WIN32_SURFACE_EXTENSION_NAME)) {
        *error = std::string("Vulkan library exposes no ") +
                 VK_KHR_WIN32_SURFACE_EXTENSION_NAME +
                 " (no Vulkan-capable GPU driver, or the "
                 "loader is SwiftShader without WSI; install "
                 "a GPU driver / LunarG SDK, or set "
                 "FUSION_VULKAN_LIB)";
        return false;
    }
    out->extensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
    out->extensions.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
    out->win32_surface = true;
    return true;
}

// Tear the Vulkan side down (fallback switch / shutdown):
// textures die before the device, atlas entries reset.
inline void renderer_teardown(Shell *s) {
    s->renderer.wait_idle();
    s->renderer.destroy_texture(&s->atlas);
    s->renderer.destroy_texture(&s->text_atlas.texture);
    for (auto &kv : s->image_texes)
        s->renderer.destroy_texture(&kv.second);
    s->image_texes.clear();
    s->image_hashes.clear();
    s->text_atlas.reset();
    s->renderer.shutdown();
}

// Software-oracle frame for the labelled fallback: the
// engine's own rasteriser (golden oracle) into fb, converted
// to RGBA bytes. Shaped text paints as the oracle's tofu
// boxes in this mode -- stated in the log, never claimed as
// DirectWrite shaping.
inline void oracle_frame_rgba(Shell *s,
                              std::vector<unsigned char> *rgba) {
    Fusion &e = s->engine;
    update_Widgets(e);
    fusion_render(e, fusion_color(std::string("#12121E", 7)));
    drain_measure_requests(s);
    rgba->assign((size_t)kLogicalW * kLogicalH * 4, 255);
    size_t count = e.fb.size();
    size_t want = (size_t)kLogicalW * kLogicalH;
    if (count > want) count = want;
    for (size_t i = 0; i < count; i++) {
        long long packed = e.fb[i];
        (*rgba)[i * 4 + 0] = (unsigned char)((packed >> 24) & 255);
        (*rgba)[i * 4 + 1] = (unsigned char)((packed >> 16) & 255);
        (*rgba)[i * 4 + 2] = (unsigned char)((packed >> 8) & 255);
        (*rgba)[i * 4 + 3] = 255;
    }
}

inline bool write_ppm(const char *path,
                      const std::vector<unsigned char> &rgba, int w,
                      int h) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (size_t i = 0; i + 3 < rgba.size(); i += 4)
        fwrite(&rgba[i], 1, 3, f);
    fclose(f);
    return true;
}

} // namespace fusion_win
