// annotate.cpp - figure annotations (see annotate.h).
#include "annotate.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>

#include "font_embedded.h"  // generated: kDvFontTtf / kDvFontTtfSize

// stb_truetype: the copy vendored with Dear ImGui, compiled with STBTT_STATIC so every symbol
// has internal linkage (ImGui compiles its own static copy in imgui_draw.cpp; no clashes).
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#endif
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imgui/imstb_truetype.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace dicom {

// ------------------------------------------------------------------ primitives
static inline void ensure_rgba(Image& img) {
    if (img.format != PixelFormat::RGBA8) img = to_rgba8(img);
}

void blend_pixel(Image& img, int x, int y, const uint8_t c[4], float cov) {
    if (x < 0 || y < 0 || x >= img.w || y >= img.h) return;
    float sa = (c[3] / 255.f) * std::max(0.f, std::min(1.f, cov));
    if (sa <= 0.f) return;
    uint8_t* d = img.px(x, y);
    float da = d[3] / 255.f;
    float oa = sa + da * (1.f - sa);
    if (oa <= 0.f) return;
    float wd = da * (1.f - sa);
    for (int k = 0; k < 3; k++) {
        float v = (c[k] * sa + d[k] * wd) / oa;
        d[k] = (uint8_t)std::lround(std::max(0.f, std::min(255.f, v)));
    }
    d[3] = (uint8_t)std::lround(oa * 255.f);
}

void fill_rect(Image& img, const Rect& r, const uint8_t c[4]) {
    ensure_rgba(img);
    int x0 = std::max(0, r.x), y0 = std::max(0, r.y), x1 = std::min(img.w, r.x1()), y1 = std::min(img.h, r.y1());
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) blend_pixel(img, x, y, c, 1.f);
}

void stroke_rect(Image& img, const Rect& r, int t, const uint8_t c[4]) {
    if (t <= 0 || r.w <= 0 || r.h <= 0) return;
    t = std::min(t, std::min(r.w, r.h) / 2 + 1);
    fill_rect(img, Rect{r.x, r.y, r.w, t}, c);
    fill_rect(img, Rect{r.x, r.y1() - t, r.w, t}, c);
    fill_rect(img, Rect{r.x, r.y + t, t, r.h - 2 * t}, c);
    fill_rect(img, Rect{r.x1() - t, r.y + t, t, r.h - 2 * t}, c);
}

void composite_over(Image& dst, const Image& src0, int x0, int y0, float opacity) {
    ensure_rgba(dst);
    const Image& src = src0.format == PixelFormat::RGBA8 ? src0 : to_rgba8(src0);
    for (int y = 0; y < src.h; y++) {
        int dy = y0 + y;
        if (dy < 0 || dy >= dst.h) continue;
        for (int x = 0; x < src.w; x++) {
            int dx = x0 + x;
            if (dx < 0 || dx >= dst.w) continue;
            blend_pixel(dst, dx, dy, src.px(x, y), opacity);
        }
    }
}

namespace {
struct Tap { int i; float w; };
// Separable resampling weights: tent (bilinear) when enlarging, box coverage when shrinking.
std::vector<std::vector<Tap>> resample_weights(int sn, int dn) {
    std::vector<std::vector<Tap>> W(dn);
    double f = (double)sn / dn;
    for (int d = 0; d < dn; d++) {
        if (f <= 1.0) {
            double s = (d + 0.5) * f - 0.5;
            int i0 = (int)std::floor(s);
            double t = s - i0;
            int a = std::max(0, std::min(sn - 1, i0)), b = std::max(0, std::min(sn - 1, i0 + 1));
            W[d].push_back({a, (float)(1 - t)});
            W[d].push_back({b, (float)t});
        } else {
            double s0 = d * f, s1 = (d + 1) * f;
            for (int i = (int)std::floor(s0); i < (int)std::ceil(s1) && i < sn; i++) {
                double w = std::min(s1, (double)i + 1) - std::max(s0, (double)i);
                if (w > 0) W[d].push_back({i, (float)(w / f)});
            }
        }
    }
    return W;
}
}  // namespace

Image resize_rgba(const Image& src0, int w, int h) {
    const Image& src = src0.format == PixelFormat::RGBA8 ? src0 : to_rgba8(src0);
    Image out(std::max(1, w), std::max(1, h), PixelFormat::RGBA8);
    if (!src.valid()) return out;
    if (w == src.w && h == src.h) return src;
    auto wx = resample_weights(src.w, out.w), wy = resample_weights(src.h, out.h);
    std::vector<float> pm((size_t)src.w * src.h * 4), tmp((size_t)out.w * src.h * 4, 0.f);
    for (size_t i = 0; i < (size_t)src.w * src.h; i++) {
        float a = src.data8[i * 4 + 3] / 255.f;
        for (int k = 0; k < 3; k++) pm[i * 4 + k] = src.data8[i * 4 + k] * a;
        pm[i * 4 + 3] = a;
    }
    for (int y = 0; y < src.h; y++)
        for (int x = 0; x < out.w; x++) {
            float* t = &tmp[((size_t)y * out.w + x) * 4];
            for (const Tap& tp : wx[x]) {
                const float* s = &pm[((size_t)y * src.w + tp.i) * 4];
                for (int k = 0; k < 4; k++) t[k] += tp.w * s[k];
            }
        }
    for (int y = 0; y < out.h; y++)
        for (int x = 0; x < out.w; x++) {
            float acc[4] = {0, 0, 0, 0};
            for (const Tap& tp : wy[y]) {
                const float* s = &tmp[((size_t)tp.i * out.w + x) * 4];
                for (int k = 0; k < 4; k++) acc[k] += tp.w * s[k];
            }
            uint8_t* d = out.px(x, y);
            float a = std::max(0.f, std::min(1.f, acc[3]));
            d[3] = (uint8_t)std::lround(a * 255.f);
            for (int k = 0; k < 3; k++) d[k] = a > 0 ? (uint8_t)std::lround(std::max(0.f, std::min(255.f, acc[k] / a))) : 0;
        }
    return out;
}

