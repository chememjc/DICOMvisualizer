// test_ct_bone.cpp - CT local half-maximum bone field: plate and sphere phantoms (bias versus
// the documented ctscans values), CPU/GPU equality, slab independence, anisotropic voxels,
// noise-adaptive floor, label-free analysis and a timing run on a real CT.
// Usage: test_ct_bone <case> [ct_dir]
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "compute_policy.h"
#include "ct_bone.h"
#include "mesh.h"
#include "series.h"

using namespace dicom;

static int g_fail = 0;
#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::printf("CHECK FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            g_fail++;                                                           \
        }                                                                       \
    } while (0)

static std::string g_ctDir;

// ---------------------------------------------------------------- plate phantom (port of iso.plate_phantom)
struct Plates {
    VolumeF vol;
    std::vector<double> z0, z1;  // true faces (mm along the normal axis)
    double voxel = 0.08;
    int axis = 2;
};

// Plates normal to `axis`, true thickness t, Gaussian PSF of fwhm, white noise. The 1-D
// profile is built at 0.005 mm, blurred by convolution and linearly interpolated at the
// voxel centres (as ctscans iso.plate_phantom). The other two axes have nxy voxels of
// spacing spOther (mm). rot: if true the voxel axes are permuted in world space (the
// affine is not diagonal) so the code must use column norms for the spacing.
static Plates plate_phantom(const std::vector<double>& th, double voxel = 0.08, double fwhm = 0.4,
                            double noise = 20.0, double plateau = 1800.0, double background = 40.0,
                            double spacingMm = 4.0, int nxy = 24, unsigned seed = 0, bool airSide = false,
                            int axis = 2, double spOther1 = -1, double spOther2 = -1, bool rot = false) {
    Plates P;
    P.voxel = voxel;
    P.axis = axis;
    const double fine = 0.005;
    long n = std::lround(th.size() * spacingMm / fine) + std::lround(spacingMm / fine);
    std::vector<double> z(n), prof(n, background);
    for (long i = 0; i < n; i++) z[i] = (i + 0.5) * fine;
    for (size_t m = 0; m < th.size(); m++) {
        double c = (m + 1) * spacingMm, a = c - th[m] / 2, b = c + th[m] / 2;
        for (long i = 0; i < n; i++) {
            if (z[i] >= a && z[i] < b) prof[i] = plateau;
            if (airSide && z[i] >= b && z[i] < b + 1.5) prof[i] = -1000.0;
        }
        P.z0.push_back(a);
        P.z1.push_back(b);
    }
    double sig = fwhm / 2.3548 / fine;
    int R = (int)(4.0 * sig + 0.5);
    std::vector<double> w(2 * R + 1);
    double ws = 0;
    for (int t = -R; t <= R; t++) ws += (w[t + R] = std::exp(-0.5 * t * t / (sig * sig)));
    std::vector<double> bl(n);
    for (long i = 0; i < n; i++) {
        double s = 0;
        for (int t = -R; t <= R; t++) s += w[t + R] * prof[std::min(n - 1, std::max(0L, i + t))];
        bl[i] = s / ws;
    }
    int nv = (int)(n * fine / voxel);
    std::vector<float> d(nv);
    for (int k = 0; k < nv; k++) {
        double zs = (k + 0.5) * voxel;
        double pos = zs / fine - 0.5;
        long i0 = (long)std::floor(pos);
        if (i0 < 0) {
            d[k] = (float)bl[0];
            continue;
        }
        if (i0 >= n - 1) {
            d[k] = (float)bl[n - 1];
            continue;
        }
        double t = pos - i0;
        d[k] = (float)((1 - t) * bl[i0] + t * bl[i0 + 1]);
    }
    int dims[3] = {nxy, nxy, nxy};
    dims[axis] = nv;
    double sp[3] = {spOther1 > 0 ? spOther1 : voxel, spOther2 > 0 ? spOther2 : voxel, voxel};
    if (axis == 0) sp[0] = voxel, sp[1] = spOther1 > 0 ? spOther1 : voxel, sp[2] = spOther2 > 0 ? spOther2 : voxel;
    if (axis == 1) sp[1] = voxel, sp[0] = spOther1 > 0 ? spOther1 : voxel, sp[2] = spOther2 > 0 ? spOther2 : voxel;
    P.vol.resize(dims[0], dims[1], dims[2]);
    P.vol.ijk2lps = Mat4();
    if (!rot) {
        for (int a = 0; a < 3; a++) P.vol.ijk2lps.m[a][a] = sp[a];
    } else {
        // i -> world z, j -> world x, k -> world y, plus a 30 degree rotation about world z
        double c = std::cos(0.5236), s = std::sin(0.5236);
        Vec3 ex(c, s, 0), ey(-s, c, 0), ez(0, 0, 1);
        P.vol.ijk2lps.setCol(0, ez * sp[0]);
        P.vol.ijk2lps.setCol(1, ex * sp[1]);
        P.vol.ijk2lps.setCol(2, ey * sp[2]);
    }
    std::mt19937 rng(seed);
    std::normal_distribution<float> nd(0.f, (float)noise);
    for (int k = 0; k < dims[2]; k++)
        for (int j = 0; j < dims[1]; j++)
            for (int i = 0; i < dims[0]; i++) {
                int c = axis == 0 ? i : (axis == 1 ? j : k);
                P.vol.at(i, j, k) = d[c] + (noise > 0 ? nd(rng) : 0.f);
            }
    return P;
}

struct PlateMeas {
    double tTrue = 0, tMeas = NAN, bias = NAN, lowerBias = NAN, upperBias = NAN;
};

