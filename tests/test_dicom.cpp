// test_dicom.cpp - DICOM robustness tests: transfer syntaxes, pixel semantics, codecs,
// multi-frame, geometry (tilt, irregular, duplicates, mixed), filtering, ranking, large
// volumes, privacy, and real-data checks.
//
// Usage: test_dicom <case> [args]. Real-data cases return 77 (skip) when data is absent.
#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <random>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "compat.h"
#include "codec.h"
#include "dicom.h"
#include "dicom_filter.h"
#include "jpeg_baseline.h"
#include "rle.h"
#include "segment.h"
#include "series.h"
#include "volume.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb/stb_image_write.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#ifdef DV_HAVE_GDCM
#include <gdcmImageChangeTransferSyntax.h>
#include <gdcmImageReader.h>
#include <gdcmImageWriter.h>
#include <gdcmTrace.h>
#endif

namespace fs = std::filesystem;
using namespace dicom;

static int g_fail = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("CHECK FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            g_fail++;                                                            \
        }                                                                        \
    } while (0)
static const int SKIP = 77;
static std::vector<std::string> g_args;
// Set by ctest (tests/CMakeLists.txt); the real-data cases skip when they are unset or absent.
static std::string env_dir(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
}
static const std::string kLocal = env_dir("DV_LOCAL_DIR");
static const std::string kTestdata = env_dir("DV_TESTDATA_DIR");

static double now_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ============================================================ test-side DICOM writer
struct DS;
struct El {
    Tag tag = 0;
    std::string vr;
    std::string text;                 // text VRs
    std::vector<double> nums;         // binary numeric VRs (US SS UL SL FL FD)
    std::vector<uint8_t> bytes;       // OB / OW / UN raw bytes (written as is)
    std::vector<DS> items;            // SQ
    bool encaps = false;              // encapsulated pixel data
    std::vector<std::vector<uint8_t>> frags;
    std::vector<uint32_t> bot;
};
struct DS {
    std::vector<El> els;
    El& add(Tag t, const char* vr) {
        for (auto& e : els)
            if (e.tag == t) { e = El(); e.tag = t; e.vr = vr; return e; }
        els.push_back(El());
        els.back().tag = t;
        els.back().vr = vr;
        return els.back();
    }
    DS& s(Tag t, const char* vr, const std::string& v) { add(t, vr).text = v; return *this; }
    DS& n(Tag t, const char* vr, std::vector<double> v) { add(t, vr).nums = v; return *this; }
    DS& ds(Tag t, std::vector<double> v) {
        std::string r;
        for (size_t i = 0; i < v.size(); i++) {
            char b[32];
            std::snprintf(b, sizeof b, "%.10g", v[i]);
            if (i) r += '\\';
            r += b;
        }
        return s(t, "DS", r);
    }
    DS& is(Tag t, int v) { return s(t, "IS", std::to_string(v)); }
    DS& us(Tag t, int v) { return n(t, "US", {(double)v}); }
    DS& seq(Tag t, std::vector<DS> items) { add(t, "SQ").items = items; return *this; }
    DS& raw(Tag t, const char* vr, std::vector<uint8_t> b) { add(t, vr).bytes = b; return *this; }
    DS& encaps(std::vector<std::vector<uint8_t>> f, std::vector<uint32_t> bot = {}) {
        El& e = add(dcm::PixelData, "OB");
        e.encaps = true;
        e.frags = f;
        e.bot = bot;
        return *this;
    }
    DS& del(Tag t) {
        els.erase(std::remove_if(els.begin(), els.end(), [&](const El& e) { return e.tag == t; }), els.end());
        return *this;
    }
};

struct W {
    bool expl, be;
    std::vector<uint8_t> b;
    void w16(uint32_t v) {
        if (be) { b.push_back((v >> 8) & 255); b.push_back(v & 255); }
        else { b.push_back(v & 255); b.push_back((v >> 8) & 255); }
    }
    void w32(uint32_t v) {
        if (be) { w16(v >> 16); w16(v & 0xFFFF); }
        else { w16(v & 0xFFFF); w16(v >> 16); }
    }
    void w64(uint64_t v) {
        if (be) { w32((uint32_t)(v >> 32)); w32((uint32_t)v); }
        else { w32((uint32_t)v); w32((uint32_t)(v >> 32)); }
    }
    static bool longVR(const std::string& vr) {
        for (const char* l : {"OB", "OW", "OF", "OD", "OL", "OV", "SQ", "UN", "UT", "UC", "UR", "SV", "UV"})
            if (vr == l) return true;
        return false;
    }
    void header(Tag t, const std::string& vr, uint32_t len) {
        w16(t >> 16);
        w16(t & 0xFFFF);
        if (expl) {
            b.push_back(vr[0]);
            b.push_back(vr[1]);
            if (longVR(vr)) { w16(0); w32(len); }
            else w16(len);
        } else {
            w32(len);
        }
    }
    std::vector<uint8_t> value(const El& e) {
        W v{expl, be, {}};
        if (!e.nums.empty()) {
            for (double d : e.nums) {
                if (e.vr == "US" || e.vr == "SS") v.w16((uint32_t)(int32_t)std::lround(d) & 0xFFFF);
                else if (e.vr == "UL" || e.vr == "SL") v.w32((uint32_t)(int64_t)std::llround(d));
                else if (e.vr == "FL") { float f = (float)d; uint32_t u; std::memcpy(&u, &f, 4); v.w32(u); }
                else { uint64_t u; std::memcpy(&u, &d, 8); v.w64(u); }
            }
            return v.b;
        }
        if (!e.bytes.empty()) {
            std::vector<uint8_t> r = e.bytes;
            if (r.size() & 1) r.push_back(0);
            return r;
        }
        std::vector<uint8_t> r(e.text.begin(), e.text.end());
        if (r.size() & 1) r.push_back(e.vr == "UI" ? 0 : ' ');
        return r;
    }
    void dataset(const DS& d) {
        std::vector<const El*> v;
        for (auto& e : d.els) v.push_back(&e);
        std::stable_sort(v.begin(), v.end(), [](const El* a, const El* c) { return a->tag < c->tag; });
        for (const El* e : v) element(*e);
    }
    void element(const El& e) {
        if (e.vr == "SQ") {
            header(e.tag, "SQ", 0xFFFFFFFFu);
            for (const DS& it : e.items) {
                w16(0xFFFE); w16(0xE000); w32(0xFFFFFFFFu);
                dataset(it);
                w16(0xFFFE); w16(0xE00D); w32(0);
            }
            w16(0xFFFE); w16(0xE0DD); w32(0);
            return;
        }
        if (e.encaps) {
            header(e.tag, "OB", 0xFFFFFFFFu);
            w16(0xFFFE); w16(0xE000); w32((uint32_t)(e.bot.size() * 4));
            for (uint32_t o : e.bot) w32(o);
            for (const auto& f : e.frags) {
                std::vector<uint8_t> x = f;
                if (x.size() & 1) x.push_back(0);
                w16(0xFFFE); w16(0xE000); w32((uint32_t)x.size());
                b.insert(b.end(), x.begin(), x.end());
            }
            w16(0xFFFE); w16(0xE0DD); w32(0);
            return;
        }
        std::vector<uint8_t> val = value(e);
        header(e.tag, e.vr, (uint32_t)val.size());
        b.insert(b.end(), val.begin(), val.end());
    }
};

static std::vector<uint8_t> deflate_raw(const std::vector<uint8_t>& in) {
    z_stream zs;
    std::memset(&zs, 0, sizeof zs);
    deflateInit2(&zs, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
    std::vector<uint8_t> out(in.size() + 1024);
    zs.next_in = const_cast<uint8_t*>(in.data());
    zs.avail_in = (uInt)in.size();
    zs.next_out = out.data();
    zs.avail_out = (uInt)out.size();
    deflate(&zs, Z_FINISH);
    out.resize(out.size() - zs.avail_out);
    deflateEnd(&zs);
    return out;
}

// Part-10 file: preamble + meta (explicit LE) + data set in the transfer syntax.
static std::vector<uint8_t> part10(const DS& d, const std::string& tsuid, bool preamble = true, bool meta = true) {
    std::vector<uint8_t> out;
    if (preamble) {
        out.assign(128, 0);
        out.insert(out.end(), {'D', 'I', 'C', 'M'});
    }
    if (meta) {
        DS m;
        std::string sop;
        for (auto& e : d.els)
            if (e.tag == dcm::SOPClassUID) sop = e.text;
        m.s(MKTAG(0x0002, 0x0002), "UI", sop.empty() ? "1.2.840.10008.5.1.4.1.1.7" : sop);
        m.s(MKTAG(0x0002, 0x0003), "UI", "1.2.3.4.5");
        m.s(dcm::TransferSyntaxUID, "UI", tsuid);
        W mw{true, false, {}};
        mw.dataset(m);
        W gl{true, false, {}};
        DS g;
        g.n(MKTAG(0x0002, 0x0000), "UL", {(double)mw.b.size()});
        gl.dataset(g);
        out.insert(out.end(), gl.b.begin(), gl.b.end());
        out.insert(out.end(), mw.b.begin(), mw.b.end());
    }
    bool expl = tsuid != ts::ImplicitLE, be = tsuid == ts::ExplicitBE;
    W dw{expl, be, {}};
    dw.dataset(d);
    if (tsuid == ts::DeflatedExplicitLE) {
        std::vector<uint8_t> c = deflate_raw(dw.b);
        out.insert(out.end(), c.begin(), c.end());
    } else {
        out.insert(out.end(), dw.b.begin(), dw.b.end());
    }
    return out;
}

static void write_file(const std::string& path, const std::vector<uint8_t>& b) {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream(path, std::ios::binary).write((const char*)b.data(), (std::streamsize)b.size());
}

// Native pixel bytes from stored integers.
static std::vector<uint8_t> native_bytes(const std::vector<int64_t>& v, int bitsAllocated, bool be) {
    std::vector<uint8_t> r;
    int bytes = bitsAllocated / 8;
    for (int64_t x : v) {
        uint64_t u = (uint64_t)x;
        for (int k = 0; k < bytes; k++) {
            int sh = be ? 8 * (bytes - 1 - k) : 8 * k;
            r.push_back((uint8_t)(u >> sh));
        }
    }
    return r;
}

struct Img {
    std::string sop = "1.2.840.10008.5.1.4.1.1.2";
    std::string modality = "CT";
    std::string series = "1.2.826.0.1.99.1";
    int seriesNumber = 1, instance = 1;
    int rows = 8, cols = 6;
    int alloc = 16, stored = 16, high = -1, pixrep = 1, spp = 1;
    std::string photometric = "MONOCHROME2";
    Vec3 ipp = Vec3(0, 0, 0);
    Vec3 rowDir = Vec3(1, 0, 0), colDir = Vec3(0, 1, 0);
    double psr = 0.5, psc = 0.7, thick = 1.0;
    bool geometry = true;
    std::string imageType = "ORIGINAL\\PRIMARY\\AXIAL";
    std::string desc = "test series";
    double slope = 1, intercept = 0;
    bool rescale = false;
};

static DS image_ds(const Img& m) {
    DS d;
    d.s(dcm::SOPClassUID, "UI", m.sop);
    d.s(dcm::SOPInstanceUID, "UI", m.series + "." + std::to_string(m.instance) + ".9");
    d.s(dcm::Modality, "CS", m.modality);
    d.s(dcm::ImageType, "CS", m.imageType);
    d.s(dcm::SeriesDescription, "LO", m.desc);
    d.s(dcm::StudyInstanceUID, "UI", "1.2.826.0.1.99");
    d.s(dcm::SeriesInstanceUID, "UI", m.series);
    d.is(dcm::SeriesNumber, m.seriesNumber);
    d.is(dcm::InstanceNumber, m.instance);
    d.s(dcm::PatientName, "PN", "DOE^JANE");
    if (m.geometry) {
        d.ds(dcm::ImagePositionPatient, {m.ipp.x, m.ipp.y, m.ipp.z});
        d.ds(dcm::ImageOrientationPatient, {m.rowDir.x, m.rowDir.y, m.rowDir.z, m.colDir.x, m.colDir.y, m.colDir.z});
        d.ds(dcm::PixelSpacing, {m.psr, m.psc});
        d.ds(dcm::SliceThickness, {m.thick});
    }
    d.us(dcm::SamplesPerPixel, m.spp);
    d.s(dcm::PhotometricInterpretation, "CS", m.photometric);
    if (m.spp > 1) d.us(dcm::PlanarConfiguration, 0);
    d.us(dcm::Rows, m.rows);
    d.us(dcm::Columns, m.cols);
    d.us(dcm::BitsAllocated, m.alloc);
    d.us(dcm::BitsStored, m.stored);
    d.us(dcm::HighBit, m.high >= 0 ? m.high : m.stored - 1);
    d.us(dcm::PixelRepresentation, m.pixrep);
    if (m.rescale) {
        d.ds(dcm::RescaleIntercept, {m.intercept});
        d.ds(dcm::RescaleSlope, {m.slope});
    }
    return d;
}

static std::vector<uint8_t> native_file(const Img& m, const std::vector<int64_t>& px, const std::string& tsuid,
                                        DS* extra = nullptr, bool preamble = true) {
    DS d = image_ds(m);
    if (extra)
        for (auto& e : extra->els) d.add(e.tag, e.vr.c_str()) = e;
    d.raw(dcm::PixelData, m.alloc == 8 ? "OB" : "OW", native_bytes(px, m.alloc, tsuid == ts::ExplicitBE));
    return part10(d, tsuid, preamble, preamble);
}

static std::string tmpdir(const std::string& name) {
    std::string d = "td_" + name;
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d);
    return d;
}

static bool load_mem(DicomFile& f, const std::vector<uint8_t>& b) { return f.loadMemory(b.data(), b.size(), false); }

// ============================================================ RLE / JPEG helpers (encoders)
static std::vector<uint8_t> packbits(const std::vector<uint8_t>& s) {
    std::vector<uint8_t> o;
    size_t i = 0;
    while (i < s.size()) {
        size_t run = 1;
        while (i + run < s.size() && run < 128 && s[i + run] == s[i]) run++;
        if (run >= 2) {
            o.push_back((uint8_t)(int8_t)(1 - (int)run));
            o.push_back(s[i]);
            i += run;
            continue;
        }
        size_t j = i;
        std::vector<uint8_t> lit;
        while (j < s.size() && lit.size() < 128) {
            if (j + 1 < s.size() && s[j + 1] == s[j]) break;
            lit.push_back(s[j++]);
        }
        if (lit.empty()) lit.push_back(s[j++]);
        o.push_back((uint8_t)(lit.size() - 1));
        o.insert(o.end(), lit.begin(), lit.end());
        i = j;
    }
    return o;
}

// RLE frame from interleaved samples (spp samples per pixel, bytes per sample).
static std::vector<uint8_t> rle_encode(const std::vector<int64_t>& v, int npix, int spp, int bytes) {
    int nseg = spp * bytes;
    std::vector<std::vector<uint8_t>> segs(nseg);
    for (int s = 0; s < spp; s++)
        for (int b = 0; b < bytes; b++) {
            std::vector<uint8_t> plane(npix);
            for (int p = 0; p < npix; p++) plane[p] = (uint8_t)((uint64_t)v[(size_t)p * spp + s] >> (8 * (bytes - 1 - b)));
            segs[s * bytes + b] = packbits(plane);
            if (segs[s * bytes + b].size() & 1) segs[s * bytes + b].push_back(0x80);  // no-op pad
        }
    std::vector<uint8_t> o(64, 0);
    auto put32 = [&](size_t at, uint32_t x) { for (int k = 0; k < 4; k++) o[at + k] = (uint8_t)(x >> (8 * k)); };
    put32(0, (uint32_t)nseg);
    uint32_t off = 64;
    for (int s = 0; s < nseg; s++) {
        put32(4 + 4 * s, off);
        off += (uint32_t)segs[s].size();
    }
    for (auto& s : segs) o.insert(o.end(), s.begin(), s.end());
    return o;
}

static void jpg_sink(void* ctx, void* data, int size) {
    auto* v = (std::vector<uint8_t>*)ctx;
    v->insert(v->end(), (uint8_t*)data, (uint8_t*)data + size);
}

// ============================================================ synthetic cases
static int test_syntaxes() {
    // every native syntax x bit depth x signedness; with and without preamble
    struct Case { const char* ts; int alloc, stored, high, pixrep; bool pre; };
    std::vector<Case> cases;
    for (const char* t : {"1.2.840.10008.1.2.1", "1.2.840.10008.1.2", "1.2.840.10008.1.2.2", "1.2.840.10008.1.2.1.99"})
        for (int alloc : {8, 16, 32})
            for (int pixrep : {0, 1}) cases.push_back({t, alloc, alloc, alloc - 1, pixrep, true});
    cases.push_back({"1.2.840.10008.1.2", 16, 16, 15, 1, false});  // implicit, no preamble, no meta
    cases.push_back({"1.2.840.10008.1.2.1", 16, 16, 15, 0, false});
    cases.push_back({"1.2.840.10008.1.2.2", 16, 16, 15, 1, false});
    std::mt19937 rng(7);
    int n = 0;
    for (auto& c : cases) {
        Img m;
        m.alloc = c.alloc;
        m.stored = c.stored;
        m.high = c.high;
        m.pixrep = c.pixrep;
        int64_t lo = c.pixrep ? -(int64_t(1) << (c.stored - 1)) : 0;
        int64_t hi = c.pixrep ? (int64_t(1) << (c.stored - 1)) - 1 : (int64_t(1) << c.stored) - 1;
        if (c.stored == 32) { lo = c.pixrep ? -2000000000LL : 0; hi = 2000000000LL; }
        std::vector<int64_t> px((size_t)m.rows * m.cols);
        for (size_t i = 0; i < px.size(); i++) {
            px[i] = lo + (int64_t)(rng() % (uint64_t)std::min<int64_t>(hi - lo + 1, 1 << 23));
            if (i == 0) px[i] = lo;
            if (i == 1) px[i] = hi > (1 << 23) ? (1 << 23) : hi;
        }
        std::vector<uint8_t> f = native_file(m, px, c.ts, nullptr, c.pre);
        DicomFile d;
        bool ok = load_mem(d, f);
        if (!ok) std::printf("parse failed ts=%s alloc=%d: %s\n", c.ts, c.alloc, d.error().c_str());
        CHECK(ok);
        if (!ok) continue;
        std::vector<float> out;
        int r, cc, fr;
        std::string err;
        ok = decode_pixels(d, out, r, cc, fr, &err);
        if (!ok) std::printf("decode failed ts=%s alloc=%d: %s\n", c.ts, c.alloc, err.c_str());
        CHECK(ok && r == m.rows && cc == m.cols && fr == 1);
        bool same = ok && out.size() == px.size();
        for (size_t i = 0; same && i < px.size(); i++) same = out[i] == (float)px[i];
        if (!same) std::printf("value mismatch ts=%s alloc=%d pixrep=%d\n", c.ts, c.alloc, c.pixrep);
        CHECK(same);
        n++;
    }
    // BitsStored 12 sign extension with garbage in the unused high bits, HighBit 11
    {
        Img m;
        m.stored = 12;
        m.pixrep = 1;
        std::vector<int64_t> want = {-2048, -1, 0, 2047, -1000, 1000};
        want.resize((size_t)m.rows * m.cols, 5);
        std::vector<int64_t> raw;
        for (int64_t v : want) raw.push_back(((uint64_t)v & 0xFFF) | 0xA000);  // junk in bits 12..15
        for (const char* t : {"1.2.840.10008.1.2.1", "1.2.840.10008.1.2.2"}) {
            DicomFile d;
            CHECK(load_mem(d, native_file(m, raw, t)));
            std::vector<float> out;
            int r, c, f;
            CHECK(decode_pixels(d, out, r, c, f, nullptr, false));
            bool same = out.size() == want.size();
            for (size_t i = 0; same && i < want.size(); i++) same = out[i] == (float)want[i];
            CHECK(same);
        }
        // HighBit not at BitsStored-1: stored bits 4..15 (shifted)
        Img s = m;
        s.high = 15;
        std::vector<int64_t> raw2;
        for (int64_t v : want) raw2.push_back(((uint64_t)v & 0xFFF) << 4);
        DicomFile d;
        CHECK(load_mem(d, native_file(s, raw2, ts::ExplicitLE)));
        std::vector<float> out;
        int r, c, f;
        CHECK(decode_pixels(d, out, r, c, f, nullptr, false));
        CHECK(out.size() == want.size() && out[0] == -2048 && out[3] == 2047 && out[4] == -1000);
    }
    // rescale slope / intercept
    {
        Img m;
        m.rescale = true;
        m.slope = 2.5;
        m.intercept = -1024;
        std::vector<int64_t> px((size_t)m.rows * m.cols, 100);
        DicomFile d;
        CHECK(load_mem(d, native_file(m, px, ts::ExplicitLE)));
        std::vector<float> out;
        int r, c, f;
        CHECK(decode_pixels(d, out, r, c, f, nullptr));
        CHECK(!out.empty() && out[0] == (float)(100 * 2.5 - 1024));
    }
    std::printf("native syntax cases: %d\n", n);
    return g_fail ? 1 : 0;
}

static int test_rle() {
    std::mt19937 rng(3);
    // segment decoder edge cases
    {
        std::vector<uint8_t> s = {0x02, 1, 2, 3, 0xFE, 9, 0x80, 0x00, 7};
        uint8_t d[7];
        CHECK(rle_decode_segment(s.data(), s.size(), d, 7));
        uint8_t want[7] = {1, 2, 3, 9, 9, 9, 7};
        CHECK(std::memcmp(d, want, 7) == 0);
    }
    struct Case { int alloc, pixrep, spp, frames; bool bot; };
    for (Case c : std::vector<Case>{{8, 0, 1, 1, false}, {16, 0, 1, 1, false}, {16, 1, 1, 1, false}, {32, 1, 1, 1, false},
                                    {8, 0, 3, 1, false}, {16, 1, 1, 3, true}, {16, 1, 1, 3, false}, {8, 1, 1, 2, false}}) {
        Img m;
        m.rows = 17;
        m.cols = 23;
        m.alloc = m.stored = c.alloc;
        m.pixrep = c.pixrep;
        m.spp = c.spp;
        if (c.spp == 3) m.photometric = "RGB";
        int npix = m.rows * m.cols;
        std::vector<std::vector<uint8_t>> frags;
        std::vector<std::vector<int64_t>> want(c.frames);
        for (int f = 0; f < c.frames; f++) {
            std::vector<int64_t> v((size_t)npix * c.spp);
            for (size_t i = 0; i < v.size(); i++) {
                int64_t x = (i / 7 % 3 == 0) ? 42 : (int64_t)(rng() % 200);  // runs and literals
                if (c.pixrep) x -= 100;
                if (c.alloc == 16 && i % 5 == 0) x *= 120;
                if (c.alloc == 32 && i % 3 == 0) x *= 1000000;
                v[i] = x;
            }
            want[f] = v;
            std::vector<int64_t> u = v;
            for (auto& x : u) x = (int64_t)((uint64_t)x & (c.alloc == 32 ? 0xFFFFFFFFull : ((1ull << c.alloc) - 1)));
            frags.push_back(rle_encode(u, npix, c.spp, c.alloc / 8));
        }
        DS d = image_ds(m);
        if (c.frames > 1) d.is(dcm::NumberOfFrames, c.frames);
        std::vector<uint32_t> bot;
        if (c.bot) {
            uint32_t o = 0;
            for (auto& f : frags) { bot.push_back(o); o += 8 + (uint32_t)((f.size() + 1) & ~1u); }
        }
        d.encaps(frags, bot);
        DicomFile f;
        CHECK(load_mem(f, part10(d, ts::RLELossless)));
        std::vector<float> out;
        int r, cc, nf;
        std::string err;
        bool ok = decode_pixels(f, out, r, cc, nf, &err);
        if (!ok) std::printf("RLE decode failed alloc=%d spp=%d: %s\n", c.alloc, c.spp, err.c_str());
        CHECK(ok && nf == c.frames);
        bool same = ok;
        for (int fr = 0; same && fr < c.frames; fr++)
            for (int p = 0; same && p < npix; p++) {
                double w;
                if (c.spp == 3) w = rgb_luminance((float)want[fr][p * 3], (float)want[fr][p * 3 + 1], (float)want[fr][p * 3 + 2]);
                else w = (double)want[fr][p];
                same = std::fabs(out[(size_t)fr * npix + p] - w) < 1e-3 * std::max(1.0, std::fabs(w));
            }
        if (!same) std::printf("RLE mismatch alloc=%d pixrep=%d spp=%d frames=%d\n", c.alloc, c.pixrep, c.spp, c.frames);
        CHECK(same);
        // single frame access
        if (c.frames > 1) {
            std::vector<float> one;
            CHECK(decode_frame_stored(f, 2 % c.frames, one, &err));
            CHECK(one.size() == (size_t)npix && one[5] == (float)want[2 % c.frames][5]);
        }
    }
    // corrupt: wrong segment count is a clean error
    {
        std::vector<uint8_t> bad(64, 0);
        bad[0] = 5;
        std::vector<uint8_t> out;
        std::string err;
        CHECK(!rle_decode_frame(bad.data(), bad.size(), 4, 4, 1, 16, out, &err));
        CHECK(!err.empty());
    }
    return g_fail ? 1 : 0;
}

static std::vector<uint8_t> jpeg_of(const std::vector<uint8_t>& px, int w, int h, int comp) {
    std::vector<uint8_t> o;
    stbi_write_jpg_to_func(jpg_sink, &o, w, h, comp, px.data(), 100);
    return o;
}

static int test_jpeg_baseline() {
    int w = 40, h = 24;
    std::vector<uint8_t> gray((size_t)w * h), rgb((size_t)w * h * 3);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            gray[(size_t)y * w + x] = (uint8_t)(20 + 4 * x + 2 * y);
            rgb[((size_t)y * w + x) * 3 + 0] = (uint8_t)(30 + 5 * x);
            rgb[((size_t)y * w + x) * 3 + 1] = (uint8_t)(10 + 6 * y);
            rgb[((size_t)y * w + x) * 3 + 2] = (uint8_t)(200 - 3 * x);
        }
    for (int comp : {1, 3}) {
        Img m;
        m.rows = h;
        m.cols = w;
        m.alloc = m.stored = 8;
        m.pixrep = 0;
        m.spp = comp;
        m.photometric = comp == 1 ? "MONOCHROME2" : "YBR_FULL_422";
        std::vector<uint8_t> j = jpeg_of(comp == 1 ? gray : rgb, w, h, comp);
        // 3 frames: frame 0 one fragment, frame 1 split in 2 fragments (BOT), frame 2 one fragment
        std::vector<std::vector<uint8_t>> frags = {j, std::vector<uint8_t>(j.begin(), j.begin() + 100),
                                                   std::vector<uint8_t>(j.begin() + 100, j.end()), j};
        std::vector<uint32_t> bot = {0, 0, 0};
        bot[1] = 8 + (uint32_t)((frags[0].size() + 1) & ~1u);
        bot[2] = bot[1] + 8 + (uint32_t)((frags[1].size() + 1) & ~1u) + 8 + (uint32_t)((frags[2].size() + 1) & ~1u);
        // fragment 1 is 100 bytes (even): joining the two fragments reproduces the stream
        DS d = image_ds(m);
        d.is(dcm::NumberOfFrames, 3);
        d.encaps(frags, bot);
        DicomFile f;
        CHECK(load_mem(f, part10(d, ts::JPEGBaseline)));
        std::vector<float> out;
        int r, c, nf;
        std::string err;
        bool ok = decode_pixels(f, out, r, c, nf, &err);
        if (!ok) std::printf("baseline decode failed comp=%d: %s\n", comp, err.c_str());
        CHECK(ok && nf == 3 && r == h && c == w);
        if (!ok) continue;
        double maxErr = 0;
        for (int fr = 0; fr < 3; fr++)
            for (int i = 0; i < w * h; i++) {
                double want = comp == 1 ? gray[i] : rgb_luminance(rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2]);
                maxErr = std::max(maxErr, std::fabs(out[(size_t)fr * w * h + i] - want));
            }
        std::printf("JPEG baseline comp=%d: max abs error %.2f\n", comp, maxErr);
        CHECK(maxErr < 6.0);
    }
    // 12-bit extended codestream through the built-in path gives a clear error
    {
        std::vector<uint8_t> j = jpeg_of(gray, w, h, 1);
        for (size_t i = 2; i + 4 < j.size(); i++)
            if (j[i] == 0xFF && j[i + 1] == 0xC0) { j[i + 4] = 12; break; }
        std::vector<uint8_t> o;
        int ww, hh, cc;
        std::string err;
        CHECK(!dicom::jpeg_baseline_decode_luma(j.data(), j.size(), o, ww, hh, cc, &err));
        CHECK(err.find("8-bit") != std::string::npos);
    }
    return g_fail ? 1 : 0;
}