// ------------------------------------------------------------------ font
namespace {
struct Glyph {
    int w = 0, h = 0, x0 = 0, y0 = 0;
    std::vector<uint8_t> bmp;
};
struct FontState {
    bool ok = false;
    stbtt_fontinfo info;
    int ascent = 0, descent = 0, lineGap = 0;
    std::mutex mu;
    std::map<uint64_t, Glyph> cache;
    FontState() {
        std::memset(&info, 0, sizeof info);
        int off = stbtt_GetFontOffsetForIndex(kDvFontTtf, 0);
        if (off >= 0 && stbtt_InitFont(&info, kDvFontTtf, off)) {
            ok = true;
            stbtt_GetFontVMetrics(&info, &ascent, &descent, &lineGap);
        }
    }
};
FontState& font() {
    static FontState f;
    return f;
}

std::vector<uint32_t> utf8_decode(const std::string& s) {
    std::vector<uint32_t> cps;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        int n = c < 0x80 ? 0 : (c >= 0xC2 && c < 0xE0) ? 1 : (c >= 0xE0 && c < 0xF0) ? 2 : (c >= 0xF0 && c < 0xF5) ? 3 : -1;
        uint32_t cp = n == 0 ? c : n == 1 ? (c & 31u) : n == 2 ? (c & 15u) : (c & 7u);
        bool ok = n >= 0 && i + (size_t)n < s.size() + (n == 0 ? 1 : 0) && i + (size_t)n <= s.size() - 1;
        for (int k = 1; ok && k <= n; k++) {
            unsigned char t = (unsigned char)s[i + k];
            if ((t & 0xC0) != 0x80) ok = false;
            else cp = (cp << 6) | (t & 0x3Fu);
        }
        if (!ok) {  // invalid UTF-8: take the byte as Latin-1
            cps.push_back(c);
            i++;
            continue;
        }
        cps.push_back(cp);
        i += 1 + (size_t)n;
    }
    return cps;
}

struct Metrics {
    float scale;
    int ascent, descent, lineHeight;
};
Metrics metrics(float px) {
    FontState& f = font();
    Metrics m;
    m.scale = f.ok ? stbtt_ScaleForPixelHeight(&f.info, std::max(1.f, px)) : 1.f;
    m.ascent = (int)std::lround(f.ascent * m.scale);
    m.descent = (int)std::lround(f.descent * m.scale);  // negative
    m.lineHeight = std::max(1, (int)std::lround((f.ascent - f.descent + f.lineGap) * m.scale));
    return m;
}

int glyph_index(uint32_t cp) {
    FontState& f = font();
    int g = stbtt_FindGlyphIndex(&f.info, (int)cp);
    if (g == 0 && cp != ' ') g = stbtt_FindGlyphIndex(&f.info, '?');
    return g;
}

const Glyph& glyph(int gi, float px, int sub) {
    FontState& f = font();
    uint64_t key = ((uint64_t)(uint32_t)gi << 40) | ((uint64_t)(uint32_t)std::lround(px * 64) << 4) | (uint64_t)sub;
    std::lock_guard<std::mutex> lk(f.mu);
    auto it = f.cache.find(key);
    if (it != f.cache.end()) return it->second;
    Glyph g;
    float sc = stbtt_ScaleForPixelHeight(&f.info, std::max(1.f, px));
    float sx = sub / 4.f;
    int x0, y0, x1, y1;
    stbtt_GetGlyphBitmapBoxSubpixel(&f.info, gi, sc, sc, sx, 0.f, &x0, &y0, &x1, &y1);
    g.w = std::max(0, x1 - x0);
    g.h = std::max(0, y1 - y0);
    g.x0 = x0;
    g.y0 = y0;
    if (g.w > 0 && g.h > 0) {
        g.bmp.assign((size_t)g.w * g.h, 0);
        stbtt_MakeGlyphBitmapSubpixel(&f.info, g.bmp.data(), g.w, g.h, g.w, sc, sc, sx, 0.f, gi);
    }
    if (f.cache.size() > 20000) f.cache.clear();
    return f.cache.emplace(key, std::move(g)).first->second;
}

float line_advance_width(const std::vector<uint32_t>& cps, float px) {
    FontState& f = font();
    if (!f.ok) return 0;
    float sc = stbtt_ScaleForPixelHeight(&f.info, std::max(1.f, px));
    float pen = 0;
    int prev = -1;
    for (uint32_t cp : cps) {
        int gi = glyph_index(cp);
        if (prev >= 0) pen += stbtt_GetGlyphKernAdvance(&f.info, prev, gi) * sc;
        int adv, lsb;
        stbtt_GetGlyphHMetrics(&f.info, gi, &adv, &lsb);
        pen += adv * sc;
        prev = gi;
    }
    return pen;
}

int line_width(const std::string& s, float px) { return (int)std::ceil(line_advance_width(utf8_decode(s), px) - 1e-4f); }

std::vector<std::string> split_lines(const std::string& s) {
    std::vector<std::string> r;
    size_t a = 0;
    while (true) {
        size_t b = s.find('\n', a);
        r.push_back(s.substr(a, b == std::string::npos ? std::string::npos : b - a));
        if (b == std::string::npos) break;
        a = b + 1;
    }
    return r;
}

