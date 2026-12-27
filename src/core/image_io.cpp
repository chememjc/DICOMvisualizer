// image_io.cpp - PNG / JPEG / TIFF writers and readers (see image_io.h).
#include "image_io.h"

#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

// stb codecs: private (static) copies so they never clash with other translation units
// that compile their own implementation (render.cpp, the viewer, the CLI).
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#endif
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb/stb_image_write.h"
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#include "stb/stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace dicom {

static bool fail(std::string* err, const std::string& m) {
    if (err) *err = m;
    return false;
}

int pixel_format_channels(PixelFormat f) {
    switch (f) {
    case PixelFormat::Gray8: return 1;
    case PixelFormat::Gray16: return 1;
    case PixelFormat::RGB8: return 3;
    case PixelFormat::RGBA8: return 4;
    }
    return 4;
}

const char* pixel_format_name(PixelFormat f) {
    switch (f) {
    case PixelFormat::Gray8: return "gray8";
    case PixelFormat::Gray16: return "gray16";
    case PixelFormat::RGB8: return "rgb8";
    case PixelFormat::RGBA8: return "rgba8";
    }
    return "?";
}

void Image::allocate(int w_, int h_, PixelFormat f) {
    w = std::max(0, w_);
    h = std::max(0, h_);
    format = f;
    data8.clear();
    data16.clear();
    if (f == PixelFormat::Gray16) data16.assign((size_t)w * h, 0);
    else data8.assign((size_t)w * h * pixel_format_channels(f), 0);
}

bool Image::valid() const {
    if (w <= 0 || h <= 0) return false;
    if (format == PixelFormat::Gray16) return data16.size() == (size_t)w * h;
    return data8.size() == (size_t)w * h * channels();
}

void Image::fill(const uint8_t rgba[4]) {
    int c = channels();
    if (format == PixelFormat::Gray16) {
        std::fill(data16.begin(), data16.end(), (uint16_t)(rgba[0] * 257));
        return;
    }
    for (size_t i = 0; i < (size_t)w * h; i++)
        for (int k = 0; k < c; k++) data8[i * c + k] = c == 1 ? rgba[0] : rgba[k];
}

Image to_rgba8(const Image& in) {
    Image o(in.w, in.h, PixelFormat::RGBA8);
    size_t n = (size_t)in.w * in.h;
    for (size_t i = 0; i < n; i++) {
        uint8_t* d = &o.data8[i * 4];
        switch (in.format) {
        case PixelFormat::Gray8: d[0] = d[1] = d[2] = in.data8[i]; d[3] = 255; break;
        case PixelFormat::Gray16: d[0] = d[1] = d[2] = (uint8_t)(in.data16[i] >> 8); d[3] = 255; break;
        case PixelFormat::RGB8: d[0] = in.data8[i * 3]; d[1] = in.data8[i * 3 + 1]; d[2] = in.data8[i * 3 + 2]; d[3] = 255; break;
        case PixelFormat::RGBA8: std::memcpy(d, &in.data8[i * 4], 4); break;
        }
    }
    return o;
}

Image flatten_rgba(const Image& in, const uint8_t bg[3]) {
    Image src = in.format == PixelFormat::RGBA8 ? in : to_rgba8(in);
    Image o(in.w, in.h, PixelFormat::RGB8);
    size_t n = (size_t)in.w * in.h;
    for (size_t i = 0; i < n; i++) {
        const uint8_t* s = &src.data8[i * 4];
        int a = s[3];
        for (int k = 0; k < 3; k++) o.data8[i * 3 + k] = (uint8_t)((s[k] * a + bg[k] * (255 - a) + 127) / 255);
    }
    return o;
}

Image to_gray8(const Image& in) {
    Image o(in.w, in.h, PixelFormat::Gray8);
    size_t n = (size_t)in.w * in.h;
    for (size_t i = 0; i < n; i++) {
        switch (in.format) {
        case PixelFormat::Gray8: o.data8[i] = in.data8[i]; break;
        case PixelFormat::Gray16: o.data8[i] = (uint8_t)(in.data16[i] >> 8); break;
        case PixelFormat::RGB8:
        case PixelFormat::RGBA8: {
            int c = in.channels();
            const uint8_t* s = &in.data8[i * c];
            o.data8[i] = (uint8_t)std::lround(0.299 * s[0] + 0.587 * s[1] + 0.114 * s[2]);
            break;
        }
        }
    }
    return o;
}

