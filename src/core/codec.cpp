// codec.cpp - pixel decoding: native, JPEG lossless, RLE, baseline JPEG; GDCM dispatch.
#include "codec.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "codec_internal.h"
#include "jpeg_baseline.h"
#include "jpeg_lossless.h"
#include "rle.h"

namespace dicom {

namespace {

bool is_native_ts(const std::string& t) {
    return t == ts::ImplicitLE || t == ts::ExplicitLE || t == ts::DeflatedExplicitLE ||
           t == ts::ExplicitBE;
}
bool is_lossless_ts(const std::string& t) { return t == ts::JPEGLosslessSV1 || t == ts::JPEGLossless; }
bool is_rle_ts(const std::string& t) { return t == ts::RLELossless; }
bool is_baseline_ts(const std::string& t) { return t == ts::JPEGBaseline; }
bool is_jpeg_family(const std::string& t) {
    return t.compare(0, 22, "1.2.840.10008.1.2.4.") == 0;  // JPEG, JPEG-LS, JPEG 2000, MPEG
}

bool setfail(std::string* err, const std::string& m) {
    if (err) *err = m;
    return false;
}

uint16_t rd16(const uint8_t* e, bool be) { return be ? (uint16_t)((e[0] << 8) | e[1]) : (uint16_t)((e[1] << 8) | e[0]); }
uint32_t rd32(const uint8_t* e, bool be) {
    return be ? ((uint32_t)e[0] << 24) | ((uint32_t)e[1] << 16) | ((uint32_t)e[2] << 8) | e[3]
              : ((uint32_t)e[3] << 24) | ((uint32_t)e[2] << 16) | ((uint32_t)e[1] << 8) | e[0];
}
uint64_t rd64le(const uint8_t* e) { return (uint64_t)rd32(e, false) | ((uint64_t)rd32(e + 4, false) << 32); }

// Raw stored bits -> stored value: shift out bits below the high bit window, mask to
// BitsStored and sign-extend when PixelRepresentation is 1.
struct Conv {
    uint32_t mask = 0xFFFF;
    uint32_t sign = 0;
    int shift = 0;
    void init(const PixelLayout& L) {
        mask = L.bitsStored >= 32 ? 0xFFFFFFFFu : ((1u << L.bitsStored) - 1u);
        sign = L.pixelRepresentation ? (1u << (L.bitsStored - 1)) : 0u;
        shift = L.highBit + 1 - L.bitsStored;
        if (shift < 0 || shift > 24) shift = 0;
    }
    inline float operator()(uint32_t raw) const {
        uint32_t v = (raw >> shift) & mask;
        if (sign && (v & sign)) return (float)((int64_t)v - ((int64_t)mask + 1));
        return (float)v;
    }
};

// Palette lookup tables (luminance per index).
struct Palette {
    std::vector<float> lum;
    int first = 0;
    bool load(const DicomDataset& ds, std::string* err) {
        const Tag desc[3] = {dcm::RedPaletteDescriptor, dcm::GreenPaletteDescriptor, dcm::BluePaletteDescriptor};
        const Tag data[3] = {dcm::RedPaletteData, dcm::GreenPaletteData, dcm::BluePaletteData};
        std::vector<float> ch[3];
        size_t n = 0;
        for (int c = 0; c < 3; c++) {
            const DicomElement* d = ds.find(desc[c]);
            const DicomElement* v = ds.find(data[c]);
            if (!d || !v || d->raw.size() < 6) return setfail(err, "PALETTE COLOR without (non-segmented) lookup tables");
            // descriptor: number of entries (0 = 65536), first mapped value, bits per entry
            size_t cnt = rd16(d->raw.data(), d->bigEndian);
            if (cnt == 0) cnt = 65536;
            int firstMapped = (int)rd16(d->raw.data() + 2, d->bigEndian);
            if (d->vr == "SS") firstMapped = (int16_t)firstMapped;
            int bits = rd16(d->raw.data() + 4, d->bigEndian);
            if (c == 0) {
                n = cnt;
                first = firstMapped;
            } else if (cnt != n) {
                return setfail(err, "PALETTE COLOR tables differ in length");
            }
            ch[c].resize(cnt);
            if (bits == 8 && v->raw.size() == cnt) {
                for (size_t i = 0; i < cnt; i++) ch[c][i] = v->raw[i];
            } else if (v->raw.size() >= cnt * 2) {
                for (size_t i = 0; i < cnt; i++) ch[c][i] = rd16(v->raw.data() + 2 * i, v->bigEndian);
            } else {
                return setfail(err, "PALETTE COLOR lookup table data too short");
            }
        }
        lum.resize(n);
        for (size_t i = 0; i < n; i++) lum[i] = rgb_luminance(ch[0][i], ch[1][i], ch[2][i]);
        return true;
    }
    float operator()(float idx) const {
        long i = (long)idx - first;
        if (i < 0) i = 0;
        if (i >= (long)lum.size()) i = (long)lum.size() - 1;
        return lum[(size_t)i];
    }
};

enum class ColorMode { Gray, Rgb, YbrTakeY, Palette, Mean };

ColorMode color_mode(const PixelLayout& L, bool decoderMadeRgb) {
    const std::string& pi = L.photometric;
    if (pi == "PALETTE COLOR") return ColorMode::Palette;
    if (L.samplesPerPixel == 1) return ColorMode::Gray;
    if (L.samplesPerPixel != 3) return ColorMode::Mean;
    if (pi == "RGB" || pi == "YBR_RCT" || pi == "YBR_ICT") return ColorMode::Rgb;
    if (pi.compare(0, 4, "YBR_") == 0) return decoderMadeRgb ? ColorMode::Rgb : ColorMode::YbrTakeY;
    return ColorMode::Rgb;
}

void color_warning(const PixelLayout& L, std::string* warn) {
    if (warn && L.isColor())
        *warn = "color image (" + (L.photometric.empty() ? std::string("unknown") : L.photometric) +
                ") converted to luminance";
}

// Reduce interleaved samples (stored values) of one frame to one value per pixel.
void reduce(const PixelLayout& L, ColorMode m, const Palette* pal, const float* s, size_t npix, float* out) {
    int spp = L.samplesPerPixel;
    switch (m) {
        case ColorMode::Gray:
            std::memcpy(out, s, npix * sizeof(float));
            break;
        case ColorMode::Palette:
            for (size_t i = 0; i < npix; i++) out[i] = (*pal)(s[i * spp]);
            break;
        case ColorMode::Rgb:
            for (size_t i = 0; i < npix; i++) out[i] = rgb_luminance(s[i * 3], s[i * 3 + 1], s[i * 3 + 2]);
            break;
        case ColorMode::YbrTakeY:
            for (size_t i = 0; i < npix; i++) out[i] = s[i * 3];
            break;
        case ColorMode::Mean:
            for (size_t i = 0; i < npix; i++) {
                float a = 0;
                for (int c = 0; c < spp; c++) a += s[i * spp + c];
                out[i] = a / (float)spp;
            }
            break;
    }
}

// Native frame: bytes of one frame -> stored values per pixel.
bool convert_native_frame(const PixelLayout& L, const Palette* pal, const uint8_t* q, size_t avail, bool be,
                          int planar, float* out, std::string* err) {
    size_t npix = (size_t)L.rows * L.cols;
    int spp = L.samplesPerPixel;
    int bps = L.bitsAllocated / 8;
    Conv cv;
    cv.init(L);
    if (L.photometric == "YBR_FULL_422" && spp == 3) {
        // two pixels share Cb/Cr: Y0 Y1 Cb Cr ...; luminance is Y.
        if (L.bitsAllocated != 8) return setfail(err, "YBR_FULL_422 with BitsAllocated != 8");
        size_t need = npix * 2;
        if (avail < need) return setfail(err, "pixel data shorter than expected");
        for (size_t i = 0; i < npix; i++) {
            size_t pair = i / 2, off = pair * 4 + (i & 1);
            out[i] = cv(q[off]);
        }
        return true;
    }
    size_t need = npix * spp * bps;
    if (avail < need) return setfail(err, "pixel data shorter than expected");
    std::vector<float> samp(npix * spp);
    for (size_t i = 0; i < npix; i++)
        for (int s = 0; s < spp; s++) {
            size_t idx = (spp == 1 || planar == 0) ? (i * spp + s) : ((size_t)s * npix + i);
            const uint8_t* e = q + idx * bps;
            uint32_t raw = bps == 1 ? e[0] : (bps == 2 ? rd16(e, be) : rd32(e, be));
            samp[i * spp + s] = cv(raw);
        }
    reduce(L, color_mode(L, false), pal, samp.data(), npix, out);
    return true;
}

}  // namespace

bool PixelLayout::isColor() const { return samplesPerPixel > 1 || photometric == "PALETTE COLOR"; }

bool codec_have_gdcm() {
#ifdef DV_HAVE_GDCM
    return true;
#else
    return false;
#endif
}

bool codec_is_builtin_syntax(const std::string& t) {
    return is_native_ts(t) || is_lossless_ts(t) || is_rle_ts(t) || is_baseline_ts(t);
}

bool codec_can_decode(const std::string& t, std::string* why) {
    if (codec_is_builtin_syntax(t) || codec_have_gdcm()) return true;
    if (why) {
        std::string n = transfer_syntax_name(t);
        *why = "transfer syntax " + n + (n != t ? " (" + t + ")" : std::string()) + " requires GDCM";
    }
    return false;
}

std::string codec_name(const std::string& t) {
    if (is_native_ts(t)) return "native";
    if (is_lossless_ts(t)) return "jpeg-lossless";
    if (is_rle_ts(t)) return "rle";
    if (is_baseline_ts(t)) return "jpeg-baseline";
    return codec_have_gdcm() ? "gdcm" : "unsupported";
}

bool read_pixel_layout(const DicomFile& f, PixelLayout& L, std::string* err) {
    L = PixelLayout();
    L.rows = f.intval(dcm::Rows);
    L.cols = f.intval(dcm::Columns);
    L.samplesPerPixel = std::max(1, f.intval(dcm::SamplesPerPixel, 1));
    L.bitsAllocated = f.intval(dcm::BitsAllocated, 16);
    L.bitsStored = f.intval(dcm::BitsStored, L.bitsAllocated);
    L.highBit = f.intval(dcm::HighBit, L.bitsStored - 1);
    L.pixelRepresentation = f.intval(dcm::PixelRepresentation, 0);
    L.planarConfiguration = f.intval(dcm::PlanarConfiguration, 0);
    L.photometric = f.str(dcm::PhotometricInterpretation);
    L.transferSyntax = f.transferSyntax();
    std::string nf = f.str(dcm::NumberOfFrames);
    L.frames = nf.empty() ? 1 : std::max(1, (int)std::atof(nf.c_str()));
    if (L.rows <= 0 || L.cols <= 0) return setfail(err, "missing Rows/Columns");
    if (L.bitsStored <= 0 || L.bitsStored > L.bitsAllocated || L.bitsStored > 32)
        return setfail(err, "bad BitsStored");
    return true;
}

bool frame_codestream(const DicomFile& f, int frame, int nframes, std::vector<uint8_t>& scratch,
                      const uint8_t*& data, size_t& n, std::string* err) {
    auto frs = f.fragments();
    if (frs.empty()) return setfail(err, "no pixel data fragments");
    if (frame < 0 || frame >= nframes) return setfail(err, "frame index out of range");
    auto join = [&](size_t a, size_t b) {
        if (b - a == 1) {
            data = frs[a].first;
            n = frs[a].second;
            return true;
        }
        scratch.clear();
        for (size_t i = a; i < b; i++) scratch.insert(scratch.end(), frs[i].first, frs[i].first + frs[i].second);
        data = scratch.data();
        n = scratch.size();
        return true;
    };
    // byte offset of every fragment item (item tag) relative to the first fragment item
    std::vector<uint64_t> itemOff(frs.size());
    for (size_t i = 0; i < frs.size(); i++) itemOff[i] = (uint64_t)(frs[i].first - frs[0].first);
    // 1) Extended Offset Table (one fragment per frame)
    const DicomElement* eot = f.find(dcm::ExtendedOffsetTable);
    const DicomElement* eotl = f.find(dcm::ExtendedOffsetTableLengths);
    if (eot && eotl && eot->raw.size() >= 8 * (size_t)nframes && eotl->raw.size() >= 8 * (size_t)nframes) {
        uint64_t off = rd64le(eot->raw.data() + 8 * frame), len = rd64le(eotl->raw.data() + 8 * frame);
        for (size_t i = 0; i < frs.size(); i++)
            if (itemOff[i] == off) {
                data = frs[i].first;
                n = (size_t)std::min<uint64_t>(len, frs[i].second);
                return true;
            }
        return setfail(err, "Extended Offset Table does not match the fragments");
    }
    if (nframes == 1) return join(0, frs.size());
    // 2) Basic Offset Table
    const std::vector<uint32_t>& bot = f.basicOffsetTable();
    if (bot.size() == (size_t)nframes) {
        bool mono = bot[0] == 0;
        for (size_t i = 1; i < bot.size() && mono; i++) mono = bot[i] > bot[i - 1];
        if (mono) {
            uint64_t lo = bot[frame], hi = frame + 1 < nframes ? bot[frame + 1] : UINT64_MAX;
            size_t a = frs.size(), b = frs.size();
            for (size_t i = 0; i < frs.size(); i++) {
                if (itemOff[i] >= lo && a == frs.size()) a = i;
                if (itemOff[i] >= hi) { b = i; break; }
            }
            if (a < b && itemOff[a] == lo) return join(a, b);
        }
    }
    // 3) one fragment per frame
    if (frs.size() == (size_t)nframes) return join((size_t)frame, (size_t)frame + 1);
    // 4) JPEG family: a frame starts with an SOI marker
    if (is_jpeg_family(f.transferSyntax())) {
        std::vector<size_t> starts;
        for (size_t i = 0; i < frs.size(); i++)
            if (frs[i].second >= 2 && frs[i].first[0] == 0xFF && frs[i].first[1] == 0xD8) starts.push_back(i);
        if (!starts.empty() && starts[0] == 0 && starts.size() == (size_t)nframes) {
            size_t a = starts[frame], b = frame + 1 < nframes ? starts[frame + 1] : frs.size();
            return join(a, b);
        }
    }
    return setfail(err, "cannot map " + std::to_string(frs.size()) + " fragments to " + std::to_string(nframes) +
                            " frames (no usable offset table)");
}

// Built-in decode of one frame. Precondition: syntax is built in.
static bool decode_builtin_frame(const DicomFile& f, const PixelLayout& L, const Palette* pal, int frame,
                                 float* out, std::string* err) {
    const std::string& tsu = L.transferSyntax;
    size_t npix = (size_t)L.rows * L.cols;
    int spp = L.samplesPerPixel;
    if (is_native_ts(tsu)) {
        size_t len = 0;
        const uint8_t* p = f.pixelData(len);
        if (!p) return setfail(err, "native pixel data missing");
        if (L.bitsAllocated != 8 && L.bitsAllocated != 16 && L.bitsAllocated != 32)
            return setfail(err, "unsupported BitsAllocated " + std::to_string(L.bitsAllocated));
        size_t frameBytes = (L.photometric == "YBR_FULL_422" && spp == 3)
                                ? npix * 2
                                : npix * spp * (size_t)(L.bitsAllocated / 8);
        size_t off = frameBytes * (size_t)frame;
        if (off + frameBytes > len) return setfail(err, "pixel data shorter than expected");
        return convert_native_frame(L, pal, p + off, len - off, f.bigEndian, L.planarConfiguration, out, err);
    }
    if (!f.isEncapsulated()) return setfail(err, "compressed transfer syntax but pixel data not encapsulated");
    std::vector<uint8_t> scratch;
    const uint8_t* cs = nullptr;
    size_t csn = 0;
    if (!frame_codestream(f, frame, L.frames, scratch, cs, csn, err)) return false;
    Conv cv;
    cv.init(L);
    if (is_lossless_ts(tsu)) {
        std::vector<uint16_t> px;
        int w, h, c, prec;
        if (!jpeg_lossless_decode(cs, csn, px, w, h, c, prec, err)) return false;
        if (w != L.cols || h != L.rows) return setfail(err, "JPEG dimensions differ from DICOM header");
        if (c != spp) return setfail(err, "JPEG component count differs from SamplesPerPixel");
        std::vector<float> samp(npix * spp);
        for (size_t i = 0; i < samp.size(); i++) samp[i] = cv((uint32_t)px[i]);
        // JPEG lossless keeps the color space as stored (no transform), so YBR stays YBR
        reduce(L, color_mode(L, false), pal, samp.data(), npix, out);
        return true;
    }
    if (is_rle_ts(tsu)) {
        std::vector<uint8_t> nat;
        if (!rle_decode_frame(cs, csn, L.rows, L.cols, spp, L.bitsAllocated, nat, err)) return false;
        PixelLayout L2 = L;
        if (L2.photometric == "YBR_FULL_422") L2.photometric = "YBR_FULL";  // RLE carries full-resolution chroma
        return convert_native_frame(L2, pal, nat.data(), nat.size(), false, 0, out, err);
    }
    if (is_baseline_ts(tsu)) {
        std::vector<uint8_t> px;
        int w, h, c;
        if (!jpeg_baseline_decode_luma(cs, csn, px, w, h, c, err, L.photometric == "RGB")) return false;
        if (w != L.cols || h != L.rows) return setfail(err, "JPEG dimensions differ from DICOM header");
        PixelLayout L8 = L;
        L8.bitsStored = std::min(8, L.bitsStored);
        L8.highBit = L8.bitsStored - 1;
        Conv c8;
        c8.init(L8);
        if (L.photometric == "PALETTE COLOR") {
            for (size_t i = 0; i < npix; i++) out[i] = (*pal)(c8(px[i]));
        } else {
            for (size_t i = 0; i < npix; i++) out[i] = c8(px[i]);
        }
        return true;
    }
    return setfail(err, "no built-in decoder for " + tsu);
}

#ifdef DV_HAVE_GDCM
// GDCM path: all frames, stored values, color reduced.
static bool decode_gdcm_stored(const std::string& path, const PixelLayout& Lfile, const Palette* pal,
                               std::vector<float>& out, int& frames, double* slope, double* inter,
                               std::string* err) {
    GdcmSamples g;
    if (!gdcm_decode_samples(path, g, err)) return false;
    PixelLayout L = Lfile;
    if (L.rows != g.rows || L.cols != g.cols) return setfail(err, "GDCM image size differs from the header");
    L.samplesPerPixel = g.spp;
    frames = g.frames;
    // JPEG-family decoders (libjpeg, OpenJPEG, CharLS) return RGB for YBR input.
    bool madeRgb = is_jpeg_family(L.transferSyntax);
    ColorMode m = color_mode(L, madeRgb);
    if (L.photometric == "YBR_FULL_422" && g.photometric == "YBR_FULL_422" && !madeRgb) m = ColorMode::YbrTakeY;
    size_t npix = (size_t)g.rows * g.cols;
    out.assign(npix * frames, 0.f);
    Conv cv;
    cv.init(L);
    std::vector<float> samp(npix * g.spp);
    for (int fr = 0; fr < frames; fr++) {
        const float* src = g.v.data() + (size_t)fr * npix * g.spp;
        for (size_t i = 0; i < samp.size(); i++) {
            float v = src[i];
            if (!g.isFloat) {
                // re-apply the stored-bits window (sign extension) on the integer sample
                int64_t iv = (int64_t)std::llround(v);
                v = cv((uint32_t)iv << cv.shift);
            }
            samp[i] = v;
        }
        reduce(L, m, pal, samp.data(), npix, out.data() + (size_t)fr * npix);
    }
    if (slope) *slope = g.slope;
    if (inter) *inter = g.intercept;
    return true;
}
#endif

static bool load_palette(const DicomFile& f, const PixelLayout& L, Palette& pal, std::string* err) {
    if (L.photometric != "PALETTE COLOR") return true;
    return pal.load(f, err);
}

bool decode_frame_stored(const DicomFile& f, int frame, std::vector<float>& out, std::string* err,
                         std::string* warn) {
    PixelLayout L;
    if (!read_pixel_layout(f, L, err)) return false;
    if (!f.hasPixelData()) return setfail(err, "no pixel data in file (loaded header only?)");
    if (frame < 0 || frame >= L.frames) return setfail(err, "frame index out of range");
    Palette pal;
    if (!load_palette(f, L, pal, err)) return false;
    color_warning(L, warn);
    size_t npix = (size_t)L.rows * L.cols;
    if (codec_is_builtin_syntax(L.transferSyntax)) {
        out.assign(npix, 0.f);
        return decode_builtin_frame(f, L, &pal, frame, out.data(), err);
    }
#ifdef DV_HAVE_GDCM
    if (f.path().empty()) return setfail(err, "GDCM decoding needs a file path");
    std::vector<float> all;
    int frames = 0;
    if (!decode_gdcm_stored(f.path(), L, &pal, all, frames, nullptr, nullptr, err)) return false;
    if (frame >= frames) return setfail(err, "frame index out of range (GDCM)");
    out.assign(all.begin() + (size_t)frame * npix, all.begin() + (size_t)(frame + 1) * npix);
    return true;
#else
    std::string why;
    codec_can_decode(L.transferSyntax, &why);
    return setfail(err, why);
#endif
}

bool decode_all_stored(const DicomFile& f, std::vector<float>& out, int& frames, std::string* err,
                       std::string* warn) {
    PixelLayout L;
    frames = 0;
    if (!read_pixel_layout(f, L, err)) return false;
    if (!f.hasPixelData()) return setfail(err, "no pixel data in file (loaded header only?)");
    Palette pal;
    if (!load_palette(f, L, pal, err)) return false;
    color_warning(L, warn);
    size_t npix = (size_t)L.rows * L.cols;
    if (codec_is_builtin_syntax(L.transferSyntax)) {
        frames = L.frames;
        out.assign(npix * frames, 0.f);
        for (int fr = 0; fr < frames; fr++)
            if (!decode_builtin_frame(f, L, &pal, fr, out.data() + (size_t)fr * npix, err)) return false;
        return true;
    }
#ifdef DV_HAVE_GDCM
    if (f.path().empty()) return setfail(err, "GDCM decoding needs a file path");
    return decode_gdcm_stored(f.path(), L, &pal, out, frames, nullptr, nullptr, err);
#else
    std::string why;
    codec_can_decode(L.transferSyntax, &why);
    return setfail(err, why);
#endif
}

// Rescale of a whole file: top level, else shared functional group, else identity.
static void file_rescale(const DicomFile& f, double& slope, double& inter) {
    slope = 1.0;
    inter = 0.0;
    const DicomDataset* src = &f;
    if (!f.has(dcm::RescaleSlope) && !f.has(dcm::RescaleIntercept)) {
        if (const DicomDataset* sh = f.seqItem(dcm::SharedFunctionalGroupsSequence, 0))
            if (const DicomDataset* pv = sh->seqItem(dcm::PixelValueTransformationSequence, 0)) src = pv;
    }
    slope = src->num(dcm::RescaleSlope, 0, 1.0);
    inter = src->num(dcm::RescaleIntercept, 0, 0.0);
    if (slope == 0.0 || !std::isfinite(slope)) slope = 1.0;
    if (!std::isfinite(inter)) inter = 0.0;
}

bool decode_pixels(const DicomFile& f, std::vector<float>& out, int& rows, int& cols, int& frames,
                   std::string* err, bool applyRescale) {
    rows = f.intval(dcm::Rows);
    cols = f.intval(dcm::Columns);
    frames = 0;
    if (!decode_all_stored(f, out, frames, err)) return false;
    if (applyRescale) {
        double slope, inter;
        file_rescale(f, slope, inter);
        if (slope != 1.0 || inter != 0.0)
            for (float& v : out) v = (float)((double)v * slope + inter);
    }
    return true;
}

bool decode_pixels_gdcm(const std::string& path, std::vector<float>& out, int& rows, int& cols, int& frames,
                        std::string* err, bool applyRescale) {
#ifdef DV_HAVE_GDCM
    DicomFile hdr;
    if (!hdr.load(path, true)) return setfail(err, "cannot parse header: " + hdr.error());
    PixelLayout L;
    if (!read_pixel_layout(hdr, L, err)) return false;
    Palette pal;
    if (!load_palette(hdr, L, pal, err)) return false;
    double slope = 1, inter = 0;
    if (!decode_gdcm_stored(path, L, &pal, out, frames, &slope, &inter, err)) return false;
    rows = L.rows;
    cols = L.cols;
    if (applyRescale) {
        if (slope == 0.0) slope = 1.0;
        if (slope != 1.0 || inter != 0.0)
            for (float& v : out) v = (float)((double)v * slope + inter);
    }
    return true;
#else
    (void)path;
    (void)out;
    (void)rows;
    (void)cols;
    (void)frames;
    (void)applyRescale;
    return setfail(err, "built without GDCM");
#endif
}

}  // namespace dicom