// Port of iso.measure_plates: linear zero crossings of the profile of (field - level)
// averaged over the plane, matched to the true faces.
static std::vector<PlateMeas> measure_plates(const VolumeF& f, double level, const Plates& P, double margin = 1.2) {
    int n = P.axis == 0 ? f.nx : (P.axis == 1 ? f.ny : f.nz);
    std::vector<double> prof(n, 0.0);
    std::vector<long> cnt(n, 0);
    for (int k = 0; k < f.nz; k++)
        for (int j = 0; j < f.ny; j++)
            for (int i = 0; i < f.nx; i++) {
                int c = P.axis == 0 ? i : (P.axis == 1 ? j : k);
                prof[c] += f.at(i, j, k) - level;
                cnt[c]++;
            }
    for (int c = 0; c < n; c++) prof[c] /= cnt[c];
    std::vector<double> up, dn;
    for (int c = 0; c + 1 < n; c++) {
        double s0 = (prof[c] > 0) - (prof[c] < 0), s1 = (prof[c + 1] > 0) - (prof[c + 1] < 0);
        if (s0 * s1 < 0) {
            double z0 = (c + 0.5) * P.voxel, z1 = (c + 1.5) * P.voxel;
            double x = z0 - prof[c] * (z1 - z0) / (prof[c + 1] - prof[c]);
            (s0 < 0 ? up : dn).push_back(x);
        }
    }
    std::vector<PlateMeas> out;
    for (size_t m = 0; m < P.z0.size(); m++) {
        double a = P.z0[m], b = P.z1[m], mid = 0.5 * (a + b);
        PlateMeas pm;
        pm.tTrue = b - a;
        double bu = NAN, bd = NAN;
        for (double u : up)
            if (u > a - margin && u < mid && (std::isnan(bu) || std::fabs(u - a) < std::fabs(bu - a))) bu = u;
        for (double d : dn)
            if (d < b + margin && d > mid && (std::isnan(bd) || std::fabs(d - b) < std::fabs(bd - b))) bd = d;
        if (!std::isnan(bu) && !std::isnan(bd)) {
            pm.tMeas = bd - bu;
            pm.bias = pm.tMeas - pm.tTrue;
            pm.lowerBias = bu - a;
            pm.upperBias = bd - b;
        }
        out.push_back(pm);
    }
    return out;
}

static void print_row(const char* name, const std::vector<PlateMeas>& m) {
    std::printf("  %-16s", name);
    for (auto& x : m) {
        if (std::isnan(x.bias))
            std::printf("   lost");
        else
            std::printf(" %+6.3f", x.bias);
    }
    std::printf("\n");
}

static const std::vector<double> kTh = {0.1, 0.2, 0.3, 0.4, 0.5, 0.6, 0.7, 0.8, 0.9, 1.0};

static VolumeF field_of(const VolumeF& v, CtBoneParams p = CtBoneParams(), CtBoneReport* rep = nullptr) {
    VolumeF f;
    std::string err;
    bool ok = ct_bone_field(v, f, p, rep, nullptr, &err);
    CHECK(ok);
    return f;
}

// Documented local half-max biases (ctscans docs/SEGMENTATION.md section 2), soft tissue
// on both sides: thickness -> bias (mm). NaN = not tabulated (0.7, 0.9).
static double doc_soft(double t) {
    const double tt[] = {0.1, 0.2, 0.3, 0.4, 0.5, 0.6, 0.8, 1.0};
    const double bb[] = {0.38, 0.31, 0.24, 0.18, 0.13, 0.09, 0.05, 0.03};
    for (int i = 0; i < 8; i++)
        if (std::fabs(t - tt[i]) < 1e-9) return bb[i];
    return NAN;
}
static double doc_air(double t) {
    const double tt[] = {0.2, 0.3, 0.4, 0.5, 0.6, 0.8, 1.0};
    const double bb[] = {0.22, 0.24, 0.22, 0.19, 0.15, 0.09, 0.05};
    for (int i = 0; i < 7; i++)
        if (std::fabs(t - tt[i]) < 1e-9) return bb[i];
    return NAN;
}

// Tolerance of the bias comparison: 0.02 mm (1/4 voxel). The documented values are
// rounded to 0.01 mm (+-0.005); the profile is averaged over 24 x 24 columns so the
// noise jitter of a crossing is about 1e-3 mm; the different random noise realization
// changes the noise bias of the max filter by less than 0.005 mm (seeds 0..4 measured).
static const double kTol = 0.02;