static std::string lower_ext(const std::string& path) {
    size_t d = path.find_last_of('.');
    size_t s = path.find_last_of('/');
    if (d == std::string::npos || (s != std::string::npos && d < s)) return "";
    std::string e = path.substr(d + 1);
    for (auto& c : e) c = (char)std::tolower((unsigned char)c);
    return e;
}

ImageFileFormat image_format_from_path(const std::string& path) {
    std::string e = lower_ext(path);
    if (e == "png") return ImageFileFormat::PNG;
    if (e == "jpg" || e == "jpeg") return ImageFileFormat::JPEG;
    if (e == "tif" || e == "tiff") return ImageFileFormat::TIFF;
    return ImageFileFormat::Auto;
}

static bool write_file(const std::string& path, const std::vector<uint8_t>& d, std::string* err) {
    std::ofstream f(path, std::ios::binary);
    if (!f) return fail(err, "cannot write " + path);
    f.write((const char*)d.data(), (std::streamsize)d.size());
    f.close();
    return f ? true : fail(err, "write error " + path);
}

static bool read_file(const std::string& path, std::vector<uint8_t>& d, std::string* err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return fail(err, "cannot open " + path);
    f.seekg(0, std::ios::end);
    std::streamoff n = f.tellg();
    f.seekg(0);
    if (n < 0) return fail(err, "cannot read " + path);
    d.resize((size_t)n);
    f.read((char*)d.data(), n);
    return f ? true : fail(err, "read error " + path);
}

// Description / software text is kept 7-bit printable (anything else becomes '?').
static std::string clean_text(const std::string& s) {
    std::string r;
    for (char c : s) {
        unsigned char u = (unsigned char)c;
        r += (u >= 32 && u < 127) || u == '\n' ? c : '?';
    }
    return r;
}

// ------------------------------------------------------------------ PNG
static void put_be32(std::vector<uint8_t>& o, uint32_t v) {
    o.push_back((uint8_t)(v >> 24));
    o.push_back((uint8_t)(v >> 16));
    o.push_back((uint8_t)(v >> 8));
    o.push_back((uint8_t)v);
}

static void png_chunk(std::vector<uint8_t>& o, const char* type, const uint8_t* data, size_t n) {
    put_be32(o, (uint32_t)n);
    size_t start = o.size();
    o.insert(o.end(), type, type + 4);
    if (n) o.insert(o.end(), data, data + n);
    uLong crc = crc32(0L, Z_NULL, 0);
    crc = crc32(crc, &o[start], (uInt)(n + 4));
    put_be32(o, (uint32_t)crc);
}

static inline uint8_t paeth(int a, int b, int c) {
    int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
    if (pa <= pb && pa <= pc) return (uint8_t)a;
    return pb <= pc ? (uint8_t)b : (uint8_t)c;
}

