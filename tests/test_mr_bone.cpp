// test_mr_bone.cpp - MRI bone detection: long-bone and vertebra phantoms (all channel
// combinations) and the real lumbar study (marrow volume, PNG overlays).
// Usage: test_mr_bone <case> [dicom_dir] [png_out_dir]

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

#include "compat.h"
#include "mesh.h"
#include "mr_bone.h"
#include "segment.h"
#include "series.h"
#include "vol_morph.h"

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb/stb_image_write.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

using namespace dicom;

static int g_fail = 0;
#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::printf("CHECK FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            g_fail++;                                                           \
        }                                                                       \
    } while (0)

static std::string g_dicomDir, g_pngDir;

// tissue codes of the phantoms
enum { AIR = 0, MARROW = 1, CORTEX = 2, MUSCLE = 3, SUBFAT = 4, RED = 5, DISC = 6, DEEPFAT = 7 };
struct Sig {
    float t1, t2, fs;
};
static Sig sig_of(int t) {
    switch (t) {
        case MARROW: return {2.5f, 2.2f, 0.3f};
        case CORTEX: return {0.1f, 0.1f, 0.1f};
        case MUSCLE: return {1.0f, 1.0f, 1.0f};
        case SUBFAT: return {2.8f, 2.5f, 0.3f};
        case RED: return {1.2f, 1.1f, 1.3f};
        case DISC: return {1.0f, 3.0f, 2.5f};
        case DEEPFAT: return {2.8f, 2.5f, 0.3f};
        default: return {0.02f, 0.02f, 0.02f};
    }
}

struct Phantom {
    VolumeF t1, t2, fs;
    LabelVolume body, truth;  // truth: tissue code at the voxel centre
};

// Builds a phantom from a tissue function on a grid (voxel centres + ss^2 in-plane
// sub-samples for partial volume), adds Gaussian noise (sd 0.05 x muscle).
template <class F>
static Phantom build(int nx, int ny, int nz, double vx, double vz, F tissue, unsigned seed) {
    Phantom P;
    Mat4 M;
    M.m[0][0] = vx;
    M.m[1][1] = vx;
    M.m[2][2] = vz;
    for (VolumeF* v : {&P.t1, &P.t2, &P.fs}) {
        v->resize(nx, ny, nz, 0.f);
        v->ijk2lps = M;
    }
    P.body.resize(nx, ny, nz, 0);
    P.body.ijk2lps = M;
    P.truth = P.body;
    std::mt19937 rng(seed);
    std::normal_distribution<float> nd(0.f, 0.05f);
    const int ss = 3;
    for (int k = 0; k < nz; k++)
        for (int j = 0; j < ny; j++)
            for (int i = 0; i < nx; i++) {
                double x = i * vx, y = j * vx, z = k * vz;
                int tc = tissue(x, y, z);
                P.truth.at(i, j, k) = (uint8_t)tc;
                P.body.at(i, j, k) = tc != AIR;
                double a = 0, b = 0, c = 0;
                for (int u = 0; u < ss; u++)
                    for (int w = 0; w < ss; w++) {
                        Sig s = sig_of(tissue(x + (u - 1) * vx / ss, y + (w - 1) * vx / ss, z));
                        a += s.t1;
                        b += s.t2;
                        c += s.fs;
                    }
                P.t1.at(i, j, k) = (float)(a / (ss * ss)) + nd(rng);
                P.t2.at(i, j, k) = (float)(b / (ss * ss)) + nd(rng);
                P.fs.at(i, j, k) = (float)(c / (ss * ss)) + nd(rng);
            }
    return P;
}

static double dice(const LabelVolume& a, const LabelVolume& truth, std::initializer_list<int> codes) {
    size_t A = 0, B = 0, AB = 0;
    for (size_t q = 0; q < a.size(); q++) {
        bool t = false;
        for (int c : codes) t = t || truth.data[q] == c;
        bool x = a.data[q] != 0;
        A += x;
        B += t;
        AB += x && t;
    }
    return (A + B) ? 2.0 * AB / (A + B) : 1.0;
}

