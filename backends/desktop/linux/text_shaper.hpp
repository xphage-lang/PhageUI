// text_shaper.hpp -- desktop shaped-text rasteriser (DL kind 6).
//
// The desktop counterpart of the Android Paint/HarfBuzz shell
// contract (docs/dl-spec.md): the engine hands over one shaped
// cluster (UTF-8) plus a packed style seed; this module shapes
// it with HarfBuzz, rasterises with FreeType into a premultiplied
// RGBA bitmap, and packs bitmaps into ONE dynamic atlas
// (2048x1024, shelf packing, free-rect reuse, LRU eviction,
// 1024-entry budget -- the same shape as the Android atlas).
// Monochrome glyphs rasterise white and the shader tints them
// with the DL colour; colour emoji keep their saturated RGB
// (premultiplied) and the shader's saturation test paints them
// in colour. Font discovery is fontconfig: family (UI sans /
// mono) + weight + the cluster's charset, with a per-codepoint
// fallback chain (registered asset font -> system per-script
// font -> .notdef) and a colour-font preference for emoji
// clusters so 😀 does not land on a monochrome outline font
// that merely covers the codepoint. No font found / rasterise
// failure is LOUD (log + false), never silent tofu.
//
// Metrics: measure() returns advance/ascent/descent in logical
// px at the cluster's natural size (16 * milli/1000); the shell
// feeds them to fusion_text_metrics_provide in milli-px.
// rasterise() renders at natural size * raster_scale device px
// (window/HiDPI scale); the atlas entry key includes the scale,
// exactly like the Android shell.
#pragma once

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <map>
#include <string>
#include <vector>

#include <hb.h>
#include <hb-ft.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <fontconfig/fontconfig.h>