bool encode_png(const Image& img, const ImageWriteOptions& opt, std::vector<uint8_t>& out, std::string* err) {
    if (!img.valid()) return fail(err, "png: invalid image");
    int ch = img.channels(), bps = img.is16() ? 2 : 1, bpp = ch * bps;
    size_t rowBytes = (size_t)img.w * bpp;
    // raw big-endian rows
    std::vector<uint8_t> raw(rowBytes * img.h);
    if (img.is16()) {
        for (size_t i = 0; i < (size_t)img.w * img.h; i++) {
            raw[i * 2] = (uint8_t)(img.data16[i] >> 8);
            raw[i * 2 + 1] = (uint8_t)(img.data16[i] & 255);
        }
    } else {
        std::memcpy(raw.data(), img.data8.data(), raw.size());
    }
    // adaptive filtering (minimum sum of absolute signed residuals)
    std::vector<uint8_t> filt((rowBytes + 1) * img.h);
    std::vector<uint8_t> cand[5];
    for (auto& c : cand) c.resize(rowBytes);
    std::vector<uint8_t> zero(rowBytes, 0);
    for (int y = 0; y < img.h; y++) {
        const uint8_t* cur = &raw[(size_t)y * rowBytes];
        const uint8_t* up = y ? &raw[(size_t)(y - 1) * rowBytes] : zero.data();
        for (size_t x = 0; x < rowBytes; x++) {
            int a = x >= (size_t)bpp ? cur[x - bpp] : 0, b = up[x], c = x >= (size_t)bpp ? up[x - bpp] : 0;
            cand[0][x] = cur[x];
            cand[1][x] = (uint8_t)(cur[x] - a);
            cand[2][x] = (uint8_t)(cur[x] - b);
            cand[3][x] = (uint8_t)(cur[x] - ((a + b) >> 1));
            cand[4][x] = (uint8_t)(cur[x] - paeth(a, b, c));
        }
        int best = 0;
        uint64_t bestSum = ~0ull;
        for (int f = 0; f < 5; f++) {
            uint64_t s = 0;
            for (size_t x = 0; x < rowBytes; x++) s += (uint64_t)std::abs((int)(int8_t)cand[f][x]);
            if (s < bestSum) { bestSum = s; best = f; }
        }
        uint8_t* d = &filt[(size_t)y * (rowBytes + 1)];
        d[0] = (uint8_t)best;
        std::memcpy(d + 1, cand[best].data(), rowBytes);
    }
    uLongf zn = compressBound((uLong)filt.size());
    std::vector<uint8_t> z(zn);
    if (compress2(z.data(), &zn, filt.data(), (uLong)filt.size(), std::max(0, std::min(9, opt.pngLevel))) != Z_OK)
        return fail(err, "png: zlib compression failed");
    z.resize(zn);

    out.clear();
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    out.insert(out.end(), sig, sig + 8);
    std::vector<uint8_t> ihdr;
    put_be32(ihdr, (uint32_t)img.w);
    put_be32(ihdr, (uint32_t)img.h);
    ihdr.push_back((uint8_t)(bps * 8));
    uint8_t ct = 0;
    if (img.format == PixelFormat::RGB8) ct = 2;
    if (img.format == PixelFormat::RGBA8) ct = 6;
    ihdr.push_back(ct);
    ihdr.push_back(0);
    ihdr.push_back(0);
    ihdr.push_back(0);
    png_chunk(out, "IHDR", ihdr.data(), ihdr.size());
    if (opt.pixelSizeMmX > 0 && opt.pixelSizeMmY > 0) {
        std::vector<uint8_t> p;
        put_be32(p, (uint32_t)std::lround(1000.0 / opt.pixelSizeMmX));
        put_be32(p, (uint32_t)std::lround(1000.0 / opt.pixelSizeMmY));
        p.push_back(1);  // metre
        png_chunk(out, "pHYs", p.data(), p.size());
    }
    auto text = [&](const char* key, const std::string& val) {
        if (val.empty()) return;
        std::string s = std::string(key) + '\0' + clean_text(val);
        png_chunk(out, "tEXt", (const uint8_t*)s.data(), s.size());
    };
    text("Description", opt.description);
    text("Software", opt.software);
    const size_t kIdat = 1 << 20;
    for (size_t o = 0; o < z.size() || o == 0; o += kIdat) {
        size_t n = std::min(kIdat, z.size() - o);
        png_chunk(out, "IDAT", z.data() + o, n);
        if (z.empty()) break;
    }
    png_chunk(out, "IEND", nullptr, 0);
    return true;
}

bool write_png_image(const std::string& path, const Image& img, const ImageWriteOptions& opt, std::string* err) {
    std::vector<uint8_t> d;
    if (!encode_png(img, opt, d, err)) return false;
    return write_file(path, d, err);
}

// ------------------------------------------------------------------ JPEG
static void jpg_sink(void* ctx, void* data, int size) {
    auto* v = (std::vector<uint8_t>*)ctx;
    v->insert(v->end(), (const uint8_t*)data, (const uint8_t*)data + size);
}

bool write_jpeg_image(const std::string& path, const Image& img, const ImageWriteOptions& opt, std::string* err) {
    if (!img.valid()) return fail(err, "jpeg: invalid image");
    Image tmp;
    const Image* src = &img;
    if (img.format == PixelFormat::RGBA8) {
        tmp = flatten_rgba(img, opt.flatten);
        src = &tmp;
    } else if (img.format == PixelFormat::Gray16) {
        tmp = to_gray8(img);
        src = &tmp;
    }
    std::vector<uint8_t> d;
    int q = std::max(1, std::min(100, opt.jpegQuality));
    if (!stbi_write_jpg_to_func(jpg_sink, &d, src->w, src->h, src->channels(), src->data8.data(), q))
        return fail(err, "jpeg: encoder failed");
    return write_file(path, d, err);
}