// Rasterize one line into a coverage buffer at integer offset (ox, baselineY).
void raster_line(const std::string& s, float px, std::vector<float>& cov, int cw, int ch, int ox, int baseY) {
    FontState& f = font();
    if (!f.ok) return;
    float sc = stbtt_ScaleForPixelHeight(&f.info, std::max(1.f, px));
    float pen = 0;
    int prev = -1;
    for (uint32_t cp : utf8_decode(s)) {
        int gi = glyph_index(cp);
        if (prev >= 0) pen += stbtt_GetGlyphKernAdvance(&f.info, prev, gi) * sc;
        int ip = (int)std::floor(pen);
        int sub = (int)std::floor((pen - ip) * 4.f);
        if (sub > 3) sub = 3;
        const Glyph& g = glyph(gi, px, sub);
        for (int y = 0; y < g.h; y++) {
            int yy = baseY + g.y0 + y;
            if (yy < 0 || yy >= ch) continue;
            for (int x = 0; x < g.w; x++) {
                int xx = ox + ip + g.x0 + x;
                if (xx < 0 || xx >= cw) continue;
                float v = g.bmp[(size_t)y * g.w + x] / 255.f;
                float& c = cov[(size_t)yy * cw + xx];
                c = std::min(1.f, c + v);
            }
        }
        int adv, lsb;
        stbtt_GetGlyphHMetrics(&f.info, gi, &adv, &lsb);
        pen += adv * sc;
        prev = gi;
    }
}

Rect anchored(double x, double y, int w, int h, Anchor a) {
    double ox = x, oy = y;
    switch (a) {
    case Anchor::TopLeft: break;
    case Anchor::TopCenter: ox -= w / 2.0; break;
    case Anchor::TopRight: ox -= w; break;
    case Anchor::CenterLeft: oy -= h / 2.0; break;
    case Anchor::Center: ox -= w / 2.0; oy -= h / 2.0; break;
    case Anchor::CenterRight: ox -= w; oy -= h / 2.0; break;
    case Anchor::BottomLeft: oy -= h; break;
    case Anchor::BottomCenter: ox -= w / 2.0; oy -= h; break;
    case Anchor::BottomRight: ox -= w; oy -= h; break;
    }
    return Rect{(int)std::floor(ox + 0.5), (int)std::floor(oy + 0.5), w, h};
}
}  // namespace

bool annotate_font_ok() { return font().ok; }

TextMetrics measure_text(const std::string& s, float px) {
    TextMetrics t;
    Metrics m = metrics(px);
    auto lines = split_lines(s);
    for (auto& l : lines) t.width = std::max(t.width, line_width(l, px));
    t.lines = (int)lines.size();
    t.ascent = m.ascent;
    t.descent = m.descent;
    t.lineHeight = m.lineHeight;
    t.height = t.lines * m.lineHeight;
    return t;
}

std::vector<std::string> wrap_text(const std::string& s, float px, int maxWidth) {
    std::vector<std::string> out;
    for (const std::string& para : split_lines(s)) {
        if (maxWidth <= 0 || line_width(para, px) <= maxWidth) { out.push_back(para); continue; }
        std::vector<std::string> words;
        size_t a = 0;
        while (a < para.size()) {
            size_t b = para.find(' ', a);
            if (b == std::string::npos) b = para.size();
            if (b > a) words.push_back(para.substr(a, b - a));
            a = b + 1;
        }
        std::string cur;
        for (std::string w : words) {
            std::string cand = cur.empty() ? w : cur + " " + w;
            if (line_width(cand, px) <= maxWidth) { cur = cand; continue; }
            if (!cur.empty()) { out.push_back(cur); cur.clear(); }
            // break an over-long word at UTF-8 character boundaries
            while (line_width(w, px) > maxWidth) {
                size_t cut = 0, best = 0;
                while (cut < w.size()) {
                    size_t nx = cut + 1;
                    while (nx < w.size() && ((unsigned char)w[nx] & 0xC0) == 0x80) nx++;
                    if (line_width(w.substr(0, nx), px) > maxWidth) break;
                    best = nx;
                    cut = nx;
                }
                if (best == 0) {  // not even one character fits: emit it alone
                    best = 1;
                    while (best < w.size() && ((unsigned char)w[best] & 0xC0) == 0x80) best++;
                }
                out.push_back(w.substr(0, best));
                w = w.substr(best);
            }
            cur = w;
        }
        out.push_back(cur);
    }
    return out;
}

Rect draw_text(Image& img, double x, double y, const std::string& s, const TextStyle& st, Anchor anchor) {
    ensure_rgba(img);
    TextMetrics tm = measure_text(s, st.sizePx);
    Rect box = anchored(x, y, tm.width, tm.height, anchor);
    if (!font().ok || s.empty()) return box;
    int r = (int)std::ceil(std::max(0.f, st.haloPx));
    int pad = r + 2 + (int)std::ceil(st.sizePx * 0.25f);
    int cw = tm.width + 2 * pad, ch = tm.height + 2 * pad;
    std::vector<float> cov((size_t)cw * ch, 0.f);
    auto lines = split_lines(s);
    for (size_t i = 0; i < lines.size(); i++)
        raster_line(lines[i], st.sizePx, cov, cw, ch, pad, pad + (int)i * tm.lineHeight + tm.ascent);
    if (st.haloPx > 0) {
        std::vector<float> halo((size_t)cw * ch, 0.f);
        float hr = st.haloPx;
        for (int yy = 0; yy < ch; yy++)
            for (int xx = 0; xx < cw; xx++) {
                float m = 0;
                for (int dy = -r; dy <= r; dy++) {
                    int sy = yy + dy;
                    if (sy < 0 || sy >= ch) continue;
                    for (int dx = -r; dx <= r; dx++) {
                        int sx = xx + dx;
                        if (sx < 0 || sx >= cw) continue;
                        float wgt = std::max(0.f, std::min(1.f, hr + 0.5f - std::sqrt((float)(dx * dx + dy * dy))));
                        m = std::max(m, wgt * cov[(size_t)sy * cw + sx]);
                    }
                }
                halo[(size_t)yy * cw + xx] = m;
            }
        for (int yy = 0; yy < ch; yy++)
            for (int xx = 0; xx < cw; xx++)
                if (halo[(size_t)yy * cw + xx] > 0) blend_pixel(img, box.x - pad + xx, box.y - pad + yy, st.haloColor, halo[(size_t)yy * cw + xx]);
    }
    for (int yy = 0; yy < ch; yy++)
        for (int xx = 0; xx < cw; xx++)
            if (cov[(size_t)yy * cw + xx] > 0) blend_pixel(img, box.x - pad + xx, box.y - pad + yy, st.color, cov[(size_t)yy * cw + xx]);
    return box;
}