// GDCM-only syntaxes: clear per-series error without GDCM; real decode with GDCM.
static int test_gdcm_syntaxes() {
    std::string dir = tmpdir("gdcm");
    Img m;
    m.rows = 32;
    m.cols = 32;
    m.stored = 12;
    m.pixrep = 0;
    std::vector<int64_t> px((size_t)m.rows * m.cols);
    for (size_t i = 0; i < px.size(); i++) px[i] = (int64_t)((i * 37) % 4000);
    // series A: native; series B: "JPEG 2000" with a dummy codestream
    for (int k = 0; k < 3; k++) {
        Img a = m;
        a.instance = k + 1;
        a.ipp = Vec3(0, 0, k);
        write_file(dir + "/a" + std::to_string(k) + ".dcm", native_file(a, px, ts::ExplicitLE));
        Img b = a;
        b.series = "1.2.826.0.1.99.2";
        b.seriesNumber = 2;
        DS d = image_ds(b);
        d.encaps({{0xFF, 0x4F, 0xFF, 0x51, 0, 0}});
        write_file(dir + "/b" + std::to_string(k) + ".dcm", part10(d, ts::JPEG2000Lossless));
    }
    ScanResult res;
    CHECK(scan_directory(dir, res));
#ifndef DV_HAVE_GDCM
    CHECK(res.stacks.size() == 1);
    CHECK(res.unsupported.size() == 1);
    if (res.unsupported.size() == 1) {
        CHECK(res.unsupported[0].decodeError.find("requires GDCM") != std::string::npos);
        CHECK(res.unsupported[0].decodeError.find("J2K") != std::string::npos);
        Volume<float> v;
        std::string err;
        CHECK(!load_stack(res.unsupported[0], v, &err));
        CHECK(err.find("requires GDCM") != std::string::npos);
    }
    std::string why;
    CHECK(!codec_can_decode(ts::JPEGLSLossless, &why) && why.find("requires GDCM") != std::string::npos);
#else
    CHECK(res.stacks.size() == 2 && res.unsupported.empty());
    // the dummy J2K stream fails cleanly (no crash)
    for (auto& s : res.stacks)
        if (s.seriesNumber == 2) {
            Volume<float> v;
            std::string err;
            CHECK(!load_stack(s, v, &err));
            CHECK(!err.empty());
        }
    // real J2K / JPEG-LS / JPEG extended through GDCM transcoding of the native file
    gdcm::Trace::SetWarning(false);
    gdcm::Trace::SetError(false);
    struct T { gdcm::TransferSyntax::TSType t; const char* name; bool lossless; };
    for (T t : {T{gdcm::TransferSyntax::JPEG2000Lossless, "j2k", true}, T{gdcm::TransferSyntax::JPEGLSLossless, "jls", true},
                T{gdcm::TransferSyntax::JPEGExtendedProcess2_4, "jpx", false}, T{gdcm::TransferSyntax::RLELossless, "rle", true},
                T{gdcm::TransferSyntax::JPEGLosslessProcess14_1, "jll", true}}) {
        gdcm::ImageReader rd;
        std::string src = dir + "/a0.dcm";
        rd.SetFileName(src.c_str());
        CHECK(rd.Read());
        gdcm::ImageChangeTransferSyntax ch;
        ch.SetTransferSyntax(gdcm::TransferSyntax(t.t));
        ch.SetInput(rd.GetImage());
        bool ok = ch.Change();
        if (!ok) { std::printf("GDCM cannot encode %s here, skipped\n", t.name); continue; }
        gdcm::ImageWriter wr;
        std::string out = dir + "/conv_" + t.name + ".dcm";
        wr.SetFileName(out.c_str());
        wr.SetFile(rd.GetFile());
        wr.SetImage(ch.GetOutput());
        CHECK(wr.Write());
        DicomFile f;
        CHECK(f.load(out, false));
        std::vector<float> v;
        int r, c, nf;
        std::string err;
        ok = decode_pixels(f, v, r, c, nf, &err);
        if (!ok) std::printf("decode %s failed: %s\n", t.name, err.c_str());
        CHECK(ok);
        double maxErr = 0;
        for (size_t i = 0; ok && i < px.size(); i++) maxErr = std::max(maxErr, std::fabs(v[i] - (double)px[i]));
        std::printf("GDCM %s (%s via %s): max abs error %.3f\n", t.name, transfer_syntax_name(f.transferSyntax()).c_str(),
                    codec_name(f.transferSyntax()).c_str(), maxErr);
        CHECK(t.lossless ? maxErr == 0 : maxErr < 80);
    }
#endif
    fs::remove_all(dir);
    return g_fail ? 1 : 0;
}