// ------------------------------------------------------------------ TIFF writer
namespace {
struct TiffEntry {
    uint16_t tag, type;
    uint32_t count;
    std::vector<uint8_t> data;  // little-endian payload
};
void le16(std::vector<uint8_t>& o, uint16_t v) { o.push_back((uint8_t)v); o.push_back((uint8_t)(v >> 8)); }
void le32(std::vector<uint8_t>& o, uint32_t v) { for (int i = 0; i < 4; i++) o.push_back((uint8_t)(v >> (8 * i))); }
void set_le32(std::vector<uint8_t>& o, size_t at, uint32_t v) { for (int i = 0; i < 4; i++) o[at + i] = (uint8_t)(v >> (8 * i)); }
TiffEntry t_short(uint16_t tag, std::initializer_list<uint16_t> v) {
    TiffEntry e{tag, 3, (uint32_t)v.size(), {}};
    for (uint16_t x : v) le16(e.data, x);
    return e;
}
TiffEntry t_shorts(uint16_t tag, const std::vector<uint16_t>& v) {
    TiffEntry e{tag, 3, (uint32_t)v.size(), {}};
    for (uint16_t x : v) le16(e.data, x);
    return e;
}
TiffEntry t_longs(uint16_t tag, const std::vector<uint32_t>& v) {
    TiffEntry e{tag, 4, (uint32_t)v.size(), {}};
    for (uint32_t x : v) le32(e.data, x);
    return e;
}
TiffEntry t_ascii(uint16_t tag, const std::string& s) {
    TiffEntry e{tag, 2, (uint32_t)s.size() + 1, {}};
    e.data.assign(s.begin(), s.end());
    e.data.push_back(0);
    return e;
}
TiffEntry t_rational(uint16_t tag, uint32_t num, uint32_t den) {
    TiffEntry e{tag, 5, 1, {}};
    le32(e.data, num);
    le32(e.data, den);
    return e;
}
// Best rational approximation with denominator up to 1e6 for a positive value.
void to_rational(double v, uint32_t& num, uint32_t& den) {
    den = 1;
    while (den < 1000000 && std::fabs(v * den - std::round(v * den)) > 1e-9 * v * den && v * den * 10 < 4.0e9)
        den *= 10;
    num = (uint32_t)std::llround(v * den);
    if (num == 0) { num = 1; den = 1000000; }
}
}  // namespace