// ------------------------------------------------------------------ legend
static Rect place_box(int imgW, int imgH, int w, int h, Corner c, int ex, int ey, int margin) {
    switch (c) {
    case Corner::TopLeft: return Rect{margin, margin, w, h};
    case Corner::TopRight: return Rect{imgW - margin - w, margin, w, h};
    case Corner::BottomLeft: return Rect{margin, imgH - margin - h, w, h};
    case Corner::BottomRight: return Rect{imgW - margin - w, imgH - margin - h, w, h};
    case Corner::Explicit: return Rect{ex, ey, w, h};
    }
    return Rect{margin, margin, w, h};
}

LegendLayout layout_legend(int imgW, int imgH, const std::vector<LegendEntry>& entries, const LegendStyle& st) {
    LegendLayout L;
    float f = std::max(4.f, st.fontPx);
    float tf = st.titlePx > 0 ? st.titlePx : f * 1.15f;
    int pad = st.padding >= 0 ? st.padding : (int)std::lround(0.5f * f);
    int sw = st.swatchPx > 0 ? st.swatchPx : (int)std::lround(0.9f * f);
    int gap = std::max(2, (int)std::lround(0.4f * f));
    int maxW = st.maxWidth > 0 ? st.maxWidth : std::max((int)(4 * f), (int)(imgW * 0.45));
    Metrics m = metrics(f), mt = metrics(tf);
    L.lineHeight = m.lineHeight;
    L.titleLineHeight = mt.lineHeight;
    int vw = 0;
    for (auto& e : entries)
        if (!e.value.empty()) vw = std::max(vw, line_width(e.value, f));
    L.valueColumn = vw;
    int labelAvail = maxW - 2 * pad - sw - gap - (vw ? vw + gap : 0);
    labelAvail = std::max(labelAvail, (int)(3 * f));
    int labelW = 0;
    for (auto& e : entries) {
        auto lines = wrap_text(e.label, f, labelAvail);
        for (auto& l : lines) labelW = std::max(labelW, line_width(l, f));
        L.lines.push_back(lines);
    }
    int contentW = sw + gap + labelW + (vw ? gap + vw : 0);
    if (!st.title.empty()) {
        L.titleLines = wrap_text(st.title, tf, std::max(contentW, maxW - 2 * pad));
        for (auto& l : L.titleLines) contentW = std::max(contentW, line_width(l, tf));
    }
    int rowGap = std::max(1, (int)std::lround(0.2f * f));
    int h = pad;
    if (!L.titleLines.empty()) h += (int)L.titleLines.size() * L.titleLineHeight + gap;
    std::vector<int> rowTop;
    for (size_t i = 0; i < entries.size(); i++) {
        if (i) h += rowGap;
        rowTop.push_back(h);
        h += std::max<size_t>(1, L.lines[i].size()) * L.lineHeight;
    }
    h += pad;
    int w = contentW + 2 * pad;
    L.box = place_box(imgW, imgH, w, h, st.corner, st.x, st.y, st.margin);
    for (size_t i = 0; i < entries.size(); i++)
        L.swatches.push_back(Rect{L.box.x + pad, L.box.y + rowTop[i] + (L.lineHeight - sw) / 2, sw, sw});
    return L;
}

LegendLayout draw_legend(Image& img, const std::vector<LegendEntry>& entries, const LegendStyle& st) {
    ensure_rgba(img);
    LegendLayout L = layout_legend(img.w, img.h, entries, st);
    float f = std::max(4.f, st.fontPx);
    float tf = st.titlePx > 0 ? st.titlePx : f * 1.15f;
    int pad = st.padding >= 0 ? st.padding : (int)std::lround(0.5f * f);
    int gap = std::max(2, (int)std::lround(0.4f * f));
    uint8_t bg[4] = {st.background[0], st.background[1], st.background[2],
                     (uint8_t)std::lround(std::max(0.f, std::min(1.f, st.backgroundOpacity)) * 255.f)};
    fill_rect(img, L.box, bg);
    if (st.border) stroke_rect(img, L.box, st.borderPx, st.borderColor);
    TextStyle ts;
    ts.sizePx = f;
    std::memcpy(ts.color, st.textColor, 4);
    int y = L.box.y + pad;
    if (!L.titleLines.empty()) {
        TextStyle tt = ts;
        tt.sizePx = tf;
        for (auto& l : L.titleLines) {
            draw_text(img, L.box.x + pad, y, l, tt, Anchor::TopLeft);
            y += L.titleLineHeight;
        }
    }
    for (size_t i = 0; i < entries.size(); i++) {
        const Rect& sr = L.swatches[i];
        uint8_t sc[4] = {entries[i].color[0], entries[i].color[1], entries[i].color[2], 255};
        fill_rect(img, sr, sc);
        uint8_t edge[4] = {st.textColor[0], st.textColor[1], st.textColor[2], 160};
        stroke_rect(img, Rect{sr.x - 1, sr.y - 1, sr.w + 2, sr.h + 2}, 1, edge);
        int rowY = sr.y - (L.lineHeight - sr.h) / 2;
        int tx = sr.x1() + gap;
        for (size_t k = 0; k < L.lines[i].size(); k++)
            draw_text(img, tx, rowY + (int)k * L.lineHeight, L.lines[i][k], ts, Anchor::TopLeft);
        if (!entries[i].value.empty()) {
            TextStyle tv = ts;
            std::memcpy(tv.color, st.valueColor, 4);
            draw_text(img, L.box.x1() - pad, rowY, entries[i].value, tv, Anchor::TopRight);
        }
    }
    return L;
}