// Series helper: write n slices of a series to dir with a value function.
static void write_series(const std::string& dir, const std::string& prefix, Img base, const std::vector<Vec3>& ipps,
                         const std::function<int64_t(int k, int i, int j)>& val, const std::string& tsuid = ts::ExplicitLE,
                         DS* extra = nullptr) {
    for (size_t k = 0; k < ipps.size(); k++) {
        Img m = base;
        m.ipp = ipps[k];
        m.instance = base.instance + (int)k;
        std::vector<int64_t> px((size_t)m.rows * m.cols);
        for (int j = 0; j < m.rows; j++)
            for (int i = 0; i < m.cols; i++) px[(size_t)j * m.cols + i] = val((int)k, i, j);
        write_file(dir + "/" + prefix + std::to_string(k) + ".dcm", native_file(m, px, tsuid, extra));
    }
}

static int test_padding() {
    std::string dir = tmpdir("pad");
    // CT: signed, PixelPaddingValue -2000 (stored), intercept -1024, plus a stored value giving <= -2000 HU
    Img ct;
    ct.rescale = true;
    ct.intercept = -1024;
    ct.rows = 4;
    ct.cols = 4;
    DS extra;
    extra.n(dcm::PixelPaddingValue, "SS", {-2000});
    write_series(dir + "/ct", "s", ct, {Vec3(0, 0, 0), Vec3(0, 0, 1)}, [](int k, int i, int j) -> int64_t {
        if (i == 0) return -2000;       // padding value
        if (i == 1) return -1500;       // -2524 HU (below -2000 HU) -> air
        return 1024 + 40 + j + k;       // soft tissue
    }, ts::ExplicitLE, &extra);
    ScanResult r;
    CHECK(scan_directory(dir + "/ct", r));
    CHECK(r.stacks.size() == 1);
    if (r.stacks.size() == 1) {
        const Stack& s = r.stacks[0];
        CHECK(s.hasPixelPadding && s.pixelPaddingValue == -2000);
        CHECK(s.rescaleIntercept == -1024 && !s.rescaleVaries);
        CHECK(s.flags().find("PAD") != std::string::npos);
        Volume<float> v;
        LoadOptions o;
        o.wantPadMask = true;
        LoadReport rep;
        CHECK(load_stack(s, v, o, &rep));
        CHECK(rep.padVoxels == 2 * 4 * 2);
        CHECK(v.at(0, 0, 0) == -1024 && v.at(1, 2, 1) == -1024 && v.at(2, 3, 1) == 40 + 3 + 1);
        CHECK(rep.padMask.at(0, 1, 0) == 1 && rep.padMask.at(3, 1, 0) == 0);
        // padding off: raw HU
        LoadOptions o2;
        o2.applyPadding = false;
        CHECK(load_stack(s, v, o2, nullptr));
        CHECK(v.at(0, 0, 0) == -2000 - 1024);
    }
    // implicit VR file: padding is read as US and reinterpreted as signed via PixelRepresentation
    {
        Img m = ct;
        DS e;
        e.n(dcm::PixelPaddingValue, "US", {(double)(65536 - 3000)});
        std::string d2 = dir + "/impl";
        write_series(d2, "s", m, {Vec3(0, 0, 0), Vec3(0, 0, 1)}, [](int, int i, int) -> int64_t { return i == 0 ? -3000 : 1024; },
                     ts::ImplicitLE, &e);
        ScanResult r2;
        CHECK(scan_directory(d2, r2));
        CHECK(r2.stacks.size() == 1 && r2.stacks[0].pixelPaddingValue == -3000);
    }
    // range limit: stored values 0..10 are padding (unsigned MR)
    {
        Img mr;
        mr.modality = "MR";
        mr.sop = "1.2.840.10008.5.1.4.1.1.4";
        mr.pixrep = 0;
        mr.rows = 4;
        mr.cols = 4;
        DS e;
        e.n(dcm::PixelPaddingValue, "US", {0});
        e.n(dcm::PixelPaddingRangeLimit, "US", {10});
        std::string d3 = dir + "/mr";
        write_series(d3, "s", mr, {Vec3(0, 0, 0), Vec3(0, 0, 2)}, [](int, int i, int j) -> int64_t { return i * 4 + j; },
                     ts::ExplicitLE, &e);
        ScanResult r3;
        CHECK(scan_directory(d3, r3));
        CHECK(r3.stacks.size() == 1);
        if (!r3.stacks.empty()) {
            Volume<float> v;
            LoadReport rep;
            CHECK(load_stack(r3.stacks[0], v, LoadOptions(), &rep));
            CHECK(rep.padVoxels == 2 * 11);
            CHECK(v.at(2, 2, 0) == 0 && v.at(2, 3, 0) == 11 && v.at(3, 3, 1) == 15);  // value 10 padded, 11 kept
        }
    }
    fs::remove_all(dir);
    return g_fail ? 1 : 0;
}