static double frac_labelled(const LabelVolume& a, const LabelVolume& truth, int code) {
    size_t n = 0, c = 0;
    for (size_t q = 0; q < a.size(); q++)
        if (truth.data[q] == code) {
            n++;
            c += a.data[q] != 0;
        }
    return n ? (double)c / n : 0;
}

// ---------------------------------------------------------------- long bone
// Cylinder along z: marrow r < 8, cortex 8..10 (2 mm), muscle 10..22, subcutaneous fat
// 22..27, air outside. Voxel 0.5 mm in-plane, 1.0 mm along z.
static Phantom long_bone() {
    const double c = 30.0;
    auto tissue = [&](double x, double y, double) {
        double r = std::sqrt((x - c) * (x - c) + (y - c) * (y - c));
        if (r < 8) return (int)MARROW;
        if (r < 10) return (int)CORTEX;
        if (r < 22) return (int)MUSCLE;
        if (r < 27) return (int)SUBFAT;
        return (int)AIR;
    };
    return build(121, 121, 40, 0.5, 1.0, tissue, 1);
}

static double field_radius(const VolumeF& f, double cx, double cy, double* sd) {
    std::vector<float> verts;
    std::vector<uint32_t> idx;
    marching_cubes_field(f.data, f.nx, f.ny, f.nz, 0.5f, false, verts, idx);
    Vec3 sp = f.spacing();
    double s = 0, ss = 0;
    size_t n = 0;
    for (size_t q = 0; q < verts.size() / 3; q++) {
        double z = verts[3 * q + 2];
        if (z < 5 || z > f.nz - 6) continue;
        double x = verts[3 * q] * sp.x - cx, y = verts[3 * q + 1] * sp.y - cy;
        double r = std::sqrt(x * x + y * y);
        s += r;
        ss += r * r;
        n++;
    }
    double m = n ? s / n : NAN;
    if (sd) *sd = n ? std::sqrt(std::max(0.0, ss / n - m * m)) : NAN;
    return m;
}

static void run_long_bone(const char* name, bool t1, bool t2, bool fs, double minMarrowDice, double minCortexDice,
                          MrRimMethod method = MrRimMethod::Rays) {
    Phantom P = long_bone();
    MrBoneInputs in;
    in.t1 = t1 ? &P.t1 : nullptr;
    in.t2 = t2 ? &P.t2 : nullptr;
    in.fs = fs ? &P.fs : nullptr;
    in.body = &P.body;
    MrBoneResult R;
    std::string err;
    MrBoneParams prm;
    prm.rimMethod = method;
    bool ok = mr_bone_detect(in, prm, R, &err);
    CHECK(ok);
    if (!ok) {
        std::printf("  %s\n", err.c_str());
        return;
    }
    std::printf("%s", R.log.c_str());
    double dm = dice(R.marrow, P.truth, {MARROW});
    double dc = dice(R.cortex, P.truth, {CORTEX});
    double fp = frac_labelled(R.marrow, P.truth, SUBFAT);
    double fpc = frac_labelled(R.cortex, P.truth, MUSCLE);
    double sd;
    double rf = field_radius(R.field, 30.0, 30.0, &sd);
    double de = dice(R.envelope, P.truth, {MARROW, CORTEX});
    std::printf("  %-10s marrow Dice %.3f, cortex Dice %.3f, envelope Dice %.3f, subcut fat as marrow %.4f, muscle as "
                "cortex %.4f, field surface radius %.3f mm (sd %.3f, truth 10.0)\n",
                name, dm, dc, de, fp, fpc, rf, sd);
    CHECK(dm > minMarrowDice);
    CHECK(dc > minCortexDice);
    CHECK(fp < 0.01);
    CHECK(std::fabs(rf - 10.0) < 0.5);
    // outline: boundary of the envelope, 1 voxel thick
    size_t ol = 0, bad = 0;
    for (size_t q = 0; q < R.outline.size(); q++) {
        ol += R.outline.data[q];
        bad += R.outline.data[q] && !R.envelope.data[q];
    }
    CHECK(ol > 0 && bad == 0);
    // field is ~1 inside the bone and ~0 in the muscle
    CHECK(R.field.at(60, 60, 20) > 0.99f && R.field.at(60 + 32, 60, 20) < 0.01f);
}

