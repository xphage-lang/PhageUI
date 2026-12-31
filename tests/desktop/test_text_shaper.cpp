// test_text_shaper.cpp -- shaped-text rasteriser unit test:
// HarfBuzz shaping + FreeType rasterise + fontconfig discovery
// + packed atlas, exact ink/metrics checks (no GPU needed).
#include <stdio.h>
#include <string.h>
#include <string>

#include "backends/desktop/linux/text_shaper.hpp"

static int failures = 0;
static void check(bool ok, const char *name) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok) failures++;
}

static long ink_pixels(const fusion_text::Raster &r) {
    long n = 0;
    for (size_t i = 3; i < r.rgba.size(); i += 4)
        if (r.rgba[i] > 16) n++;
    return n;
}
static long saturated_pixels(const fusion_text::Raster &r) {
    long n = 0;
    for (size_t i = 0; i + 3 < r.rgba.size(); i += 4) {
        int a = r.rgba[i + 3];
        if (a < 64) continue;
        int rr = r.rgba[i] * 255 / a, gg = r.rgba[i + 1] * 255 / a,
            bb = r.rgba[i + 2] * 255 / a;
        int mx = rr > gg ? (rr > bb ? rr : bb) : (gg > bb ? gg : bb);
        int mn = rr < gg ? (rr < bb ? rr : bb) : (gg < bb ? gg : bb);
        if (mx - mn > 60) n++;
    }
    return n;
}

int main() {
    using namespace fusion_text;
    Shaper shaper;
    std::string error;
    check(shaper.init(&error), "shaper init (FreeType+fontconfig)");
    if (!shaper.ready()) {
        printf("SHAPER FAIL %s\n", error.c_str());
        return 1;
    }

    // Seed decode round-trips the DL_TEXT packing.
    Style st = style_from_seed(2000 + (3 + 1 * 4 + 0 * 8) * 10000);
    check(st.milli == 2000 && st.weight == 700 && st.family == 1 &&
              st.font_id == 0,
          "seed decode milli/weight/family/font_id");

    Style body;
    body.milli = 2000; // 32px em
    body.weight = 400;

    // Bengali conjunct ক্ষ shapes to ink with a real advance,
    // discovered via fontconfig (Bengali font, named in log).
    Metrics m;
    check(shaper.measure("\xe0\xa6\x95\xe0\xa7\x8d\xe0\xa6\xb7",
                         body, &m),
          "measure Bengali conjunct");
    printf("     conjunct adv=%.2f asc=%.2f desc=%.2f font=%s\n",
           m.adv_px, m.ascent_px, m.descent_px,
           shaper.last_fonts.c_str());
    check(m.adv_px > 10 && m.adv_px < 64, "conjunct advance sane");
    check(m.ascent_px > 16 && m.descent_px > 4,
          "conjunct ascent/descent sane");
    check(shaper.last_fonts.find("Bengali") != std::string::npos,
          "fontconfig discovered a Bengali font");

    Raster r;
    check(shaper.rasterise("\xe0\xa6\x95\xe0\xa7\x8d\xe0\xa6\xb7",
                           body, 1.0, &r),
          "rasterise Bengali conjunct");
    printf("     conjunct bitmap %dx%d ink=%ld saturated=%ld\n",
           r.w, r.h, ink_pixels(r), saturated_pixels(r));
    check(ink_pixels(r) > 100, "conjunct ink present");
    check(saturated_pixels(r) == 0,
          "monochrome cluster stays white (shader tints)");

    // স্ত্রী: reph + conjunct + vowel sign, still one cluster.
    check(shaper.rasterise(
              "\xe0\xa6\xb8\xe0\xa7\x8d\xe0\xa6\xa4\xe0\xa7\x8d"
              "\xe0\xa6\xb0\xe0\xa7\x80",
              body, 1.0, &r),
          "rasterise স্ত্রী cluster");
    check(ink_pixels(r) > 100, "স্ত্রী ink present");

    // Colour emoji: saturated RGB kept, colour font chosen even
    // though a monochrome font also covers U+1F600.
    check(shaper.rasterise("\xf0\x9f\x98\x80", body, 1.0, &r),
          "rasterise 😀");
    printf("     emoji bitmap %dx%d ink=%ld saturated=%ld font=%s\n",
           r.w, r.h, ink_pixels(r), saturated_pixels(r),
           shaper.last_fonts.c_str());
    check(ink_pixels(r) > 200, "emoji ink present");
    check(saturated_pixels(r) > 100,
          "emoji keeps saturated colour RGB");
    check(shaper.last_fonts.find("Emoji") != std::string::npos,
          "fontconfig discovered a colour emoji font");

    // Flag pair + ZWJ family: one cluster each, colour ink.
    check(shaper.rasterise("\xf0\x9f\x87\xa7\xf0\x9f\x87\xa9",
                           body, 1.0, &r) &&
              saturated_pixels(r) > 50,
          "flag pair rasterises in colour");
    check(shaper.rasterise(
              "\xf0\x9f\x91\xa8\xe2\x80\x8d\xf0\x9f\x91\xa9"
              "\xe2\x80\x8d\xf0\x9f\x91\xa7",
              body, 1.0, &r) &&
              ink_pixels(r) > 100,
          "ZWJ family rasterises");

    // Bold weight resolves to a bold face (different file).
    Style bold = body;
    bold.weight = 700;
    check(shaper.measure("\xe0\xa6\x95", bold, &m) &&
              shaper.last_fonts.find("Bold") != std::string::npos,
          "bold weight discovers bold Bengali face");

    // Raster scale doubles the bitmap (HiDPI path).
    Raster r1, r2;
    shaper.rasterise("\xe0\xa6\x95\xe0\xa7\x8d\xe0\xa6\xb7", body,
                     1.0, &r1);
    shaper.rasterise("\xe0\xa6\x95\xe0\xa7\x8d\xe0\xa6\xb7", body,
                     2.0, &r2);
    check(r2.w > r1.w * 3 / 2 && ink_pixels(r2) > ink_pixels(r1) * 2,
          "raster_scale 2 enlarges bitmap and ink");

    // Packed atlas: entries pack without overlap, LRU eviction
    // reuses space, oversize bitmap refused.
    Atlas atlas;
    Raster cell;
    cell.w = 64; cell.h = 48; cell.pad = 6;
    cell.adv_px = 52; cell.ascent_px = 30;
    bool reused = false;
    Atlas::Entry e1, e2;
    check(atlas.insert("a", cell, 1, &e1, &reused) && !reused,
          "atlas first insert");
    check(atlas.insert("b", cell, 1, &e2, &reused) &&
              (e2.x != e1.x || e2.y != e1.y),
          "atlas second insert packs elsewhere");
    check(atlas.find("a", 2) != nullptr &&
              atlas.find("missing", 2) == nullptr,
          "atlas find hit/miss");
    Raster huge;
    huge.w = Atlas::kW + 1; huge.h = 10;
    Atlas::Entry eh;
    check(!atlas.insert("huge", huge, 1, &eh, &reused),
          "atlas refuses oversize bitmap");
    // Fill past the entry budget: size stays capped.
    for (int i = 0; i < 1100; i++) {
        Atlas::Entry e;
        atlas.insert("k" + std::to_string(i), cell, 10 + i, &e,
                     &reused);
    }
    printf("     atlas entries after 1100 inserts: %zu\n",
           atlas.size());
    check(atlas.size() <= Atlas::kMaxEntries,
          "atlas LRU budget enforced");

    printf(failures ? "SHAPER FAIL (%d)\n" : "SHAPER OK\n",
           failures);
    return failures ? 1 : 0;
}
