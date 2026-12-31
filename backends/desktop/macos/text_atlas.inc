// text_atlas.inc -- CoreText shaped-text rasterisation and
// the packed RGBA atlas for the macOS shell (included by
// shell.mm.inc; not a standalone TU).
//
// Same contract as Android (docs/dl-spec.md kind 6): the
// platform shaper (here CoreText, there Paint/HarfBuzz)
// shapes + rasterises one cluster at natural size
// (16 * milli/1000 logical px, times the device raster
// scale) into ONE packed dynamic atlas -- 2048x1024
// premultiplied RGBA8, shelf packing, free-rect reuse, LRU
// eviction, 1024-entry budget -- bound once per frame.
// Monochrome clusters rasterise white and the shader tints
// them with the DL colour; colour emoji keep their saturated
// RGB (CoreText font fallback reaches Apple Color Emoji and
// CTLineDraw paints it in colour) and the shader's
// saturation test keeps it. Glyphs are never squeezed to
// fit the DL rect: the rect width is the engine advance,
// the bitmap is the shell-measured advance plus pad.
//
// Bitmap orientation: CGBitmapContext memory row 0 is the
// TOP row while its coordinate origin is bottom-left, so
// the baseline is placed at h - (pad_y + ascent) in context
// coordinates and the atlas rows need no flip. Byte order
// kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big
// is R,G,B,A in memory on both Intel and Apple silicon.

namespace fusion_mac {

// DL_TEXT seed decode (docs/dl-spec.md): seed = milli +
// style * 10000, style = weight_code + family * 4 +
// font_id * 8. Mirrors the Android shell's decode.
inline void text_style(long long seed, int *milli, int *weight,
                       int *family, int *font_id) {
    *milli = (int)(seed % 10000);
    if (*milli <= 0) *milli = 1000;
    long long style = seed / 10000;
    int wc = (int)(style % 4);
    *weight = 400 + wc * 100;
    *family = (int)((style / 4) % 2);
    *font_id = (int)(style / 8);
}

// RAII for CoreFoundation refs created in this file.
template <typename T> struct CfRef {
    T ref = nullptr;
    CfRef() = default;
    explicit CfRef(T r) : ref(r) {}
    ~CfRef() { if (ref) CFRelease(ref); }
    CfRef(const CfRef &) = delete;
    CfRef &operator=(const CfRef &) = delete;
    T get() const { return ref; }
    explicit operator bool() const { return ref != nullptr; }
};

// Registered asset fonts (fusion_font_register hook): font_id
// -> descriptor loaded from the asset path. The shell owns
// the map; a failed load is remembered and logged once by
// the caller, and shaping falls back to the system font --
// the registered -> system -> .notdef chain, never silent.
struct FontRegistry {
    std::map<int, CTFontDescriptorRef> descriptors; // retained
    std::set<int> failed;

    ~FontRegistry() {
        for (auto &kv : descriptors) CFRelease(kv.second);
    }