static void test_plates() {
    Plates P = plate_phantom(kTh);
    CtBoneReport rep;
    VolumeF f = field_of(P.vol, CtBoneParams(), &rep);
    std::printf("%s", rep.log.c_str());
    std::vector<PlateMeas> loc = measure_plates(f, 0.0, P);
    std::vector<PlateMeas> g226 = measure_plates(P.vol, 226.0, P);
    std::vector<PlateMeas> g600 = measure_plates(P.vol, 600.0, P);
    std::printf("  thickness (mm)  ");
    for (double t : kTh) std::printf(" %6.1f", t);
    std::printf("\n");
    print_row("local half-max", loc);
    print_row("global 226 HU", g226);
    print_row("global 600 HU", g600);
    for (size_t i = 0; i < kTh.size(); i++) {
        double d = doc_soft(kTh[i]);
        CHECK(!std::isnan(loc[i].bias));
        if (!std::isnan(d)) {
            if (std::fabs(loc[i].bias - d) > kTol)
                std::printf("  plate %.1f: bias %+.3f vs documented %+.2f\n", kTh[i], loc[i].bias, d);
            CHECK(std::fabs(loc[i].bias - d) <= kTol);
        }
        // mid-plane unbiased with soft tissue on both sides
        CHECK(std::fabs(0.5 * (loc[i].lowerBias + loc[i].upperBias)) < 0.01);
    }
    // explicit task targets: +0.03 at 1.0 mm, +0.09 at 0.6 mm
    CHECK(std::fabs(loc[9].bias - 0.03) <= kTol);
    CHECK(std::fabs(loc[5].bias - 0.09) <= kTol);
    // the global 226 HU threshold over-thickens much more (documented +0.43/+0.44)
    for (int i : {5, 7, 9}) {
        CHECK(g226[i].bias > 0.35 && g226[i].bias < 0.50);
        CHECK(g226[i].bias > loc[i].bias + 0.25);
    }
    // the 0.1 mm plate is kept by the local rule and lost by a 600 HU threshold
    CHECK(std::isnan(g600[0].bias));
    // the threshold field is clamped to [T_floor, T_ceil]
    VolumeF T;
    CHECK(ct_threshold_field(P.vol, T));
    float tmin = 1e9f, tmax = -1e9f;
    for (float x : T.data) tmin = std::min(tmin, x), tmax = std::max(tmax, x);
    CHECK(tmin >= 200.f - 1e-3f && tmax <= 900.f + 1e-3f);
    // global method: field = I - level
    CtBoneParams g;
    g.method = CtBoneMethod::Global;
    g.globalLevelHu = 226;
    VolumeF fg = field_of(P.vol, g);
    std::vector<PlateMeas> gm = measure_plates(fg, 0.0, P);
    CHECK(std::fabs(gm[9].bias - g226[9].bias) < 1e-9);
    // noise seeds: spread of the 0.6 / 1.0 mm bias
    double lo6 = 1, hi6 = -1, lo10 = 1, hi10 = -1;
    for (unsigned s = 1; s < 5; s++) {
        Plates Q = plate_phantom(kTh, 0.08, 0.4, 20.0, 1800.0, 40.0, 4.0, 24, s);
        std::vector<PlateMeas> m = measure_plates(field_of(Q.vol), 0.0, Q);
        lo6 = std::min(lo6, m[5].bias), hi6 = std::max(hi6, m[5].bias);
        lo10 = std::min(lo10, m[9].bias), hi10 = std::max(hi10, m[9].bias);
    }
    std::printf("  seeds 1-4: bias 0.6 mm in [%+.4f, %+.4f], 1.0 mm in [%+.4f, %+.4f]\n", lo6, hi6, lo10, hi10);
    CHECK(hi6 - lo6 < 0.01 && hi10 - lo10 < 0.01);
}

static void test_plates_air() {
    Plates P = plate_phantom(kTh, 0.08, 0.4, 20.0, 1800.0, 40.0, 4.0, 24, 0, true);
    VolumeF f = field_of(P.vol);
    std::vector<PlateMeas> loc = measure_plates(f, 0.0, P);
    std::vector<PlateMeas> g226 = measure_plates(P.vol, 226.0, P);
    print_row("local (air)", loc);
    print_row("global 226 (air)", g226);
    CHECK(std::isnan(loc[0].bias));  // documented: 0.1 mm plate lost with air on one side
    for (size_t i = 1; i < kTh.size(); i++) {
        double d = doc_air(kTh[i]);
        CHECK(!std::isnan(loc[i].bias));
        if (!std::isnan(d)) {
            if (std::fabs(loc[i].bias - d) > kTol)
                std::printf("  plate %.1f (air): bias %+.3f vs documented %+.2f\n", kTh[i], loc[i].bias, d);
            CHECK(std::fabs(loc[i].bias - d) <= kTol);
        }
    }
    CHECK(g226[9].bias > loc[9].bias + 0.1);
}

// ---------------------------------------------------------------- sphere phantom
// Analytic 3-D Gaussian blur (std s) of a ball of radius R at distance r from its centre.
static double blurred_ball(double r, double R, double s) {
    const double sq2 = std::sqrt(2.0);
    if (r < 1e-6) {
        // limit r -> 0
        return std::erf(R / (sq2 * s)) - std::sqrt(2.0 / M_PI) * (R / s) * std::exp(-R * R / (2 * s * s));
    }
    double a = 0.5 * (std::erf((R - r) / (sq2 * s)) + std::erf((R + r) / (sq2 * s)));
    double b = s / (r * std::sqrt(2 * M_PI)) * (std::exp(-(R - r) * (R - r) / (2 * s * s)) -
                                                 std::exp(-(R + r) * (R + r) / (2 * s * s)));
    return a - b;
}

static VolumeF sphere_phantom(double R, double vox, double fwhm, double noise, double plateau, double bg,
                              unsigned seed, Vec3 spv = Vec3(0, 0, 0)) {
    Vec3 sp = spv.x > 0 ? spv : Vec3(vox, vox, vox);
    double half = R + 2.0;
    int n[3] = {(int)std::ceil(2 * half / sp.x), (int)std::ceil(2 * half / sp.y), (int)std::ceil(2 * half / sp.z)};
    VolumeF v(n[0], n[1], n[2]);
    v.ijk2lps = Mat4();
    v.ijk2lps.m[0][0] = sp.x;
    v.ijk2lps.m[1][1] = sp.y;
    v.ijk2lps.m[2][2] = sp.z;
    double s = fwhm / 2.3548;
    std::mt19937 rng(seed);
    std::normal_distribution<float> nd(0.f, (float)noise);
    for (int k = 0; k < n[2]; k++)
        for (int j = 0; j < n[1]; j++)
            for (int i = 0; i < n[0]; i++) {
                double x = (i - 0.5 * (n[0] - 1)) * sp.x, y = (j - 0.5 * (n[1] - 1)) * sp.y,
                       z = (k - 0.5 * (n[2] - 1)) * sp.z;
                double r = std::sqrt(x * x + y * y + z * z);
                v.at(i, j, k) = (float)(bg + (plateau - bg) * blurred_ball(r, R, s)) + (noise > 0 ? nd(rng) : 0.f);
            }
    return v;
}

