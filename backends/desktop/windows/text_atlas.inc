// text_atlas.inc -- DirectWrite shaped-text rasterisation
// and the packed RGBA atlas for the Windows shell (included
// by shell.cpp.inc; not a standalone TU).
//
// Same contract as Android/macOS (docs/dl-spec.md kind 6):
// the platform shaper (here DirectWrite, there Paint /
// CoreText) shapes + rasterises one cluster at natural size
// (16 * milli/1000 logical px, times the device raster
// scale) into ONE packed dynamic atlas -- 2048x1024
// premultiplied RGBA8, shelf packing, free-rect reuse, LRU
// eviction, 1024-entry budget -- bound once per frame.
// Rasterisation goes DirectWrite layout -> Direct2D draw
// into a WIC bitmap (no HWND, no GPU needed for the atlas
// itself). Monochrome clusters rasterise white and the
// shader tints them with the DL colour; colour emoji keep
// their saturated RGB (DirectWrite font fallback reaches
// Segoe UI Emoji and Direct2D draws it in colour when
// D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT is set) and the
// shader's saturation test keeps it. Glyphs are never
// squeezed to fit the DL rect: the rect width is the engine
// advance, the bitmap is the shell-measured advance + pad.

namespace fusion_win {

// DL_TEXT seed decode (docs/dl-spec.md): seed = milli +
// style * 10000, style = weight_code + family * 4 +
// font_id * 8. Mirrors the Android/macOS shells' decode.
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

inline std::wstring utf8_to_wide(const std::string &s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(),
                                (int)s.size(), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(),
                        &out[0], n);
    return out;
}

inline std::string wide_to_utf8(const std::wstring &s) {
    if (s.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(),
                                (int)s.size(), nullptr, 0,
                                nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(),
                        &out[0], n, nullptr, nullptr);
    return out;
}

// Minimal COM smart pointer (no ATL/WRL dependency, so the
// MinGW cross build and the MSVC build share one source).
template <typename T> struct ComPtr {
    T *ptr = nullptr;
    ComPtr() = default;
    ~ComPtr() { reset(); }
    ComPtr(const ComPtr &) = delete;
    ComPtr &operator=(const ComPtr &) = delete;
    void reset() {
        if (ptr) { ptr->Release(); ptr = nullptr; }
    }
    T *get() const { return ptr; }
    T **put() { reset(); return &ptr; }
    T *operator->() const { return ptr; }
    explicit operator bool() const { return ptr != nullptr; }
};

inline std::string hr_error(const char *what, HRESULT hr) {
    char buf[160];
    snprintf(buf, sizeof(buf), "%s failed (HRESULT 0x%08lx)",
             what, (unsigned long)hr);
    return std::string(buf);
}

// DirectWrite/Direct2D/WIC factories, created once. COM is
// initialised by the shell entry point (CoInitializeEx).
struct TextEngine {
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IWICImagingFactory> wic;
    std::string error;

    bool ensure() {
        if (dwrite && d2d && wic) return true;
        HRESULT hr = DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown **>(dwrite.put()));
        if (FAILED(hr)) {
            error = hr_error("DWriteCreateFactory", hr);
            return false;
        }
        hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                               d2d.put());
        if (FAILED(hr)) {
            error = hr_error("D2D1CreateFactory", hr);
            return false;
        }
        hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                              CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(wic.put()));
        if (FAILED(hr)) {
            error = hr_error("CoCreateInstance(WICImagingFactory)",
                             hr);
            return false;
        }
        return true;
    }
};

// Registered asset fonts (fusion_font_register hook):
// font_id -> family name, loaded into the process with
// AddFontResourceEx(FR_PRIVATE) so DirectWrite's system
// collection can resolve the family. A failed load is
// remembered and logged once by the caller, and shaping
// falls back to the system font -- the registered ->
// system -> .notdef chain, never silent.
struct FontRegistry {
    std::map<int, std::wstring> families;
    std::set<int> failed;

    // Register (once) the asset for font_id under the hook's
    // family name. Returns the family to shape with, or an
    // empty string when the asset cannot be loaded (*error
    // names why; caller falls back to the system font).
    std::wstring family_for(int font_id, const std::string &name,
                            const std::string &asset,
                            std::string *error) {
        auto it = families.find(font_id);
        if (it != families.end()) return it->second;
        if (failed.count(font_id)) {
            *error = "registered font asset failed to load "
                     "earlier: " + asset;
            return std::wstring();
        }
        std::wstring path = utf8_to_wide(asset);
        int added = AddFontResourceExW(path.c_str(), FR_PRIVATE,
                                       nullptr);
        if (added <= 0) {
            failed.insert(font_id);
            *error = "AddFontResourceEx found no font in "
                     "asset: " + asset;
            return std::wstring();
        }
        std::wstring family = utf8_to_wide(name);
        if (family.empty()) family = L"Segoe UI";
        families[font_id] = family;
        return family;
    }
};

