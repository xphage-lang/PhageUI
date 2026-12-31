// shell_core.hpp -- shared desktop shell core (Linux X11 and
// Wayland runners include this after the generated engine TU).
//
// Owns everything platform-neutral: the engine instance, the
// shared Vulkan renderer, SDF glyph atlas + packed shaped-text
// atlas upload, kind-5 image textures, one frame of DL ->
// vertices/segments (kind 6 shaped via text_shaper.hpp with
// metrics feedback into the engine), hook draining, the
// headless offscreen runner and the --dump-state test hook.
// Window/input/presentation live in shell.cpp.inc (X11) and
// wayland_shell.cpp.inc; no widget logic in C++ anywhere --
// the scene is examples/widgets.xp (or a test scene with the
// same build_Widgets/absorb_event/update_Widgets contract).
#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "backends/vulkan/fusion_vulkan.hpp"
#include "backends/common/fusion_dl_vertex.hpp"
#include "backends/desktop/linux/text_shaper.hpp"

static_assert(sizeof(fusion_dl::Vertex) == sizeof(fusion_vk::Vertex),
              "DL vertex layouts must match");
static_assert(offsetof(fusion_dl::Vertex, u0) ==
                  offsetof(fusion_vk::Vertex, u0),
              "DL vertex layouts must match");