static double mean_radius(const VolumeF& f, double* sdOut = nullptr, size_t* nv = nullptr) {
    std::vector<float> verts;
    std::vector<uint32_t> idx;
    bool ok = marching_cubes_field(f.data, f.nx, f.ny, f.nz, 0.0f, false, verts, idx);
    CHECK(ok);
    Vec3 sp = f.spacing();
    double s = 0, ss = 0;
    size_t n = verts.size() / 3;
    for (size_t q = 0; q < n; q++) {
        double x = (verts[3 * q] - 0.5 * (f.nx - 1)) * sp.x, y = (verts[3 * q + 1] - 0.5 * (f.ny - 1)) * sp.y,
               z = (verts[3 * q + 2] - 0.5 * (f.nz - 1)) * sp.z;
        double r = std::sqrt(x * x + y * y + z * z);
        s += r;
        ss += r * r;
    }
    if (nv) *nv = n;
    double m = n ? s / n : NAN;
    if (sdOut) *sdOut = n ? std::sqrt(std::max(0.0, ss / n - m * m)) : NAN;
    return m;
}

static void test_sphere() {
    // 5 mm sphere (radius 2.5 mm) and a 5 mm radius sphere, 0.4 mm FWHM blur, 20 HU noise
    for (double R : {2.5, 5.0}) {
        VolumeF v = sphere_phantom(R, 0.1, 0.4, 20.0, 1800.0, 40.0, 3);
        VolumeF f = field_of(v);
        double sd;
        size_t nv;
        double mr = mean_radius(f, &sd, &nv);
        // global 226 HU for comparison
        CtBoneParams g;
        g.method = CtBoneMethod::Global;
        double mg = mean_radius(field_of(v, g));
        std::printf("  sphere R %.2f mm: local half-max mean radius %.4f mm (sd %.4f, %zu vertices), "
                    "error %+.4f; global 226 HU %+.4f\n",
                    R, mr, sd, nv, mr - R, mg - R);
        CHECK(std::fabs(mr - R) < 0.05);
        CHECK(mg - R > 0.1);
    }
}

// ---------------------------------------------------------------- CPU / GPU equality and slabs
static VolumeF mixed_phantom(int nx, int ny, int nz, Vec3 sp, unsigned seed, bool withNan) {
    VolumeF v(nx, ny, nz);
    v.ijk2lps = Mat4();
    v.ijk2lps.m[0][0] = sp.x;
    v.ijk2lps.m[1][1] = sp.y;
    v.ijk2lps.m[2][2] = sp.z;
    std::mt19937 rng(seed);
    std::normal_distribution<float> nd(0.f, 25.f);
    for (int k = 0; k < nz; k++)
        for (int j = 0; j < ny; j++)
            for (int i = 0; i < nx; i++) {
                double x = i * sp.x, y = j * sp.y, z = k * sp.z;
                double cx = 0.5 * nx * sp.x, cy = 0.5 * ny * sp.y, cz = 0.5 * nz * sp.z;
                double r = std::sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy) + (z - cz) * (z - cz));
                float val = 40.f;
                if (x < 3.0) val = -1000.f;                                  // air
                if (r < 6.0 && r > 4.5) val = 1600.f;                        // shell
                if (std::fabs(z - cz - 7.0) < 0.3) val = 1200.f;             // thin plate
                if (r <= 4.5) val = 300.f;                                   // cancellous core
                v.at(i, j, k) = val + nd(rng);
            }
    if (withNan)
        for (int k = 0; k < nz / 4; k++)
            for (int j = 0; j < ny; j++)
                for (int i = 0; i < nx / 3; i++) v.at(i, j, k) = NAN;
    return v;
}

static void compare(const VolumeF& a, const VolumeF& b, double& maxDiff, size_t& nanMismatch) {
    maxDiff = 0;
    nanMismatch = 0;
    for (size_t q = 0; q < a.size(); q++) {
        bool na = std::isnan(a.data[q]), nb = std::isnan(b.data[q]);
        if (na != nb) {
            nanMismatch++;
            continue;
        }
        if (!na) maxDiff = std::max(maxDiff, (double)std::fabs(a.data[q] - b.data[q]));
    }
}

static void test_slabs() {
    VolumeF v = mixed_phantom(90, 80, 70, Vec3(0.2, 0.25, 0.3), 5, true);
    CtBoneParams p;
    p.compute = CtCompute::Cpu;
    CtBoneReport r1, r2;
    VolumeF a = field_of(v, p, &r1);
    p.maxSlabVoxels = (size_t)90 * 80 * 20;  // force many slabs
    VolumeF b = field_of(v, p, &r2);
    double md;
    size_t nm;
    compare(a, b, md, nm);
    std::printf("  slabs: %d vs %d (halo %d): max diff %.3g, NaN mismatches %zu\n", r1.slabs, r2.slabs, r2.haloSlices,
                md, nm);
    CHECK(r2.slabs > 1);
    CHECK(md == 0.0 && nm == 0);
    // NaN stays NaN, finite elsewhere
    size_t nanIn = 0, nanOut = 0, bad = 0;
    for (size_t q = 0; q < v.size(); q++) {
        bool ni = std::isnan(v.data[q]);
        nanIn += ni;
        nanOut += std::isnan(a.data[q]);
        if (!ni && !std::isfinite(a.data[q])) bad++;
    }
    CHECK(nanIn == nanOut && bad == 0);
}