    // Load (once) the descriptor for font_id from asset path
    // (absolute, or relative to the working directory -- the
    // same path the app registered). Returns nullptr when
    // the asset cannot be loaded; *error names why.
    CTFontDescriptorRef descriptor_for(int font_id,
                                       const std::string &asset,
                                       std::string *error) {
        auto it = descriptors.find(font_id);
        if (it != descriptors.end()) return it->second;
        if (failed.count(font_id)) {
            *error = "registered font asset failed to load earlier: " +
                     asset;
            return nullptr;
        }
        CfRef<CFStringRef> path(CFStringCreateWithCString(
            kCFAllocatorDefault, asset.c_str(),
            kCFStringEncodingUTF8));
        CfRef<CFURLRef> url(path ? CFURLCreateWithFileSystemPath(
                                       kCFAllocatorDefault, path.get(),
                                       kCFURLPOSIXPathStyle, false)
                                 : nullptr);
        CfRef<CFArrayRef> descs(
            url ? CTFontManagerCreateFontDescriptorsFromURL(url.get())
                : nullptr);
        if (!descs || CFArrayGetCount(descs.get()) == 0) {
            failed.insert(font_id);
            *error = "CTFontManagerCreateFontDescriptorsFromURL "
                     "found no font in asset: " +
                     asset;
            return nullptr;
        }
        CTFontDescriptorRef desc = (CTFontDescriptorRef)CFRetain(
            CFArrayGetValueAtIndex(descs.get(), 0));
        descriptors[font_id] = desc;
        return desc;
    }
};

// Create the CTFont for one style at a device-px size.
// Caller releases. Weight maps 400/500/600/700 onto the
// CoreText weight trait (0 / 0.23 / 0.3 / 0.4, the
// NSFontWeight regular/medium/semibold/bold values).
inline CTFontRef make_font(FontRegistry *registry, int font_id,
                           const std::string &asset, int weight,
                           int family, double size_px,
                           std::string *error) {
    if (font_id > 0 && registry) {
        std::string load_error;
        CTFontDescriptorRef desc =
            registry->descriptor_for(font_id, asset, &load_error);
        if (desc) {
            CTFontRef font =
                CTFontCreateWithFontDescriptor(desc, size_px, nullptr);
            if (font) return font;
            load_error = "CTFontCreateWithFontDescriptor failed "
                         "for registered font asset: " +
                         asset;
        }
        if (error) *error = load_error;
        // Fall through to the system font (logged by caller).
    }
    CTFontRef base = nullptr;
    if (family == 1) {
        // Mono family: Menlo ships with macOS; SF Mono is the
        // fallback name on newer systems.
        base = CTFontCreateWithName(CFSTR("Menlo"), size_px, nullptr);
        if (!base)
            base = CTFontCreateWithName(CFSTR("SFMono-Regular"),
                                        size_px, nullptr);
    }
    if (!base)
        base = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem,
                                             size_px, nullptr);
    if (!base) {
        if (error && error->empty())
            *error = "no system UI font (CTFontCreateUIFontForLanguage "
                     "returned null)";
        return nullptr;
    }
    if (weight == 400) return base;
    double trait = weight >= 700 ? 0.4 : weight >= 600 ? 0.3 : 0.23;
    CfRef<CFNumberRef> weight_num(CFNumberCreate(
        kCFAllocatorDefault, kCFNumberDoubleType, &trait));
    const void *trait_keys[] = {kCTFontWeightTrait};
    const void *trait_vals[] = {weight_num.get()};
    CfRef<CFDictionaryRef> traits(CFDictionaryCreate(
        kCFAllocatorDefault, trait_keys, trait_vals, 1,
        &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks));
    const void *attr_keys[] = {kCTFontTraitsAttribute};
    const void *attr_vals[] = {traits.get()};
    CfRef<CFDictionaryRef> attrs(CFDictionaryCreate(
        kCFAllocatorDefault, attr_keys, attr_vals, 1,
        &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks));
    CfRef<CTFontDescriptorRef> base_desc(CTFontCopyFontDescriptor(base));
    CfRef<CTFontDescriptorRef> desc(
        base_desc && attrs
            ? CTFontDescriptorCreateCopyWithAttributes(base_desc.get(),
                                                       attrs.get())
            : nullptr);
    CTFontRef weighted = desc ? CTFontCreateWithFontDescriptor(
                                    desc.get(), size_px, nullptr)
                              : nullptr;
    if (!weighted) return base; // weight trait unsupported: keep base
    CFRelease(base);
    return weighted;
}

// Shape one cluster into a CTLine. Caller releases the line
// and the font. CoreText typesetting performs font fallback
// for scripts/emoji the base font lacks (Bengali, CJK,
// Arabic, Apple Color Emoji), mirroring Android Paint.
inline CTLineRef shape_cluster(CTFontRef font,
                               const std::string &cluster) {
    CfRef<CFStringRef> text(CFStringCreateWithBytes(
        kCFAllocatorDefault, (const UInt8 *)cluster.data(),
        (CFIndex)cluster.size(), kCFStringEncodingUTF8, false));
    if (!text) return nullptr;
    const void *keys[] = {kCTFontAttributeName};
    const void *vals[] = {font};
    CfRef<CFDictionaryRef> attrs(CFDictionaryCreate(
        kCFAllocatorDefault, keys, vals, 1,
        &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks));
    CfRef<CFAttributedStringRef> attr(CFAttributedStringCreate(
        kCFAllocatorDefault, text.get(), attrs.get()));
    if (!attr) return nullptr;
    return CTLineCreateWithAttributedString(attr.get());
}

struct ClusterMetrics {
    float adv_px = 0;     // device px at the raster scale
    float ascent_px = 0;  // font ascent (positive up)
    float descent_px = 0; // font descent (positive down)
};