bool encode_tiff(const Image& img, const ImageWriteOptions& opt, std::vector<uint8_t>& out, std::string* err) {
    if (!img.valid()) return fail(err, "tiff: invalid image");
    int spp = img.channels(), bps = img.is16() ? 16 : 8, bytesPerSample = bps / 8;
    size_t rowBytes = (size_t)img.w * spp * bytesPerSample;
    uint32_t rowsPerStrip = (uint32_t)std::max<size_t>(1, std::min<size_t>(img.h, 65536 / std::max<size_t>(1, rowBytes)));
    bool deflate = opt.tiffCompression == TiffCompression::Deflate;
    out.clear();
    out.push_back('I');
    out.push_back('I');
    le16(out, 42);
    le32(out, 0);  // IFD offset patched later
    std::vector<uint32_t> offsets, counts;
    std::vector<uint8_t> strip;
    for (uint32_t y0 = 0; y0 < (uint32_t)img.h; y0 += rowsPerStrip) {
        uint32_t rows = std::min<uint32_t>(rowsPerStrip, (uint32_t)img.h - y0);
        strip.resize(rows * rowBytes);
        for (uint32_t r = 0; r < rows; r++) {
            uint8_t* d = &strip[r * rowBytes];
            size_t y = y0 + r;
            if (img.is16()) {
                const uint16_t* s = &img.data16[y * img.w];
                std::vector<uint16_t> row(s, s + img.w);
                if (deflate)
                    for (int x = img.w - 1; x >= 1; x--) row[x] = (uint16_t)(row[x] - row[x - 1]);
                for (int x = 0; x < img.w; x++) { d[x * 2] = (uint8_t)row[x]; d[x * 2 + 1] = (uint8_t)(row[x] >> 8); }
            } else {
                std::memcpy(d, &img.data8[y * rowBytes], rowBytes);
                if (deflate)
                    for (size_t x = rowBytes - 1; x >= (size_t)spp; x--) d[x] = (uint8_t)(d[x] - d[x - spp]);
            }
        }
        if (out.size() & 1) out.push_back(0);
        offsets.push_back((uint32_t)out.size());
        if (deflate) {
            uLongf zn = compressBound((uLong)strip.size());
            size_t at = out.size();
            out.resize(at + zn);
            if (compress2(&out[at], &zn, strip.data(), (uLong)strip.size(), 6) != Z_OK)
                return fail(err, "tiff: zlib compression failed");
            out.resize(at + zn);
            counts.push_back((uint32_t)zn);
        } else {
            out.insert(out.end(), strip.begin(), strip.end());
            counts.push_back((uint32_t)strip.size());
        }
        if (out.size() > 0xFFFF0000ull) return fail(err, "tiff: image exceeds 4 GiB (BigTIFF not supported)");
    }
    std::vector<TiffEntry> E;
    E.push_back(t_longs(256, {(uint32_t)img.w}));
    E.push_back(t_longs(257, {(uint32_t)img.h}));
    E.push_back(t_shorts(258, std::vector<uint16_t>(spp, (uint16_t)bps)));
    E.push_back(t_short(259, {(uint16_t)(deflate ? 8 : 1)}));
    E.push_back(t_short(262, {(uint16_t)(spp >= 3 ? 2 : 1)}));
    std::string desc = clean_text(opt.description);
    if (!desc.empty()) E.push_back(t_ascii(270, desc));
    E.push_back(t_longs(273, offsets));
    E.push_back(t_short(277, {(uint16_t)spp}));
    E.push_back(t_longs(278, {rowsPerStrip}));
    E.push_back(t_longs(279, counts));
    uint32_t xn = 72, xd = 1, yn = 72, yd = 1;
    uint16_t unit = 2;
    if (opt.pixelSizeMmX > 0 && opt.pixelSizeMmY > 0) {
        to_rational(10.0 / opt.pixelSizeMmX, xn, xd);
        to_rational(10.0 / opt.pixelSizeMmY, yn, yd);
        unit = 3;
    }
    E.push_back(t_rational(282, xn, xd));
    E.push_back(t_rational(283, yn, yd));
    E.push_back(t_short(284, {1}));
    E.push_back(t_short(296, {unit}));
    std::string sw = clean_text(opt.software);
    if (!sw.empty()) E.push_back(t_ascii(305, sw));
    if (deflate) E.push_back(t_short(317, {2}));
    if (spp == 4) E.push_back(t_short(338, {2}));
    E.push_back(t_shorts(339, std::vector<uint16_t>(spp, 1)));
    std::sort(E.begin(), E.end(), [](const TiffEntry& a, const TiffEntry& b) { return a.tag < b.tag; });

    if (out.size() & 1) out.push_back(0);
    uint32_t ifd = (uint32_t)out.size();
    set_le32(out, 4, ifd);
    size_t extra = ifd + 2 + E.size() * 12 + 4;  // out-of-line values follow the IFD
    std::vector<uint8_t> ifdb, extb;
    le16(ifdb, (uint16_t)E.size());
    for (auto& e : E) {
        le16(ifdb, e.tag);
        le16(ifdb, e.type);
        le32(ifdb, e.count);
        if (e.data.size() <= 4) {
            std::vector<uint8_t> v = e.data;
            v.resize(4, 0);
            ifdb.insert(ifdb.end(), v.begin(), v.end());
        } else {
            if (extb.size() & 1) extb.push_back(0);
            le32(ifdb, (uint32_t)(extra + extb.size()));
            extb.insert(extb.end(), e.data.begin(), e.data.end());
        }
    }
    le32(ifdb, 0);  // no next IFD
    out.insert(out.end(), ifdb.begin(), ifdb.end());
    out.insert(out.end(), extb.begin(), extb.end());
    return true;
}

bool write_tiff_image(const std::string& path, const Image& img, const ImageWriteOptions& opt, std::string* err) {
    std::vector<uint8_t> d;
    if (!encode_tiff(img, opt, d, err)) return false;
    return write_file(path, d, err);
}