static void test_gpu_equal() {
    if (!ComputePolicy::instance().gpuAvailable()) {
        std::printf("  no CUDA device / CUDA not compiled in: skipping\n");
        std::exit(77);
    }
    struct Case {
        int nx, ny, nz;
        Vec3 sp;
        bool nan;
    } cases[] = {{160, 150, 120, Vec3(0.2, 0.25, 0.3), true}, {96, 96, 60, Vec3(0.08, 0.08, 0.08), false}};
    for (auto& c : cases) {
        VolumeF v = mixed_phantom(c.nx, c.ny, c.nz, c.sp, 7, c.nan);
        CtBoneParams p;
        p.compute = CtCompute::Cpu;
        CtBoneReport rc, rg;
        VolumeF a = field_of(v, p, &rc);
        p.compute = CtCompute::Gpu;
        VolumeF b = field_of(v, p, &rg);
        double md;
        size_t nm;
        compare(a, b, md, nm);
        std::printf("  %dx%dx%d: CPU %.3f s, GPU %.3f s (used %d): max |diff| %.3g HU, NaN mismatches %zu\n", c.nx,
                    c.ny, c.nz, rc.seconds, rg.seconds, (int)rg.usedGpu, md, nm);
        CHECK(rg.usedGpu && !rc.usedGpu);
        CHECK(md <= 1e-3 && nm == 0);
        VolumeF Ta, Tb;
        p.compute = CtCompute::Cpu;
        CHECK(ct_threshold_field(v, Ta, p));
        p.compute = CtCompute::Gpu;
        CHECK(ct_threshold_field(v, Tb, p));
        compare(Ta, Tb, md, nm);
        CHECK(md <= 1e-3 && nm == 0);
    }
}

// ---------------------------------------------------------------- anisotropic voxels
static void test_anisotropic() {
    // plates normal to the voxel i axis (0.08 mm), other axes 0.3 and 0.5 mm, rotated affine
    Plates P = plate_phantom(kTh, 0.08, 0.4, 20.0, 1800.0, 40.0, 4.0, 16, 2, false, 0, 0.3, 0.5, true);
    CtBoneReport rep;
    VolumeF f = field_of(P.vol, CtBoneParams(), &rep);
    std::printf("  r_peak vox %d %d %d, r_bg vox %d %d %d\n", rep.rPeakVox[0], rep.rPeakVox[1], rep.rPeakVox[2],
                rep.rBgVox[0], rep.rBgVox[1], rep.rBgVox[2]);
    CHECK(rep.rPeakVox[0] == 10 && rep.rPeakVox[1] == 3 && rep.rPeakVox[2] == 2);
    CHECK(rep.rBgVox[0] == 12 && rep.rBgVox[1] == 3 && rep.rBgVox[2] == 2);
    std::vector<PlateMeas> loc = measure_plates(f, 0.0, P);
    print_row("local (aniso)", loc);
    for (size_t i = 0; i < kTh.size(); i++) {
        double d = doc_soft(kTh[i]);
        if (!std::isnan(d)) CHECK(std::fabs(loc[i].bias - d) <= kTol);
    }
    // the same plates normal to a 0.5 mm axis still give a half-max surface: thick plate
    // within a quarter of that voxel
    Plates Q = plate_phantom({1.0, 2.0}, 0.05, 0.4, 0.0, 1800.0, 40.0, 4.0, 8, 0, false, 2, 0.3, 0.3);
    // downsample the fine z axis (0.05 mm) by 10 to 0.5 mm voxels (box average = slice profile)
    VolumeF D(Q.vol.nx, Q.vol.ny, Q.vol.nz / 10);
    D.ijk2lps = Mat4();
    D.ijk2lps.m[0][0] = 0.3;
    D.ijk2lps.m[1][1] = 0.3;
    D.ijk2lps.m[2][2] = 0.5;
    for (int k = 0; k < D.nz; k++)
        for (int j = 0; j < D.ny; j++)
            for (int i = 0; i < D.nx; i++) {
                double s = 0;
                for (int t = 0; t < 10; t++) s += Q.vol.at(i, j, 10 * k + t);
                D.at(i, j, k) = (float)(s / 10);
            }
    Plates Qd = Q;
    Qd.vol = D;
    Qd.voxel = 0.5;
    std::vector<PlateMeas> m = measure_plates(field_of(D), 0.0, Qd);
    std::printf("  0.5 mm slices: 1.0 mm plate bias %+.3f, 2.0 mm plate bias %+.3f\n", m[0].bias, m[1].bias);
    CHECK(std::fabs(m[1].bias) < 0.125);
    CHECK(!std::isnan(m[0].bias));
}

