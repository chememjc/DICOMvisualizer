// ct_bone.cpp - CT local half-maximum bone field and label-free CT analysis (see ct_bone.h).
#include "ct_bone.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <mutex>

#include "compute_policy.h"
#include "cpu_affinity.h"
#include "ct_bone_gpu.h"
#include "gpu_kernels.h"
#include "vol_morph.h"

namespace dicom {

namespace {

ThreadPool& tp_of(ThreadPool* p) { return p ? *p : global_pool(); }

inline bool finite_f(float v) { return v == v && v - v == 0.0f; }

void spacing_of(const VolumeF& v, double sp[3]) {
    Vec3 s = v.spacing();
    sp[0] = s.x > 0 ? s.x : 1.0;
    sp[1] = s.y > 0 ? s.y : 1.0;
    sp[2] = s.z > 0 ? s.z : 1.0;
}

struct Plan {
    int rPeak[3], rBg[3];
    std::vector<double> wPeak[3], wBg[3], wT[3];
    int halo = 0;
    float tFloor, tCeil, bgLo, bgHi;
};

Plan make_plan(const double sp[3], const CtBoneParams& p, double tFloor) {
    Plan P;
    for (int a = 0; a < 3; a++) {
        P.rPeak[a] = ct_halfwidth_vox(p.rPeakMm, sp[a]);
        P.rBg[a] = ct_halfwidth_vox(p.rBgMm, sp[a]);
        P.wPeak[a] = vm::gauss_kernel(p.sigmaPeakMm > 0 ? p.sigmaPeakMm / sp[a] : 0.0);
        P.wBg[a] = vm::gauss_kernel(p.bgSigmaMm > 0 ? p.bgSigmaMm / sp[a] : 0.0);
        P.wT[a] = vm::gauss_kernel(p.sigmaTMm > 0 ? p.sigmaTMm / sp[a] : 0.0);
    }
    int gp = (int)P.wPeak[2].size() / 2, gb = (int)P.wBg[2].size() / 2, gt = (int)P.wT[2].size() / 2;
    // Exact support of one output slice along z: every value it depends on lies within
    // halo slices, so a slab with this halo gives the same result as the whole volume.
    P.halo = gt + std::max(P.rPeak[2] + gp, P.rBg[2] + gb);
    P.tFloor = (float)tFloor;
    P.tCeil = (float)p.tCeilHu;
    P.bgLo = (float)p.bgLoHu;
    P.bgHi = (float)p.bgHiHu;
    return P;
}

// Separable Gaussian of src into out (tmp = scratch). src may alias neither.
void gauss3(const float* src, std::vector<float>& out, std::vector<float>& tmp, const vm::Dims& d,
            const std::vector<double> w[3], ThreadPool* pool) {
    const float* s = src;
    for (int a = 0; a < 3; a++) {
        if (w[a].size() < 2) continue;
        float* dst = (s == out.data()) ? tmp.data() : out.data();
        vm::gauss_axis(s, dst, d, a, w[a], vm::Boundary::Nearest, pool);
        s = dst;
    }
    if (s == src)
        std::memcpy(out.data(), src, d.n() * sizeof(float));
    else if (s == tmp.data())
        out.swap(tmp);
}

void minmax3(std::vector<float>& a, std::vector<float>& tmp, const vm::Dims& d, const int r[3], bool isMax,
             ThreadPool* pool) {
    for (int ax = 0; ax < 3; ax++) {
        if (r[ax] <= 0 || d.dim(ax) < 2) continue;
        vm::minmax_axis(a.data(), tmp.data(), d, ax, r[ax], isMax, pool);
        a.swap(tmp);
    }
}

inline float clipf(float v, float lo, float hi) {
    if (!(v == v)) return v;
    return v < lo ? lo : (v > hi ? hi : v);
}

// CPU reference for one slab buffer: writes slices [z0, z1) of the field (or T) to out.
void cpu_slab(const float* in, const vm::Dims& d, const Plan& P, int z0, int z1, float* out, bool fieldOut,
              ThreadPool* pool) {
    const size_t n = d.n();
    std::vector<float> A(n), B(n), C(n);
    gauss3(in, A, C, d, P.wPeak, pool);
    minmax3(A, C, d, P.rPeak, true, pool);
    gauss3(in, B, C, d, P.wBg, pool);
    minmax3(B, C, d, P.rBg, false, pool);
    ThreadPool& tp = tp_of(pool);
    tp.parallel_for_range(0, (int64_t)n, [&](int64_t b, int64_t e) {
        for (int64_t q = b; q < e; q++) {
            float bg = clipf(B[q], P.bgLo, P.bgHi);
            A[q] = clipf(0.5f * (A[q] + bg), P.tFloor, P.tCeil);
        }
    }, 1 << 18);
    gauss3(A.data(), B, C, d, P.wT, pool);
    const size_t nxy = (size_t)d.nx * d.ny;
    tp.parallel_for_range((int64_t)z0 * nxy, (int64_t)z1 * nxy, [&](int64_t b, int64_t e) {
        for (int64_t q = b; q < e; q++) {
            float t = B[q];
            out[q - (int64_t)z0 * nxy] = fieldOut ? in[q] - t : t;
        }
    }, 1 << 18);
}

bool choose_gpu(const CtBoneParams& p, size_t voxels) {
    ComputePolicy& cp = ComputePolicy::instance();
    if (p.compute == CtCompute::Cpu || cp.mode() == GpuMode::ForceCpu) return false;
    if (!cp.gpuAvailable()) return false;
    if (p.compute == CtCompute::Gpu || cp.mode() == GpuMode::ForceGpu) return true;
    // automatic: the compute policy (Kernel::CtBone, measured by dicomproc bench) and the size floor
    return voxels >= p.minGpuVoxels && cp.useGpu(Kernel::CtBone, voxels);
}

bool run_halfmax(const VolumeF& hu, VolumeF& out, const CtBoneParams& p, bool fieldOut, CtBoneReport* rep,
                 ThreadPool* pool, std::string* err) {
    auto t0 = std::chrono::steady_clock::now();
    if (hu.empty() || hu.nx <= 0 || hu.ny <= 0 || hu.nz <= 0) {
        if (err) *err = "ct bone field: empty volume";
        return false;
    }
    CtBoneReport local;
    CtBoneReport& R = rep ? *rep : local;
    R = CtBoneReport();
    double sp[3];
    spacing_of(hu, sp);
    out.resize(hu.nx, hu.ny, hu.nz, 0.f);
    out.ijk2lps = hu.ijk2lps;
    const size_t nxy = (size_t)hu.nx * hu.ny;
    char buf[512];

    if (p.method == CtBoneMethod::Global) {
        const float lev = (float)p.globalLevelHu;
        tp_of(pool).parallel_for_range(0, (int64_t)hu.size(), [&](int64_t b, int64_t e) {
            for (int64_t q = b; q < e; q++) out.data[q] = fieldOut ? hu.data[q] - lev : lev;
        }, 1 << 20);
        R.tFloorHu = p.globalLevelHu;
        R.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::snprintf(buf, sizeof(buf), "ct bone: global level %.1f HU (%.3f s)\n", p.globalLevelHu, R.seconds);
        R.log += buf;
        return true;
    }

    double tFloor = p.tFloorHu;
    if (p.noiseAdaptiveFloor) {
        R.noise = ct_noise_raised_floor(hu, p.tFloorHu, p.noiseTargetHu, p.floorKSd, p.noiseBoxMm, pool);
        R.noise.boxMm = p.noiseBoxMm;
        // the central box can miss soft tissue on body CT (foot, pelvis, thick slices): retry once
        // with a box three times as large (still bounded: about 27 x the voxels of the first box)
        if (R.noise.samples < kNoiseMinSamples && p.noiseBoxMm > 0) {
            CtNoiseInfo n2 = ct_noise_raised_floor(hu, p.tFloorHu, p.noiseTargetHu, p.floorKSd, 3.0 * p.noiseBoxMm, pool);
            if (n2.samples > R.noise.samples) {
                R.noise = n2;
                R.noise.boxMm = 3.0 * p.noiseBoxMm;
            }
        }
        tFloor = R.noise.tFloorHu;
        std::snprintf(buf, sizeof(buf),
                      "ct bone: soft-tissue noise sd %.1f HU, mean %.1f HU (%zu samples, central box %.0f mm) -> "
                      "T_floor %.1f HU%s\n",
                      R.noise.noiseSdHu, R.noise.softMeanHu, R.noise.samples, R.noise.boxMm, tFloor,
                      R.noise.raised ? " (raised)" : "");
        R.log += buf;
    }
    R.tFloorHu = tFloor;
    Plan P = make_plan(sp, p, tFloor);
    R.haloSlices = P.halo;
    for (int a = 0; a < 3; a++) {
        R.rPeakVox[a] = P.rPeak[a];
        R.rBgVox[a] = P.rBg[a];
    }
    const int nz = hu.nz;
    bool useGpu = choose_gpu(p, hu.size());
    size_t slabVox = std::max<size_t>(p.maxSlabVoxels, nxy * (size_t)(2 * P.halo + 8));
    if (useGpu) {
        size_t freeB = ComputePolicy::instance().freeVramBytes();
        size_t avail = freeB > ((size_t)768 << 20) ? freeB - ((size_t)768 << 20) : 0;
        size_t gv = avail / gpu::ct_halfmax_bytes(1);
        if (gv < nxy * (size_t)(2 * P.halo + 8)) {
            useGpu = false;
        } else {
            slabVox = gv;
        }
    }
    int S;  // output slices per slab
    if ((size_t)nz * nxy <= slabVox)
        S = nz;
    else
        S = std::max(8, (int)(slabVox / nxy) - 2 * P.halo);

    gpu::CtHalfmaxSlab G;
    if (useGpu) {
        G.nx = hu.nx;
        G.ny = hu.ny;
        G.tFloor = P.tFloor;
        G.tCeil = P.tCeil;
        G.bgLo = P.bgLo;
        G.bgHi = P.bgHi;
        for (int a = 0; a < 3; a++) {
            G.rPeak[a] = P.rPeak[a];
            G.rBg[a] = P.rBg[a];
            G.wPeak[a] = P.wPeak[a];
            G.wBg[a] = P.wBg[a];
            G.wT[a] = P.wT[a];
        }
        G.fieldOut = fieldOut;
    }
    bool gpuUsed = false, gpuFailed = false;
    for (int a = 0; a < nz; a += S) {
        int b = std::min(nz, a + S);
        int lo = std::max(0, a - P.halo), hi = std::min(nz, b + P.halo);
        const float* in = hu.data.data() + (size_t)lo * nxy;
        float* dst = out.data.data() + (size_t)a * nxy;
        vm::Dims d(hu.nx, hu.ny, hi - lo);
        bool done = false;
        if (useGpu && !gpuFailed) {
            G.nzBuf = hi - lo;
            G.outZ0 = a - lo;
            G.outZ1 = b - lo;
            done = gpu::ct_halfmax_slab(in, G, dst);
            if (done)
                gpuUsed = true;
            else {
                gpuFailed = true;
                R.log += "ct bone: GPU path failed, continuing on the CPU\n";
            }
        }
        if (!done) cpu_slab(in, d, P, a - lo, b - lo, dst, fieldOut, pool);
        R.slabs++;
    }
    R.usedGpu = gpuUsed && !gpuFailed;
    R.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::snprintf(buf, sizeof(buf),
                  "ct bone: local half-max, spacing %.3f x %.3f x %.3f mm, r_peak %d/%d/%d vox, r_bg %d/%d/%d vox, "
                  "T in [%.0f, %.0f] HU, %d slab(s) of %d slices (halo %d), %s, %.3f s\n",
                  sp[0], sp[1], sp[2], P.rPeak[0], P.rPeak[1], P.rPeak[2], P.rBg[0], P.rBg[1], P.rBg[2], tFloor,
                  p.tCeilHu, R.slabs, S, P.halo, R.usedGpu ? "GPU" : "CPU", R.seconds);
    R.log += buf;
    return true;
}

// ---------------------------------------------------------------- soft tissue / noise
struct SubBox {
    int lo[3], hi[3];
};

SubBox central_box(const VolumeF& v, const double sp[3], double boxMm) {
    SubBox b;
    int n[3] = {v.nx, v.ny, v.nz};
    for (int a = 0; a < 3; a++) {
        if (!(boxMm > 0)) {
            b.lo[a] = 0;
            b.hi[a] = n[a];
            continue;
        }
        int c = n[a] / 2;
        int h = (int)std::nearbyint(0.5 * boxMm / sp[a]);
        b.lo[a] = std::max(0, c - h);
        b.hi[a] = std::min(n[a], c + h + 1);
    }
    return b;
}

// Box copy, 1 mm Gaussian (reflect) and the soft-tissue mask (positions in the box grid).
struct SoftTissue {
    vm::Dims d;
    std::vector<float> data, smooth;
    std::vector<size_t> maskIdx;  // box-grid indices of mask voxels
};

SoftTissue soft_tissue(const VolumeF& v, double boxMm, ThreadPool* pool) {
    SoftTissue S;
    double sp[3];
    spacing_of(v, sp);
    SubBox b = central_box(v, sp, boxMm);
    S.d = vm::Dims(b.hi[0] - b.lo[0], b.hi[1] - b.lo[1], b.hi[2] - b.lo[2]);
    S.data.resize(S.d.n());
    for (int k = 0; k < S.d.nz; k++)
        for (int j = 0; j < S.d.ny; j++)
            std::memcpy(&S.data[S.d.idx(0, j, k)], &v.data[v.index(b.lo[0], b.lo[1] + j, b.lo[2] + k)],
                        sizeof(float) * S.d.nx);
    S.smooth = S.data;
    double sig[3] = {1.0 / sp[0], 1.0 / sp[1], 1.0 / sp[2]};
    vm::gauss_separable(S.smooth, S.d, sig, vm::Boundary::Reflect, pool);
    int f = std::max(1, (int)std::nearbyint(0.32 / ((sp[0] + sp[1] + sp[2]) / 3.0)));
    vm::Dims s((S.d.nx + f - 1) / f, (S.d.ny + f - 1) / f, (S.d.nz + f - 1) / f);
    std::vector<float> sub(s.n()), lo(s.n()), hi(s.n());
    for (int k = 0; k < s.nz; k++)
        for (int j = 0; j < s.ny; j++)
            for (int i = 0; i < s.nx; i++) sub[s.idx(i, j, k)] = S.smooth[S.d.idx(i * f, j * f, k * f)];
    // min/max over 5 samples per axis (reflect == clipped window for min/max)
    std::vector<float> tmp(s.n());
    lo = sub;
    hi = sub;
    for (int a = 0; a < 3; a++) {
        if (s.dim(a) < 2) continue;
        vm::minmax_axis(lo.data(), tmp.data(), s, a, 2, false, pool);
        lo.swap(tmp);
        vm::minmax_axis(hi.data(), tmp.data(), s, a, 2, true, pool);
        hi.swap(tmp);
    }
    std::vector<uint8_t> m(s.n()), e(s.n());
    for (size_t q = 0; q < s.n(); q++) {
        float x = sub[q];
        m[q] = (x > 5.0f && x < 90.0f && (hi[q] - lo[q]) < 40.0f) ? 1 : 0;
    }
    // binary_erosion(iterations=2), 6-neighbour cross, border value 0
    for (int it = 0; it < 2; it++) {
        for (int k = 0; k < s.nz; k++)
            for (int j = 0; j < s.ny; j++)
                for (int i = 0; i < s.nx; i++) {
                    size_t q = s.idx(i, j, k);
                    uint8_t r = m[q];
                    if (r) {
                        r = (i > 0 && m[q - 1]) && (i + 1 < s.nx && m[q + 1]) && (j > 0 && m[q - s.nx]) &&
                            (j + 1 < s.ny && m[q + s.nx]) && (k > 0 && m[q - (size_t)s.nx * s.ny]) &&
                            (k + 1 < s.nz && m[q + (size_t)s.nx * s.ny]);
                    }
                    e[q] = r;
                }
        m.swap(e);
    }
    for (int k = 0; k < s.nz; k++)
        for (int j = 0; j < s.ny; j++)
            for (int i = 0; i < s.nx; i++)
                if (m[s.idx(i, j, k)]) S.maskIdx.push_back(S.d.idx(i * f, j * f, k * f));
    return S;
}

}  // namespace

int ct_halfwidth_vox(double rMm, double spacingMm) {
    if (!(spacingMm > 0) || !(rMm > 0)) return 0;
    return std::max(0, (int)std::nearbyint(rMm / spacingMm));
}

bool ct_bone_field(const VolumeF& hu, VolumeF& field, const CtBoneParams& p, CtBoneReport* rep, ThreadPool* pool,
                   std::string* err) {
    return run_halfmax(hu, field, p, true, rep, pool, err);
}

bool ct_threshold_field(const VolumeF& hu, VolumeF& T, const CtBoneParams& p, CtBoneReport* rep, ThreadPool* pool,
                        std::string* err) {
    return run_halfmax(hu, T, p, false, rep, pool, err);
}

CtNoiseInfo ct_noise_raised_floor(const VolumeF& hu, double floor0, double targetHu, double kSd, double boxMm,
                                  ThreadPool* pool) {
    CtNoiseInfo I;
    I.tFloorHu = floor0;
    if (hu.empty()) return I;
    SoftTissue S = soft_tissue(hu, boxMm, pool);
    double sr = 0, srr = 0, sd = 0;
    size_t n = 0;
    for (size_t q : S.maskIdx) {
        float x = S.data[q], g = S.smooth[q];
        if (!finite_f(x) || !finite_f(g)) continue;
        double r = (double)(x - g);  // float32 residual as numpy
        sr += r;
        srr += r * r;
        sd += x;
        n++;
    }
    I.samples = n;
    if (n == 0) return I;
    double mr = sr / (double)n;
    // two-pass population sd for accuracy
    double acc = 0;
    for (size_t q : S.maskIdx) {
        float x = S.data[q], g = S.smooth[q];
        if (!finite_f(x) || !finite_f(g)) continue;
        double r = (double)(x - g) - mr;
        acc += r * r;
    }
    (void)srr;
    I.noiseSdHu = std::sqrt(acc / (double)n);
    I.softMeanHu = sd / (double)n;
    double fl = floor0;
    if (std::isfinite(I.noiseSdHu) && I.noiseSdHu > targetHu && std::isfinite(I.softMeanHu))
        fl = std::max(fl, I.softMeanHu + kSd * I.noiseSdHu);
    I.raised = fl > floor0;
    I.tFloorHu = fl;
    return I;
}

double ct_noise_sd_mad(const VolumeF& hu, size_t* samples, double* softMeanHu, double boxMm, ThreadPool* pool) {
    if (samples) *samples = 0;
    if (softMeanHu) *softMeanHu = NAN;
    if (hu.empty()) return NAN;
    SoftTissue S = soft_tissue(hu, boxMm, pool);
    std::vector<float> r;
    r.reserve(S.maskIdx.size());
    double sm = 0;
    for (size_t q : S.maskIdx) {
        float x = S.data[q], g = S.smooth[q];
        if (!finite_f(x) || !finite_f(g)) continue;
        r.push_back(x - g);
        sm += x;
    }
    if (samples) *samples = r.size();
    if (r.size() < 10) return NAN;
    if (softMeanHu) *softMeanHu = sm / (double)r.size();
    size_t h = r.size() / 2;
    std::nth_element(r.begin(), r.begin() + (long)h, r.end());
    float med = r[h];
    for (auto& x : r) x = std::fabs(x - med);
    std::nth_element(r.begin(), r.begin() + (long)h, r.end());
    return 1.4826 * (double)r[h];
}

std::vector<double> ct_hu_percentiles(const VolumeF& hu, const std::vector<double>& q, const LabelVolume* mask,
                                      size_t maxSamples) {
    std::vector<double> out(q.size(), NAN);
    size_t N = hu.size();
    if (!N) return out;
    size_t stride = std::max<size_t>(1, N / std::max<size_t>(1, maxSamples));
    std::vector<float> v;
    v.reserve(N / stride + 1);
    bool useMask = mask && mask->size() == N;
    for (size_t p = 0; p < N; p += stride) {
        float x = hu.data[p];
        if (!finite_f(x)) continue;
        if (useMask && !mask->data[p]) continue;
        v.push_back(x);
    }
    if (v.empty()) return out;
    std::sort(v.begin(), v.end());
    for (size_t i = 0; i < q.size(); i++) {
        double pos = std::min(100.0, std::max(0.0, q[i])) / 100.0 * (double)(v.size() - 1);
        size_t a = (size_t)std::floor(pos);
        size_t b = std::min(v.size() - 1, a + 1);
        double t = pos - (double)a;
        out[i] = (1 - t) * v[a] + t * v[b];
    }
    return out;
}

CtAnalysis ct_analysis(const VolumeF& hu, const VolumeF* boneField, ThreadPool* pool) {
    CtAnalysis A;
    if (hu.empty()) return A;
    Vec3 s = hu.spacing();
    A.voxelMm3 = s.x * s.y * s.z;
    A.pctQ = {1, 5, 25, 50, 75, 95, 99};
    A.pctHu = ct_hu_percentiles(hu, A.pctQ);
    A.noiseSdMad = ct_noise_sd_mad(hu, &A.noiseSamples, &A.softMeanHu, 60.0, pool);
    const size_t N = hu.size();
    bool haveField = boneField && boneField->size() == N;
    std::mutex mtx;
    size_t fin = 0, bone = 0, cort = 0, canc = 0, low = 0;
    tp_of(pool).parallel_for_range(0, (int64_t)N, [&](int64_t b, int64_t e) {
        size_t f = 0, bn = 0, c = 0, ca = 0, lw = 0;
        for (int64_t p = b; p < e; p++) {
            float x = hu.data[p];
            if (!finite_f(x)) continue;
            f++;
            if (!haveField) continue;
            float fv = boneField->data[p];
            if (!(fv > 0)) continue;
            bn++;
            if (x > 700.f)
                c++;
            else if (x >= 150.f)
                ca++;
            else
                lw++;
        }
        std::lock_guard<std::mutex> lk(mtx);
        fin += f;
        bone += bn;
        cort += c;
        canc += ca;
        low += lw;
    }, 1 << 20);
    A.finiteVoxels = fin;
    A.boneVoxels = bone;
    A.boneMm3 = (double)bone * A.voxelMm3;
    if (bone) {
        A.fracCorticalLike = (double)cort / (double)bone;
        A.fracCancellousLike = (double)canc / (double)bone;
        A.fracBoneBelow150 = (double)low / (double)bone;
    }
    return A;
}

}  // namespace dicom