bool write_image(const std::string& path, const Image& img, const ImageWriteOptions& opt, std::string* err) {
    ImageFileFormat f = opt.format == ImageFileFormat::Auto ? image_format_from_path(path) : opt.format;
    switch (f) {
    case ImageFileFormat::PNG: return write_png_image(path, img, opt, err);
    case ImageFileFormat::JPEG: return write_jpeg_image(path, img, opt, err);
    case ImageFileFormat::TIFF: return write_tiff_image(path, img, opt, err);
    default: return fail(err, "unknown image format for " + path + " (use .png, .jpg or .tif)");
    }
}

// ------------------------------------------------------------------ TIFF reader
namespace {
struct TiffReader {
    const uint8_t* d;
    size_t n;
    bool be = false;
    bool ok = true;
    uint16_t u16(size_t at) {
        if (at + 2 > n) { ok = false; return 0; }
        return be ? (uint16_t)(d[at] << 8 | d[at + 1]) : (uint16_t)(d[at] | d[at + 1] << 8);
    }
    uint32_t u32(size_t at) {
        if (at + 4 > n) { ok = false; return 0; }
        return be ? ((uint32_t)d[at] << 24 | (uint32_t)d[at + 1] << 16 | (uint32_t)d[at + 2] << 8 | d[at + 3])
                  : ((uint32_t)d[at] | (uint32_t)d[at + 1] << 8 | (uint32_t)d[at + 2] << 16 | (uint32_t)d[at + 3] << 24);
    }
};
int type_size(int t) {
    switch (t) {
    case 1: case 2: case 6: case 7: return 1;
    case 3: case 8: return 2;
    case 4: case 9: case 11: return 4;
    case 5: case 10: case 12: return 8;
    }
    return 0;
}
}  // namespace