// ------------------------------------------------------------------ scale bar
double nice_scale_length_mm(double mmpp, int width, double frac, double maxFrac) {
    if (!(mmpp > 0) || width <= 0) return 0;
    double target = std::max(1e-9, frac * width * mmpp), maxLen = maxFrac * width * mmpp;
    double e = std::floor(std::log10(target));
    double best = 0, bestErr = 1e300;
    for (double ex = e - 1; ex <= e + 1; ex++)
        for (double m : {1.0, 2.0, 5.0}) {
            double c = m * std::pow(10.0, ex);
            if (c > maxLen * (1 + 1e-9)) continue;
            double er = std::fabs(std::log(c / target));
            if (er < bestErr - 1e-12) { bestErr = er; best = c; }
        }
    if (best == 0) {  // even the smallest candidate is too long: go down until it fits
        best = std::pow(10.0, e - 1);
        while (best > maxLen && best > 1e-6) best /= 10;
    }
    // remove floating noise (e.g. 0.30000000000000004)
    double p = std::pow(10.0, std::floor(std::log10(best)));
    return std::round(best / p) * p;
}

static std::string fmt_num(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.6g", v);
    return b;
}

std::string scale_label(double mm) {
    if (mm >= 10.0 - 1e-9) return fmt_num(mm / 10.0) + " cm";
    return fmt_num(mm) + " mm";
}

ScaleBarInfo draw_scale_bar(Image& img, double mmpp, const ScaleBarStyle& st) {
    ensure_rgba(img);
    ScaleBarInfo info;
    info.lengthMm = nice_scale_length_mm(mmpp, img.w, st.targetFraction);
    if (info.lengthMm <= 0) return info;
    info.lengthPx = std::max(1, (int)std::lround(info.lengthMm / mmpp));
    info.label = scale_label(info.lengthMm);
    int t = st.thicknessPx > 0 ? st.thicknessPx : std::max(2, (int)std::lround(st.fontPx / 4));
    int tickH = st.ticks ? std::max(3, (int)std::lround(t * 2.0)) : 0;
    int gap = std::max(2, (int)std::lround(st.fontPx * 0.2));
    TextMetrics tm = measure_text(info.label, st.fontPx);
    int boxW = std::max(info.lengthPx, tm.width), boxH = tm.height + gap + tickH + t;
    Rect box = place_box(img.w, img.h, boxW, boxH, st.corner, st.x, st.y - tm.height - gap - tickH, st.margin);
    int x0 = box.x;
    if (st.corner == Corner::BottomRight || st.corner == Corner::TopRight) x0 = box.x1() - info.lengthPx;
    int by = box.y1() - t;
    info.barX0 = x0;
    info.barY0 = by;
    info.barThickness = t;
    info.box = box;
    std::vector<Rect> parts;
    parts.push_back(Rect{x0, by, info.lengthPx, t});
    if (st.ticks) {
        int tw = std::max(1, std::min(t, info.lengthPx / 4));
        parts.push_back(Rect{x0, by - tickH, tw, tickH});
        parts.push_back(Rect{x0 + info.lengthPx - tw, by - tickH, tw, tickH});
        int mh = std::max(2, tickH * 2 / 3);
        parts.push_back(Rect{x0 + info.lengthPx / 2 - tw / 2, by - mh, tw, mh});
    }
    if (st.halo) {
        // halo: union of the parts grown by one pixel, drawn once per pixel
        Rect hb{box.x - 2, box.y - 2, box.w + 4, box.h + 4};
        std::vector<uint8_t> mask((size_t)hb.w * hb.h, 0);
        for (const Rect& r : parts)
            for (int y = r.y - 1; y < r.y1() + 1; y++)
                for (int x = r.x - 1; x < r.x1() + 1; x++) {
                    int mx = x - hb.x, my = y - hb.y;
                    if (mx >= 0 && my >= 0 && mx < hb.w && my < hb.h) mask[(size_t)my * hb.w + mx] = 1;
                }
        for (const Rect& r : parts)
            for (int y = r.y; y < r.y1(); y++)
                for (int x = r.x; x < r.x1(); x++) {
                    int mx = x - hb.x, my = y - hb.y;
                    if (mx >= 0 && my >= 0 && mx < hb.w && my < hb.h) mask[(size_t)my * hb.w + mx] = 0;
                }
        for (int y = 0; y < hb.h; y++)
            for (int x = 0; x < hb.w; x++)
                if (mask[(size_t)y * hb.w + x]) blend_pixel(img, hb.x + x, hb.y + y, st.haloColor, 1.f);
    }
    for (const Rect& r : parts) {
        // parts may overlap (ticks inside the bar span); draw each pixel once
        for (int y = r.y; y < r.y1(); y++)
            for (int x = r.x; x < r.x1(); x++) {
                bool seen = false;
                for (const Rect& q : parts) {
                    if (&q == &r) break;
                    if (q.contains(x, y)) { seen = true; break; }
                }
                if (!seen) blend_pixel(img, x, y, st.color, 1.f);
            }
    }
    TextStyle ts;
    ts.sizePx = st.fontPx;
    std::memcpy(ts.color, st.color, 4);
    if (st.halo) { ts.haloPx = 1.5f; std::memcpy(ts.haloColor, st.haloColor, 4); }
    draw_text(img, x0 + info.lengthPx / 2.0, box.y, info.label, ts, Anchor::TopCenter);
    return info;
}