// ---------------------------------------------------------------- noise floor and analysis
static void test_noise_floor() {
    // homogeneous soft tissue (40 HU) block with white noise
    for (double sdTrue : {20.0, 100.0}) {
        VolumeF v(120, 120, 60);
        v.ijk2lps = Mat4();
        v.ijk2lps.m[0][0] = v.ijk2lps.m[1][1] = 0.25;
        v.ijk2lps.m[2][2] = 0.5;
        std::mt19937 rng(11);
        std::normal_distribution<float> nd(0.f, (float)sdTrue);
        for (auto& x : v.data) x = 40.f + nd(rng);
        CtNoiseInfo I = ct_noise_raised_floor(v);
        size_t n;
        double mean;
        double mad = ct_noise_sd_mad(v, &n, &mean);
        std::printf("  white noise sd %.0f: measured sd %.2f (MAD %.2f), mean %.2f, %zu samples -> floor %.1f%s\n",
                    sdTrue, I.noiseSdHu, mad, I.softMeanHu, I.samples, I.tFloorHu, I.raised ? " raised" : "");
        if (sdTrue < 40) {
            CHECK(!I.raised && I.tFloorHu == 200.0);
            // high-pass of white noise keeps most of the variance (1 mm >> voxel)
            CHECK(I.noiseSdHu > 0.85 * sdTrue && I.noiseSdHu < 1.0 * sdTrue);
            CHECK(std::fabs(mad - I.noiseSdHu) < 0.05 * sdTrue);
        } else {
            // with sd 100 HU most smoothed values stay in (5, 90) HU only near 40; the mask
            // still finds homogeneous tissue and raises the floor to mean + 4 sd
            CHECK(I.samples > 100);
            CHECK(I.raised);
            CHECK(std::fabs(I.tFloorHu - (I.softMeanHu + 4 * I.noiseSdHu)) < 1e-6);
            CHECK(I.tFloorHu > 380 && I.tFloorHu < 460);
        }
    }
    // the field uses the raised floor when asked
    Plates P = plate_phantom({0.6, 1.0}, 0.08, 0.4, 100.0, 1800.0, 40.0, 6.0, 40, 1);
    CtBoneParams p;
    p.noiseAdaptiveFloor = true;
    CtBoneReport rep;
    VolumeF f = field_of(P.vol, p, &rep);
    std::printf("%s", rep.log.c_str());
    CHECK(rep.noise.raised && rep.tFloorHu > 300);
    std::vector<PlateMeas> m = measure_plates(f, 0.0, P);
    print_row("raised floor", m);
    CHECK(!std::isnan(m[0].bias) && !std::isnan(m[1].bias));
    // false positives in soft tissue (> 1.5 mm from a plate) drop with the raised floor
    auto fp = [&](const VolumeF& fld) {
        size_t c = 0, n = 0;
        for (int k = 0; k < fld.nz; k++) {
            double z = (k + 0.5) * P.voxel;
            bool far = true;
            for (size_t q = 0; q < P.z0.size(); q++)
                if (z > P.z0[q] - 1.5 && z < P.z1[q] + 1.5) far = false;
            if (!far) continue;
            for (int j = 0; j < fld.ny; j++)
                for (int i = 0; i < fld.nx; i++) {
                    n++;
                    c += fld.at(i, j, k) > 0;
                }
        }
        return (double)c / (double)n;
    };
    double fpRaw = fp(field_of(P.vol)), fpFl = fp(f);
    std::printf("  false-positive fraction: floor 200 %.4f%%, raised floor %.4f%%\n", 100 * fpRaw, 100 * fpFl);
    CHECK(fpFl < 0.2 * fpRaw);
    // central 40 mm box without soft tissue (air core, 1 mm voxels): the field retries with a
    // 120 mm box and finds the noisy soft tissue around it
    {
        VolumeF v(100, 100, 100);
        v.ijk2lps = Mat4();
        std::mt19937 rng(5);
        std::normal_distribution<float> nd(0.f, 80.f);
        for (int k = 0; k < 100; k++)
            for (int j = 0; j < 100; j++)
                for (int i = 0; i < 100; i++) {
                    bool core = std::abs(i - 50) < 30 && std::abs(j - 50) < 30 && std::abs(k - 50) < 30;
                    v.at(i, j, k) = core ? -1000.f : 40.f + nd(rng);
                }
        CtNoiseInfo I0 = ct_noise_raised_floor(v, 200.0, 40.0, 4.0, 40.0);
        CtBoneParams q;
        q.noiseAdaptiveFloor = true;
        CtBoneReport r2;
        field_of(v, q, &r2);
        std::printf("  air core: 40 mm box %zu samples; field: %zu samples, box %.0f mm, floor %.1f%s\n", I0.samples,
                    r2.noise.samples, r2.noise.boxMm, r2.tFloorHu, r2.noise.raised ? " raised" : "");
        CHECK(I0.samples < kNoiseMinSamples);
        CHECK(r2.noise.samples > 50 && r2.noise.boxMm == 120.0);
        CHECK(r2.noise.raised && r2.tFloorHu > 300);
    }
}