bool decode_tiff(const uint8_t* data, size_t size, Image& out, ImageMeta* meta, std::string* err) {
    TiffReader R{data, size};
    if (size < 8) return fail(err, "tiff: too short");
    if (data[0] == 'M' && data[1] == 'M') R.be = true;
    else if (!(data[0] == 'I' && data[1] == 'I')) return fail(err, "tiff: bad byte order mark");
    if (R.u16(2) != 42) return fail(err, "tiff: bad magic (BigTIFF not supported)");
    uint32_t ifd = R.u32(4);
    uint16_t ne = R.u16(ifd);
    if (!R.ok) return fail(err, "tiff: truncated IFD");
    uint32_t W = 0, H = 0, spp = 1, comp = 1, photo = 1, rps = 0xFFFFFFFFu, planar = 1, pred = 1, unit = 2;
    std::vector<uint32_t> bps, offs, cnts;
    double xres = 0, yres = 0;
    std::string desc, soft;
    for (uint16_t e = 0; e < ne; e++) {
        size_t at = ifd + 2 + (size_t)e * 12;
        uint16_t tag = R.u16(at), type = R.u16(at + 2);
        uint32_t cnt = R.u32(at + 4);
        int ts = type_size(type);
        if (!ts) continue;
        size_t bytes = (size_t)ts * cnt;
        size_t vat = bytes <= 4 ? at + 8 : R.u32(at + 8);
        if (vat + bytes > size) return fail(err, "tiff: tag value outside file");
        auto ints = [&]() {
            std::vector<uint32_t> v(cnt);
            for (uint32_t i = 0; i < cnt; i++) v[i] = type == 3 ? R.u16(vat + i * 2) : (ts == 1 ? data[vat + i] : R.u32(vat + i * 4));
            return v;
        };
        auto rat = [&]() { uint32_t a = R.u32(vat), b = R.u32(vat + 4); return b ? (double)a / b : 0.0; };
        auto str = [&]() { std::string s((const char*)data + vat, cnt); while (!s.empty() && s.back() == 0) s.pop_back(); return s; };
        switch (tag) {
        case 256: W = ints()[0]; break;
        case 257: H = ints()[0]; break;
        case 258: bps = ints(); break;
        case 259: comp = ints()[0]; break;
        case 262: photo = ints()[0]; break;
        case 270: desc = str(); break;
        case 273: offs = ints(); break;
        case 277: spp = ints()[0]; break;
        case 278: rps = ints()[0]; break;
        case 279: cnts = ints(); break;
        case 282: xres = rat(); break;
        case 283: yres = rat(); break;
        case 284: planar = ints()[0]; break;
        case 296: unit = ints()[0]; break;
        case 305: soft = str(); break;
        case 317: pred = ints()[0]; break;
        default: break;
        }
    }
    if (!R.ok) return fail(err, "tiff: truncated");
    if (!W || !H) return fail(err, "tiff: missing dimensions");
    if (bps.empty()) bps.assign(spp, 1);
    int bits = (int)bps[0];
    for (uint32_t b : bps)
        if ((int)b != bits) return fail(err, "tiff: mixed bits per sample unsupported");
    if (bits != 8 && bits != 16) return fail(err, "tiff: only 8/16-bit samples supported");
    if (planar != 1 && spp > 1) return fail(err, "tiff: planar configuration 2 unsupported");
    if (comp != 1 && comp != 8 && comp != 32946) return fail(err, "tiff: unsupported compression " + std::to_string(comp));
    PixelFormat pf;
    if (spp == 1) pf = bits == 16 ? PixelFormat::Gray16 : PixelFormat::Gray8;
    else if (spp == 3 && bits == 8) pf = PixelFormat::RGB8;
    else if (spp == 4 && bits == 8) pf = PixelFormat::RGBA8;
    else return fail(err, "tiff: unsupported sample layout");
    if (offs.size() != cnts.size() || offs.empty()) return fail(err, "tiff: bad strip tables");
    if (rps == 0 || rps > H) rps = H;
    size_t bpsBytes = bits / 8, rowBytes = (size_t)W * spp * bpsBytes;
    std::vector<uint8_t> raw(rowBytes * H);
    size_t nStrips = (H + rps - 1) / rps;
    if (offs.size() < nStrips) return fail(err, "tiff: too few strips");
    for (size_t s = 0; s < nStrips; s++) {
        size_t rows = std::min<size_t>(rps, H - s * rps);
        size_t want = rows * rowBytes;
        uint8_t* dst = &raw[s * rps * rowBytes];
        if ((size_t)offs[s] + cnts[s] > size) return fail(err, "tiff: strip outside file");
        if (comp == 1) {
            if (cnts[s] < want) return fail(err, "tiff: short strip");
            std::memcpy(dst, data + offs[s], want);
        } else {
            uLongf dn = (uLongf)want;
            if (uncompress(dst, &dn, data + offs[s], cnts[s]) != Z_OK || dn != want)
                return fail(err, "tiff: inflate failed");
        }
    }
    // byte order of 16-bit samples, then predictor
    std::vector<uint16_t> s16;
    if (bits == 16) {
        s16.resize((size_t)W * H * spp);
        for (size_t i = 0; i < s16.size(); i++)
            s16[i] = R.be ? (uint16_t)(raw[i * 2] << 8 | raw[i * 2 + 1]) : (uint16_t)(raw[i * 2] | raw[i * 2 + 1] << 8);
    }
    if (pred == 2) {
        for (size_t y = 0; y < H; y++) {
            if (bits == 16) {
                uint16_t* r = &s16[y * W * spp];
                for (size_t x = spp; x < (size_t)W * spp; x++) r[x] = (uint16_t)(r[x] + r[x - spp]);
            } else {
                uint8_t* r = &raw[y * rowBytes];
                for (size_t x = spp; x < rowBytes; x++) r[x] = (uint8_t)(r[x] + r[x - spp]);
            }
        }
    } else if (pred != 1) {
        return fail(err, "tiff: unsupported predictor");
    }
    out.allocate((int)W, (int)H, pf);
    if (bits == 16) out.data16 = s16;
    else out.data8 = raw;
    if (photo == 0 && spp == 1) {  // WhiteIsZero
        if (bits == 16) for (auto& v : out.data16) v = (uint16_t)(65535 - v);
        else for (auto& v : out.data8) v = (uint8_t)(255 - v);
    }
    if (meta) {
        *meta = ImageMeta();
        meta->description = desc;
        meta->software = soft;
        meta->bitsPerSample = bits;
        meta->samplesPerPixel = (int)spp;
        meta->compression = (int)comp;
        double perMm = unit == 3 ? 0.1 : (unit == 2 ? 1.0 / 25.4 : 0.0);
        if (perMm > 0 && xres > 0 && yres > 0) {
            meta->pixelSizeMmX = 1.0 / (xres * perMm);
            meta->pixelSizeMmY = 1.0 / (yres * perMm);
        }
    }
    return true;
}