// ------------------------------------------------------------------ orientation letters
std::string patient_direction_letters(const Vec3& d0, double secondary) {
    Vec3 d = d0.normalized();
    const char pos[3] = {'L', 'P', 'S'}, neg[3] = {'R', 'A', 'I'};
    int ord[3] = {0, 1, 2};
    std::stable_sort(ord, ord + 3, [&](int a, int b) { return std::fabs(d[a]) > std::fabs(d[b]); });
    std::string s;
    if (std::fabs(d[ord[0]]) < 1e-12) return s;
    s += d[ord[0]] > 0 ? pos[ord[0]] : neg[ord[0]];
    if (std::fabs(d[ord[1]]) >= secondary) s += d[ord[1]] > 0 ? pos[ord[1]] : neg[ord[1]];
    return s;
}

OrientationLetters orientation_letters(const Vec3& r, const Vec3& u, double secondary) {
    OrientationLetters o;
    o.right = patient_direction_letters(r, secondary);
    o.left = patient_direction_letters(-r, secondary);
    o.top = patient_direction_letters(u, secondary);
    o.bottom = patient_direction_letters(-u, secondary);
    return o;
}

OrientationLetters draw_orientation_labels(Image& img, const Vec3& r, const Vec3& u, const OrientationLabelStyle& st,
                                           std::vector<Rect>* rects) {
    ensure_rgba(img);
    OrientationLetters o = orientation_letters(r, u, st.secondary);
    TextStyle ts;
    ts.sizePx = st.fontPx;
    std::memcpy(ts.color, st.color, 4);
    ts.haloPx = st.haloPx;
    std::memcpy(ts.haloColor, st.haloColor, 4);
    Rect a = draw_text(img, st.margin, img.h / 2.0, o.left, ts, Anchor::CenterLeft);
    Rect b = draw_text(img, img.w - st.margin, img.h / 2.0, o.right, ts, Anchor::CenterRight);
    Rect c = draw_text(img, img.w / 2.0, st.margin, o.top, ts, Anchor::TopCenter);
    Rect d = draw_text(img, img.w / 2.0, img.h - st.margin, o.bottom, ts, Anchor::BottomCenter);
    if (rects) *rects = {a, b, c, d};
    return o;
}

// ------------------------------------------------------------------ orientation cube
ViewRotation view_rotation(const Vec3& r0, const Vec3& u0) {
    Vec3 r = r0.normalized();
    Vec3 u = (u0 - r * u0.dot(r)).normalized();
    Vec3 b = r.cross(u);
    ViewRotation v;
    for (int k = 0; k < 3; k++) { v.m[0][k] = r[k]; v.m[1][k] = u[k]; v.m[2][k] = b[k]; }
    return v;
}

namespace {
struct CubeFace {
    Vec3 n, up;
    const char* letter;
    int axis;
};
const CubeFace kFaces[6] = {
    {Vec3(1, 0, 0), Vec3(0, 0, 1), "L", 0},  {Vec3(-1, 0, 0), Vec3(0, 0, 1), "R", 0},
    {Vec3(0, 1, 0), Vec3(0, 0, 1), "P", 1},  {Vec3(0, -1, 0), Vec3(0, 0, 1), "A", 1},
    {Vec3(0, 0, 1), Vec3(0, -1, 0), "S", 2}, {Vec3(0, 0, -1), Vec3(0, -1, 0), "I", 2},
};
Vec3 rot(const ViewRotation& v, const Vec3& p) {
    return Vec3(v.m[0][0] * p.x + v.m[0][1] * p.y + v.m[0][2] * p.z, v.m[1][0] * p.x + v.m[1][1] * p.y + v.m[1][2] * p.z,
                v.m[2][0] * p.x + v.m[2][1] * p.y + v.m[2][2] * p.z);
}
}  // namespace

std::vector<std::string> orientation_cube_visible_faces(const ViewRotation& v) {
    std::vector<std::pair<double, std::string>> f;
    for (const CubeFace& c : kFaces) {
        double z = rot(v, c.n).z;
        if (z > 1e-6) f.push_back({-z, c.letter});
    }
    std::sort(f.begin(), f.end());
    std::vector<std::string> r;
    for (auto& p : f) r.push_back(p.second);
    return r;
}