static void test_analysis() {
    VolumeF v = mixed_phantom(100, 100, 60, Vec3(0.25, 0.25, 0.3), 9, false);
    VolumeF f = field_of(v);
    CtAnalysis A = ct_analysis(v, &f);
    std::printf("  finite %zu, bone %zu (%.1f mm3), >700 HU %.3f, 150..700 HU %.3f, <150 %.3f, noise MAD %.2f HU "
                "(%zu samples), soft mean %.1f\n",
                A.finiteVoxels, A.boneVoxels, A.boneMm3, A.fracCorticalLike, A.fracCancellousLike, A.fracBoneBelow150,
                A.noiseSdMad, A.noiseSamples, A.softMeanHu);
    for (size_t i = 0; i < A.pctQ.size(); i++) std::printf("  P%.0f = %.1f HU\n", A.pctQ[i], A.pctHu[i]);
    CHECK(A.finiteVoxels == v.size());
    CHECK(A.boneVoxels > 0);
    CHECK(std::fabs(A.fracCorticalLike + A.fracCancellousLike + A.fracBoneBelow150 - 1.0) < 1e-9);
    CHECK(A.fracCorticalLike > 0.4);     // the 1600 HU shell and the 1200 HU plate
    // the 300 HU core is bone where it is more than ~1 mm from the 1600 HU shell (nearer, the
    // local half-max of the shell, about 820 HU, applies)
    CHECK(A.fracCancellousLike > 0.05);
    CHECK(f.at(50, 50, 30) > 0 && v.at(50, 50, 30) < 700);
    CHECK(std::fabs(A.noiseSdMad - 25.0) < 4.0);
    CHECK(A.pctHu[0] < -900 && A.pctHu[3] > 0 && A.pctHu[3] < 100 && A.pctHu[6] > 1000);
    // percentiles are exact for small volumes
    VolumeF s(10, 1, 1);
    for (int i = 0; i < 10; i++) s.data[i] = (float)i;
    std::vector<double> q = ct_hu_percentiles(s, {0, 50, 100, 25});
    CHECK(q[0] == 0 && std::fabs(q[1] - 4.5) < 1e-9 && q[2] == 9 && std::fabs(q[3] - 2.25) < 1e-9);
}

// ---------------------------------------------------------------- real CT
static void test_real_ct() {
    ScanResult sr;
    std::string err;
    if (!scan_directory(g_ctDir, sr, &err) || sr.stacks.empty()) {
        std::printf("  CT directory not available (%s): skipping\n", g_ctDir.c_str());
        std::exit(77);
    }
    const Stack* st = nullptr;
    for (auto& s : sr.stacks)
        if (s.seriesNumber == 4 && s.nslices == 214) st = &s;
    if (!st) {
        std::printf("  series 4 with 214 slices not found: skipping\n");
        std::exit(77);
    }
    VolumeF hu;
    auto t0 = std::chrono::steady_clock::now();
    CHECK(load_stack(*st, hu, &err));
    double tl = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    Vec3 sp = hu.spacing();
    std::printf("  stack %dx%dx%d, spacing %.3f x %.3f x %.3f mm, load %.2f s\n", hu.nx, hu.ny, hu.nz, sp.x, sp.y,
                sp.z, tl);
    CtBoneParams p;
    p.compute = CtCompute::Cpu;
    p.noiseAdaptiveFloor = true;
    CtBoneReport rc;
    VolumeF fc;
    CHECK(ct_bone_field(hu, fc, p, &rc, nullptr, &err));
    std::printf("%s", rc.log.c_str());
    std::printf("  CPU field: %.3f s\n", rc.seconds);
    bool gpu = ComputePolicy::instance().gpuAvailable();
    if (gpu) {
        p.compute = CtCompute::Gpu;
        CtBoneReport rg;
        VolumeF fg;
        CHECK(ct_bone_field(hu, fg, p, &rg, nullptr, &err));
        std::printf("  GPU field: %.3f s (used %d)\n", rg.seconds, (int)rg.usedGpu);
        double md;
        size_t nm;
        compare(fc, fg, md, nm);
        std::printf("  CPU vs GPU on the real CT: max |diff| %.3g HU, NaN mismatches %zu\n", md, nm);
        CHECK(md <= 1e-3 && nm == 0);
        CHECK(rg.usedGpu);
    } else {
        std::printf("  GPU not available\n");
    }
    size_t hi = 0, hiBone = 0;
    for (size_t q = 0; q < hu.size(); q++)
        if (hu.data[q] > 1000.f) {
            hi++;
            hiBone += fc.data[q] > 0;
        }
    double frac = hi ? (double)hiBone / hi : 0;
    std::printf("  voxels > 1000 HU: %zu, with field > 0: %.5f\n", hi, frac);
    CHECK(hi > 1000 && frac > 0.99);
    CtAnalysis A = ct_analysis(hu, &fc);
    std::printf("  bone %.1f cm3, >700 HU %.3f, 150..700 HU %.3f, <150 HU %.3f; noise MAD %.1f HU (%zu samples), soft "
                "mean %.1f HU\n",
                A.boneMm3 / 1000, A.fracCorticalLike, A.fracCancellousLike, A.fracBoneBelow150, A.noiseSdMad,
                A.noiseSamples, A.softMeanHu);
    for (size_t i = 0; i < A.pctQ.size(); i++) std::printf("  P%.0f = %.0f HU\n", A.pctQ[i], A.pctHu[i]);
    // CPU timing target: a few seconds
    CHECK(rc.seconds < 15.0);
}