static void test_long_bone() { run_long_bone("T1+STIR", true, false, true, 0.95, 0.8); }
static void test_long_bone_t1() { run_long_bone("T1 only", true, false, false, 0.95, 0.8); }
static void test_long_bone_t2fs() { run_long_bone("T2+STIR", false, true, true, 0.95, 0.8); }
static void test_long_bone_all() {
    run_long_bone("T1+T2", true, true, false, 0.95, 0.8);
    run_long_bone("T1+T2+STIR", true, true, true, 0.95, 0.8);
    // the component boundary-rim criterion (exact on resolved cortex)
    run_long_bone("rim T1+FS", true, false, true, 0.95, 0.8, MrRimMethod::Component);
    run_long_bone("rim T1", true, false, false, 0.95, 0.8, MrRimMethod::Component);
    // refused combinations
    Phantom P = long_bone();
    MrBoneInputs in;
    in.t2 = &P.t2;
    in.body = &P.body;
    MrBoneResult R;
    std::string err;
    CHECK(!mr_bone_detect(in, MrBoneParams(), R, &err));
    std::printf("  T2 only refused: %s\n", err.c_str());
    MrBoneInputs in2;
    in2.fs = &P.fs;
    CHECK(!mr_bone_detect(in2, MrBoneParams(), R, &err));
    // missing body mask: still works (no subcutaneous test), subcutaneous shell has no rim
    MrBoneInputs in3;
    in3.t1 = &P.t1;
    in3.fs = &P.fs;
    CHECK(mr_bone_detect(in3, MrBoneParams(), R, &err));
    double dm = dice(R.marrow, P.truth, {MARROW}), fp = frac_labelled(R.marrow, P.truth, SUBFAT);
    std::printf("  no body mask: marrow Dice %.3f, subcut fat as marrow %.4f\n", dm, fp);
    CHECK(dm > 0.9 && fp < 0.01);
    // NaN coverage: T1 missing in a slab -> no marrow there, finite elsewhere
    Phantom Q = long_bone();
    for (int k = 0; k < 10; k++)
        for (int j = 0; j < Q.t1.ny; j++)
            for (int i = 0; i < Q.t1.nx; i++) Q.t1.at(i, j, k) = NAN;
    MrBoneInputs in4;
    in4.t1 = &Q.t1;
    in4.fs = &Q.fs;
    in4.body = &Q.body;
    CHECK(mr_bone_detect(in4, MrBoneParams(), R, &err));
    size_t mNan = 0, mIn = 0;
    for (int k = 0; k < Q.t1.nz; k++)
        for (int j = 0; j < Q.t1.ny; j++)
            for (int i = 0; i < Q.t1.nx; i++)
                if (R.marrow.at(i, j, k)) (k < 10 ? mNan : mIn)++;
    std::printf("  T1 NaN in 10 of 40 slices: marrow voxels there %zu, elsewhere %zu\n", mNan, mIn);
    CHECK(mIn > 0);
}