Rect draw_orientation_cube(Image& img, const ViewRotation& view, const OrientationCubeStyle& st) {
    ensure_rgba(img);
    int S = std::max(16, st.sizePx);
    Rect sq = place_box(img.w, img.h, S, S, st.corner, st.x, st.y, st.margin);
    const int SS = 4;  // supersampling factor
    int N = S * SS;
    std::vector<float> buf((size_t)N * N * 4, 0.f);  // premultiplied RGBA
    double k = 0.5 * N / 1.78;                       // unit cube half-diagonal sqrt(3) fits
    double cx = N / 2.0, cy = N / 2.0;
    // letter texture (coverage) rendered once per letter
    const int T = 64;
    std::map<std::string, std::vector<float>> tex;
    for (const CubeFace& c : kFaces) {
        std::vector<float> cov((size_t)T * T, 0.f);
        float px = T * 0.78f;
        TextMetrics tm = measure_text(c.letter, px);
        Metrics m = metrics(px);
        raster_line(c.letter, px, cov, T, T, (T - tm.width) / 2, (T - tm.height) / 2 + m.ascent);
        tex[c.letter] = cov;
    }
    // painter's algorithm: farthest face first, only faces turned toward the viewer
    std::vector<std::pair<double, int>> order;
    for (int i = 0; i < 6; i++) {
        double z = rot(view, kFaces[i].n).z;
        if (z > 1e-6) order.push_back({z, i});
    }
    std::sort(order.begin(), order.end());
    for (auto& oi : order) {
        const CubeFace& c = kFaces[oi.second];
        Vec3 r = c.up.cross(c.n);  // reading direction seen from outside
        // face point(a,b) = n - r + up + 2a r - 2b up, a,b in [0,1]
        Vec3 O3 = rot(view, c.n - r + c.up), U3 = rot(view, r * 2.0), V3 = rot(view, -c.up * 2.0);
        double ox = cx + k * O3.x, oy = cy - k * O3.y;
        double ux = k * U3.x, uy = -k * U3.y, vx = k * V3.x, vy = -k * V3.y;
        double det = ux * vy - uy * vx;
        if (std::fabs(det) < 1e-9) continue;
        double shade = st.ambient + (1.0 - st.ambient) * std::max(0.0, rot(view, c.n).z);
        const uint8_t* base = c.axis == 0 ? st.colorLR : c.axis == 1 ? st.colorAP : st.colorSI;
        double lu = std::sqrt(ux * ux + uy * uy), lv = std::sqrt(vx * vx + vy * vy);
        double ea = st.edgePx * SS / std::max(1e-9, lu), eb = st.edgePx * SS / std::max(1e-9, lv);
        const std::vector<float>& tx = tex[c.letter];
        double xs[4] = {ox, ox + ux, ox + vx, ox + ux + vx}, ys[4] = {oy, oy + uy, oy + vy, oy + uy + vy};
        int bx0 = std::max(0, (int)std::floor(*std::min_element(xs, xs + 4))), bx1 = std::min(N - 1, (int)std::ceil(*std::max_element(xs, xs + 4)));
        int by0 = std::max(0, (int)std::floor(*std::min_element(ys, ys + 4))), by1 = std::min(N - 1, (int)std::ceil(*std::max_element(ys, ys + 4)));
        for (int y = by0; y <= by1; y++)
            for (int x = bx0; x <= bx1; x++) {
                double px = x + 0.5 - ox, py = y + 0.5 - oy;
                double a = (px * vy - py * vx) / det, b = (ux * py - uy * px) / det;
                if (a < 0 || a > 1 || b < 0 || b > 1) continue;
                float col[4];
                for (int q = 0; q < 3; q++) col[q] = (float)std::min(255.0, base[q] * shade) / 255.f;
                col[3] = 1.f;
                // letter
                double tu = a * T - 0.5, tv = b * T - 0.5;
                int iu = (int)std::floor(tu), iv = (int)std::floor(tv);
                double fu = tu - iu, fv = tv - iv;
                auto tget = [&](int u, int v) { return (u < 0 || v < 0 || u >= T || v >= T) ? 0.f : tx[(size_t)v * T + u]; };
                float lc = (float)((1 - fu) * (1 - fv) * tget(iu, iv) + fu * (1 - fv) * tget(iu + 1, iv) +
                                   (1 - fu) * fv * tget(iu, iv + 1) + fu * fv * tget(iu + 1, iv + 1));
                float la = lc * st.letterColor[3] / 255.f;
                for (int q = 0; q < 3; q++) col[q] = col[q] * (1 - la) + st.letterColor[q] / 255.f * la;
                // edges
                if (a < ea || a > 1 - ea || b < eb || b > 1 - eb) {
                    float eA = st.edgeColor[3] / 255.f;
                    for (int q = 0; q < 3; q++) col[q] = col[q] * (1 - eA) + st.edgeColor[q] / 255.f * eA;
                }
                float* d = &buf[((size_t)y * N + x) * 4];
                for (int q = 0; q < 3; q++) d[q] = col[q];  // opaque face replaces what is behind
                d[3] = 1.f;
            }
    }
    float op = std::max(0.f, std::min(1.f, st.opacity));
    for (int y = 0; y < S; y++)
        for (int x = 0; x < S; x++) {
            float acc[4] = {0, 0, 0, 0};
            for (int sy = 0; sy < SS; sy++)
                for (int sx = 0; sx < SS; sx++) {
                    const float* p = &buf[((size_t)(y * SS + sy) * N + (x * SS + sx)) * 4];
                    for (int q = 0; q < 4; q++) acc[q] += p[q];
                }
            float a = acc[3] / (SS * SS);
            if (a <= 0) continue;
            uint8_t c[4];
            for (int q = 0; q < 3; q++) c[q] = (uint8_t)std::lround(std::min(1.f, acc[q] / acc[3]) * 255.f);
            c[3] = (uint8_t)std::lround(op * 255.f);
            blend_pixel(img, sq.x + x, sq.y + y, c, a);
        }
    return sq;
}