// Field mesh on a real CT (crop of series 4): the label is BONE >= 0 & HU >= 150 (the bone classes
// of ct_default) and the mesh of that label on the BONE field lies on field == 0: every vertex on
// a consistent edge (locked) exactly, the others within a fraction of the HU scale.
static void test_field_mesh_real() {
    ScanResult sr;
    std::string err;
    if (!scan_directory(g_ctDir, sr, &err) || sr.stacks.empty()) {
        std::printf("  CT directory not available (%s): skipping\n", g_ctDir.c_str());
        std::exit(77);
    }
    const Stack* st = nullptr;
    for (auto& s : sr.stacks)
        if (s.seriesNumber == 4 && s.nslices == 214) st = &s;
    if (!st) {
        std::printf("  series 4 with 214 slices not found: skipping\n");
        std::exit(77);
    }
    VolumeF full;
    CHECK(load_stack(*st, full, &err));
    // crop 192 x 192 x 96 around the centre of the dense bone
    double c[3] = {0, 0, 0};
    size_t n = 0;
    for (int k = 0; k < full.nz; k++)
        for (int j = 0; j < full.ny; j++)
            for (int i = 0; i < full.nx; i++)
                if (full.at(i, j, k) > 1000.f) c[0] += i, c[1] += j, c[2] += k, n++;
    CHECK(n > 1000);
    if (!n) return;
    const int S[3] = {std::min(192, full.nx), std::min(192, full.ny), std::min(96, full.nz)};
    int o[3];
    const int dims[3] = {full.nx, full.ny, full.nz};
    for (int a = 0; a < 3; a++) o[a] = std::max(0, std::min(dims[a] - S[a], (int)(c[a] / n) - S[a] / 2));
    VolumeF hu(S[0], S[1], S[2], 0.f);
    hu.ijk2lps = full.ijk2lps;
    Vec3 org = full.ijk2lps.apply(Vec3(o[0], o[1], o[2]));
    hu.ijk2lps.m[0][3] = org.x;
    hu.ijk2lps.m[1][3] = org.y;
    hu.ijk2lps.m[2][3] = org.z;
    for (int k = 0; k < S[2]; k++)
        for (int j = 0; j < S[1]; j++)
            for (int i = 0; i < S[0]; i++) hu.at(i, j, k) = full.at(i + o[0], j + o[1], k + o[2]);
    full = VolumeF();
    CtBoneParams p;
    p.compute = CtCompute::Cpu;
    p.noiseAdaptiveFloor = true;
    VolumeF f;
    CHECK(ct_bone_field(hu, f, p, nullptr, nullptr, &err));
    LabelVolume L(S[0], S[1], S[2], 0);
    L.ijk2lps = hu.ijk2lps;
    size_t nb = 0;
    for (size_t q = 0; q < L.size(); q++) {
        L.data[q] = f.data[q] >= 0.f && hu.data[q] >= 150.f ? 1 : 0;
        nb += L.data[q];
    }
    CHECK(nb > 10000);
    MeshOptions opt;
    opt.useGpu = false;
    opt.maxTriangles = 0;
    Mesh m;
    FieldMeshStats fs;
    CHECK(extract_field_mesh(L, 1, f, 0.f, 2, m, opt, &fs, &err));
    CHECK(m.vertexCount() > 1000);
    Mat4 inv = hu.ijk2lps.inverse();
    auto sample = [&](float x, float y, float z) {
        Vec3 q = inv.apply(Vec3(x, y, z));
        double cc[3] = {q.x, q.y, q.z};
        int i0[3];
        double w[3];
        for (int a = 0; a < 3; a++) {
            if (cc[a] < 0 || cc[a] > S[a] - 1) return (double)NAN;
            i0[a] = std::min(S[a] - 2, (int)std::floor(cc[a]));
            w[a] = cc[a] - i0[a];
        }
        double s = 0;
        for (int dz = 0; dz < 2; dz++)
            for (int dy = 0; dy < 2; dy++)
                for (int dx = 0; dx < 2; dx++)
                    s += (dx ? w[0] : 1 - w[0]) * (dy ? w[1] : 1 - w[1]) * (dz ? w[2] : 1 - w[2]) *
                         f.at(i0[0] + dx, i0[1] + dy, i0[2] + dz);
        return s;
    };
    std::vector<double> absF;
    for (size_t v = 0; v < m.vertexCount(); v++) {
        double s = sample(m.pos[3 * v], m.pos[3 * v + 1], m.pos[3 * v + 2]);
        if (s == s) absF.push_back(std::fabs(s));
    }
    std::sort(absF.begin(), absF.end());
    const double med = absF[absF.size() / 2], p90 = absF[absF.size() * 9 / 10];
    const double lockedFrac = (double)fs.locked / std::max<size_t>(1, fs.vertices);
    std::printf("  crop %dx%dx%d at %d,%d,%d: label %zu voxels, mesh %zu vertices, %.1f%% locked; |BONE| at the "
                "vertices: median %.3g HU, P90 %.3g HU\n",
                S[0], S[1], S[2], o[0], o[1], o[2], nb, m.vertexCount(), 100 * lockedFrac, med, p90);
    // trilinear interpolation reproduces the linear edge interpolation of the marching cubes on the
    // locked vertices; the remaining vertices sit where HU < 150 meets BONE >= 0 (rare)
    CHECK(lockedFrac > 0.9);
    CHECK(med < 1.0 && p90 < 25.0);
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: test_ct_bone <case> [ct_dir]\n");
        return 2;
    }
    std::string c = argv[1];
    g_ctDir = argc > 2 ? argv[2] : "local/data/ct_temporal_a";
    if (c == "plates") test_plates();
    else if (c == "plates_air") test_plates_air();
    else if (c == "sphere") test_sphere();
    else if (c == "slabs") test_slabs();
    else if (c == "gpu_equal") test_gpu_equal();
    else if (c == "anisotropic") test_anisotropic();
    else if (c == "noise_floor") test_noise_floor();
    else if (c == "analysis") test_analysis();
    else if (c == "real_ct") test_real_ct();
    else if (c == "field_mesh_real") test_field_mesh_real();
    else {
        std::printf("unknown case %s\n", c.c_str());
        return 2;
    }
    std::printf("%s: %s\n", c.c_str(), g_fail ? "FAIL" : "ok");
    return g_fail ? 1 : 0;
}