// ---------------------------------------------------------------- vertebra-like phantom
// Two vertebral bodies (boxes 30 x 24 x 20 mm, cortex shell 1.5 mm, fatty marrow with red
// marrow islands) separated by a 10 mm disc, inside muscle with a deep fat pad (not
// enclosed by cortex), a subcutaneous fat layer and air. Voxel 0.7 mm.
static void test_vertebra() {
    const double vx = 0.7;
    auto inBox = [](double x, double y, double z, double x0, double x1, double y0, double y1, double z0, double z1) {
        return x >= x0 && x < x1 && y >= y0 && y < y1 && z >= z0 && z < z1;
    };
    auto tissue = [&](double x, double y, double z) {
        // body box 10..90 x 10..80 x 0..95 (z: open at the grid ends), fat 10..16 from the skin
        if (!inBox(x, y, z, 10, 90, 10, 80, -1, 1000)) return (int)AIR;
        double ds = std::min(std::min(x - 10, 90 - x), std::min(y - 10, 80 - y));
        if (ds < 6) return (int)SUBFAT;
        for (int v = 0; v < 2; v++) {
            double z0 = 15 + v * 32, z1 = z0 + 20;
            if (inBox(x, y, z, 35, 65, 30, 54, z0, z1)) {
                if (!inBox(x, y, z, 36.5, 63.5, 31.5, 52.5, z0 + 1.5, z1 - 1.5)) return (int)CORTEX;
                double cx = 50, cy = 42, cz = z0 + 10;
                double r = std::sqrt((x - cx + 6) * (x - cx + 6) + (y - cy) * (y - cy) + (z - cz) * (z - cz));
                double r2 = std::sqrt((x - cx - 6) * (x - cx - 6) + (y - cy - 3) * (y - cy - 3) + (z - cz) * (z - cz));
                if (r < 3.0 || r2 < 2.5) return (int)RED;
                return (int)MARROW;
            }
        }
        if (inBox(x, y, z, 35, 65, 30, 54, 35, 47)) return (int)DISC;
        if (inBox(x, y, z, 20, 30, 60, 70, 30, 60)) return (int)DEEPFAT;  // deep fat pad
        return (int)MUSCLE;
    };
    Phantom P = build((int)(100 / vx), (int)(90 / vx), (int)(95 / vx), vx, vx, tissue, 2);
    for (int mode = 0; mode < 2; mode++) {
        MrBoneInputs in;
        in.t1 = &P.t1;
        in.fs = &P.fs;
        if (mode == 1) in.t2 = &P.t2;
        in.body = &P.body;
        MrBoneResult R;
        std::string err;
        CHECK(mr_bone_detect(in, MrBoneParams(), R, &err));
        std::printf("%s", R.log.c_str());
        double dm = dice(R.marrow, P.truth, {MARROW, RED});
        double red = frac_labelled(R.marrow, P.truth, RED);
        double disc = frac_labelled(R.marrow, P.truth, DISC) + frac_labelled(R.cortex, P.truth, DISC);
        double pad = frac_labelled(R.marrow, P.truth, DEEPFAT);
        double sub = frac_labelled(R.marrow, P.truth, SUBFAT);
        double cortCov = frac_labelled(R.cortex, P.truth, CORTEX);
        double cortEnv = frac_labelled(R.envelope, P.truth, CORTEX);
        double de = dice(R.envelope, P.truth, {MARROW, RED, CORTEX});
        std::printf("  vertebra (%s): marrow Dice %.3f (red islands %.3f), envelope Dice %.3f, cortex labelled %.3f (in envelope %.3f), "
                    "disc %.4f, deep fat pad %.4f, subcut %.4f\n",
                    R.mode.c_str(), dm, red, de, cortCov, cortEnv, disc, pad, sub);
        CHECK(R.marrowComponents == 2);
        CHECK(dm > 0.93);
        CHECK(red > 0.9);
        CHECK(de > 0.93);
        // the 1.5 mm shell is about 2 voxels; its outer voxel is partial-volume with muscle
        // (T1 0.4..0.7), so about 3/4 is labelled cortex and about 9/10 lies in the envelope
        CHECK(cortCov > 0.65);
        CHECK(cortEnv > 0.85);
        CHECK(disc < 0.01 && pad < 0.01 && sub < 0.01);
    }
}