// Measure one cluster at a device raster scale (device px
// per logical px). Advance is the shaped line's typographic
// width; ascent/descent are the font metrics -- the same
// quantities Android's measureRun returns, so the engine
// metrics cache means the same thing on both shells.
inline bool measure_cluster(FontRegistry *registry, int font_id,
                            const std::string &asset,
                            const std::string &cluster, int milli,
                            int weight, int family, double scale,
                            ClusterMetrics *out, std::string *error) {
    double size_px = 16.0 * (milli / 1000.0) * scale;
    if (size_px <= 0) size_px = 16.0 * scale;
    std::string font_error;
    CfRef<CTFontRef> font(make_font(registry, font_id, asset, weight,
                                    family, size_px, &font_error));
    if (!font) {
        *error = font_error.empty() ? "CoreText font creation failed"
                                    : font_error;
        return false;
    }
    if (!font_error.empty() && error) *error = font_error;
    CfRef<CTLineRef> line(shape_cluster(font.get(), cluster));
    if (!line) {
        *error = "CoreText shaping failed (CTLineCreate) for cluster";
        return false;
    }
    CGFloat ascent = 0, descent = 0, leading = 0;
    double width =
        CTLineGetTypographicBounds(line.get(), &ascent, &descent,
                                   &leading);
    out->adv_px = (float)width;
    out->ascent_px = (float)CTFontGetAscent(font.get());
    out->descent_px = (float)CTFontGetDescent(font.get());
    if (out->ascent_px <= 0) out->ascent_px = (float)ascent;
    if (out->descent_px < 0) out->descent_px = (float)descent;
    return true;
}

// Rasterise one cluster into a w*h premultiplied RGBA
// bitmap: pen at pad_x, baseline at pad_y + ascent from the
// top. White fill (shader tints monochrome); colour emoji
// ignore the fill and keep their RGB.
inline bool raster_cluster(FontRegistry *registry, int font_id,
                           const std::string &asset,
                           const std::string &cluster, int milli,
                           int weight, int family, double scale,
                           int w, int h, int pad_x, int pad_y,
                           float ascent_px,
                           std::vector<unsigned char> *rgba,
                           std::string *error) {
    double size_px = 16.0 * (milli / 1000.0) * scale;
    if (size_px <= 0) size_px = 16.0 * scale;
    std::string font_error;
    CfRef<CTFontRef> font(make_font(registry, font_id, asset, weight,
                                    family, size_px, &font_error));
    if (!font) {
        *error = font_error.empty() ? "CoreText font creation failed"
                                    : font_error;
        return false;
    }
    if (!font_error.empty() && error) *error = font_error;
    CfRef<CTLineRef> line(shape_cluster(font.get(), cluster));
    if (!line) {
        *error = "CoreText shaping failed (CTLineCreate) for cluster";
        return false;
    }
    rgba->assign((size_t)w * (size_t)h * 4, 0);
    CfRef<CGColorSpaceRef> cs(CGColorSpaceCreateDeviceRGB());
    CfRef<CGContextRef> ctx(CGBitmapContextCreate(
        rgba->data(), (size_t)w, (size_t)h, 8, (size_t)w * 4, cs.get(),
        kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big));
    if (!ctx) {
        *error = "CGBitmapContextCreate failed for shaped cluster";
        return false;
    }
    CGContextSetShouldAntialias(ctx.get(), true);
    CGContextSetAllowsFontSmoothing(ctx.get(), false);
    CGContextSetShouldSmoothFonts(ctx.get(), false);
    CGContextSetRGBFillColor(ctx.get(), 1, 1, 1, 1);
    CGContextSetTextMatrix(ctx.get(), CGAffineTransformIdentity);
    // Context origin is bottom-left; memory row 0 is the top.
    CGContextSetTextPosition(ctx.get(), pad_x,
                             (CGFloat)h - (pad_y + ascent_px));
    CTLineDraw(line.get(), ctx.get());
    CGContextFlush(ctx.get());
    return true;
}

// Packed dynamic shaped-text atlas (Android contract).
struct TextAtlas {
    static const int kW = 2048;
    static const int kH = 1024;
    static const size_t kMaxEntries = 1024;

    struct Entry {
        int x, y, w, h, pad_x, pad_y;
        float adv_px, ascent_px;
        long long last_used;
    };
    struct FreeRect { int x, y, w, h; };

    fusion_vk::Texture texture;
    std::map<std::string, Entry> entries;
    std::vector<FreeRect> free_rects;
    int shelf_x = 0, shelf_y = 0, shelf_h = 0;

    bool ensure_texture(fusion_vk::Renderer *renderer) {
        if (texture.valid()) return true;
        std::vector<unsigned char> clear((size_t)kW * kH * 4, 0);
        return renderer->upload_texture(&texture, kW, kH,
                                        VK_FORMAT_R8G8B8A8_UNORM,
                                        clear.data());
    }

    // Drop all entries (device/swapchain teardown): the
    // texture dies with the renderer, entries would point
    // into a dead atlas.
    void reset() {
        texture = fusion_vk::Texture{};
        entries.clear();
        free_rects.clear();
        shelf_x = shelf_y = shelf_h = 0;
    }