// Enhanced CT multi-frame with per-frame functional groups in shuffled order.
static DS enhanced_ds(int nf, const std::vector<int>& order, bool sharedGeometry, double slopeBase) {
    Img m;
    m.sop = "1.2.840.10008.5.1.4.1.1.2.1";
    m.rows = 6;
    m.cols = 5;
    m.geometry = false;
    m.imageType = "ORIGINAL\\PRIMARY\\VOLUME\\NONE";
    DS d = image_ds(m);
    d.is(dcm::NumberOfFrames, nf);
    DS shared;
    if (sharedGeometry) {
        DS po;
        po.ds(dcm::ImageOrientationPatient, {1, 0, 0, 0, 1, 0});
        DS pm;
        pm.ds(dcm::PixelSpacing, {0.4, 0.6});
        pm.ds(dcm::SliceThickness, {1.5});
        shared.seq(dcm::PlaneOrientationSequence, {po});
        shared.seq(dcm::PixelMeasuresSequence, {pm});
    }
    DS ft;
    ft.s(dcm::FrameType, "CS", "ORIGINAL\\PRIMARY\\VOLUME\\NONE");
    shared.seq(dcm::CTImageFrameTypeSequence, {ft});
    d.seq(dcm::SharedFunctionalGroupsSequence, {shared});
    std::vector<DS> per;
    for (int i = 0; i < nf; i++) {
        int z = order[i];  // frame i is at slice position z
        DS pf;
        DS pp;
        pp.ds(dcm::ImagePositionPatient, {-10, -20, 5.0 + 1.5 * z});
        pf.seq(dcm::PlanePositionSequence, {pp});
        if (!sharedGeometry) {
            DS po;
            po.ds(dcm::ImageOrientationPatient, {1, 0, 0, 0, 1, 0});
            DS pm;
            pm.ds(dcm::PixelSpacing, {0.4, 0.6});
            pm.ds(dcm::SliceThickness, {1.5});
            pf.seq(dcm::PlaneOrientationSequence, {po});
            pf.seq(dcm::PixelMeasuresSequence, {pm});
        }
        DS pv;
        pv.ds(dcm::RescaleSlope, {slopeBase + (z % 2)});
        pv.ds(dcm::RescaleIntercept, {-1024});
        pv.s(dcm::RescaleType, "LO", "HU");
        pf.seq(dcm::PixelValueTransformationSequence, {pv});
        DS fc;
        fc.s(dcm::StackID, "SH", "1");
        fc.n(dcm::InStackPositionNumber, "UL", {(double)(z + 1)});
        pf.seq(dcm::FrameContentSequence, {fc});
        per.push_back(pf);
    }
    d.seq(dcm::PerFrameFunctionalGroupsSequence, per);
    return d;
}

static int test_enhanced() {
    std::string dir = tmpdir("enh");
    const int nf = 7;
    std::vector<int> order = {3, 0, 6, 1, 5, 2, 4};  // shuffled
    int npix = 30;
    auto stored = [&](int z, int p) -> int64_t { return 1000 + 100 * z + p; };
    // native, per-frame geometry
    {
        DS d = enhanced_ds(nf, order, false, 1.0);
        std::vector<int64_t> px;
        for (int i = 0; i < nf; i++)
            for (int p = 0; p < npix; p++) px.push_back(stored(order[i], p));
        d.raw(dcm::PixelData, "OW", native_bytes(px, 16, false));
        write_file(dir + "/native/enh.dcm", part10(d, ts::ExplicitLE));
    }
    // RLE encapsulated, shared geometry, Basic Offset Table
    {
        DS d = enhanced_ds(nf, order, true, 1.0);
        std::vector<std::vector<uint8_t>> frags;
        std::vector<uint32_t> bot;
        uint32_t off = 0;
        for (int i = 0; i < nf; i++) {
            std::vector<int64_t> v;
            for (int p = 0; p < npix; p++) v.push_back(stored(order[i], p));
            frags.push_back(rle_encode(v, npix, 1, 2));
            bot.push_back(off);
            off += 8 + (uint32_t)((frags.back().size() + 1) & ~1u);
        }
        d.encaps(frags, bot);
        write_file(dir + "/rle/enh.dcm", part10(d, ts::RLELossless));
    }
    for (const char* sub : {"native", "rle"}) {
        ScanResult r;
        CHECK(scan_directory(dir + "/" + sub, r));
        CHECK(r.stacks.size() == 1);
        if (r.stacks.size() != 1) continue;
        const Stack& s = r.stacks[0];
        CHECK(s.multiframe && s.nslices == nf && s.rows == 6 && s.cols == 5);
        CHECK(std::fabs(s.sliceSpacing - 1.5) < 1e-9 && std::fabs(s.pixelSpacingRow - 0.4) < 1e-9 &&
              std::fabs(s.pixelSpacingCol - 0.6) < 1e-9);
        CHECK(s.rescaleVaries && s.rescaleType == "HU");
        CHECK(s.flags().find("MF") != std::string::npos);
        CHECK(!s.localizer && !s.secondary);
        Volume<float> v;
        std::string err;
        bool ok = load_stack(s, v, &err);
        if (!ok) std::printf("%s: %s\n", sub, err.c_str());
        CHECK(ok);
        bool same = ok;
        for (int z = 0; same && z < nf; z++)
            for (int p = 0; same && p < npix; p++) {
                double want = stored(z, p) * (1.0 + (z % 2)) - 1024;
                same = v.data[(size_t)z * npix + p] == (float)want;
            }
        if (!same) std::printf("%s: enhanced frame order / per-frame rescale wrong\n", sub);
        CHECK(same);
        Vec3 o = v.ijk2lps.apply(Vec3(0, 0, 3));
        CHECK(std::fabs(o.z - (5.0 + 4.5)) < 1e-9 && std::fabs(o.x + 10) < 1e-9);
    }
    // two stacks (StackID) and a localizer frame type inside one enhanced object
    {
        DS d = enhanced_ds(4, {0, 1, 0, 1}, true, 1.0);
        El* per = nullptr;
        for (auto& e : d.els)
            if (e.tag == dcm::PerFrameFunctionalGroupsSequence) per = &e;
        for (int i = 2; i < 4; i++) {
            DS fc;
            fc.s(dcm::StackID, "SH", "2");
            per->items[i].seq(dcm::FrameContentSequence, {fc});
        }
        DS ft;
        ft.s(dcm::FrameType, "CS", "ORIGINAL\\PRIMARY\\LOCALIZER\\NONE");
        per->items[3].seq(dcm::CTImageFrameTypeSequence, {ft});
        d.raw(dcm::PixelData, "OW", native_bytes(std::vector<int64_t>(4 * npix, 7), 16, false));
        write_file(dir + "/multi/enh.dcm", part10(d, ts::ExplicitLE));
        ScanResult r;
        CHECK(scan_directory(dir + "/multi", r));
        int loc = 0;
        for (auto& s : r.stacks) loc += s.localizer && s.classifyReason == "ImageType LOCALIZER";
        CHECK(r.stacks.size() == 3);
        CHECK(loc == 1);
    }
    fs::remove_all(dir);
    return g_fail ? 1 : 0;
}