namespace fusion_shell {

const int kLogicalW = 420;
const int kLogicalH = 760;

inline void log_line(const char *msg) { printf("desktop: %s\n", msg); }

inline long long now_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

struct Shell {
    Fusion engine = fusion_new(kLogicalW, kLogicalH);
    fusion_vk::Renderer renderer;
    fusion_vk::Texture atlas;      // SDF glyph atlas (R8)
    fusion_vk::Texture text_atlas; // packed shaped RGBA atlas
    std::map<long long, fusion_vk::Texture> image_texes;
    std::map<long long, long long> image_hashes;
    fusion_text::Shaper shaper;
    fusion_text::Atlas text_entries;
    bool shaper_ready = false;
    bool shaped_warned = false;
    // Device px per logical px for shaped-text rasterisation
    // (window scale / HiDPI scale); entry keys include it.
    double raster_scale = 1.0;
    double display_scale = 1.0; // reported HiDPI scale
    long long frame_no = 0;
    long long shaped_cmds = 0;
    long long dl_cmds = 0;
    long long metrics_provided = 0;
    long long keys_received = 0;
    long long pointer_events = 0;
    long long last_clipboard_seq = 0;
    std::string mode = "offscreen";
    // DL signature of the last built frame; runners skip
    // presenting unchanged frames in interactive mode (the
    // engine already skips repainting; re-rendering the same
    // DL through SwiftShader/blit every 8ms is pure burn,
    // and a huge text field makes it starve input).
    unsigned long long dl_sig = 0;
    bool dl_changed = true;
    bool shutdown_done = false;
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
    // Packed shaped-text atlas, transparent; entries upload by
    // region as clusters rasterise. Pixel (0,0) is never
    // allocated (text_shaper Atlas), the safe failed-cluster UV.
    std::vector<unsigned char> clear(
        (size_t)fusion_text::Atlas::kW * fusion_text::Atlas::kH * 4,
        0);
    if (!s->renderer.upload_texture(&s->text_atlas,
                                    fusion_text::Atlas::kW,
                                    fusion_text::Atlas::kH,
                                    VK_FORMAT_R8G8B8A8_UNORM,
                                    clear.data()))
        return false;
    s->text_entries.clear();
    if (!s->shaper_ready) {
        std::string error;
        s->shaper_ready = s->shaper.init(&error);
        if (!s->shaper_ready)
            printf("desktop: WARNING shaped text unavailable (%s); "
                   "kind-6 clusters paint nothing\n",
                   error.c_str());
    }
    return true;
}

// Kind-5 texture for one seed, uploaded from the engine arena
// on first use / content change (same contract as Android).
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

// Batched text-run measure (docs/dl-spec.md): drain the engine
// request queue, measure with HarfBuzz, provide logical
// milli-px advances back. Returns how many landed.
inline long long drain_measure_requests(Shell *s) {
    Fusion &e = s->engine;
    if (!s->shaper_ready || e.tm_req_text.empty()) return 0;
    struct Req {
        std::string text;
        long long milli, weight, family, font;
    };
    std::vector<Req> reqs;
    for (size_t i = 0; i < e.tm_req_text.size(); i++)
        reqs.push_back(Req{e.tm_req_text[i], e.tm_req_milli[i],
                           e.tm_req_weight[i], e.tm_req_family[i],
                           e.tm_req_font[i]});
    long long provided = 0;
    for (const Req &r : reqs) {
        fusion_text::Style style;
        style.milli = (int)r.milli;
        style.weight = (int)r.weight;
        style.family = (int)r.family;
        style.font_id = (int)r.font;
        fusion_text::Metrics m;
        if (!s->shaper.measure(r.text, style, &m)) {
            printf("desktop: WARNING shaped cluster measure "
                   "failed (no font?); fallback geometry stands\n");
            continue;
        }
        fusion_text_metrics_provide(
            e, r.text, r.milli, r.weight, r.family, r.font,
            (long long)(m.adv_px * 1000.0 + 0.5),
            (long long)(m.ascent_px * 1000.0 + 0.5),
            (long long)(m.descent_px * 1000.0 + 0.5));
        provided++;
    }
    s->metrics_provided += provided;
    return provided;
}

// Atlas entry for one kind-6 command, rasterising + uploading
// on first use at the current raster scale. Nullptr = paints
// nothing (loud once), never wrong glyphs.
inline const fusion_text::Atlas::Entry *text_entry(
    Shell *s, const std::string &cluster, long long seed) {
    if (!s->shaper_ready || !s->text_atlas.valid()) return nullptr;
    std::string key = cluster + "|" + std::to_string(seed) + "|" +
                      std::to_string((int)(s->raster_scale * 100));
    const fusion_text::Atlas::Entry *found =
        s->text_entries.find(key, s->frame_no);
    if (found) return found;
    fusion_text::Style style = fusion_text::style_from_seed(seed);
    fusion_text::Raster raster;
    if (!s->shaper.rasterise(cluster, style, s->raster_scale,
                             &raster)) {
        if (!s->shaped_warned) {
            s->shaped_warned = true;
            printf("desktop: WARNING shaped cluster rasterise "
                   "failed (font discovery?); it paints nothing. "
                   "ASCII SDF text is unaffected.\n");
        }
        return nullptr;
    }
    fusion_text::Atlas::Entry entry;
    bool reused = false;
    if (!s->text_entries.insert(key, raster, s->frame_no, &entry,
                                &reused)) {
        printf("desktop: WARNING shaped bitmap %dx%d exceeds the "
               "packed atlas; cluster paints nothing\n",
               raster.w, raster.h);
        return nullptr;
    }
    // Overwriting an evicted region a submitted frame may still
    // sample needs the GPU idle first.
    if (reused) s->renderer.wait_idle();
    if (!s->renderer.upload_texture_region(
            s->text_atlas, (uint32_t)entry.x, (uint32_t)entry.y,
            (uint32_t)entry.w, (uint32_t)entry.h, raster.rgba.data())) {
        printf("desktop: WARNING shaped atlas upload failed: %s\n",
               s->renderer.last_error.c_str());
        return nullptr;
    }
    printf("desktop: shaped entry seed=%lld rect=%d,%d %dx%d "
           "pad=%d adv=%.1f asc=%.1f font=%s\n",
           seed, entry.x, entry.y, entry.w, entry.h, entry.pad,
           entry.adv_px, entry.ascent_px,
           s->shaper.last_fonts.c_str());
    return s->text_entries.find(key, s->frame_no);
}

// One engine frame -> vertices + descriptor segments.
// Returns false with a named error (DL version/kind, Vulkan).
inline bool build_frame(Shell *s,
                        std::vector<fusion_dl::Vertex> *verts,
                        std::vector<fusion_vk::Segment> *segments,
                        std::string *error) {
    Fusion &e = s->engine;
    s->frame_no++;
    update_Widgets(e);
    fusion_render_dl(e, fusion_color(std::string("#12121E", 7)));
    // Metrics feedback: measured geometry this frame, not next
    // (provide bumps tm_version, so the re-render re-lays-out
    // with shell-measured advances agreeing with the glyphs).
    if (drain_measure_requests(s) > 0)
        fusion_render_dl(e, fusion_color(std::string("#12121E", 7)));
    size_t n = e.dl_kind.size();
    s->dl_cmds = (long long)n;
    {
        unsigned long long sig = 1469598103934665603ULL;
        auto mix = [&sig](unsigned long long v) {
            sig ^= v;
            sig *= 1099511628211ULL;
        };
        mix(n);
        for (size_t i = 0; i < n; i++) {
            mix((unsigned long long)e.dl_kind[i]);
            mix((unsigned long long)e.dl_x[i]);
            mix((unsigned long long)e.dl_y[i]);
            mix((unsigned long long)e.dl_w[i]);
            mix((unsigned long long)e.dl_h[i]);
            mix((unsigned long long)e.dl_color[i]);
            mix((unsigned long long)e.dl_seed[i]);
            if (i < e.dl_text.size())
                for (char ch : e.dl_text[i])
                    mix((unsigned char)ch);
        }
        s->dl_changed = sig != s->dl_sig;
        s->dl_sig = sig;
    }
    std::vector<fusion_dl::Command> commands;
    commands.reserve(n);
    s->shaped_cmds = 0;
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
            // Safe transparent UV until an entry lands.
            c.u0 = c.u1 = 0.5f / fusion_text::Atlas::kW;
            c.v0 = c.v1 = 0.5f / fusion_text::Atlas::kH;
            std::string cluster =
                i < e.dl_text.size() ? e.dl_text[i] : "";
            const fusion_text::Atlas::Entry *entry =
                cluster.empty() ? nullptr
                                : text_entry(s, cluster, c.seed);
            if (entry) {
                // Quad = advance box (w x line_h logical); map
                // into the bitmap: pen at pad, baseline at
                // pad+ascent, engine baseline 13/16 em below
                // the line top (Android shell contract).
                fusion_text::Style style =
                    fusion_text::style_from_seed(c.seed);
                double scale = s->raster_scale;
                double bx0 = entry->pad;
                double bx1 = entry->pad + c.w * scale;
                double baseline = entry->pad + entry->ascent_px;
                double by0 = baseline -
                             13.0 * (style.milli / 1000.0) * scale;
                double by1 = by0 + c.h * scale;
                c.u0 = (float)((entry->x + bx0) /
                               fusion_text::Atlas::kW);
                c.u1 = (float)((entry->x + bx1) /
                               fusion_text::Atlas::kW);
                c.v0 = (float)((entry->y + by0) /
                               fusion_text::Atlas::kH);
                c.v1 = (float)((entry->y + by1) /
                               fusion_text::Atlas::kH);
            }
        }
        commands.push_back(c);
    }
    std::vector<long long> image_seeds;
    if (!fusion_dl::build_vertices((int)FUSION_DL_VERSION, commands,
                                   verts, &image_seeds, error))
        return false;
    segments->clear();
    const fusion_vk::Texture &text_tex =
        s->text_atlas.valid() ? s->text_atlas : s->renderer.dummy();
    for (const fusion_dl::Segment &seg :
         fusion_dl::image_segments(image_seeds)) {
        const fusion_vk::Texture *image = &s->renderer.dummy();
        if (seg.image_seed != fusion_dl::kNoImageSeed) {
            const fusion_vk::Texture *tex =
                image_texture(s, seg.image_seed);
            if (tex) image = tex;
        }
        VkDescriptorSet set =
            s->renderer.descriptor_set(s->atlas, *image, text_tex);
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

// Engine hooks: font registration is handled here; clipboard
// hooks go to the platform handler (own/paste differ per
// display server). "clipboard:<text>" is informational -- the
// seq poll is authoritative for ownership.
inline void drain_hooks(
    Shell *s,
    const std::function<void(const std::string &)> &platform) {
    std::string hook = fusion_poll_hook(s->engine);
    while (!hook.empty()) {
        if (hook.rfind("font:", 0) == 0) {
            // font:<id>|<name>|<asset path>
            size_t bar1 = hook.find('|');
            size_t bar2 = bar1 == std::string::npos
                              ? bar1
                              : hook.find('|', bar1 + 1);
            if (bar2 != std::string::npos) {
                int font_id = atoi(hook.c_str() + 5);
                std::string asset = hook.substr(bar2 + 1);
                s->shaper.register_asset_font(font_id, asset);
                printf("desktop: registered asset font %d -> %s\n",
                       font_id, asset.c_str());
            }
        } else if (platform) {
            platform(hook);
        }
        hook = fusion_poll_hook(s->engine);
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

// Render one frame offscreen at logical size, read back RGBA.
// Caller owns instance/device/offscreen setup.
inline bool render_offscreen_rgba(Shell *s,
                                  std::vector<unsigned char> *rgba,
                                  std::string *error) {
    std::vector<fusion_dl::Vertex> verts;
    std::vector<fusion_vk::Segment> segments;
    if (!build_frame(s, &verts, &segments, error)) return false;
    fusion_vk::PushConstants push{(float)kLogicalW, (float)kLogicalH,
                                  1.0f, 0.0f, (float)kLogicalH, 0.0f};
    if (!s->renderer.render_offscreen(
            reinterpret_cast<const fusion_vk::Vertex *>(verts.data()),
            (uint32_t)verts.size(), segments, push, 0.05f, 0.05f,
            0.10f)) {
        *error = s->renderer.last_error;
        return false;
    }
    if (!s->renderer.readback_offscreen(rgba)) {
        *error = s->renderer.last_error;
        return false;
    }
    return true;
}

inline int run_offscreen(Shell *s, const char *ppm_path) {
    if (!s->renderer.init_instance({}) ||
        !s->renderer.init_device(VK_NULL_HANDLE)) {
        printf("desktop: OFFSCREEN-SKIP no Vulkan device: %s\n",
               s->renderer.last_error.c_str());
        return 3;
    }
    printf("desktop: device %s\n", s->renderer.device_name.c_str());
    if (!upload_atlas(s) ||
        !s->renderer.create_offscreen(kLogicalW, kLogicalH,
                                      VK_FORMAT_R8G8B8A8_UNORM)) {
        printf("desktop: offscreen setup failed: %s\n",
               s->renderer.last_error.c_str());
        return 1;
    }
    // Two frames: the first enqueues/provides metrics, the
    // second paints with measured geometry settled (the same
    // steady state a window reaches).
    std::vector<unsigned char> rgba;
    std::string error;
    for (int frame = 0; frame < 2; frame++) {
        if (!render_offscreen_rgba(s, &rgba, &error)) {
            printf("desktop: offscreen render failed: %s\n",
                   error.c_str());
            return 1;
        }
    }
    if (!write_ppm(ppm_path, rgba, kLogicalW, kLogicalH)) {
        printf("desktop: cannot write %s\n", ppm_path);
        return 1;
    }
    printf("desktop: OFFSCREEN-OK %s dl_cmds=%lld shaped_cmds=%lld "
           "metrics_provided=%lld atlas_entries=%zu on %s\n",
           ppm_path, s->dl_cmds, s->shaped_cmds,
           s->metrics_provided, s->text_entries.size(),
           s->renderer.device_name.c_str());
    return 0;
}

// --dump-state: auditable shell/engine state for tests and
// bug reports (key=value lines; text values raw UTF-8).
inline void dump_state(Shell *s, const char *path) {
    if (!path) return;
    FILE *f = fopen(path, "w");
    if (!f) {
        printf("desktop: cannot write dump-state %s\n", path);
        return;
    }
    fprintf(f, "mode=%s\n", s->mode.c_str());
    fprintf(f, "display_scale=%.3f\n", s->display_scale);
    fprintf(f, "raster_scale=%.3f\n", s->raster_scale);
    fprintf(f, "dl_cmds=%lld\n", s->dl_cmds);
    fprintf(f, "shaped_cmds=%lld\n", s->shaped_cmds);
    fprintf(f, "atlas_entries=%zu\n", s->text_entries.size());
    fprintf(f, "metrics_provided=%lld\n", s->metrics_provided);
    fprintf(f, "metrics_cache=%lld\n",
            (long long)fusion_text_metrics_count(s->engine));
    fprintf(f, "metrics_pending=%lld\n",
            (long long)fusion_text_metrics_pending(s->engine));
    fprintf(f, "clipboard_seq=%lld\n",
            (long long)fusion_clipboard_seq(s->engine));
    std::string clip = fusion_clipboard_get(s->engine);
    fprintf(f, "clipboard_bytes=%zu\n", clip.size());
    fprintf(f, "clipboard_text=%.200s\n", clip.c_str());
    std::string ime = fusion_ime_text(s->engine);
    fprintf(f, "ime_bytes=%zu\n", ime.size());
    fprintf(f, "ime_text=%.200s\n", ime.c_str());
    fprintf(f, "ime_caret=%lld\n",
            (long long)fusion_ime_caret(s->engine));
    fprintf(f, "keys_received=%lld\n", s->keys_received);
    fprintf(f, "pointer_events=%lld\n", s->pointer_events);
    fclose(f);
    printf("desktop: DUMP-STATE %s\n", path);
}

inline void shutdown_shell(Shell *s) {
    if (s->shutdown_done) return;
    s->shutdown_done = true;
    s->renderer.wait_idle();
    s->renderer.destroy_texture(&s->atlas);
    s->renderer.destroy_texture(&s->text_atlas);
    for (auto &kv : s->image_texes)
        s->renderer.destroy_texture(&kv.second);
    s->renderer.shutdown();
}

// Shared CLI for both runners.
struct Options {
    int win_w = 0, win_h = 0; // 0 = logical * display scale
    long long max_frames = 0;
    const char *offscreen_path = nullptr;
    const char *capture_path = nullptr;
    const char *dump_path = nullptr;
};

inline bool parse_options(int argc, char **argv, Options *opt) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc)
            opt->max_frames = atoll(argv[++i]);
        else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc)
            opt->win_w = atoi(argv[++i]);
        else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc)
            opt->win_h = atoi(argv[++i]);
        else if (strcmp(argv[i], "--offscreen") == 0 && i + 1 < argc)
            opt->offscreen_path = argv[++i];
        else if (strcmp(argv[i], "--capture") == 0 && i + 1 < argc)
            opt->capture_path = argv[++i];
        else if (strcmp(argv[i], "--dump-state") == 0 && i + 1 < argc)
            opt->dump_path = argv[++i];
        else {
            printf("usage: fusion-desktop [--width N] [--height N] "
                   "[--frames N] [--capture out.ppm] "
                   "[--offscreen out.ppm] [--dump-state out.txt]\n");
            return false;
        }
    }
    return true;
}