namespace fusion_text {

struct Style {
    int milli = 1000;  // fractional size, 1000 = 16px em
    int weight = 400;  // 400/500/600/700
    int family = 0;    // 0 = UI sans, 1 = mono
    int font_id = 0;   // 0 = system, >0 = registered asset font
};

// DL_TEXT seed packing (docs/dl-spec.md v2), same decode as the
// Android shell's shell_text_style.
inline Style style_from_seed(long long seed) {
    Style s;
    s.milli = (int)(seed % 10000);
    if (s.milli <= 0) s.milli = 1000;
    long long style = seed / 10000;
    s.weight = 400 + (int)(style % 4) * 100;
    s.family = (int)((style / 4) % 2);
    s.font_id = (int)(style / 8);
    return s;
}

struct Metrics {
    double adv_px = 0;     // logical px at natural size
    double ascent_px = 0;  // above baseline
    double descent_px = 0; // below baseline
};

struct Raster {
    std::vector<unsigned char> rgba; // premultiplied, row 0 = top
    int w = 0, h = 0, pad = 0;
    double adv_px = 0;    // device px (natural * raster_scale)
    double ascent_px = 0; // device px, baseline = pad + ascent
};

inline bool decode_utf8(const std::string &s,
                        std::vector<uint32_t> *cps,
                        std::vector<size_t> *offsets) {
    cps->clear();
    offsets->clear();
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        uint32_t cp = 0;
        size_t len = 0;
        if (c < 0x80) { cp = c; len = 1; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
        else return false;
        if (i + len > s.size()) return false;
        for (size_t k = 1; k < len; k++) {
            unsigned char cc = (unsigned char)s[i + k];
            if ((cc & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cc & 0x3F);
        }
        offsets->push_back(i);
        cps->push_back(cp);
        i += len;
    }
    return true;
}

// Codepoints that must stay in the previous run: joiners,
// variation selectors, skin tones, combining marks, keycap.
// Splitting them into another font would break the sequence
// the engine deliberately segmented as ONE cluster.
inline bool sticks_to_previous(uint32_t cp) {
    if (cp == 0x200C || cp == 0x200D) return true;        // ZWNJ/ZWJ
    if (cp >= 0xFE00 && cp <= 0xFE0F) return true;        // VS1-16
    if (cp >= 0x1F3FB && cp <= 0x1F3FF) return true;      // skin tone
    if (cp == 0x20E3) return true;                        // keycap
    if (cp >= 0x0300 && cp <= 0x036F) return true;        // combining
    if (cp >= 0x0900 && cp <= 0x097F) return true;        // Indic signs
    if (cp >= 0x0980 && cp <= 0x09FF) return true;        // Bengali block
    return false;
}

// Emoji-presentation hint: prefer a colour font (FC_COLOR) so
// the cluster paints in colour instead of a monochrome outline.
inline bool wants_colour(const std::vector<uint32_t> &cps) {
    for (uint32_t cp : cps) {
        if (cp == 0xFE0F || cp == 0x20E3) return true;
        if (cp >= 0x1F000 && cp <= 0x1FAFF) return true;
        if (cp >= 0x2600 && cp <= 0x27BF) return true;
        if (cp >= 0x1F1E6 && cp <= 0x1F1FF) return true; // flags
    }
    return false;
}

class Shaper {
  public:
    // Loud init: false + named error when FreeType/fontconfig
    // are unusable; the shell then logs and shaped text paints
    // nothing (never silently wrong glyphs).
    bool init(std::string *error) {
        if (ready_) return true;
        if (FT_Init_FreeType(&ft_) != 0) {
            *error = "FT_Init_FreeType failed";
            return false;
        }
        if (!FcInit()) {
            *error = "FcInit failed (no fontconfig)";
            return false;
        }
        ready_ = true;
        return true;
    }
    bool ready() const { return ready_; }

    // Registered asset font (fusion_font_register): the shell
    // resolves font_id -> asset path; loading is lazy and a
    // missing file is loud, then system fallback applies.
    void register_asset_font(int font_id, const std::string &path) {
        asset_fonts_[font_id] = path;
    }

    // Advance/ascent/descent in logical px at natural size.
    bool measure(const std::string &cluster, const Style &style,
                 Metrics *out) {
        double em = 16.0 * style.milli / 1000.0;
        return shape_runs(cluster, style, em, nullptr, out);
    }

    // Premultiplied RGBA bitmap at natural size * raster_scale.
    bool rasterise(const std::string &cluster, const Style &style,
                   double raster_scale, Raster *out) {
        double em = 16.0 * style.milli / 1000.0 * raster_scale;
        Metrics m;
        // First pass measures at device size to size the bitmap;
        // second pass draws into it. Shaping twice is cheap at
        // cluster granularity and keeps one code path.
        if (!shape_runs(cluster, style, em, nullptr, &m))
            return false;
        int pad = (int)(4.0 * raster_scale) + 2;
        out->pad = pad;
        out->adv_px = m.adv_px;
        out->ascent_px = m.ascent_px;
        out->w = (int)ceil(m.adv_px) + pad * 2;
        out->h = (int)ceil(m.ascent_px + m.descent_px) + pad * 2;
        if (out->w < 4) out->w = 4;
        if (out->h < 4) out->h = 4;
        out->rgba.assign((size_t)out->w * out->h * 4, 0);
        return shape_runs(cluster, style, em, out, &m);
    }

    // Font file(s) the last measure/rasterise resolved to, for
    // logs and tests (discovery must be auditable, not magic).
    std::string last_fonts;

  private:
    struct Face {
        FT_Face face = nullptr;
        std::string file;
        int index = 0;
    };
    struct Run {
        Face *face;
        size_t byte_begin, byte_end;
    };

    FT_Library ft_ = nullptr;
    bool ready_ = false;
    std::map<std::string, Face> faces_; // file#index -> face
    std::map<int, std::string> asset_fonts_;

    Face *load_face(const std::string &file, int index) {
        std::string key = file + "#" + std::to_string(index);
        auto it = faces_.find(key);
        if (it != faces_.end())
            return it->second.face ? &it->second : nullptr;
        Face f;
        f.file = file;
        f.index = index;
        if (FT_New_Face(ft_, file.c_str(), index, &f.face) != 0) {
            printf("desktop: WARNING cannot load font %s (index %d); "
                   "shaped text falls back\n",
                   file.c_str(), index);
            f.face = nullptr;
        }
        auto inserted = faces_.emplace(key, f);
        return inserted.first->second.face ? &inserted.first->second
                                           : nullptr;
    }

    static int fc_weight(int weight) {
        if (weight >= 700) return FC_WEIGHT_BOLD;
        if (weight >= 600) return FC_WEIGHT_DEMIBOLD;
        if (weight >= 500) return FC_WEIGHT_MEDIUM;
        return FC_WEIGHT_REGULAR;
    }

    // fontconfig match for a charset; nullptr + loud log when
    // fontconfig has nothing (discovery failure must surface).
    Face *match_font(const std::vector<uint32_t> &cps,
                     const Style &style, bool colour) {
        if (style.font_id > 0) {
            auto it = asset_fonts_.find(style.font_id);
            if (it != asset_fonts_.end()) {
                Face *f = load_face(it->second, 0);
                if (f) return f;
            } else {
                printf("desktop: WARNING font_id %d not registered "
                       "with the shell; system fallback\n",
                       style.font_id);
            }
        }
        FcPattern *pat = FcPatternCreate();
        FcPatternAddString(pat, FC_FAMILY,
                           (const FcChar8 *)(style.family == 1
                                                 ? "monospace"
                                                 : "sans-serif"));
        FcCharSet *cs = FcCharSetCreate();
        for (uint32_t cp : cps) FcCharSetAddChar(cs, cp);
        FcPatternAddCharSet(pat, FC_CHARSET, cs);
        FcCharSetDestroy(cs);
        FcPatternAddInteger(pat, FC_WEIGHT, fc_weight(style.weight));
        if (colour) FcPatternAddBool(pat, FC_COLOR, FcTrue);
        FcConfigSubstitute(nullptr, pat, FcMatchPattern);
        FcDefaultSubstitute(pat);
        FcResult result;
        FcPattern *match = FcFontMatch(nullptr, pat, &result);
        FcPatternDestroy(pat);
        if (!match) {
            printf("desktop: WARNING fontconfig found no font for "
                   "shaped cluster (family=%d weight=%d)\n",
                   style.family, style.weight);
            return nullptr;
        }
        FcChar8 *file = nullptr;
        int index = 0;
        FcPatternGetString(match, FC_FILE, 0, &file);
        FcPatternGetInteger(match, FC_INDEX, 0, &index);
        Face *face = file ? load_face((const char *)file, index)
                          : nullptr;
        FcPatternDestroy(match);
        return face;
    }

    static bool covers(FT_Face face, uint32_t cp) {
        return FT_Get_Char_Index(face, cp) != 0;
    }

    // Split the cluster into same-font runs. Primary font first
    // (whole-cluster charset); per-codepoint fallback only for
    // codepoints the primary does not cover.
    bool segment(const std::string &cluster, const Style &style,
                 std::vector<Run> *runs) {
        std::vector<uint32_t> cps;
        std::vector<size_t> offsets;
        if (!decode_utf8(cluster, &cps, &offsets) || cps.empty())
            return false;
        bool colour = wants_colour(cps);
        Face *primary = match_font(cps, style, colour);
        if (!primary) return false;
        last_fonts = primary->file;
        runs->clear();
        Face *current = nullptr;
        size_t run_begin = 0;
        for (size_t i = 0; i < cps.size(); i++) {
            Face *want = primary;
            if (!covers(primary->face, cps[i]) &&
                !sticks_to_previous(cps[i])) {
                want = match_font({cps[i]}, style, colour);
                if (!want) want = primary; // .notdef, still shaped
                if (want != primary &&
                    last_fonts.find(want->file) == std::string::npos)
                    last_fonts += " + " + want->file;
            }
            if (sticks_to_previous(cps[i]) && current) want = current;
            if (!current) {
                current = want;
                run_begin = offsets[i];
            } else if (want != current) {
                runs->push_back(Run{current, run_begin, offsets[i]});
                current = want;
                run_begin = offsets[i];
            }
        }
        runs->push_back(Run{current, run_begin, cluster.size()});
        return true;
    }

    // Set the face to em_px; returns the bitmap scale factor
    // (1.0 for scalable faces; em/strike-height for CBDT colour
    // emoji, which only exist at fixed strikes).
    static double set_em(FT_Face face, double em_px) {
        int px = (int)(em_px + 0.5);
        if (px < 1) px = 1;
        if (FT_Set_Pixel_Sizes(face, 0, (FT_UInt)px) == 0)
            return 1.0;
        if (face->num_fixed_sizes > 0) {
            int best = 0;
            for (int i = 0; i < face->num_fixed_sizes; i++) {
                int h = face->available_sizes[i].height;
                int bh = face->available_sizes[best].height;
                if ((h >= px && (bh < px || h < bh)) ||
                    (bh < px && h > bh))
                    best = i;
            }
            if (FT_Select_Size(face, best) == 0) {
                int strike_h = face->available_sizes[best].height;
                if (strike_h > 0) return em_px / strike_h;
            }
        }
        return 1.0;
    }

    static void face_extents(FT_Face face, double em_px,
                             double *ascent, double *descent) {
        if (face->units_per_EM > 0 && face->ascender > 0) {
            *ascent = face->ascender * em_px / face->units_per_EM;
            *descent = -face->descender * em_px / face->units_per_EM;
        } else {
            // CBDT emoji faces report no ascender; use the
            // conventional emoji line box.
            *ascent = 0.85 * em_px;
            *descent = 0.35 * em_px;
        }
    }

    // Premultiplied "over" composite of one source pixel.
    static void blend(unsigned char *dst, int sr, int sg, int sb,
                      int sa) {
        if (sa <= 0) return;
        int inv = 255 - sa;
        dst[0] = (unsigned char)(sr + dst[0] * inv / 255);
        dst[1] = (unsigned char)(sg + dst[1] * inv / 255);
        dst[2] = (unsigned char)(sb + dst[2] * inv / 255);
        dst[3] = (unsigned char)(sa + dst[3] * inv / 255);
    }

    // Draw one rendered glyph bitmap into the raster, box-
    // filtering when scale != 1 (emoji strike downscale).
    static void blit_glyph(Raster *out, FT_GlyphSlot slot,
                           double pen_x, double baseline,
                           double x_off, double y_off, double scale) {
        FT_Bitmap &bm = slot->bitmap;
        if (bm.width == 0 || bm.rows == 0) return;
        double dx = pen_x + x_off + slot->bitmap_left * scale;
        double dy = baseline - y_off - slot->bitmap_top * scale;
        int dw = (int)ceil(bm.width * scale);
        int dh = (int)ceil(bm.rows * scale);
        for (int y = 0; y < dh; y++) {
            int oy = (int)floor(dy) + y;
            if (oy < 0 || oy >= out->h) continue;
            // Source rows this dest row covers (box filter).
            double sy0 = y / scale, sy1 = (y + 1) / scale;
            int iy0 = (int)floor(sy0), iy1 = (int)ceil(sy1);
            if (iy1 > (int)bm.rows) iy1 = bm.rows;
            for (int x = 0; x < dw; x++) {
                int ox = (int)floor(dx) + x;
                if (ox < 0 || ox >= out->w) continue;
                double sx0 = x / scale, sx1 = (x + 1) / scale;
                int ix0 = (int)floor(sx0), ix1 = (int)ceil(sx1);
                if (ix1 > (int)bm.width) ix1 = bm.width;
                long acc_r = 0, acc_g = 0, acc_b = 0, acc_a = 0;
                long count = 0;
                for (int iy = iy0; iy < iy1; iy++) {
                    const unsigned char *row =
                        bm.buffer + (size_t)iy * bm.pitch;
                    for (int ix = ix0; ix < ix1; ix++) {
                        count++;
                        if (bm.pixel_mode == FT_PIXEL_MODE_BGRA) {
                            const unsigned char *p = row + ix * 4;
                            int a = p[3];
                            acc_r += p[2] * a / 255;
                            acc_g += p[1] * a / 255;
                            acc_b += p[0] * a / 255;
                            acc_a += a;
                        } else if (bm.pixel_mode ==
                                   FT_PIXEL_MODE_MONO) {
                            int cov = (row[ix >> 3] >>
                                       (7 - (ix & 7))) & 1
                                          ? 255
                                          : 0;
                            acc_r += cov; acc_g += cov;
                            acc_b += cov; acc_a += cov;
                        } else { // gray coverage: white, tinted later
                            int cov = row[ix];
                            acc_r += cov; acc_g += cov;
                            acc_b += cov; acc_a += cov;
                        }
                    }
                }
                if (count == 0 || acc_a == 0) continue;
                blend(&out->rgba[((size_t)oy * out->w + ox) * 4],
                      (int)(acc_r / count), (int)(acc_g / count),
                      (int)(acc_b / count), (int)(acc_a / count));
            }
        }
    }

    // Shape every run at em_px. When out != nullptr, also draw.
    // Metrics are in em_px units (logical or device per caller).
    bool shape_runs(const std::string &cluster, const Style &style,
                    double em_px, Raster *out, Metrics *metrics) {
        if (!ready_) return false;
        std::vector<Run> runs;
        if (!segment(cluster, style, &runs)) return false;
        metrics->adv_px = 0;
        metrics->ascent_px = 0;
        metrics->descent_px = 0;
        double pen_x = out ? out->pad : 0;
        // Baseline needs the max ascent first when drawing; the
        // raster was sized from the measure pass, so recompute
        // extents up front.
        for (const Run &run : runs) {
            double asc, desc;
            face_extents(run.face->face, em_px, &asc, &desc);
            if (asc > metrics->ascent_px) metrics->ascent_px = asc;
            if (desc > metrics->descent_px) metrics->descent_px = desc;
        }
        double baseline = out ? out->pad + metrics->ascent_px : 0;
        for (const Run &run : runs) {
            FT_Face face = run.face->face;
            double scale = set_em(face, em_px);
            hb_font_t *font = hb_ft_font_create(face, nullptr);
            hb_buffer_t *buf = hb_buffer_create();
            hb_buffer_add_utf8(buf, cluster.data() + run.byte_begin,
                               (int)(run.byte_end - run.byte_begin),
                               0, -1);
            hb_buffer_guess_segment_properties(buf);
            hb_shape(font, buf, nullptr, 0);
            unsigned n = 0;
            hb_glyph_info_t *info =
                hb_buffer_get_glyph_infos(buf, &n);
            hb_glyph_position_t *pos =
                hb_buffer_get_glyph_positions(buf, &n);
            for (unsigned i = 0; i < n; i++) {
                double adv = pos[i].x_advance / 64.0 * scale;
                if (out) {
                    FT_Error err = FT_Load_Glyph(
                        face, info[i].codepoint,
                        FT_LOAD_COLOR | FT_LOAD_RENDER);
                    if (err == 0) {
                        blit_glyph(out, face->glyph, pen_x, baseline,
                                   pos[i].x_offset / 64.0 * scale,
                                   pos[i].y_offset / 64.0 * scale,
                                   scale);
                    } else {
                        printf("desktop: WARNING glyph %u load "
                               "failed (FT error %d)\n",
                               info[i].codepoint, (int)err);
                    }
                }
                pen_x += adv;
                metrics->adv_px += adv;
            }
            hb_buffer_destroy(buf);
            hb_font_destroy(font);
        }
        if (metrics->adv_px <= 0) metrics->adv_px = em_px * 0.5;
        return true;
    }
};

// Packed dynamic atlas bookkeeping (CPU side): shelf packing,
// free-rect reuse, LRU eviction past the entry budget. The
// shell uploads the bitmap into the returned rect; eviction
// reuse is flagged so the shell can wait for the GPU before
// overwriting a region a submitted frame may still sample.
class Atlas {
  public:
    static const int kW = 2048;
    static const int kH = 1024;
    static const size_t kMaxEntries = 1024;

    struct Entry {
        int x = 0, y = 0, w = 0, h = 0, pad = 0;
        double adv_px = 0, ascent_px = 0; // device px
        long long last_used = 0;
    };

    const Entry *find(const std::string &key, long long frame) {
        auto it = entries_.find(key);
        if (it == entries_.end()) return nullptr;
        it->second.last_used = frame;
        return &it->second;
    }

    // Allocate a rect for a new entry. Returns false only when
    // the bitmap exceeds the whole atlas. *reused_evicted is
    // set when the rect came from an evicted entry.
    bool insert(const std::string &key, const Raster &raster,
                long long frame, Entry *out, bool *reused_evicted) {
        *reused_evicted = false;
        if (raster.w > kW || raster.h > kH) return false;
        int x = 0, y = 0;
        while (!alloc(raster.w, raster.h, &x, &y,
                      reused_evicted)) {
            if (!evict_lru()) return false;
            *reused_evicted = true;
        }
        while (entries_.size() >= kMaxEntries) {
            if (!evict_lru()) break;
            *reused_evicted = true;
        }
        Entry e;
        e.x = x; e.y = y; e.w = raster.w; e.h = raster.h;
        e.pad = raster.pad;
        e.adv_px = raster.adv_px;
        e.ascent_px = raster.ascent_px;
        e.last_used = frame;
        entries_[key] = e;
        *out = e;
        return true;
    }

    size_t size() const { return entries_.size(); }
    void clear() {
        entries_.clear();
        free_.clear();
        shelf_x_ = 1;
        shelf_y_ = shelf_h_ = 0;
    }

  private:
    struct Rect { int x, y, w, h; };
    std::map<std::string, Entry> entries_;
    std::vector<Rect> free_;
    // Shelf starts at x=1: pixel (0,0) stays transparent
    // forever, the safe UV for a cluster that failed to
    // rasterise (paints nothing, never a neighbour's ink).
    int shelf_x_ = 1, shelf_y_ = 0, shelf_h_ = 0;

    bool alloc(int w, int h, int *x, int *y, bool *from_free) {
        for (size_t i = 0; i < free_.size(); i++) {
            Rect &r = free_[i];
            if (r.w >= w && r.h >= h) {
                *x = r.x;
                *y = r.y;
                *from_free = true;
                // Split the remainder back into the free list.
                Rect right{r.x + w, r.y, r.w - w, h};
                Rect below{r.x, r.y + h, r.w, r.h - h};
                free_.erase(free_.begin() + (long)i);
                if (right.w > 0 && right.h > 0) free_.push_back(right);
                if (below.w > 0 && below.h > 0) free_.push_back(below);
                return true;
            }
        }
        if (shelf_x_ + w > kW) {
            shelf_y_ += shelf_h_;
            shelf_x_ = 0;
            shelf_h_ = 0;
        }
        if (shelf_y_ + h > kH) return false;
        *x = shelf_x_;
        *y = shelf_y_;
        shelf_x_ += w;
        if (h > shelf_h_) shelf_h_ = h;
        return true;
    }

    bool evict_lru() {
        if (entries_.empty()) return false;
        auto lru = entries_.begin();
        for (auto it = entries_.begin(); it != entries_.end(); ++it)
            if (it->second.last_used < lru->second.last_used)
                lru = it;
        free_.push_back(Rect{lru->second.x, lru->second.y,
                             lru->second.w, lru->second.h});
        entries_.erase(lru);
        return true;
    }
};

} // namespace fusion_text