// Create the IDWriteTextFormat for one style at a device-px
// size. Sans = Segoe UI (the Windows UI font), mono =
// Consolas (ships with Windows); DirectWrite font fallback
// covers scripts/emoji the base family lacks (Bengali,
// CJK, Arabic, Segoe UI Emoji), mirroring Android Paint /
// CoreText.
inline bool make_format(TextEngine *te, FontRegistry *registry,
                        int font_id, const std::string &asset,
                        const std::string &name, int weight,
                        int family, double size_px,
                        ComPtr<IDWriteTextFormat> *out,
                        std::string *error) {
    if (!te->ensure()) {
        *error = te->error;
        return false;
    }
    std::wstring family_name = family == 1 ? L"Consolas"
                                           : L"Segoe UI";
    if (font_id > 0 && registry) {
        std::string load_error;
        std::wstring registered = registry->family_for(
            font_id, name, asset, &load_error);
        if (!registered.empty()) {
            family_name = registered;
        } else if (error) {
            *error = load_error; // system fallback, logged
        }
    }
    HRESULT hr = te->dwrite->CreateTextFormat(
        family_name.c_str(), nullptr,
        (DWRITE_FONT_WEIGHT)weight, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, (FLOAT)size_px, L"",
        out->put());
    if (FAILED(hr)) {
        *error = hr_error("IDWriteFactory::CreateTextFormat", hr);
        return false;
    }
    return true;
}

// Shape one cluster into an IDWriteTextLayout (unbounded
// box: the cluster is one line, never wrapped/clipped).
inline bool shape_cluster(TextEngine *te,
                          IDWriteTextFormat *format,
                          const std::string &cluster,
                          ComPtr<IDWriteTextLayout> *out,
                          std::string *error) {
    std::wstring text = utf8_to_wide(cluster);
    HRESULT hr = te->dwrite->CreateTextLayout(
        text.c_str(), (UINT32)text.size(), format, 100000.0f,
        100000.0f, out->put());
    if (FAILED(hr)) {
        *error = hr_error("IDWriteFactory::CreateTextLayout", hr);
        return false;
    }
    return true;
}

struct ClusterMetrics {
    float adv_px = 0;     // device px at the raster scale
    float ascent_px = 0;  // baseline below the line top
    float descent_px = 0; // line height below the baseline
};

// Measure one cluster at a device raster scale (device px
// per logical px). Advance is the shaped layout width;
// ascent/descent split the line height at the baseline --
// the same quantities Android's measureRun / CoreText
// return, so the engine metrics cache means the same thing
// on every shell.
inline bool measure_cluster(TextEngine *te,
                            FontRegistry *registry, int font_id,
                            const std::string &asset,
                            const std::string &name,
                            const std::string &cluster, int milli,
                            int weight, int family, double scale,
                            ClusterMetrics *out,
                            std::string *error) {
    double size_px = 16.0 * (milli / 1000.0) * scale;
    if (size_px <= 0) size_px = 16.0 * scale;
    ComPtr<IDWriteTextFormat> format;
    std::string font_error;
    if (!make_format(te, registry, font_id, asset, name, weight,
                     family, size_px, &format, &font_error)) {
        *error = font_error;
        return false;
    }
    if (!font_error.empty() && error) *error = font_error;
    ComPtr<IDWriteTextLayout> layout;
    if (!shape_cluster(te, format.get(), cluster, &layout,
                       error))
        return false;
    DWRITE_TEXT_METRICS metrics{};
    HRESULT hr = layout->GetMetrics(&metrics);
    if (FAILED(hr)) {
        *error = hr_error("IDWriteTextLayout::GetMetrics", hr);
        return false;
    }
    DWRITE_LINE_METRICS line{};
    UINT32 line_count = 0;
    hr = layout->GetLineMetrics(&line, 1, &line_count);
    if (FAILED(hr) || line_count == 0) {
        *error = hr_error("IDWriteTextLayout::GetLineMetrics",
                          hr);
        return false;
    }
    out->adv_px = metrics.widthIncludingTrailingWhitespace;
    out->ascent_px = line.baseline;
    out->descent_px = line.height - line.baseline;
    if (out->descent_px < 0) out->descent_px = 0;
    return true;
}