// ------------------------------------------------------------------ readers
static void png_meta(const std::vector<uint8_t>& d, ImageMeta& m) {
    size_t p = 8;
    while (p + 12 <= d.size()) {
        uint32_t len = (uint32_t)d[p] << 24 | (uint32_t)d[p + 1] << 16 | (uint32_t)d[p + 2] << 8 | d[p + 3];
        std::string type((const char*)&d[p + 4], 4);
        if (p + 12 + (size_t)len > d.size()) break;
        const uint8_t* c = &d[p + 8];
        if (type == "IHDR" && len >= 13) {
            m.bitsPerSample = c[8];
            int ct = c[9];
            m.samplesPerPixel = ct == 0 ? 1 : ct == 2 ? 3 : ct == 4 ? 2 : ct == 6 ? 4 : 1;
        } else if (type == "pHYs" && len == 9 && c[8] == 1) {
            uint32_t x = (uint32_t)c[0] << 24 | (uint32_t)c[1] << 16 | (uint32_t)c[2] << 8 | c[3];
            uint32_t y = (uint32_t)c[4] << 24 | (uint32_t)c[5] << 16 | (uint32_t)c[6] << 8 | c[7];
            if (x && y) { m.pixelSizeMmX = 1000.0 / x; m.pixelSizeMmY = 1000.0 / y; }
        } else if (type == "tEXt") {
            std::string s((const char*)c, len);
            size_t z = s.find('\0');
            if (z != std::string::npos) {
                std::string k = s.substr(0, z), v = s.substr(z + 1);
                if (k == "Description") m.description = v;
                if (k == "Software") m.software = v;
            }
        } else if (type == "IEND") {
            break;
        }
        p += 12 + len;
    }
}

bool read_image(const std::string& path, Image& out, ImageMeta* meta, std::string* err) {
    std::vector<uint8_t> d;
    if (!read_file(path, d, err)) return false;
    if (d.size() >= 4 && ((d[0] == 'I' && d[1] == 'I') || (d[0] == 'M' && d[1] == 'M')))
        return decode_tiff(d.data(), d.size(), out, meta, err);
    ImageMeta m;
    bool isPng = d.size() > 8 && d[0] == 137 && d[1] == 'P';
    if (isPng) png_meta(d, m);
    int w = 0, h = 0, c = 0;
    if (isPng && stbi_is_16_bit_from_memory(d.data(), (int)d.size())) {
        int cc = 0;
        if (!stbi_info_from_memory(d.data(), (int)d.size(), &w, &h, &cc)) return fail(err, "cannot decode " + path);
        if (cc == 1) {
            stbi_us* p = stbi_load_16_from_memory(d.data(), (int)d.size(), &w, &h, &c, 1);
            if (!p) return fail(err, std::string("decode failed: ") + stbi_failure_reason());
            out.allocate(w, h, PixelFormat::Gray16);
            std::memcpy(out.data16.data(), p, (size_t)w * h * 2);
            stbi_image_free(p);
            if (meta) *meta = m;
            return true;
        }
    }
    if (!stbi_info_from_memory(d.data(), (int)d.size(), &w, &h, &c)) return fail(err, "cannot decode " + path);
    int want = c == 2 ? 4 : c;  // gray+alpha -> RGBA
    stbi_uc* p = stbi_load_from_memory(d.data(), (int)d.size(), &w, &h, &c, want);
    if (!p) return fail(err, std::string("decode failed: ") + stbi_failure_reason());
    PixelFormat pf = want == 1 ? PixelFormat::Gray8 : want == 3 ? PixelFormat::RGB8 : PixelFormat::RGBA8;
    out.allocate(w, h, pf);
    std::memcpy(out.data8.data(), p, out.data8.size());
    stbi_image_free(p);
    if (!isPng) {
        m.bitsPerSample = 8;
        m.samplesPerPixel = want;
    }
    if (meta) *meta = m;
    return true;
}

}  // namespace dicom