// Gantry tilt: slice origins drift along y; the affine must be sheared and world-space
// resampling (channels.cpp resample_volume) must reproduce an analytic linear field.
static int test_tilt() {
    std::string dir = tmpdir("tilt");
    double tiltDeg = 15.0, step = 1.0;
    double dy = step * std::tan(tiltDeg * M_PI / 180.0);
    Img m;
    m.rows = 20;
    m.cols = 16;
    m.psr = 0.8;
    m.psc = 0.6;
    m.rescale = true;
    m.slope = 0.25;
    m.intercept = 0;
    std::vector<Vec3> ipps;
    int nz = 12;
    for (int k = 0; k < nz; k++) ipps.push_back(Vec3(-5, -8 + dy * k, 3 + step * k));
    // field f(x,y,z) = 2x + 3y + 5z (in stored units x4)
    auto f = [](const Vec3& p) { return 2 * p.x + 3 * p.y + 5 * p.z; };
    write_series(dir, "t", m, ipps, [&](int k, int i, int j) -> int64_t {
        Vec3 p = ipps[k] + Vec3(1, 0, 0) * (i * m.psc) + Vec3(0, 1, 0) * (j * m.psr);
        return (int64_t)std::llround(4 * f(p) + 400);
    });
    ScanResult r;
    CHECK(scan_directory(dir, r));
    CHECK(r.stacks.size() == 1);
    if (r.stacks.empty()) return 1;
    const Stack& s = r.stacks[0];
    std::printf("tilt detected %d: %.3f deg, drift %.3f mm\n", s.tilted, s.tiltDeg, s.maxShearMm);
    CHECK(s.tilted && std::fabs(s.tiltDeg - tiltDeg) < 1e-6);
    CHECK(s.flags().find("TILT") != std::string::npos);
    CHECK(std::fabs(s.sliceSpacing - step) < 1e-9);
    Vec3 c2 = s.ijk2lps.col(2);
    CHECK(std::fabs(c2.y - dy) < 1e-9 && std::fabs(c2.z - step) < 1e-9);
    for (int k = 0; k < nz; k++) CHECK((s.ijk2lps.apply(Vec3(0, 0, k)) - ipps[k]).norm() < 1e-6);
    Volume<float> v;
    CHECK(load_stack(s, v));
    // resample onto an axis-aligned grid inside the sheared volume
    Mat4 g;
    g.setCol(0, Vec3(0.5, 0, 0));
    g.setCol(1, Vec3(0, 0.5, 0));
    g.setCol(2, Vec3(0, 0, 0.5));
    g.setCol(3, Vec3(-3, -8 + dy * 11 + 1, 5));  // inside for all z in [5, 10]
    VolumeF out;
    resample_volume(v, g, 10, 10, 10, out, false);
    double maxErr = 0;
    size_t nanCount = 0;
    for (int k = 0; k < 10; k++)
        for (int j = 0; j < 10; j++)
            for (int i = 0; i < 10; i++) {
                float x = out.at(i, j, k);
                if (!std::isfinite(x)) { nanCount++; continue; }
                Vec3 p = g.apply(Vec3(i, j, k));
                maxErr = std::max(maxErr, std::fabs(x - (f(p) + 100)));
            }
    std::printf("sheared resample: max error %.4f (%zu outside)\n", maxErr, nanCount);
    CHECK(nanCount == 0);
    CHECK(maxErr < 0.3);  // stored values are rounded to 0.25 units
    // the inverse of the sheared affine maps the slice origins back to (0,0,k)
    Mat4 inv = v.lps2ijk();
    CHECK((inv.apply(ipps[5]) - Vec3(0, 0, 5)).norm() < 1e-6);
    // NIfTI round trip keeps the sheared affine (sform)
    std::string e;
    CHECK(write_nifti(dir + "/t.nii.gz", v, &e));
    Volume<float> w;
    CHECK(read_nifti(dir + "/t.nii.gz", w, &e));
    double md = 0;
    for (int a = 0; a < 3; a++)
        for (int b = 0; b < 4; b++) md = std::max(md, std::fabs(w.ijk2lps.m[a][b] - v.ijk2lps.m[a][b]));
    CHECK(md < 1e-3);
    fs::remove_all(dir);
    return g_fail ? 1 : 0;
}

static int test_irregular() {
    std::string dir = tmpdir("irr");
    Img m;
    m.rows = 4;
    m.cols = 4;
    std::vector<double> z = {0, 1.0, 2.0, 3.05, 4.0, 6.0, 7.0, 8.0};  // jitter and one missing slice
    std::vector<Vec3> ipps;
    for (double v : z) ipps.push_back(Vec3(0, 0, v));
    write_series(dir, "i", m, ipps, [&](int k, int, int) -> int64_t { return (int64_t)std::llround(100 * z[k]); });
    ScanResult r;
    CHECK(scan_directory(dir, r));
    CHECK(r.stacks.size() == 1);
    if (r.stacks.empty()) return 1;
    const Stack& s = r.stacks[0];
    CHECK(s.irregular && s.flags().find("IRR") != std::string::npos);
    CHECK(s.sourcePositions.size() == z.size());
    std::printf("irregular: %d slices at %.3f mm from %zu\n", s.nslices, s.sliceSpacing, s.slices.size());
    CHECK(std::fabs(s.sliceSpacing - 0.95) < 1e-9);  // min step (>= half the median)
    CHECK(s.nslices == (int)std::floor(8.0 / 0.95 + 1e-6) + 1);
    Volume<float> v;
    LoadReport rep;
    CHECK(load_stack(s, v, LoadOptions(), &rep));
    CHECK(rep.resampled && v.nz == s.nslices);
    double maxErr = 0;
    for (int k = 0; k < v.nz; k++) {
        double zz = v.ijk2lps.apply(Vec3(0, 0, k)).z;
        maxErr = std::max(maxErr, std::fabs(v.at(1, 1, k) - 100 * zz));
    }
    CHECK(maxErr < 1e-3);
    // a large gap splits the series instead
    std::string d2 = dir + "/gap";
    std::vector<Vec3> g;
    for (int k = 0; k < 6; k++) g.push_back(Vec3(0, 0, k));
    for (int k = 0; k < 6; k++) g.push_back(Vec3(0, 0, 40 + k));
    Img m2 = m;
    m2.series = "1.2.826.0.1.99.7";
    write_series(d2, "g", m2, g, [](int, int, int) -> int64_t { return 1; });
    ScanResult r2;
    CHECK(scan_directory(d2, r2));
    CHECK(r2.stacks.size() == 2 && r2.stacks[0].nslices == 6 && !r2.stacks[0].irregular);
    fs::remove_all(dir);
    return g_fail ? 1 : 0;
}

static int test_duplicates() {
    std::string dir = tmpdir("dup");
    Img m;
    m.rows = 4;
    m.cols = 4;
    // sporadic duplicate: slice 3 acquired twice (instance 10 is the repeat)
    std::vector<Vec3> ipps;
    for (int k = 0; k < 8; k++) ipps.push_back(Vec3(0, 0, k * 2.0));
    write_series(dir + "/a", "d", m, ipps, [](int k, int, int) -> int64_t { return k; });
    Img rep = m;
    rep.instance = 10;
    rep.ipp = Vec3(0, 0, 6.0);
    write_file(dir + "/a/repeat.dcm", native_file(rep, std::vector<int64_t>(16, 99), ts::ExplicitLE));
    ScanResult r;
    CHECK(scan_directory(dir + "/a", r));
    CHECK(r.stacks.size() == 1);
    if (!r.stacks.empty()) {
        const Stack& s = r.stacks[0];
        CHECK(s.nslices == 8 && s.duplicatesRemoved == 1 && !s.irregular);
        CHECK(s.flags().find("DUP") != std::string::npos);
        Volume<float> v;
        CHECK(load_stack(s, v));
        CHECK(v.at(0, 0, 3) == 99);  // the latest instance is kept
    }
    // systematic repeats (two time points): two stacks
    Img m2 = m;
    m2.series = "1.2.826.0.1.99.8";
    write_series(dir + "/b", "p1_", m2, ipps, [](int, int, int) -> int64_t { return 1; });
    m2.instance = 100;
    write_series(dir + "/b", "p2_", m2, ipps, [](int, int, int) -> int64_t { return 2; });
    ScanResult r2;
    CHECK(scan_directory(dir + "/b", r2));
    CHECK(r2.stacks.size() == 2 && r2.stacks[0].nslices == 8 && r2.stacks[1].nslices == 8);
    fs::remove_all(dir);
    return g_fail ? 1 : 0;
}

static int test_mixed_geometry() {
    std::string dir = tmpdir("mixed");
    Img m;
    m.rows = 8;
    m.cols = 8;
    std::vector<Vec3> ipps;
    for (int k = 0; k < 5; k++) ipps.push_back(Vec3(0, 0, k));
    write_series(dir, "a", m, ipps, [](int, int, int) -> int64_t { return 1; });
    Img b = m;  // other pixel spacing (like 0.352 vs 0.469)
    b.psr = b.psc = 0.352;
    b.instance = 20;
    write_series(dir, "b", b, ipps, [](int, int, int) -> int64_t { return 1; });
    Img c = m;  // other matrix
    c.rows = 6;
    c.instance = 40;
    write_series(dir, "c", c, ipps, [](int, int, int) -> int64_t { return 1; });
    Img d = m;  // other thickness
    d.thick = 3;
    d.instance = 60;
    write_series(dir, "d", d, ipps, [](int, int, int) -> int64_t { return 1; });
    Img e = m;  // other orientation (coronal)
    e.rowDir = Vec3(1, 0, 0);
    e.colDir = Vec3(0, 0, -1);
    e.instance = 80;
    std::vector<Vec3> cor;
    for (int k = 0; k < 5; k++) cor.push_back(Vec3(0, k, 0));
    write_series(dir, "e", e, cor, [](int, int, int) -> int64_t { return 1; });
    ScanResult r;
    CHECK(scan_directory(dir, r));
    CHECK(r.stacks.size() == 5);
    for (auto& s : r.stacks) CHECK(s.nslices == 5 && s.stacksInSeries == 5);
    fs::remove_all(dir);
    return g_fail ? 1 : 0;
}