    // Allocate a w*h cell: free-rect first-fit, else shelf
    // pack, else evict the LRU entry not used this frame.
    bool alloc(int w, int h, long long frame, int *ox, int *oy) {
        if (w > kW || h > kH) return false;
        for (int attempt = 0; attempt < 4096; attempt++) {
            for (size_t i = 0; i < free_rects.size(); i++) {
                FreeRect r = free_rects[i];
                if (w <= r.w && h <= r.h) {
                    *ox = r.x; *oy = r.y;
                    free_rects.erase(free_rects.begin() + (long)i);
                    if (r.w - w > 8)
                        free_rects.push_back({r.x + w, r.y, r.w - w, h});
                    if (r.h - h > 8)
                        free_rects.push_back({r.x, r.y + h, r.w, r.h - h});
                    return true;
                }
            }
            if (shelf_x + w > kW) {
                shelf_y += shelf_h;
                shelf_x = 0;
                shelf_h = 0;
            }
            if (shelf_y + h <= kH) {
                *ox = shelf_x; *oy = shelf_y;
                shelf_x += w;
                if (h > shelf_h) shelf_h = h;
                return true;
            }
            auto lru = entries.end();
            for (auto it = entries.begin(); it != entries.end(); ++it) {
                if (it->second.last_used >= frame) continue;
                if (lru == entries.end() ||
                    it->second.last_used < lru->second.last_used)
                    lru = it;
            }
            if (lru == entries.end()) return false;
            free_rects.push_back({lru->second.x, lru->second.y,
                                  lru->second.w, lru->second.h});
            entries.erase(lru);
        }
        return false;
    }

    // Ensure an atlas entry for one cluster at the raster
    // scale, uploading its bitmap region. nullptr + *error
    // on failure (the caller logs loudly; the cluster then
    // paints nothing rather than wrong glyphs).
    const Entry *entry(fusion_vk::Renderer *renderer,
                       FontRegistry *registry, int font_id,
                       const std::string &asset,
                       const std::string &cluster, long long seed,
                       double scale, long long frame,
                       std::string *error) {
        int milli, weight, family, seed_font;
        text_style(seed, &milli, &weight, &family, &seed_font);
        std::string key = cluster + "|" + std::to_string(seed) + "|" +
                          std::to_string((int)(scale * 100 + 0.5));
        auto it = entries.find(key);
        if (it != entries.end()) {
            it->second.last_used = frame;
            return &it->second;
        }
        ClusterMetrics m;
        std::string measure_error;
        if (!measure_cluster(registry, font_id, asset, cluster, milli,
                             weight, family, scale, &m,
                             &measure_error)) {
            *error = measure_error;
            return nullptr;
        }
        if (!measure_error.empty() && error) *error = measure_error;
        int pad_x = (int)(4.0 * scale) + 2;
        int pad_y = (int)(6.0 * scale) + 2;
        int w = (int)(m.adv_px + 0.999f) + pad_x * 2;
        int h = (int)(m.ascent_px + m.descent_px + 0.999f) + pad_y * 2;
        if (w < 4) w = 4;
        if (h < 4) h = 4;
        std::vector<unsigned char> rgba;
        std::string raster_error;
        if (!raster_cluster(registry, font_id, asset, cluster, milli,
                            weight, family, scale, w, h, pad_x, pad_y,
                            m.ascent_px, &rgba, &raster_error)) {
            *error = raster_error;
            return nullptr;
        }
        if (!ensure_texture(renderer)) {
            *error = "shaped atlas texture upload failed: " +
                     renderer->last_error;
            return nullptr;
        }
        int ox = 0, oy = 0;
        if (!alloc(w, h, frame, &ox, &oy)) {
            *error = "packed shaped atlas alloc failed " +
                     std::to_string(w) + "x" + std::to_string(h) +
                     " entries=" + std::to_string(entries.size());
            return nullptr;
        }
        if (!renderer->upload_texture_region(texture, (uint32_t)ox,
                                             (uint32_t)oy, (uint32_t)w,
                                             (uint32_t)h, rgba.data())) {
            *error = "shaped atlas region upload failed: " +
                     renderer->last_error;
            return nullptr;
        }
        while (entries.size() >= kMaxEntries) {
            auto lru = entries.begin();
            for (auto itr = entries.begin(); itr != entries.end();
                 ++itr)
                if (itr->second.last_used < lru->second.last_used)
                    lru = itr;
            free_rects.push_back({lru->second.x, lru->second.y,
                                  lru->second.w, lru->second.h});
            entries.erase(lru);
        }
        Entry e{ox, oy, w, h, pad_x, pad_y, m.adv_px, m.ascent_px,
                frame};
        auto inserted = entries.emplace(key, e);
        return &inserted.first->second;
    }
};

} // namespace fusion_mac