// ---------------------------------------------------------------- real lumbar MRI
static const Stack* find_stack(const ScanResult& sr, const char* kw, const char* ori, int minSlices) {
    const Stack* best = nullptr;
    for (auto& s : sr.stacks) {
        std::string d = s.seriesDescription;
        for (auto& c : d) c = (char)std::tolower((unsigned char)c);
        if (d.find(kw) == std::string::npos || s.orientation != ori || s.nslices < minSlices) continue;
        if (!best || s.nslices > best->nslices) best = &s;
    }
    return best;
}

// Muscle reference: T1 histogram (body voxels) -> fat mode F (brightest mode with >= 15 %
// of the maximum count), muscle mode = most populated mode in [0.25, 0.65] F (as the
// existing normalize.cpp muscle finder); the muscle region = body voxels within +-15 % of
// that mode, eroded by one voxel; every channel is divided by its median there.
static bool simple_normalize(VolumeF* ch[3], const VolumeF& t1, const LabelVolume& body, std::string& log) {
    std::vector<float> v;
    for (size_t q = 0; q < t1.size(); q += 3)
        if (body.data[q] && std::isfinite(t1.data[q])) v.push_back(t1.data[q]);
    if (v.size() < 1000) return false;
    std::sort(v.begin(), v.end());
    float lo = v[v.size() / 100], hi = v[v.size() * 995 / 1000];
    const int bins = 256;
    std::vector<double> h(bins, 0);
    for (float x : v)
        if (x >= lo && x <= hi) h[std::min(bins - 1, (int)((x - lo) / (hi - lo) * bins))] += 1;
    for (int rep = 0; rep < 2; rep++) {
        std::vector<double> s(h);
        for (int i = 0; i < bins; i++) {
            auto at = [&](int q) { return h[std::min(bins - 1, std::max(0, q))]; };
            s[i] = (at(i - 2) + 4 * at(i - 1) + 6 * at(i) + 4 * at(i + 1) + at(i + 2)) / 16.0;
        }
        h.swap(s);
    }
    double hmax = *std::max_element(h.begin(), h.end());
    auto val = [&](int b) { return lo + (b + 0.5) / bins * (hi - lo); };
    int fatBin = -1, musBin = -1;
    for (int i = 1; i < bins - 1; i++)
        if (h[i] >= h[i - 1] && h[i] > h[i + 1] && h[i] >= 0.15 * hmax) fatBin = i;
    if (fatBin < 0) return false;
    double F = val(fatBin);
    for (int i = 1; i < bins - 1; i++)
        if (h[i] >= h[i - 1] && h[i] > h[i + 1] && h[i] > 0.01 * hmax && val(i) >= 0.25 * F && val(i) <= 0.65 * F &&
            (musBin < 0 || h[i] > h[musBin]))
            musBin = i;
    double Mm = musBin >= 0 ? val(musBin) : 0.4 * F;
    vm::Dims d(t1.nx, t1.ny, t1.nz);
    std::vector<uint8_t> m(d.n()), e(d.n(), 0);
    for (size_t q = 0; q < d.n(); q++)
        m[q] = body.data[q] && std::isfinite(t1.data[q]) && t1.data[q] >= 0.85 * Mm && t1.data[q] <= 1.15 * Mm;
    for (int k = 1; k + 1 < d.nz; k++)
        for (int j = 1; j + 1 < d.ny; j++)
            for (int i = 1; i + 1 < d.nx; i++) {
                size_t q = d.idx(i, j, k);
                e[q] = m[q] && m[q - 1] && m[q + 1] && m[q - d.nx] && m[q + d.nx] && m[q - (size_t)d.nx * d.ny] &&
                       m[q + (size_t)d.nx * d.ny];
            }
    char buf[256];
    std::snprintf(buf, sizeof(buf), "  normalization: T1 fat mode %.1f, muscle mode %.1f (%.2f F)%s\n", F, Mm, Mm / F,
                  musBin < 0 ? " (fallback 0.4 F)" : "");
    log += buf;
    const char* nm[3] = {"T1", "T2", "STIR"};
    for (int c = 0; c < 3; c++) {
        std::vector<float> s;
        for (size_t q = 0; q < d.n(); q++)
            if (e[q] && std::isfinite(ch[c]->data[q])) s.push_back(ch[c]->data[q]);
        if (s.size() < 100) return false;
        std::nth_element(s.begin(), s.begin() + s.size() / 2, s.end());
        float med = s[s.size() / 2];
        std::snprintf(buf, sizeof(buf), "  %-4s muscle median %.1f (%zu voxels)\n", nm[c], med, s.size());
        log += buf;
        for (auto& x : ch[c]->data) x = std::isfinite(x) ? x / med : x;
    }
    return true;
}