// Rasterise one cluster into a w*h premultiplied RGBA
// bitmap: pen at pad_x, line top at pad_y (so the baseline
// sits at pad_y + ascent). White fill (shader tints
// monochrome); colour emoji keep their RGB.
inline bool raster_cluster(TextEngine *te,
                           FontRegistry *registry, int font_id,
                           const std::string &asset,
                           const std::string &name,
                           const std::string &cluster, int milli,
                           int weight, int family, double scale,
                           int w, int h, int pad_x, int pad_y,
                           std::vector<unsigned char> *rgba,
                           std::string *error) {
    double size_px = 16.0 * (milli / 1000.0) * scale;
    if (size_px <= 0) size_px = 16.0 * scale;
    ComPtr<IDWriteTextFormat> format;
    std::string font_error;
    if (!make_format(te, registry, font_id, asset, name, weight,
                     family, size_px, &format, &font_error)) {
        *error = font_error;
        return false;
    }
    if (!font_error.empty() && error) *error = font_error;
    ComPtr<IDWriteTextLayout> layout;
    if (!shape_cluster(te, format.get(), cluster, &layout,
                       error))
        return false;
    ComPtr<IWICBitmap> bitmap;
    HRESULT hr = te->wic->CreateBitmap(
        (UINT)w, (UINT)h, GUID_WICPixelFormat32bppPBGRA,
        WICBitmapCacheOnLoad, bitmap.put());
    if (FAILED(hr)) {
        *error = hr_error("IWICImagingFactory::CreateBitmap", hr);
        return false;
    }
    D2D1_RENDER_TARGET_PROPERTIES props =
        D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                              D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
    ComPtr<ID2D1RenderTarget> target;
    hr = te->d2d->CreateWicBitmapRenderTarget(bitmap.get(), props,
                                              target.put());
    if (FAILED(hr)) {
        *error = hr_error("ID2D1Factory::"
                          "CreateWicBitmapRenderTarget", hr);
        return false;
    }
    ComPtr<ID2D1SolidColorBrush> brush;
    hr = target->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1),
                                       brush.put());
    if (FAILED(hr)) {
        *error = hr_error("ID2D1RenderTarget::"
                          "CreateSolidColorBrush", hr);
        return false;
    }
    target->BeginDraw();
    target->Clear(D2D1::ColorF(0, 0, 0, 0));
    target->DrawTextLayout(
        D2D1::Point2F((FLOAT)pad_x, (FLOAT)pad_y), layout.get(),
        brush.get(),
        D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    hr = target->EndDraw();
    if (FAILED(hr)) {
        *error = hr_error("ID2D1RenderTarget::EndDraw", hr);
        return false;
    }
    // WIC PBGRA -> premultiplied RGBA for the atlas texture.
    rgba->assign((size_t)w * (size_t)h * 4, 0);
    WICRect rect = {0, 0, w, h};
    ComPtr<IWICBitmapLock> lock;
    hr = bitmap->Lock(&rect, WICBitmapLockRead, lock.put());
    if (FAILED(hr)) {
        *error = hr_error("IWICBitmap::Lock", hr);
        return false;
    }
    UINT stride = 0, size = 0;
    BYTE *data = nullptr;
    lock->GetStride(&stride);
    lock->GetDataPointer(&size, &data);
    if (!data) {
        *error = "IWICBitmapLock returned no pixels";
        return false;
    }
    for (int y = 0; y < h; y++) {
        const BYTE *row = data + (size_t)y * stride;
        unsigned char *dst = &(*rgba)[(size_t)y * w * 4];
        for (int x = 0; x < w; x++) {
            dst[x * 4 + 0] = row[x * 4 + 2]; // R
            dst[x * 4 + 1] = row[x * 4 + 1]; // G
            dst[x * 4 + 2] = row[x * 4 + 0]; // B
            dst[x * 4 + 3] = row[x * 4 + 3]; // A
        }
    }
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

    void reset() {
        texture = fusion_vk::Texture{};
        entries.clear();
        free_rects.clear();
        shelf_x = shelf_y = shelf_h = 0;
    }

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

    const Entry *entry(fusion_vk::Renderer *renderer,
                       TextEngine *te, FontRegistry *registry,
                       int font_id, const std::string &asset,
                       const std::string &name,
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
        if (!measure_cluster(te, registry, font_id, asset, name,
                             cluster, milli, weight, family, scale,
                             &m, &measure_error)) {
            *error = measure_error;
            return nullptr;
        }
        if (!measure_error.empty() && error) *error = measure_error;
        int pad_x = (int)(4.0 * scale) + 2;
        int pad_y = (int)(6.0 * scale) + 2;
        int w = (int)(m.adv_px + 0.999f) + pad_x * 2;
        int h = (int)(m.ascent_px + m.descent_px + 0.999f) +
                pad_y * 2;
        if (w < 4) w = 4;
        if (h < 4) h = 4;
        std::vector<unsigned char> rgba;
        std::string raster_error;
        if (!raster_cluster(te, registry, font_id, asset, name,
                            cluster, milli, weight, family, scale,
                            w, h, pad_x, pad_y, &rgba,
                            &raster_error)) {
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

} // namespace fusion_win