static int test_filtering() {
    std::string dir = tmpdir("filter");
    Img m;
    m.rows = 8;
    m.cols = 8;
    std::vector<Vec3> ipps;
    for (int k = 0; k < 10; k++) ipps.push_back(Vec3(0, 0, k));
    write_series(dir + "/ax", "ax", m, ipps, [](int k, int, int) -> int64_t { return 1024 + k; });
    // localizer by ImageType (2 slices), by description, and a single slice
    Img loc = m;
    loc.series = "1.2.826.0.1.99.20";
    loc.seriesNumber = 20;
    loc.imageType = "ORIGINAL\\PRIMARY\\LOCALIZER";
    write_series(dir + "/loc", "l", loc, {Vec3(0, 0, 0), Vec3(0, 0, 50)}, [](int, int, int) -> int64_t { return 0; });
    Img sc = m;
    sc.series = "1.2.826.0.1.99.21";
    sc.seriesNumber = 21;
    sc.desc = "Topogram 0.6 T20s";
    write_series(dir + "/topo", "t", sc, {Vec3(0, 0, 0), Vec3(0, 0, 1)}, [](int, int, int) -> int64_t { return 0; });
    // secondary capture without geometry (dose page), RGB
    Img dose = m;
    dose.sop = "1.2.840.10008.5.1.4.1.1.7";
    dose.series = "1.2.826.0.1.99.22";
    dose.seriesNumber = 999;
    dose.desc = "Dose Report";
    dose.geometry = false;
    dose.alloc = dose.stored = 8;
    dose.pixrep = 0;
    dose.spp = 3;
    dose.photometric = "RGB";
    write_file(dir + "/sc/dose.dcm", native_file(dose, std::vector<int64_t>(64 * 3, 128), ts::ExplicitLE));
    // non-image objects
    for (auto sop : std::vector<std::pair<const char*, const char*>>{{"1.2.840.10008.5.1.4.1.1.88.22", "sr"},
                                                                    {"1.2.840.10008.5.1.4.1.1.88.59", "ko"},
                                                                    {"1.2.840.10008.5.1.4.1.1.11.1", "pr"},
                                                                    {"1.2.840.10008.5.1.4.1.1.104.1", "pdf"},
                                                                    {"1.2.840.10008.5.1.4.1.1.481.3", "rt"},
                                                                    {"1.2.840.10008.5.1.4.1.1.9.1.1", "ecg"}}) {
        DS d;
        d.s(dcm::SOPClassUID, "UI", sop.first);
        d.s(dcm::SeriesInstanceUID, "UI", std::string("1.2.826.0.1.99.3.") + sop.second);
        d.s(dcm::Modality, "CS", "OT");
        write_file(dir + "/misc/" + sop.second + ".dcm", part10(d, ts::ImplicitLE));
    }
    // DICOMDIR (by name and by content)
    {
        DS d;
        d.s(MKTAG(0x0004, 0x1130), "CS", "TEST");
        d.seq(dcm::DirectoryRecordSequence, {DS().s(MKTAG(0x0004, 0x1430), "CS", "PATIENT")});
        write_file(dir + "/DICOMDIR", part10(d, ts::ExplicitLE));
        write_file(dir + "/misc/dirfile", part10(DS(d).s(dcm::SOPClassUID, "UI", "1.2.840.10008.1.3.10"), ts::ExplicitLE));
    }
    // random non-DICOM files, a JPEG preview, an HTML page, an empty file
    {
        std::mt19937 rng(11);
        for (int i = 0; i < 20; i++) {
            std::vector<uint8_t> b(50 + rng() % 3000);
            for (auto& x : b) x = (uint8_t)rng();
            write_file(dir + "/junk/blob" + std::to_string(i), b);
        }
        write_file(dir + "/junk/preview.jpg", {0xFF, 0xD8, 0xFF, 0xE0, 0, 16, 'J', 'F', 'I', 'F'});
        write_file(dir + "/junk/index.html", std::vector<uint8_t>{'<', 'h', 't', 'm', 'l', '>'});
        write_file(dir + "/junk/empty", {});
        write_file(dir + "/junk/text.dat", std::vector<uint8_t>(500, 'A'));
    }
    // valid implicit-VR file without preamble and meta (must still be read)
    {
        Img p = m;
        p.series = "1.2.826.0.1.99.30";
        p.seriesNumber = 30;
        for (int k = 0; k < 3; k++) {
            p.instance = k + 1;
            p.ipp = Vec3(0, 0, k);
            write_file(dir + "/raw/IM" + std::to_string(k), native_file(p, std::vector<int64_t>(64, 5), ts::ImplicitLE, nullptr, false));
        }
    }
    ScanResult r;
    double t0 = now_s();
    CHECK(scan_directory(dir, r));
    std::printf("filter scan: %zu files, %zu DICOM, %zu image, %zu stacks, %zu non-image, %zu DICOMDIR, %zu ext, %zu non-DICOM (%.3f s)\n",
                r.filesSeen, r.dicomFiles, r.imageFiles, r.stacks.size(), r.nonImageFiles, r.dicomdirFiles, r.extensionSkipped,
                r.nonDicomFiles, now_s() - t0);
    CHECK(r.nonImageFiles == 6);
    CHECK(r.dicomdirFiles == 2);
    CHECK(r.extensionSkipped == 2);
    CHECK(r.nonDicomFiles == 22);
    CHECK(r.skippedSopClasses["SR"] == 1 && r.skippedSopClasses["KO"] == 1 && r.skippedSopClasses["PR"] == 1 &&
          r.skippedSopClasses["PDF"] == 1 && r.skippedSopClasses["RT"] == 1 && r.skippedSopClasses["WAVEFORM"] == 1);
    std::map<int, const Stack*> bySer;
    for (auto& s : r.stacks) bySer[s.seriesNumber] = &s;
    CHECK(r.stacks.size() == 5);
    CHECK(bySer.count(1) && !bySer[1]->localizer && !bySer[1]->secondary && bySer[1]->acquisitionType == "ORIGINAL");
    CHECK(bySer.count(20) && bySer[20]->is_localizer() && bySer[20]->acquisitionType == "LOCALIZER");
    CHECK(bySer.count(21) && bySer[21]->is_localizer());
    CHECK(bySer.count(999) && bySer[999]->is_secondary() && bySer[999]->doseReport && bySer[999]->noGeometry);
    CHECK(bySer.count(30) && bySer[30]->nslices == 3);
    // ranking excludes localizers and secondaries
    std::vector<int> rank = rank_stacks_for_ct(r);
    CHECK(rank.size() == 2);
    CHECK(!rank.empty() && r.stacks[(size_t)rank[0]].seriesNumber == 1);
    CHECK(r.studyModality == "CT");
    // color secondary capture loads as luminance
    if (bySer.count(999)) {
        Volume<float> v;
        CHECK(load_stack(*bySer[999], v));
        CHECK(!v.data.empty() && std::fabs(v.data[0] - 128) < 1e-3);
    }
    // description / classification helpers
    CHECK(description_is_localizer("3-Pl Loc fast") && description_is_localizer("AAHScout") &&
          description_is_localizer("SURVEY_SAG") && description_is_localizer("LOCALIZER"));
    CHECK(!description_is_localizer("Ax T1 BLOCK") && !description_is_localizer("Velocity map") &&
          !description_is_localizer("LOW DOSE CHEST"));
    CHECK(description_is_dose("Dose Report") && !description_is_dose("LOW DOSE CHEST"));
    CHECK(skip_by_extension("a/b/c.JPG") && !skip_by_extension("a/IM0001") && !skip_by_extension("x/1.2.3.4") &&
          !skip_by_extension("y.dcm"));
    fs::remove_all(dir);
    return g_fail ? 1 : 0;
}

static int test_ranking() {
    ScanResult r;
    auto mk = [&](int ser, int rows, int n, double ps, double sp, bool derived, const std::string& ori) {
        Stack s;
        s.modality = "CT";
        s.seriesNumber = ser;
        s.rows = s.cols = rows;
        s.nslices = n;
        s.pixelSpacingRow = s.pixelSpacingCol = ps;
        s.sliceSpacing = sp;
        s.derived = derived;
        s.orientation = ori;
        s.id = (int)r.stacks.size();
        r.stacks.push_back(s);
    };
    mk(1, 512, 300, 0.7, 0.7, false, "AX");   // 0: thin original axial
    mk(2, 512, 60, 0.7, 5.0, false, "AX");    // 1: thick slices
    mk(3, 512, 300, 0.7, 0.7, true, "COR");   // 2: derived coronal reformat
    mk(4, 512, 300, 0.7, 0.7, false, "COR");  // 3: original coronal
    mk(5, 512, 300, 0.35, 0.7, false, "AX");  // 4: same voxels, smaller FOV
    Stack loc;
    loc.modality = "CT";
    loc.localizer = true;
    loc.nslices = 1;
    loc.id = 5;
    r.stacks.push_back(loc);
    Stack mr = r.stacks[0];
    mr.modality = "MR";
    mr.id = 6;
    r.stacks.push_back(mr);
    std::vector<int> rank = rank_stacks_for_ct(r);
    for (int x : rank) std::printf(" %d(%.2f)", x, ct_rank_score(r.stacks[(size_t)x]));
    std::printf("\n");
    CHECK(rank.size() == 5);
    // thin original axial, then original coronal (same coverage), then the small-FOV axial
    // (quarter coverage), the derived reformat and the thick-slice stack
    CHECK(rank.size() == 5 && rank[0] == 0 && rank[1] == 3 && rank[2] == 4 && rank[3] == 2 && rank[4] == 1);
    return g_fail ? 1 : 0;
}

static int test_large() {
    // block factors
    int fi, fk;
    choose_block_factors(512, 512, 400, 0.5, 0.5, 0, fi, fk);
    CHECK(fi == 1 && fk == 1);
    choose_block_factors(512, 512, 400, 0.5, 0.5, 512 * 512 * 400 / 8, fi, fk);
    CHECK(fi == 2 && fk == 2);
    choose_block_factors(512, 512, 100, 0.5, 2.0, 512 * 512 * 100 / 4, fi, fk);
    CHECK(fi == 2 && fk == 1);  // thick slices: in-plane first
    size_t mv = suggest_max_voxels();
    std::printf("suggest_max_voxels: %zu M\n", mv >> 20);
    CHECK(mv >= ((size_t)32 << 20) && mv <= ((size_t)2048 << 20));
    // load with a budget
    std::string dir = tmpdir("large");
    Img m;
    m.rows = 30;
    m.cols = 31;
    m.psr = 0.5;
    m.psc = 0.5;
    std::vector<Vec3> ipps;
    for (int k = 0; k < 9; k++) ipps.push_back(Vec3(10, 20, 30 + 0.5 * k));
    write_series(dir, "l", m, ipps, [](int k, int i, int j) -> int64_t { return i + 100 * j + 10000 * k; });
    ScanResult r;
    CHECK(scan_directory(dir, r));
    CHECK(r.stacks.size() == 1);
    if (r.stacks.empty()) return 1;
    Volume<float> full, small;
    CHECK(load_stack(r.stacks[0], full));
    LoadOptions o;
    o.maxVoxels = 16 * 15 * 5;  // exactly the 2x2x2 block grid
    LoadReport rep;
    CHECK(load_stack(r.stacks[0], small, o, &rep));
    std::printf("block averaged to %dx%dx%d (factors %d,%d)\n", small.nx, small.ny, small.nz, rep.blockInPlane, rep.blockSlice);
    CHECK(small.size() <= o.maxVoxels);
    CHECK(rep.blockInPlane == 2 && rep.blockSlice == 2);
    CHECK(small.nx == 16 && small.ny == 15 && small.nz == 5);
    // a full block: mean of the 8 voxels, at the centre of the block in world space
    double sum = 0;
    for (int k = 2; k < 4; k++)
        for (int j = 4; j < 6; j++)
            for (int i = 6; i < 8; i++) sum += full.at(i, j, k);
    CHECK(std::fabs(small.at(3, 2, 1) - sum / 8) < 1e-3);
    Vec3 cs = small.ijk2lps.apply(Vec3(3, 2, 1)), cf = full.ijk2lps.apply(Vec3(6.5, 4.5, 2.5));
    CHECK((cs - cf).norm() < 1e-9);
    CHECK(std::fabs(small.spacing().x - 1.0) < 1e-9 && std::fabs(small.spacing().z - 1.0) < 1e-9);
    fs::remove_all(dir);
    return g_fail ? 1 : 0;
}