// ------------------------------------------------------------------ figure compositor
bool compose_figure(const std::vector<FigurePanel>& panels, const FigureLayout& L, Image& out, FigureResult* result,
                    std::string* err) {
    if (panels.empty()) {
        if (err) *err = "compose_figure: no panels";
        return false;
    }
    int n = (int)panels.size();
    int cols = L.cols, rows = L.rows;
    if (cols <= 0 && rows <= 0) { cols = (int)std::ceil(std::sqrt((double)n)); rows = (n + cols - 1) / cols; }
    else if (cols <= 0) cols = (n + rows - 1) / rows;
    else if (rows <= 0) rows = (n + cols - 1) / cols;
    if (rows * cols < n) {
        if (err) *err = "compose_figure: grid too small for the panels";
        return false;
    }
    int cw = L.cellW, chh = L.cellH;
    for (auto& p : panels) {
        if (!p.image.valid()) {
            if (err) *err = "compose_figure: invalid panel image";
            return false;
        }
        if (L.cellW <= 0) cw = std::max(cw, p.image.w);
        if (L.cellH <= 0) chh = std::max(chh, p.image.h);
    }
    bool anyTitle = false;
    for (auto& p : panels) anyTitle = anyTitle || !p.title.empty();
    int titleBand = anyTitle ? metrics(L.titlePx).lineHeight + (int)std::lround(L.titlePx * 0.3f) : 0;
    float ftp = L.figureTitlePx > 0 ? L.figureTitlePx : L.titlePx * 1.3f;
    int figTitleBand = L.figureTitle.empty() ? 0 : metrics(ftp).lineHeight + (int)std::lround(ftp * 0.4f);
    int gridW = cols * cw + (cols - 1) * L.gapPx, gridH = rows * (chh + titleBand) + (rows - 1) * L.gapPx;
    LegendLayout leg;
    bool hasLegend = !L.legend.empty() && L.legendPlacement != LegendPlacement::None;
    int extraW = 0, extraH = 0;
    if (hasLegend && L.legendPlacement != LegendPlacement::Overlay) {
        LegendStyle ls = L.legendStyle;
        ls.corner = Corner::Explicit;
        ls.x = ls.y = 0;
        if (ls.maxWidth <= 0) ls.maxWidth = L.legendPlacement == LegendPlacement::Right ? std::max(160, gridW / 3) : gridW;
        leg = layout_legend(gridW, gridH, L.legend, ls);
        if (L.legendPlacement == LegendPlacement::Right) extraW = L.gapPx + leg.box.w;
        else extraH = L.gapPx + leg.box.h;
    }
    int W = 2 * L.marginPx + gridW + extraW;
    int H = 2 * L.marginPx + figTitleBand + gridH + extraH;
    if (hasLegend && L.legendPlacement == LegendPlacement::Right)
        H = std::max(H, 2 * L.marginPx + figTitleBand + leg.box.h);
    out.allocate(W, H, PixelFormat::RGBA8);
    out.fill(L.background);
    FigureResult res;
    if (!L.figureTitle.empty()) {
        TextStyle ts;
        ts.sizePx = ftp;
        std::memcpy(ts.color, L.titleColor, 4);
        draw_text(out, W / 2.0, L.marginPx, L.figureTitle, ts, Anchor::TopCenter);
    }
    int gx = L.marginPx, gy = L.marginPx + figTitleBand;
    for (int i = 0; i < n; i++) {
        int r = i / cols, c = i % cols;
        int cellX = gx + c * (cw + L.gapPx), cellY = gy + r * (chh + titleBand + L.gapPx);
        const Image& src = panels[i].image;
        Image scaled;
        const Image* use = &src;
        int pw = src.w, ph = src.h;
        if (L.fitToCell && (pw != cw || ph != chh)) {
            double s = std::min((double)cw / pw, (double)chh / ph);
            pw = std::max(1, (int)std::lround(pw * s));
            ph = std::max(1, (int)std::lround(ph * s));
        } else {
            pw = std::min(pw, cw);
            ph = std::min(ph, chh);
        }
        if (pw != src.w || ph != src.h) {
            if (L.fitToCell) scaled = resize_rgba(src, pw, ph);
            else {  // crop the centre
                Image s8 = src.format == PixelFormat::RGBA8 ? src : to_rgba8(src);
                scaled.allocate(pw, ph, PixelFormat::RGBA8);
                int ox = (src.w - pw) / 2, oy = (src.h - ph) / 2;
                for (int y = 0; y < ph; y++) std::memcpy(scaled.px(0, y), s8.px(ox, oy + y), (size_t)pw * 4);
            }
            use = &scaled;
        }
        int px = cellX + (cw - pw) / 2, py = cellY + titleBand + (chh - ph) / 2;
        composite_over(out, *use, px, py, 1.f);
        res.panelRects.push_back(Rect{px, py, pw, ph});
        Rect tr{cellX, cellY, cw, titleBand};
        if (!panels[i].title.empty()) {
            TextStyle ts;
            ts.sizePx = L.titlePx;
            std::memcpy(ts.color, L.titleColor, 4);
            tr = draw_text(out, cellX + cw / 2.0, cellY + titleBand / 2.0, panels[i].title, ts, Anchor::Center);
        }
        res.titleRects.push_back(tr);
    }
    if (hasLegend) {
        LegendStyle ls = L.legendStyle;
        if (L.legendPlacement == LegendPlacement::Overlay) {
            leg = draw_legend(out, L.legend, ls);
        } else {
            ls.corner = Corner::Explicit;
            if (ls.maxWidth <= 0) ls.maxWidth = L.legendPlacement == LegendPlacement::Right ? std::max(160, gridW / 3) : gridW;
            if (L.legendPlacement == LegendPlacement::Right) { ls.x = gx + gridW + L.gapPx; ls.y = gy; }
            else { ls.x = gx; ls.y = gy + gridH + L.gapPx; }
            leg = draw_legend(out, L.legend, ls);
        }
        res.legendBox = leg.box;
    }
    if (result) *result = res;
    return true;
}

}  // namespace dicom