static void write_png(const std::string& path, const VolumeF& gray, float gmax, const MrBoneResult& R, int axis,
                      int slice) {
    // slice orthogonal to axis; u = first remaining axis (columns), v = second (rows)
    int au = axis == 0 ? 1 : 0, av = axis == 2 ? 1 : 2;
    int n[3] = {gray.nx, gray.ny, gray.nz};
    int W = n[au], H = n[av];
    std::vector<unsigned char> img((size_t)W * H * 3);
    for (int v = 0; v < H; v++)
        for (int u = 0; u < W; u++) {
            int c[3];
            c[axis] = slice;
            c[au] = u;
            c[av] = v;
            size_t q = gray.index(c[0], c[1], c[2]);
            float g = gray.data[q];
            float x = std::isfinite(g) ? std::min(1.f, std::max(0.f, g / gmax)) : 0.f;
            float r = x, gg = x, b = x;
            if (R.marrow.data[q]) r = 0.55f * r + 0.45f, gg = 0.55f * gg + 0.05f, b = 0.55f * b + 0.05f;
            if (R.cortex.data[q]) r = 0.5f * r + 0.05f, gg = 0.5f * gg + 0.45f, b = 0.5f * b + 0.4f;
            if (R.outline.data[q]) r = 1.f, gg = 0.9f, b = 0.1f;
            unsigned char* o = &img[((size_t)v * W + u) * 3];
            o[0] = (unsigned char)(255 * r);
            o[1] = (unsigned char)(255 * gg);
            o[2] = (unsigned char)(255 * b);
        }
    stbi_write_png(path.c_str(), W, H, 3, img.data(), W * 3);
}