// Keysym -> engine key code (core.xp FUSION_KEY_*), or the
// ASCII/control code fusion_key expects. -1 = unmapped.
// Printable text goes through the IME/commit path instead.
// Keysym values are the standard X11/xkbcommon numbers, so
// both runners share this table.
inline long long map_keysym(unsigned long sym, bool ctrl,
                            bool shift) {
    switch (sym) {
        case 0xff1b: return 1010; // Escape
        case 0xff09: return shift ? 1008 : 9; // Tab
        case 0xfe20: return 1008; // ISO_Left_Tab
        case 0xff0d: case 0xff8d: return 13; // Return/KP_Enter
        case 0xff08: return 8; // BackSpace
        case 0xffff: return 1007; // Delete
        case 0xff51: return ctrl ? 1022 : (shift ? 1014 : 1001);
        case 0xff53: return ctrl ? 1023 : (shift ? 1015 : 1002);
        case 0xff52: return shift ? 1016 : 1003; // Up
        case 0xff54: return shift ? 1017 : 1004; // Down
        case 0xff50: return ctrl ? 1020 : (shift ? 1018 : 1005);
        case 0xff57: return ctrl ? 1021 : (shift ? 1019 : 1006);
        case 0xff55: return 1012; // Page_Up
        case 0xff56: return 1013; // Page_Down
        default: break;
    }
    if (ctrl && sym >= 'a' && sym <= 'z')
        return (long long)(sym - 'a' + 1);
    if (ctrl && sym >= 'A' && sym <= 'Z')
        return (long long)(sym - 'A' + 1);
    return -1;
}

} // namespace fusion_shell