static int test_color() {
    int rows = 4, cols = 6, n = rows * cols;
    std::vector<int64_t> rgb;
    for (int i = 0; i < n; i++) { rgb.push_back(10 * i); rgb.push_back(5 * i); rgb.push_back(255 - 10 * i % 256); }
    auto lum = [&](int i) { return rgb_luminance((float)rgb[i * 3], (float)rgb[i * 3 + 1], (float)rgb[i * 3 + 2]); };
    for (int planar : {0, 1}) {
        Img m;
        m.rows = rows;
        m.cols = cols;
        m.alloc = m.stored = 8;
        m.pixrep = 0;
        m.spp = 3;
        m.photometric = "RGB";
        DS d = image_ds(m);
        d.us(dcm::PlanarConfiguration, planar);
        std::vector<int64_t> v = rgb;
        if (planar) {
            v.clear();
            for (int s = 0; s < 3; s++)
                for (int i = 0; i < n; i++) v.push_back(rgb[i * 3 + s] & 255);
        } else {
            for (auto& x : v) x &= 255;
        }
        for (auto& x : rgb) x &= 255;
        d.raw(dcm::PixelData, "OB", native_bytes(v, 8, false));
        DicomFile f;
        CHECK(load_mem(f, part10(d, ts::ExplicitLE)));
        std::vector<float> out;
        std::string err, warn;
        CHECK(decode_frame_stored(f, 0, out, &err, &warn));
        CHECK(warn.find("luminance") != std::string::npos);
        bool same = out.size() == (size_t)n;
        for (int i = 0; same && i < n; i++) same = std::fabs(out[i] - lum(i)) < 1e-3;
        CHECK(same);
    }
    // YBR_FULL: luminance is Y; YBR_FULL_422: Y Y Cb Cr
    {
        Img m;
        m.rows = rows;
        m.cols = cols;
        m.alloc = m.stored = 8;
        m.pixrep = 0;
        m.spp = 3;
        m.photometric = "YBR_FULL";
        std::vector<int64_t> v;
        for (int i = 0; i < n; i++) { v.push_back(i * 7); v.push_back(128); v.push_back(90); }
        DicomFile f;
        CHECK(load_mem(f, native_file(m, v, ts::ExplicitLE)));
        std::vector<float> out;
        CHECK(decode_frame_stored(f, 0, out, nullptr));
        CHECK(out.size() == (size_t)n && out[5] == 35);
        m.photometric = "YBR_FULL_422";
        std::vector<int64_t> v2;
        for (int i = 0; i < n; i += 2) { v2.push_back(i * 7); v2.push_back((i + 1) * 7); v2.push_back(128); v2.push_back(90); }
        DS d = image_ds(m);
        d.raw(dcm::PixelData, "OB", native_bytes(v2, 8, false));
        DicomFile g;
        CHECK(load_mem(g, part10(d, ts::ExplicitLE)));
        CHECK(decode_frame_stored(g, 0, out, nullptr));
        CHECK(out.size() == (size_t)n && out[5] == 35 && out[6] == 42);
    }
    // PALETTE COLOR with 16-bit tables
    {
        Img m;
        m.rows = rows;
        m.cols = cols;
        m.alloc = m.stored = 8;
        m.pixrep = 0;
        m.photometric = "PALETTE COLOR";
        DS d = image_ds(m);
        std::vector<int64_t> lr, lg, lb;
        for (int i = 0; i < 256; i++) { lr.push_back(i * 256); lg.push_back(65535 - i * 256); lb.push_back(1000); }
        for (Tag t : {dcm::RedPaletteDescriptor, dcm::GreenPaletteDescriptor, dcm::BluePaletteDescriptor})
            d.n(t, "US", {256, 0, 16});
        d.raw(dcm::RedPaletteData, "OW", native_bytes(lr, 16, false));
        d.raw(dcm::GreenPaletteData, "OW", native_bytes(lg, 16, false));
        d.raw(dcm::BluePaletteData, "OW", native_bytes(lb, 16, false));
        std::vector<int64_t> idx;
        for (int i = 0; i < n; i++) idx.push_back(i * 10);
        d.raw(dcm::PixelData, "OB", native_bytes(idx, 8, false));
        DicomFile f;
        CHECK(load_mem(f, part10(d, ts::ExplicitLE)));
        std::vector<float> out;
        std::string warn;
        CHECK(decode_frame_stored(f, 0, out, nullptr, &warn));
        float want = rgb_luminance(30 * 256.f, 65535 - 30 * 256.f, 1000);
        CHECK(out.size() == (size_t)n && std::fabs(out[3] - want) < 0.5f);
        CHECK(warn.find("PALETTE") != std::string::npos);
    }
    return g_fail ? 1 : 0;
}

static int test_phi() {
    DicomElement e;
    e.tag = dcm::PatientName;
    e.vr = "PN";
    CHECK(dicom_is_phi_element(e));
    for (Tag t : {dcm::PatientID, dcm::PatientBirthDate, dcm::StudyDate, MKTAG(0x0008, 0x0050), MKTAG(0x0008, 0x0080),
                  MKTAG(0x0008, 0x0090), MKTAG(0x0008, 0x1010), MKTAG(0x0008, 0x1070), MKTAG(0x0020, 0x0010),
                  MKTAG(0x0040, 0xA160)})
        CHECK(dicom_is_phi_tag(t));
    for (Tag t : {dcm::Modality, dcm::SeriesDescription, dcm::Rows, dcm::RescaleIntercept, MKTAG(0x0010, 0x0040)})
        CHECK(!dicom_is_phi_tag(t));
    e.tag = MKTAG(0x0009, 0x1010);  // private
    e.vr = "LO";
    CHECK(dicom_is_phi_element(e));
    // the scan keeps no identifying values: Stack holds technical fields only
    std::string dir = tmpdir("phi");
    Img m;
    write_series(dir, "p", m, {Vec3(0, 0, 0), Vec3(0, 0, 1)}, [](int, int, int) -> int64_t { return 0; });
    ScanResult r;
    CHECK(scan_directory(dir, r));
    CHECK(r.stacks.size() == 1);
    // dumpTags masks names unless asked
    DicomFile f;
    CHECK(f.load(r.stacks[0].slices[0].path, false));
    std::ostringstream a, b;
    f.dumpTags(a, false);
    f.dumpTags(b, true);
    CHECK(a.str().find("DOE^JANE") == std::string::npos && b.str().find("DOE^JANE") != std::string::npos);
    fs::remove_all(dir);
    return g_fail ? 1 : 0;
}

// ============================================================ real data
static std::vector<std::string> local_studies() {
    std::vector<std::string> r;
    for (const char* n : {"mri_lumbar", "ct_temporal_a", "ct_iac_b"}) {
        std::string d = kLocal + "/data/" + n;
        if (!kLocal.empty() && fs::exists(d)) r.push_back(d);
    }
    return r;
}

static std::vector<std::string> testdata_studies() {
    std::vector<std::string> r;
    std::string root = kTestdata;
    std::error_code ec;
    if (root.empty() || !fs::is_directory(root, ec)) return r;
    for (auto& e : fs::directory_iterator(root, ec))
        if (e.is_directory()) r.push_back(e.path().string());
    std::sort(r.begin(), r.end());
    return r;
}

struct HuStats {
    double air = 0, soft = 0, bone = 0;
    size_t n = 0;
};
static HuStats hu_stats(const Volume<float>& v) {
    HuStats h;
    size_t air = 0, soft = 0, bone = 0, n = 0;
    for (float x : v.data) {
        if (x == -1024.f) continue;  // padding / exact air replacement
        n++;
        if (x >= -1100 && x <= -900) air++;
        if (x >= 0 && x <= 100) soft++;
        if (x > 700) bone++;
    }
    h.n = n;
    h.air = n ? (double)air / n : 0;
    h.soft = n ? (double)soft / n : 0;
    h.bone = n ? (double)bone / n : 0;
    return h;
}

// Most common value bin (10 HU) below -500 HU must lie within -1000 +- 100.
static double air_peak(const Volume<float>& v) {
    std::map<int, size_t> hist;
    for (float x : v.data)
        if (x < -500 && x != -1024.f) hist[(int)std::floor(x / 10)]++;
    int best = 0;
    size_t bc = 0;
    for (auto& kv : hist)
        if (kv.second > bc) { bc = kv.second; best = kv.first; }
    return bc ? best * 10.0 + 5 : 0;
}

static int check_ct_study(const std::string& name, double expectIntercept) {
    std::string d = kLocal + "/data/" + name;
    if (kLocal.empty() || !fs::exists(d)) { std::printf("SKIP: %s absent\n", name.c_str()); return SKIP; }
    ScanResult r;
    CHECK(scan_directory(d, r));
    CHECK(r.studyModality == "CT");
    std::vector<int> rank = rank_stacks_for_ct(r);
    CHECK(!rank.empty());
    if (rank.empty()) return 1;
    const Stack* wide = nullptr;  // widest-FOV original stack (has air around the head)
    for (int id : rank) {
        const Stack& s = r.stacks[(size_t)id];
        if (s.derived) continue;
        if (!wide || s.cols * s.pixelSpacingCol > wide->cols * wide->pixelSpacingCol) wide = &s;
    }
    CHECK(wide != nullptr);
    if (!wide) return 1;
    CHECK(std::fabs(wide->rescaleIntercept - expectIntercept) < 1e-6);
    Volume<float> v;
    LoadReport rep;
    std::string err;
    CHECK(load_stack(*wide, v, LoadOptions(), &rep, &err));
    HuStats h = hu_stats(v);
    double peak = air_peak(v);
    float mn = *std::min_element(v.data.begin(), v.data.end());
    std::printf("%s stack %d (series %d): air peak %.0f HU, air %.3f soft %.3f bone %.4f, min %.0f, %zu padded\n",
                name.c_str(), wide->id, wide->seriesNumber, peak, h.air, h.soft, h.bone, mn, rep.padVoxels);
    CHECK(std::fabs(peak + 1000) <= 100);
    CHECK(h.air > 0.02);
    CHECK(h.soft > 0.05);
    CHECK(h.bone > 0.001);
    CHECK(mn > -2000);  // padding and <= -2000 HU replaced
    if (wide->hasPixelPadding) CHECK(rep.padVoxels > 0);
    return g_fail ? 1 : 0;
}

static int test_real_ct_temporal() { return check_ct_study("ct_temporal_a", 0.0); }