static void test_real_lumbar() {
    ScanResult sr;
    std::string err;
    if (!scan_directory(g_dicomDir, sr, &err) || sr.stacks.empty()) {
        std::printf("  study not available (%s): skipping\n", g_dicomDir.c_str());
        std::exit(77);
    }
    const Stack* sT1 = find_stack(sr, "t1", "SAG", 10);
    const Stack* sST = find_stack(sr, "stir", "SAG", 10);
    const Stack* sT2 = find_stack(sr, "cube", "SAG", 100);
    if (!sT1 || !sST || !sT2) {
        std::printf("  T1 / STIR / T2 CUBE sagittal stacks not found: skipping\n");
        std::exit(77);
    }
    VolumeF r1, r2, r3;
    CHECK(load_stack(*sT1, r1, &err) && load_stack(*sST, r2, &err) && load_stack(*sT2, r3, &err));
    // grid: the T2 CUBE extent at 2x its voxel size (about 1 mm)
    Mat4 G = r3.ijk2lps;
    for (int a = 0; a < 3; a++) {
        Vec3 col = r3.ijk2lps.col(a);
        G.setCol(a, col * 2.0);
    }
    Vec3 o = r3.ijk2lps.apply(Vec3(0.5, 0.5, 0.5));
    G.m[0][3] = o.x;
    G.m[1][3] = o.y;
    G.m[2][3] = o.z;
    int nx = r3.nx / 2, ny = r3.ny / 2, nz = r3.nz / 2;
    VolumeF t1, st, t2;
    resample_volume(r1, G, nx, ny, nz, t1, true);
    resample_volume(r2, G, nx, ny, nz, st, true);
    resample_volume(r3, G, nx, ny, nz, t2, true);
    // receive-coil bias: the existing N4-style correction (segment.h) on each channel
    for (VolumeF* v : {&t1, &st, &t2}) {
        float ratio = 0;
        std::string bl;
        bias_correct_volume(*v, &bl, &ratio);
        std::printf("  bias field max/min %.2f\n", ratio);
    }
    Vec3 sp = t2.spacing();
    std::printf("  grid %dx%dx%d, voxel %.2f x %.2f x %.2f mm\n", nx, ny, nz, sp.x, sp.y, sp.z);
    // body mask from the T2 CUBE (smoothed), closing, hole fill per sagittal slice and in
    // 3-D, largest component
    vm::Dims d(nx, ny, nz);
    std::vector<float> sm = t2.data;
    for (auto& x : sm)
        if (!std::isfinite(x)) x = 0;
    double sg[3] = {1.5, 1.5, 1.5};
    vm::gauss_separable(sm, d, sg, vm::Boundary::Nearest, nullptr);
    std::vector<float> s2(sm);
    std::sort(s2.begin(), s2.end());
    float hi = s2[s2.size() * 995 / 1000];
    std::vector<double> hist(256, 0);
    for (float x : sm) hist[std::min(255, std::max(0, (int)(x / hi * 255)))] += 1;
    double tot = 0, sumAll = 0;
    for (int i = 0; i < 256; i++) tot += hist[i], sumAll += i * hist[i];
    double wB = 0, sumB = 0, best = -1;
    int thr = 0;
    for (int i = 0; i < 256; i++) {
        wB += hist[i];
        if (wB == 0 || wB == tot) continue;
        sumB += i * hist[i];
        double mB = sumB / wB, mF = (sumAll - sumB) / (tot - wB);
        double between = wB * (tot - wB) * (mB - mF) * (mB - mF);
        if (between > best) best = between, thr = i;
    }
    // receive-coil fall-off makes the anterior abdomen faint on the posterior spine coil, so
    // the threshold is a small fraction (8 %) of the median of the Otsu foreground (air is
    // below 2 % of it)
    float ot = (thr + 0.5f) / 255.f * hi;
    std::vector<float> fg;
    for (float x : sm)
        if (x > ot) fg.push_back(x);
    std::nth_element(fg.begin(), fg.begin() + fg.size() / 2, fg.end());
    float bt = 0.08f * fg[fg.size() / 2];
    std::vector<uint8_t> bm(d.n());
    for (size_t q = 0; q < d.n(); q++) bm[q] = sm[q] > bt;
    double spa[3] = {sp.x, sp.y, sp.z};
    std::vector<uint8_t> t;
    vm::dilate_mm(bm.data(), d, spa, 3.0, t, nullptr);
    vm::erode_mm(t.data(), d, spa, 3.0, bm, nullptr);
    vm::fill_holes_2d(bm.data(), d, 2, nullptr);
    vm::fill_holes_3d(bm.data(), d, nullptr);
    std::vector<int32_t> lab;
    std::vector<int64_t> sz;
    int nl = vm::label_components(bm.data(), d, 6, lab, &sz, nullptr);
    int bigL = 1;
    for (int l = 1; l <= nl; l++)
        if (sz[l] > sz[bigL]) bigL = l;
    LabelVolume body(nx, ny, nz, 0);
    body.ijk2lps = G;
    for (size_t q = 0; q < d.n(); q++) body.data[q] = nl > 0 && lab[q] == bigL;
    double vmm = sp.x * sp.y * sp.z;
    size_t nb = 0;
    for (auto x : body.data) nb += x;
    std::printf("  body mask %.0f cm3\n", nb * vmm / 1000);
    std::string log;
    VolumeF* ch[3] = {&t1, &t2, &st};
    VolumeF t1raw = t1;
    CHECK(simple_normalize(ch, t1raw, body, log));
    std::printf("%s", log.c_str());
    MrBoneInputs in;
    in.t1 = &t1;
    in.t2 = &t2;
    in.fs = &st;
    in.body = &body;
    MrBoneResult R;
    CHECK(mr_bone_detect(in, MrBoneParams(), R, &err));
    std::printf("%s", R.log.c_str());
    size_t mIn = 0;
    for (size_t q = 0; q < d.n(); q++) mIn += R.marrow.data[q] && body.data[q];
    double mcm3 = mIn * vmm / 1000;
    std::printf("  real lumbar: marrow inside the body %.1f cm3, cortex %.1f cm3, bone envelope %.1f cm3, %d marrow "
                "components, %.2f s\n",
                mcm3, R.cortexMm3 / 1000, R.envelopeMm3 / 1000, R.marrowComponents, R.seconds);
    CHECK(mcm3 > 50.0);
    // L1..S1 marrow of an adult is of the order of 150..300 cm3: far more would mean that
    // retroperitoneal / paraspinal fat leaked in
    CHECK(mcm3 < 400.0);
    // T1-only and T2+STIR-only runs for the record
    for (int mode = 0; mode < 2; mode++) {
        MrBoneInputs i2;
        i2.body = &body;
        if (mode == 0) i2.t1 = &t1;
        else i2.t2 = &t2, i2.fs = &st;
        MrBoneResult R2;
        if (mr_bone_detect(i2, MrBoneParams(), R2, &err))
            std::printf("  %s: marrow %.1f cm3, cortex %.1f cm3, envelope %.1f cm3, %d marrow components\n",
                        R2.mode.c_str(), R2.marrowMm3 / 1000, R2.cortexMm3 / 1000, R2.envelopeMm3 / 1000,
                        R2.marrowComponents);
    }
    if (!g_pngDir.empty()) {
        dicom::plat::make_dirs(g_pngDir);
        // sagittal grid: slices along k are sagittal
        int mid = nz / 2;
        for (int off : {-6, 0, 6}) {
            char nm[64];
            std::snprintf(nm, sizeof(nm), "/mrbone_sag_t1_%+d.png", off);
            write_png(g_pngDir + nm, t1, 3.0f, R, 2, std::min(nz - 1, std::max(0, mid + off)));
        }
        write_png(g_pngDir + "/mrbone_sag_t2_0.png", t2, 4.0f, R, 2, mid);
        // orthogonal reformats through the middle (rows/columns of the sagittal grid)
        write_png(g_pngDir + "/mrbone_reformat_j.png", t1, 3.0f, R, 1, ny / 2);
        write_png(g_pngDir + "/mrbone_reformat_i.png", t1, 3.0f, R, 0, nx / 2);
        std::printf("  PNG overlays written to %s\n", g_pngDir.c_str());
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: test_mr_bone <case> [dicom_dir] [png_out_dir]\n");
        return 2;
    }
    std::string c = argv[1];
    g_dicomDir = argc > 2 ? argv[2] : "local/data/mri_lumbar";
    g_pngDir = argc > 3 ? argv[3] : "";
    if (c == "long_bone") test_long_bone();
    else if (c == "long_bone_t1") test_long_bone_t1();
    else if (c == "long_bone_t2fs") test_long_bone_t2fs();
    else if (c == "long_bone_all") test_long_bone_all();
    else if (c == "vertebra") test_vertebra();
    else if (c == "real_lumbar") test_real_lumbar();
    else {
        std::printf("unknown case %s\n", c.c_str());
        return 2;
    }
    std::printf("%s: %s\n", c.c_str(), g_fail ? "FAIL" : "ok");
    return g_fail ? 1 : 0;
}
