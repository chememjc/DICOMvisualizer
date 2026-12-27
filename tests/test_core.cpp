// test_core.cpp - tests for the core I/O layer. Usage: test_core <case> [dicom_dir]
#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <random>
#include <sstream>
#include <set>

#include "codec.h"
#include "cpu_affinity.h"
#include "dicom.h"
#include "jpeg_lossless.h"
#include "series.h"
#include "volume.h"

#ifdef __linux__
#include <sched.h>
#include <unistd.h>
#endif

using namespace dicom;

static int g_fail = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::printf("CHECK FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            g_fail++;                                                        \
        }                                                                    \
    } while (0)

static std::string g_dicomDir;
static const int SKIP = 77;

static bool dir_exists(const std::string& d) {
    std::ifstream f(d + "/DICOMDIR");
    if (f.good()) return true;
    return !list_files_recursive(d).empty();
}

static double now_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ------------------------------------------------------------ DICOM encoder for tests
struct Enc {
    bool expl, be;
    std::vector<uint8_t> b;
    Enc(bool e, bool bg) : expl(e), be(bg) {}
    void w16(uint16_t v) {
        if (be) { b.push_back(v >> 8); b.push_back(v & 255); }
        else { b.push_back(v & 255); b.push_back(v >> 8); }
    }
    void w32(uint32_t v) {
        if (be) { w16(v >> 16); w16(v & 0xFFFF); }
        else { w16(v & 0xFFFF); w16(v >> 16); }
    }
    static bool longVR(const char* vr) {
        static const char* l[] = {"OB", "OW", "OF", "SQ", "UN", "UT", "UC", "UR", "OD", "OL"};
        for (auto s : l) if (!std::strncmp(vr, s, 2)) return true;
        return false;
    }
    void el(Tag t, const char* vr, const std::vector<uint8_t>& v) {
        w16(t >> 16);
        w16(t & 0xFFFF);
        std::vector<uint8_t> val = v;
        if (val.size() & 1) val.push_back(!std::strncmp(vr, "UI", 2) ? 0 : ' ');
        if (expl) {
            b.push_back(vr[0]);
            b.push_back(vr[1]);
            if (longVR(vr)) { w16(0); w32((uint32_t)val.size()); }
            else w16((uint16_t)val.size());
        } else {
            w32((uint32_t)val.size());
        }
        b.insert(b.end(), val.begin(), val.end());
    }
    void str(Tag t, const char* vr, const std::string& s) { el(t, vr, std::vector<uint8_t>(s.begin(), s.end())); }
    std::vector<uint8_t> us(std::vector<int> v) {
        Enc e(true, be);
        for (int x : v) e.w16((uint16_t)x);
        return e.b;
    }
    std::vector<uint8_t> fd(double d) {
        uint64_t u;
        std::memcpy(&u, &d, 8);
        Enc e(true, be);
        e.w32((uint32_t)(be ? u >> 32 : (u & 0xFFFFFFFF)));
        e.w32((uint32_t)(be ? (u & 0xFFFFFFFF) : u >> 32));
        return e.b;
    }
    void seqBegin(Tag t, bool undef, uint32_t len = 0) {
        w16(t >> 16);
        w16(t & 0xFFFF);
        if (expl) { b.push_back('S'); b.push_back('Q'); w16(0); }
        w32(undef ? 0xFFFFFFFFu : len);
    }
    void itemBegin(bool undef, uint32_t len = 0) { w16(0xFFFE); w16(0xE000); w32(undef ? 0xFFFFFFFFu : len); }
    void itemEnd() { w16(0xFFFE); w16(0xE00D); w32(0); }
    void seqEnd() { w16(0xFFFE); w16(0xE0DD); w32(0); }
    void append(const std::vector<uint8_t>& o) { b.insert(b.end(), o.begin(), o.end()); }
};

static std::vector<uint8_t> build_test_dicom(const std::string& tsuid, bool preamble, bool metaPresent,
                                             bool doDeflate) {
    bool expl = tsuid != "1.2.840.10008.1.2";
    bool be = tsuid == "1.2.840.10008.1.2.2";
    std::vector<uint8_t> out;
    if (preamble) {
        out.assign(128, 0);
        out.insert(out.end(), {'D', 'I', 'C', 'M'});
    }
    if (metaPresent) {
        Enc m(true, false);
        m.str(MKTAG(0x0002, 0x0010), "UI", tsuid);
        Enc m2(true, false);
        m2.el(MKTAG(0x0002, 0x0000), "UL", [&] { Enc t(true, false); t.w32((uint32_t)m.b.size()); return t.b; }());
        out.insert(out.end(), m2.b.begin(), m2.b.end());
        out.insert(out.end(), m.b.begin(), m.b.end());
    }
    Enc d(expl, be);
    d.str(MKTAG(0x0008, 0x0060), "CS", "MR");
    d.seqBegin(MKTAG(0x0008, 0x1140), true);
    {
        Enc it(expl, be);
        it.str(MKTAG(0x0008, 0x1150), "UI", "1.2.3.4");
        d.itemBegin(false, (uint32_t)it.b.size());
        d.append(it.b);
    }
    {
        d.itemBegin(true);
        d.str(MKTAG(0x0008, 0x1155), "UI", "5.6.7");
        // nested sequence with defined length
        Enc inner(expl, be);
        Enc innerItem(expl, be);
        innerItem.el(MKTAG(0x0018, 0x9087), "FD", d.fd(1500.5));
        inner.itemBegin(false, (uint32_t)innerItem.b.size());
        inner.append(innerItem.b);
        d.seqBegin(MKTAG(0x0018, 0x9117), false, (uint32_t)inner.b.size());
        d.append(inner.b);
        d.itemEnd();
    }
    d.seqEnd();
    d.str(MKTAG(0x0010, 0x0010), "PN", "TEST^NAME");
    d.str(MKTAG(0x0020, 0x0032), "DS", "1.5\\-2.25\\3");
    d.el(MKTAG(0x0028, 0x0010), "US", d.us({64}));
    d.el(MKTAG(0x0028, 0x0011), "US", d.us({32}));
    d.el(MKTAG(0x0018, 0x1310), "US", d.us({0, 256, 192, 0}));
    {
        Enc t(true, be);
        t.w32(0xFFFFFFFEu);  // -2 as SL; tag for test: private-ish (0009,1001)
        d.el(MKTAG(0x0028, 0x0106), "SS", d.us({0xFFFF}));
    }
    if (doDeflate) {
        z_stream zs;
        std::memset(&zs, 0, sizeof zs);
        deflateInit2(&zs, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
        std::vector<uint8_t> comp(d.b.size() + 128);
        zs.next_in = d.b.data();
        zs.avail_in = (uInt)d.b.size();
        zs.next_out = comp.data();
        zs.avail_out = (uInt)comp.size();
        ::deflate(&zs, Z_FINISH);
        comp.resize(comp.size() - zs.avail_out);
        deflateEnd(&zs);
        out.insert(out.end(), comp.begin(), comp.end());
    } else {
        out.insert(out.end(), d.b.begin(), d.b.end());
    }
    return out;
}

static void check_test_dicom(const DicomFile& f, bool be) {
    CHECK(f.str(MKTAG(0x0008, 0x0060)) == "MR");
    CHECK(f.str(dcm::PatientName) == "TEST^NAME");
    std::vector<double> ipp = f.nums(dcm::ImagePositionPatient);
    CHECK(ipp.size() == 3 && ipp[0] == 1.5 && ipp[1] == -2.25 && ipp[2] == 3.0);
    CHECK(f.intval(dcm::Rows) == 64);
    CHECK(f.intval(dcm::Columns) == 32);
    std::vector<double> am = f.nums(MKTAG(0x0018, 0x1310));
    CHECK(am.size() == 4 && am[1] == 256 && am[2] == 192);
    CHECK(f.num(MKTAG(0x0028, 0x0106)) == (f.explicitVR() ? -1.0 : 65535.0));  // SS (explicit) / dictionary US (implicit)
    const DicomDataset* it0 = f.seqItem(MKTAG(0x0008, 0x1140), 0);
    const DicomDataset* it1 = f.seqItem(MKTAG(0x0008, 0x1140), 1);
    CHECK(it0 && it0->str(MKTAG(0x0008, 0x1150)) == "1.2.3.4");
    CHECK(it1 && it1->str(MKTAG(0x0008, 0x1155)) == "5.6.7");
    const DicomDataset* nested = it1 ? it1->seqItem(MKTAG(0x0018, 0x9117), 0) : nullptr;
    CHECK(nested && nested->num(MKTAG(0x0018, 0x9087)) == 1500.5);
    CHECK(f.findDeep(MKTAG(0x0018, 0x9087)) != nullptr);
    CHECK(f.bigEndian == be);
}

static int test_dicom_parser() {
    struct Case { const char* ts; bool preamble, meta, deflate; };
    Case cases[] = {
        {"1.2.840.10008.1.2.1", true, true, false}, {"1.2.840.10008.1.2", true, true, false},
        {"1.2.840.10008.1.2.2", true, true, false}, {"1.2.840.10008.1.2.1.99", true, true, true},
        {"1.2.840.10008.1.2.1", false, false, false}, {"1.2.840.10008.1.2", false, false, false},
        {"1.2.840.10008.1.2.2", false, false, false},
    };
    for (auto& c : cases) {
        std::vector<uint8_t> buf = build_test_dicom(c.ts, c.preamble, c.meta, c.deflate);
        DicomFile f;
        bool ok = f.loadMemory(buf.data(), buf.size(), false);
        if (!ok) std::printf("parse failed (%s pre=%d meta=%d): %s\n", c.ts, c.preamble, c.meta, f.error().c_str());
        CHECK(ok);
        if (ok) check_test_dicom(f, std::string(c.ts) == "1.2.840.10008.1.2.2");
        // file path variant with header-only retry logic
        std::string tmp = "test_core_tmp.dcm";
        std::ofstream(tmp, std::ios::binary).write((const char*)buf.data(), (std::streamsize)buf.size());
        DicomFile g;
        CHECK(g.load(tmp, true));
        CHECK(g.intval(dcm::Rows) == 64);
        std::remove(tmp.c_str());
    }
    // dump masks PHI
    std::vector<uint8_t> buf = build_test_dicom("1.2.840.10008.1.2.1", true, true, false);
    DicomFile f;
    CHECK(f.loadMemory(buf.data(), buf.size()));
    std::ostringstream os;
    f.dumpTags(os, false);
    CHECK(os.str().find("TEST^NAME") == std::string::npos);
    CHECK(os.str().find("***") != std::string::npos);
    std::ostringstream os2;
    f.dumpTags(os2, true);
    CHECK(os2.str().find("TEST^NAME") != std::string::npos);
    // garbage is rejected
    uint8_t junk[200];
    for (int i = 0; i < 200; i++) junk[i] = (uint8_t)(i * 37 + 11);
    DicomFile j;
    CHECK(!j.loadMemory(junk, sizeof junk));
    return g_fail ? 1 : 0;
}

// ------------------------------------------------------------ synthetic lossless JPEG encoder
namespace {
struct BitW {
    std::vector<uint8_t> out;
    uint32_t acc = 0;
    int n = 0;
    void put(uint32_t v, int bits) {
        for (int i = bits - 1; i >= 0; i--) {
            acc = (acc << 1) | ((v >> i) & 1);
            if (++n == 8) flushByte();
        }
    }
    void flushByte() {
        out.push_back((uint8_t)acc);
        if ((acc & 0xFF) == 0xFF) out.push_back(0);
        acc = 0;
        n = 0;
    }
    void align() {
        while (n != 0) put(1, 1);
    }
};

struct EncParams {
    int w, h, comps, prec, pred, pt, ri;
    bool interleaved;
};

std::vector<uint8_t> jpeg_encode(const std::vector<uint16_t>& px, const EncParams& P) {
    std::vector<uint8_t> o = {0xFF, 0xD8};
    auto m16 = [&](int v) { o.push_back(v >> 8); o.push_back(v & 255); };
    // DHT: 17 symbols (0..16), all length 5
    o.insert(o.end(), {0xFF, 0xC4});
    m16(2 + 1 + 16 + 17);
    o.push_back(0x00);
    for (int i = 1; i <= 16; i++) o.push_back(i == 5 ? 17 : 0);
    for (int i = 0; i <= 16; i++) o.push_back((uint8_t)i);
    o.insert(o.end(), {0xFF, 0xC3});
    m16(8 + 3 * P.comps);
    o.push_back((uint8_t)P.prec);
    m16(P.h);
    m16(P.w);
    o.push_back((uint8_t)P.comps);
    for (int c = 0; c < P.comps; c++) { o.push_back((uint8_t)(c + 1)); o.push_back(0x11); o.push_back(0); }
    if (P.ri) { o.insert(o.end(), {0xFF, 0xDD}); m16(4); m16(P.ri); }
    int scans = P.interleaved ? 1 : P.comps;
    for (int sc = 0; sc < scans; sc++) {
        int ns = P.interleaved ? P.comps : 1;
        o.insert(o.end(), {0xFF, 0xDA});
        m16(6 + 2 * ns);
        o.push_back((uint8_t)ns);
        for (int c = 0; c < ns; c++) { o.push_back((uint8_t)((P.interleaved ? c : sc) + 1)); o.push_back(0x00); }
        o.push_back((uint8_t)P.pred);
        o.push_back(0);
        o.push_back((uint8_t)P.pt);
        BitW bw;
        long mcu = 0, intStart = 0;
        int yStart = 0, rst = 0;
        int S = P.comps;
        std::vector<int> cs;
        if (P.interleaved) for (int c = 0; c < P.comps; c++) cs.push_back(c);
        else cs.push_back(sc);
        auto at = [&](int x, int y, int c) { return (int)(px[((size_t)y * P.w + x) * S + c] >> P.pt); };
        for (int y = 0; y < P.h; y++)
            for (int x = 0; x < P.w; x++, mcu++) {
                if (P.ri && mcu && mcu % P.ri == 0) {
                    bw.align();
                    bw.out.push_back(0xFF);
                    bw.out.push_back((uint8_t)(0xD0 + (rst++ & 7)));
                    intStart = mcu;
                    yStart = y;
                }
                for (int c : cs) {
                    int pred;
                    if (mcu == intStart) pred = 1 << (P.prec - P.pt - 1);
                    else if (y == yStart) pred = at(x - 1, y, c);
                    else if (x == 0) pred = at(x, y - 1, c);
                    else {
                        int Ra = at(x - 1, y, c), Rb = at(x, y - 1, c), Rc = at(x - 1, y - 1, c);
                        switch (P.pred) {
                            case 1: pred = Ra; break;
                            case 2: pred = Rb; break;
                            case 3: pred = Rc; break;
                            case 4: pred = Ra + Rb - Rc; break;
                            case 5: pred = Ra + ((Rb - Rc) >> 1); break;
                            case 6: pred = Rb + ((Ra - Rc) >> 1); break;
                            default: pred = (Ra + Rb) >> 1; break;
                        }
                    }
                    int diff = (at(x, y, c) - pred) & 0xFFFF;
                    if (diff >= 32768) diff -= 65536;
                    int ssss = 0;
                    if (diff == -32768) ssss = 16;
                    else {
                        int a = std::abs(diff);
                        while (a) { ssss++; a >>= 1; }
                    }
                    bw.put((uint32_t)ssss, 5);
                    if (ssss && ssss < 16) bw.put((uint32_t)(diff < 0 ? diff + (1 << ssss) - 1 : diff) & ((1u << ssss) - 1), ssss);
                }
            }
        bw.align();
        o.insert(o.end(), bw.out.begin(), bw.out.end());
    }
    o.push_back(0xFF);
    o.push_back(0xD9);
    return o;
}
}  // namespace

static int test_jpeg_synthetic() {
    std::mt19937 rng(12345);
    int ncase = 0;
    for (int prec : {8, 12, 16}) {
        for (int pred = 1; pred <= 7; pred++) {
            for (int comps : {1, 3}) {
                for (int variant = 0; variant < 3; variant++) {
                    EncParams P;
                    P.w = 37;
                    P.h = 23;
                    P.comps = comps;
                    P.prec = prec;
                    P.pred = pred;
                    P.pt = (variant == 1 && prec > 4) ? 2 : 0;
                    P.ri = (variant == 2) ? 11 : 0;
                    P.interleaved = !(comps == 3 && variant == 1);
                    std::vector<uint16_t> px((size_t)P.w * P.h * comps);
                    // smooth-ish content plus noise; also extreme values for 16 bit
                    for (size_t i = 0; i < px.size(); i++) {
                        uint32_t maxv = (1u << prec) - 1;
                        uint32_t v = (uint32_t)((i * 7) % (maxv + 1));
                        if (rng() % 5 == 0) v = rng() & maxv;
                        v = (v >> P.pt) << P.pt;
                        px[i] = (uint16_t)v;
                    }
                    if (prec == 16 && variant == 0) {
                        // force SSSS=16 case: jump of exactly 32768
                        px[0] = 0;
                        if (px.size() > (size_t)comps) px[comps] = 0x8000 >> P.pt << P.pt;
                    }
                    std::vector<uint8_t> enc = jpeg_encode(px, P);
                    std::vector<uint16_t> dec;
                    int w, h, c, pr;
                    std::string err;
                    bool ok = jpeg_lossless_decode(enc.data(), enc.size(), dec, w, h, c, pr, &err);
                    if (!ok) std::printf("decode failed prec=%d pred=%d comps=%d var=%d: %s\n", prec, pred, comps, variant, err.c_str());
                    CHECK(ok);
                    if (ok) {
                        bool same = (w == P.w && h == P.h && c == comps && pr == prec && dec == px);
                        if (!same) std::printf("mismatch prec=%d pred=%d comps=%d var=%d\n", prec, pred, comps, variant);
                        CHECK(same);
                    }
                    ncase++;
                }
            }
        }
    }
    std::printf("synthetic lossless JPEG: %d cases\n", ncase);
    // truncated stream must fail cleanly
    EncParams P{16, 16, 1, 12, 1, 0, 0, true};
    std::vector<uint16_t> px(256, 100);
    std::vector<uint8_t> enc = jpeg_encode(px, P);
    enc.resize(enc.size() / 2);
    std::vector<uint16_t> dec;
    int w, h, c, pr;
    std::string err;
    CHECK(!jpeg_lossless_decode(enc.data(), enc.size(), dec, w, h, c, pr, &err));
    return g_fail ? 1 : 0;
}

// ------------------------------------------------------------ volume I/O
static Mat4 make_affine() {
    // oblique rotation about x (20 deg) and z (-35 deg), anisotropic spacing, offset
    double a = 20 * M_PI / 180, b = -35 * M_PI / 180;
    Mat4 rx, rz;
    rx.m[1][1] = std::cos(a); rx.m[1][2] = -std::sin(a); rx.m[2][1] = std::sin(a); rx.m[2][2] = std::cos(a);
    rz.m[0][0] = std::cos(b); rz.m[0][1] = -std::sin(b); rz.m[1][0] = std::sin(b); rz.m[1][1] = std::cos(b);
    Mat4 r = rz * rx;
    Mat4 s;
    s.m[0][0] = 0.9; s.m[1][1] = 1.1; s.m[2][2] = 2.5;
    Mat4 m = r * s;
    m.m[0][3] = -45.5; m.m[1][3] = 12.25; m.m[2][3] = 100.125;
    return m;
}

static double mat_diff(const Mat4& a, const Mat4& b) {
    double d = 0;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) d = std::max(d, std::fabs(a.m[i][j] - b.m[i][j]));
    return d;
}

template <class T>
static void roundtrip(const std::string& path, bool nrrd, bool flipHand) {
    Volume<T> v(7, 5, 4);
    v.ijk2lps = make_affine();
    if (flipHand) v.ijk2lps.setCol(2, -v.ijk2lps.col(2));  // left-handed voxel grid
    for (size_t i = 0; i < v.data.size(); i++) v.data[i] = (T)((i * 37) % 200);
    std::string err;
    bool ok = nrrd ? write_nrrd(path, v, &err) : write_nifti(path, v, &err);
    if (!ok) std::printf("write failed: %s\n", err.c_str());
    CHECK(ok);
    Volume<T> r;
    ok = nrrd ? read_nrrd(path, r, &err) : read_nifti(path, r, &err);
    if (!ok) std::printf("read failed: %s\n", err.c_str());
    CHECK(ok);
    if (ok) {
        CHECK(r.nx == 7 && r.ny == 5 && r.nz == 4);
        CHECK(r.data == v.data);
        double d = mat_diff(r.ijk2lps, v.ijk2lps);
        if (d > 1e-4) std::printf("affine diff %g for %s\n", d, path.c_str());
        CHECK(d < 1e-4);
    }
    // generic dispatch
    Volume<T> r2;
    CHECK(read_volume(path, r2, &err));
    CHECK(r2.data == v.data);
    std::remove(path.c_str());
}

static int test_nifti_roundtrip() {
    roundtrip<float>("t_f32.nii", false, false);
    roundtrip<float>("t_f32.nii.gz", false, false);
    roundtrip<int16_t>("t_i16.nii.gz", false, false);
    roundtrip<uint8_t>("t_u8.nii", false, false);
    roundtrip<float>("t_f32_lh.nii", false, true);
    // header check: sform rows are RAS (first two rows negated), both codes set
    Volume<float> v(4, 3, 2);
    v.ijk2lps = make_affine();
    CHECK(write_nifti("t_hdr.nii", v));
    std::ifstream f("t_hdr.nii", std::ios::binary);
    std::vector<char> h(352);
    f.read(h.data(), 352);
    int16_t qc, sc;
    std::memcpy(&qc, &h[252], 2);
    std::memcpy(&sc, &h[254], 2);
    CHECK(qc > 0 && sc > 0);
    float sx[4];
    std::memcpy(sx, &h[280], 16);
    CHECK(std::fabs(sx[0] + v.ijk2lps.m[0][0]) < 1e-5 && std::fabs(sx[3] + v.ijk2lps.m[0][3]) < 1e-4);
    float sz[4];
    std::memcpy(sz, &h[312], 16);
    CHECK(std::fabs(sz[2] - v.ijk2lps.m[2][2]) < 1e-5);
    CHECK(std::memcmp(&h[344], "n+1", 3) == 0);
    int16_t datatype;
    std::memcpy(&datatype, &h[70], 2);
    CHECK(datatype == 16);
    f.close();
    // qform reproduces the same affine when sform is disabled
    {
        std::fstream fs("t_hdr.nii", std::ios::in | std::ios::out | std::ios::binary);
        int16_t zero = 0;
        fs.seekp(254);
        fs.write((const char*)&zero, 2);
    }
    Volume<float> q;
    CHECK(read_nifti("t_hdr.nii", q));
    double d = mat_diff(q.ijk2lps, v.ijk2lps);
    if (d > 1e-4) std::printf("qform affine diff %g\n", d);
    CHECK(d < 1e-4);
    std::remove("t_hdr.nii");
    // label helpers
    LabelVolume l = make_label_like(v);
    l.at(1, 1, 1) = 3;
    l.at(2, 1, 1) = 3;
    CHECK(label_histogram(l)[3] == 2);
    CHECK(std::fabs(label_volume_mm3(l, 3) - 2 * l.spacing().x * l.spacing().y * l.spacing().z) < 1e-9);
    // world <-> index
    Vec3 w = v.indexToWorld(Vec3(1, 2, 1));
    Vec3 i = v.worldToIndex(w);
    CHECK(std::fabs(i.x - 1) < 1e-9 && std::fabs(i.y - 2) < 1e-9 && std::fabs(i.z - 1) < 1e-9);
    return g_fail ? 1 : 0;
}

static int test_nrrd_roundtrip() {
    roundtrip<float>("t_f32.nrrd", true, false);
    roundtrip<int16_t>("t_i16.nrrd", true, false);
    roundtrip<uint8_t>("t_u8.nrrd", true, true);
    // raw encoding
    Volume<float> v(6, 4, 3);
    v.ijk2lps = make_affine();
    for (size_t i = 0; i < v.data.size(); i++) v.data[i] = (float)i * 0.5f;
    CHECK(write_nrrd("t_raw.nrrd", v, nullptr, false));
    Volume<float> r;
    std::string err;
    CHECK(read_nrrd("t_raw.nrrd", r, &err));
    CHECK(r.data == v.data);
    CHECK(mat_diff(r.ijk2lps, v.ijk2lps) < 1e-12);
    std::ifstream f("t_raw.nrrd");
    std::string all((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    CHECK(all.find("space: left-posterior-superior") != std::string::npos);
    CHECK(all.find("space directions:") != std::string::npos);
    CHECK(all.find("space origin:") != std::string::npos);
    CHECK(all.find("encoding: raw") != std::string::npos);
    std::remove("t_raw.nrrd");
    return g_fail ? 1 : 0;
}

// ------------------------------------------------------------ affinity
static int test_affinity() {
    std::vector<int> p = performance_cpus(), e = efficiency_cpus();
    std::printf("performance cpus: %zu, efficiency cpus: %zu\n", p.size(), e.size());
    CHECK(!p.empty());
    std::ifstream core("/sys/devices/cpu_core/cpus");
    if (core.good() && std::getenv("DV_CORES") == nullptr) {
        // expected on the development machine: P-cores are CPUs 0-15
        std::vector<int> expect;
        for (int i = 0; i < 16; i++) expect.push_back(i);
        CHECK(p == expect);
        CHECK(!e.empty());
        for (int c : e) CHECK(std::find(p.begin(), p.end(), c) == p.end());
    }
    ThreadPool pool(CoreClass::Performance);
    CHECK(pool.size() == (int)p.size());
    std::vector<std::atomic<int>> hits(1000);
    for (auto& h : hits) h = 0;
    std::atomic<int> bad{0};
    pool.parallel_for(0, 1000, [&](int64_t i) {
        hits[i]++;
#ifdef __linux__
        int c = sched_getcpu();
        if (c >= 0 && std::find(p.begin(), p.end(), c) == p.end()) bad++;
#endif
    }, 3);
    for (auto& h : hits) CHECK(h == 1);
    CHECK(bad == 0);
    // exceptions propagate
    bool thrown = false;
    try {
        pool.parallel_for(0, 100, [](int64_t i) { if (i == 50) throw std::runtime_error("x"); });
    } catch (const std::runtime_error&) { thrown = true; }
    CHECK(thrown);
    // nested call runs serially without deadlock
    std::atomic<int> cnt{0};
    pool.parallel_for(0, 8, [&](int64_t) { pool.parallel_for(0, 4, [&](int64_t) { cnt++; }); });
    CHECK(cnt == 32);
    ThreadPool epool(CoreClass::Efficiency, 4);
    CHECK(epool.size() == 4);
    bool okp = false;
    parse_core_class("e", &okp);
    CHECK(okp && parse_core_class("all") == CoreClass::Any && parse_core_class("p") == CoreClass::Performance);
    return g_fail ? 1 : 0;
}

// ------------------------------------------------------------ study tests
static std::vector<std::string> dicom_image_files(const std::string& dir) {
    std::vector<std::string> out;
    for (auto& f : list_files_recursive(dir)) {
        if (!DicomFile::looksLikeDicom(f)) continue;
        DicomFile d;
        if (d.load(f, true) && d.has(dcm::Rows)) out.push_back(f);
    }
    return out;
}

static int test_jpeg_vs_gdcm() {
    if (!dir_exists(g_dicomDir)) { std::printf("SKIP: dicom dir absent\n"); return SKIP; }
#ifndef DV_HAVE_GDCM
    std::printf("SKIP: built without GDCM\n");
    return SKIP;
#else
    std::vector<std::string> files = dicom_image_files(g_dicomDir);
    std::printf("%zu image files\n", files.size());
    CHECK(!files.empty());
    ThreadPool pool(CoreClass::Performance);
    std::atomic<int> bad{0}, lossless{0};
    std::vector<std::vector<float>> ours(files.size());
    double t0 = now_s();
    pool.parallel_for(0, (int64_t)files.size(), [&](int64_t i) {
        DicomFile f;
        std::string err;
        if (!f.load(files[i], false)) { bad++; return; }
        if (f.transferSyntax() == ts::JPEGLosslessSV1 || f.transferSyntax() == ts::JPEGLossless) lossless++;
        int r, c, n;
        if (!decode_pixels(f, ours[i], r, c, n, &err)) { std::printf("decode failed %s: %s\n", files[i].c_str(), err.c_str()); bad++; }
    });
    double t1 = now_s();
    std::printf("own decode of %zu files (%d lossless JPEG) on %d P-core threads: %.1f ms\n", files.size(),
                lossless.load(), pool.size(), (t1 - t0) * 1000);
    CHECK(bad == 0);
    // GDCM reference (also parallel for speed; GDCM readers are independent)
    std::vector<std::vector<float>> ref(files.size());
    double g0 = now_s();
    pool.parallel_for(0, (int64_t)files.size(), [&](int64_t i) {
        int r, c, n;
        std::string err;
        if (!decode_pixels_gdcm(files[i], ref[i], r, c, n, &err)) { std::printf("gdcm failed %s: %s\n", files[i].c_str(), err.c_str()); bad++; }
    });
    std::printf("GDCM decode of the same files: %.1f ms\n", (now_s() - g0) * 1000);
    CHECK(bad == 0);
    size_t mism = 0;
    for (size_t i = 0; i < files.size(); i++) {
        if (ours[i].size() != ref[i].size() || std::memcmp(ours[i].data(), ref[i].data(), ours[i].size() * sizeof(float)) != 0) {
            mism++;
            std::printf("MISMATCH %s\n", files[i].c_str());
        }
    }
    std::printf("bit-exact vs GDCM: %zu / %zu files identical\n", files.size() - mism, files.size());
    CHECK(mism == 0);
    // raw (no rescale) path as well
    for (size_t i = 0; i < files.size(); i += 37) {
        DicomFile f;
        CHECK(f.load(files[i], false));
        std::vector<float> a, b;
        int r, c, n;
        CHECK(decode_pixels(f, a, r, c, n, nullptr, false));
        CHECK(decode_pixels_gdcm(files[i], b, r, c, n, nullptr, false));
        CHECK(a == b);
    }
    return g_fail ? 1 : 0;
#endif
}

static int test_stack_geometry() {
    if (!dir_exists(g_dicomDir)) { std::printf("SKIP: dicom dir absent\n"); return SKIP; }
    ScanResult res;
    std::string err;
    CHECK(scan_directory(g_dicomDir, res, &err));
    CHECK(!res.stacks.empty());
    double worst = 0;
    for (const auto& s : res.stacks) {
        CHECK((int)s.slices.size() == s.nslices);
        // orthonormal in-plane axes
        CHECK(std::fabs(s.rowDir.norm() - 1) < 1e-6 && std::fabs(s.colDir.norm() - 1) < 1e-6);
        CHECK(std::fabs(s.rowDir.dot(s.colDir)) < 1e-3);
        for (int k = 0; k < s.nslices; k++) {
            Vec3 p = s.ijk2lps.apply(Vec3(0, 0, k));
            double d = (p - s.slices[k].ipp).norm();
            worst = std::max(worst, d);
            if (d > 1e-3) std::printf("stack %d slice %d: IPP deviates by %g mm\n", s.id, k, d);
            CHECK(d < 1e-3);
        }
        // spacing consistency
        Vec3 sp = Vec3(s.ijk2lps.col(0).norm(), s.ijk2lps.col(1).norm(), s.ijk2lps.col(2).norm());
        CHECK(std::fabs(sp.x - s.pixelSpacingCol) < 1e-9 && std::fabs(sp.y - s.pixelSpacingRow) < 1e-9);
        CHECK(std::fabs(sp.z - s.sliceSpacing) < 1e-9);
    }
    std::printf("worst IPP reproduction error over %zu stacks: %g mm\n", res.stacks.size(), worst);
    // cube: 0.5 mm spacing, 1 mm thickness
    const Stack* cube = nullptr;
    for (auto& s : res.stacks) if (s.nslices == 210) cube = &s;
    CHECK(cube != nullptr);
    if (cube) {
        std::printf("cube spacing %.4f thickness %.4f\n", cube->sliceSpacing, cube->sliceThickness);
        CHECK(std::fabs(cube->sliceSpacing - 0.5) < 0.01);
        CHECK(std::fabs(cube->sliceThickness - 1.0) < 0.01);
    }
    return g_fail ? 1 : 0;
}

static int test_stack_splitting() {
    if (!dir_exists(g_dicomDir)) { std::printf("SKIP: dicom dir absent\n"); return SKIP; }
    ScanResult res;
    std::string err;
    CHECK(scan_directory(g_dicomDir, res, &err));
    std::map<int, std::vector<const Stack*>> bySeries;
    size_t total = 0;
    for (auto& s : res.stacks) { bySeries[s.seriesNumber].push_back(&s); total += s.nslices; }
    for (auto& kv : bySeries) {
        std::printf("series %d: %zu stack(s):", kv.first, kv.second.size());
        for (auto* s : kv.second) std::printf(" %d(%s)", s->nslices, s->orientation.c_str());
        std::printf("\n");
    }
    auto files = dicom_image_files(g_dicomDir);
    CHECK(total == files.size());
    CHECK(res.imageFiles == files.size());
    CHECK(bySeries.count(1) && bySeries[1].size() == 3);
    if (bySeries.count(1)) {
        int n = 0;
        std::set<std::string> o;
        for (auto* s : bySeries[1]) { n += s->nslices; o.insert(s->orientation); }
        CHECK(n == 9);
        CHECK(o.size() == 3);
    }
    CHECK(bySeries.count(3) && bySeries[3].size() == 1 && bySeries[3][0]->nslices == 210);
    CHECK(bySeries.count(2) && bySeries[2].size() == 1 && bySeries[2][0]->nslices == 19);
    CHECK(bySeries.count(4) && bySeries[4].size() == 1 && bySeries[4][0]->nslices == 19);
    if (bySeries.count(5)) {
        int n = 0;
        for (auto* s : bySeries[5]) n += s->nslices;
        CHECK(n == 53);
    }
    CHECK(bySeries.count(300) && bySeries[300].size() >= 1);
    // ids are 0..N-1
    for (size_t i = 0; i < res.stacks.size(); i++) CHECK(res.stacks[i].id == (int)i);
    CHECK(sanitize_name("3D Sag T2 Cube") == "3D_Sag_T2_Cube");
    return g_fail ? 1 : 0;
}

static int test_load_stack() {
    if (!dir_exists(g_dicomDir)) { std::printf("SKIP: dicom dir absent\n"); return SKIP; }
    ScanResult res;
    std::string err;
    CHECK(scan_directory(g_dicomDir, res, &err));
    const Stack* cube = nullptr;
    for (auto& s : res.stacks) if (s.nslices == 210) cube = &s;
    CHECK(cube != nullptr);
    if (!cube) return 1;
    Volume<float> v;
    double t0 = now_s();
    CHECK(load_stack(*cube, v, &err));
    std::printf("loaded cube %dx%dx%d in %.1f ms\n", v.nx, v.ny, v.nz, (now_s() - t0) * 1000);
    CHECK(v.nx == cube->cols && v.ny == cube->rows && v.nz == 210);
    float mx = 0;
    for (float x : v.data) mx = std::max(mx, x);
    CHECK(mx > 0);
    // slice k equals what a direct decode of file k gives
    DicomFile f;
    CHECK(f.load(cube->slices[100].path, false));
    std::vector<float> px;
    int r, c, n;
    CHECK(decode_pixels(f, px, r, c, n, &err));
    CHECK(std::equal(px.begin(), px.end(), v.data.begin() + (size_t)100 * r * c));
    // write/read via NIfTI keeps geometry
    CHECK(write_nifti("t_cube.nii.gz", v, &err));
    Volume<float> w;
    CHECK(read_nifti("t_cube.nii.gz", w, &err));
    CHECK(w.data == v.data);
    CHECK(mat_diff(w.ijk2lps, v.ijk2lps) < 1e-3);
    std::remove("t_cube.nii.gz");
    return g_fail ? 1 : 0;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: test_core <case> [dicom_dir]\n");
        return 2;
    }
    std::string name = argv[1];
    g_dicomDir = argc > 2 ? argv[2] : "local/data/mri_lumbar";
    struct Case { const char* n; int (*fn)(); };
    Case cases[] = {{"dicom_parser", test_dicom_parser}, {"jpeg_synthetic", test_jpeg_synthetic},
                    {"nifti_roundtrip", test_nifti_roundtrip}, {"nrrd_roundtrip", test_nrrd_roundtrip},
                    {"affinity", test_affinity}, {"jpeg_vs_gdcm", test_jpeg_vs_gdcm},
                    {"stack_geometry", test_stack_geometry}, {"stack_splitting", test_stack_splitting},
                    {"load_stack", test_load_stack}};
    for (auto& c : cases)
        if (name == c.n) {
            int rc = c.fn();
            std::printf("%s: %s\n", c.n, rc == 0 ? "PASS" : (rc == SKIP ? "SKIP" : "FAIL"));
            return rc;
        }
    std::printf("unknown case %s\n", name.c_str());
    return 2;
}