static int test_real_ct_iac() {
    int rc = check_ct_study("ct_iac_b", -1024.0);
    if (rc == SKIP) return rc;
    std::string d = kLocal + "/data/ct_iac_b";
    ScanResult r;
    CHECK(scan_directory(d, r));
    // mixed-geometry reformat series split by pixel spacing
    for (int ser : {601, 611}) {
        std::set<long> spacings;
        int n = 0;
        for (auto& s : r.stacks)
            if (s.seriesNumber == ser) { n++; spacings.insert(std::lround(s.pixelSpacingCol * 1000)); }
        std::printf("series %d: %d stacks, %zu pixel spacings\n", ser, n, spacings.size());
        CHECK(n >= 2);
    }
    bool has352 = false, has469 = false;
    for (auto& s : r.stacks)
        if (s.seriesNumber == 601) {
            if (std::fabs(s.pixelSpacingCol - 0.352) < 0.001) has352 = true;
            if (std::fabs(s.pixelSpacingCol - 0.469) < 0.001) has469 = true;
        }
    CHECK(has352 && has469);
    CHECK(r.dicomdirFiles == 1);
    CHECK(r.extensionSkipped > 1000);  // jpg previews and the viewer bundle are never opened
    return g_fail ? 1 : 0;
}

static int load_all(const std::vector<std::string>& dirs, int& stacks) {
    int bad = 0;
    for (const std::string& d : dirs) {
        ScanResult r;
        std::string err;
        CHECK(scan_directory(d, r, &err));
        double t0 = now_s();
        for (const Stack& s : r.stacks) {
            Volume<float> v;
            LoadReport rep;
            if (!load_stack(s, v, LoadOptions(), &rep, &err)) {
                std::printf("  FAIL %s stack %d (series %d): %s\n", fs::path(d).filename().string().c_str(), s.id,
                            s.seriesNumber, err.c_str());
                bad++;
                continue;
            }
            stacks++;
            bool finite = true;
            for (float x : v.data)
                if (!std::isfinite(x)) { finite = false; break; }
            CHECK(finite);
            CHECK(v.nx == (s.cols) && v.ny == s.rows && v.nz == s.nslices);
        }
        for (const Stack& s : r.unsupported)
            std::printf("  %s: series %d not decodable in this build: %s\n", fs::path(d).filename().string().c_str(),
                        s.seriesNumber, s.decodeError.c_str());
        std::printf("%s: %zu stacks (%zu unsupported) loaded in %.2f s\n", fs::path(d).filename().string().c_str(),
                    r.stacks.size(), r.unsupported.size(), now_s() - t0);
    }
    return bad;
}

static int test_real_load_local() {
    std::vector<std::string> dirs = local_studies();
    if (dirs.empty()) { std::printf("SKIP: no local studies\n"); return SKIP; }
    int n = 0;
    CHECK(load_all(dirs, n) == 0);
    std::printf("%d stacks loaded\n", n);
    return g_fail ? 1 : 0;
}

static int test_real_load_testdata() {
    std::vector<std::string> dirs = testdata_studies();
    if (dirs.empty()) { std::printf("SKIP: no testdata\n"); return SKIP; }
    int n = 0;
    CHECK(load_all(dirs, n) == 0);
    std::printf("%d stacks loaded from %zu studies\n", n, dirs.size());
    // syntaxes / SOP classes exercised
    std::map<std::string, int> tsCount, sopCount;
    for (const std::string& d : dirs) {
        ScanResult r;
        scan_directory(d, r);
        for (auto& s : r.stacks) {
            tsCount[transfer_syntax_name(s.transferSyntaxUID)]++;
            sopCount[sop_class_name(s.sopClassUID)]++;
        }
    }
    std::printf("transfer syntaxes:");
    for (auto& kv : tsCount) std::printf(" %s(%d)", kv.first.c_str(), kv.second);
    std::printf("\nSOP classes:");
    for (auto& kv : sopCount) std::printf(" %s(%d)", kv.first.c_str(), kv.second);
    std::printf("\n");
    // enhanced CT: per-frame positions sorted, two frames 10 mm apart
    std::string enh = kTestdata + "/enh_ct_01";
    if (fs::exists(enh)) {
        ScanResult r;
        CHECK(scan_directory(enh, r));
        CHECK(r.stacks.size() == 1 && r.stacks[0].multiframe && r.stacks[0].nslices == 2);
    }
    return g_fail ? 1 : 0;
}

// Built-in decoders against GDCM on every image file of the codec sample sets.
static int test_real_codecs() {
#ifndef DV_HAVE_GDCM
    std::printf("SKIP: built without GDCM\n");
    return SKIP;
#else
    std::vector<std::string> dirs;
    for (const std::string& d : testdata_studies())
        if (d.find("codec") != std::string::npos || d.find("enh_") != std::string::npos) dirs.push_back(d);
    if (dirs.empty()) { std::printf("SKIP: codec sample sets absent\n"); return SKIP; }
    int compared = 0;
    for (const std::string& d : dirs)
        for (const std::string& p : list_files_recursive(d)) {
            if (!DicomFile::looksLikeDicom(p)) continue;
            DicomFile f;
            if (!f.load(p, false) || !f.hasPixelData()) continue;
            std::string tsu = f.transferSyntax();
            if (!codec_is_builtin_syntax(tsu)) continue;
            if (sop_is_non_image(f.str(dcm::SOPClassUID))) continue;  // e.g. 1-bit SEG objects
            std::vector<float> a, b;
            int r, c, n, r2, c2, n2;
            std::string e1, e2;
            // stored values: GDCM does not apply MR rescale (Philips), the built-in path does
            bool ok1 = decode_pixels(f, a, r, c, n, &e1, false), ok2 = decode_pixels_gdcm(p, b, r2, c2, n2, &e2, false);
            if (!ok1) std::printf("  own decode failed %s: %s\n", fs::path(p).filename().string().c_str(), e1.c_str());
            CHECK(ok1);
            if (!ok2) continue;  // GDCM cannot read it: nothing to compare
            CHECK(a.size() == b.size());
            if (a.size() != b.size()) continue;
            double maxErr = 0;
            for (size_t i = 0; i < a.size(); i++) maxErr = std::max(maxErr, (double)std::fabs(a[i] - b[i]));
            bool lossy = tsu == ts::JPEGBaseline;  // IDCT rounding differs between decoders
            std::printf("  %-36s %-12s max |own - GDCM| = %.3f\n", fs::path(p).filename().string().c_str(),
                        transfer_syntax_name(tsu).c_str(), maxErr);
            CHECK(lossy ? maxErr <= 2.0 : maxErr == 0);
            compared++;
        }
    std::printf("%d files compared\n", compared);
    CHECK(compared > 0);
    return g_fail ? 1 : 0;
#endif
}

// dicomproc list/info output never contains identifying values (denylist, whole-token).
static std::string run_capture(const std::string& cmd) { return run_shell_capture(cmd); }

static std::vector<std::string> load_denylist() {
    std::vector<std::string> r;
    if (kLocal.empty()) return r;
    std::ifstream f(kLocal + "/phi_denylist.txt");
    std::string line;
    while (std::getline(f, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        size_t a = line.find_first_not_of(" \t");
        if (a == std::string::npos) continue;
        line = line.substr(a);
        if (line[0] == '#' || line.size() < 3) continue;
        for (auto& c : line) c = (char)std::tolower((unsigned char)c);
        r.push_back(line);
    }
    return r;
}

static int count_hits(const std::string& text, const std::vector<std::string>& deny) {
    std::string low = text;
    for (auto& c : low) c = (char)std::tolower((unsigned char)c);
    int hits = 0;
    for (const std::string& d : deny) {
        size_t pos = 0;
        while ((pos = low.find(d, pos)) != std::string::npos) {
            bool lb = pos == 0 || !std::isalnum((unsigned char)low[pos - 1]);
            size_t e = pos + d.size();
            bool rb = e >= low.size() || !std::isalnum((unsigned char)low[e]);
            if (lb && rb) { hits++; break; }
            pos++;
        }
    }
    return hits;
}

static int test_real_privacy() {
    if (g_args.empty()) { std::printf("usage: test_dicom real_privacy <dicomproc>\n"); return 2; }
    std::vector<std::string> dirs = local_studies();
    std::vector<std::string> deny = load_denylist();
    if (dirs.empty() || deny.empty()) { std::printf("SKIP: local studies or denylist absent\n"); return SKIP; }
    const std::string& exe = g_args[0];
    for (const std::string& d : dirs) {
        std::string name = fs::path(d).filename().string();
        int h1 = count_hits(run_capture("'" + exe + "' list '" + d + "' -v 2>&1"), deny);
        int h2 = count_hits(run_capture("'" + exe + "' info '" + d + "' 2>&1"), deny);
        int h3 = 0;
        int nfiles = 0;
        for (const std::string& f : list_files_recursive(d)) {
            if (!DicomFile::looksLikeDicom(f) || skip_by_extension(f)) continue;
            if (nfiles++ % 40) continue;  // a sample of files, full tag dumps
            h3 += count_hits(run_capture("'" + exe + "' info '" + f + "' --tags 2>&1"), deny);
            h3 += count_hits(run_capture("'" + exe + "' info '" + f + "' 2>&1"), deny);
        }
        // never print the matching values: counts only
        std::printf("%s: identifier hits list=%d info=%d file-info=%d\n", name.c_str(), h1, h2, h3);
        CHECK(h1 == 0 && h2 == 0 && h3 == 0);
        std::string phi = run_capture("'" + exe + "' info '" + d + "' --show-phi 2>/dev/null");
        CHECK(phi.compare(0, 8, "WARNING:") == 0);
    }
    return g_fail ? 1 : 0;
}

static int test_real_scan_speed() {
    std::string d = kLocal + "/data/ct_iac_b";
    if (kLocal.empty() || !fs::exists(d)) { std::printf("SKIP: absent\n"); return SKIP; }
    ScanResult r;
    double t0 = now_s();
    CHECK(scan_directory(d, r));
    double t = now_s() - t0;
    std::printf("scan of %zu files (%zu DICOM): %.3f s\n", r.filesSeen, r.dicomFiles, t);
    CHECK(t < 5.0);
    return g_fail ? 1 : 0;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: test_dicom <case> [args]\n");
        return 2;
    }
    std::string name = argv[1];
    for (int i = 2; i < argc; i++) g_args.push_back(argv[i]);
    struct Case { const char* n; int (*fn)(); };
    Case cases[] = {{"syntaxes", test_syntaxes},
                    {"rle", test_rle},
                    {"jpeg_baseline", test_jpeg_baseline},
                    {"gdcm_syntaxes", test_gdcm_syntaxes},
                    {"padding", test_padding},
                    {"enhanced", test_enhanced},
                    {"tilt", test_tilt},
                    {"irregular", test_irregular},
                    {"duplicates", test_duplicates},
                    {"mixed_geometry", test_mixed_geometry},
                    {"filtering", test_filtering},
                    {"ranking", test_ranking},
                    {"large", test_large},
                    {"color", test_color},
                    {"phi", test_phi},
                    {"real_ct_temporal", test_real_ct_temporal},
                    {"real_ct_iac", test_real_ct_iac},
                    {"real_load_local", test_real_load_local},
                    {"real_load_testdata", test_real_load_testdata},
                    {"real_codecs", test_real_codecs},
                    {"real_privacy", test_real_privacy},
                    {"real_scan_speed", test_real_scan_speed}};
    for (auto& c : cases)
        if (name == c.n) {
            int rc = c.fn();
            std::printf("%s: %s\n", c.n, rc == 0 ? "PASS" : (rc == SKIP ? "SKIP" : "FAIL"));
            return rc;
        }
    std::printf("unknown case %s\n", name.c_str());
    return 2;
}
