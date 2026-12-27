// channels.cpp - channel assembly (auto detection + world-space resampling) and
// preprocessing (denoise, N4-style bias field correction).
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>

#include "compute_policy.h"
#include "gpu_kernels.h"
#include "modality.h"
#include "proc_util.h"
#include "segment.h"
#include "series.h"

namespace dicom {

using namespace pu;

// ------------------------------------------------------------------ resampling
static void fill_params(const VolumeF& src, const Mat4& dst, int nx, int ny, int nz, gpu::ResampleParams& p) {
    Mat4 A = src.ijk2lps.inverse() * dst;
    p.snx = src.nx; p.sny = src.ny; p.snz = src.nz;
    p.dnx = nx; p.dny = ny; p.dnz = nz;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) p.A[r * 4 + c] = A.m[r][c];
}

static void resample_cpu(const VolumeF& src, const gpu::ResampleParams& p, VolumeF& out, ThreadPool& tp) {
    const double* A = p.A;
    tp.parallel_for(0, p.dnz, [&](int64_t k) {
        for (int j = 0; j < p.dny; j++) {
            float* row = &out.data[((size_t)k * p.dny + j) * p.dnx];
            for (int i = 0; i < p.dnx; i++) {
                double x = A[0] * i + A[1] * j + A[2] * k + A[3];
                double y = A[4] * i + A[5] * j + A[6] * k + A[7];
                double z = A[8] * i + A[9] * j + A[10] * k + A[11];
                if (x < -0.5 || y < -0.5 || z < -0.5 || x > p.snx - 0.5 || y > p.sny - 0.5 || z > p.snz - 0.5) {
                    row[i] = NAN;
                    continue;
                }
                x = std::min(std::max(x, 0.0), (double)(p.snx - 1));
                y = std::min(std::max(y, 0.0), (double)(p.sny - 1));
                z = std::min(std::max(z, 0.0), (double)(p.snz - 1));
                int x0 = (int)x, y0 = (int)y, z0 = (int)z;
                int x1 = std::min(x0 + 1, p.snx - 1), y1 = std::min(y0 + 1, p.sny - 1), z1 = std::min(z0 + 1, p.snz - 1);
                float tx = (float)(x - x0), ty = (float)(y - y0), tz = (float)(z - z0);
                auto S = [&](int a, int b, int c) { return src.data[((size_t)c * p.sny + b) * p.snx + a]; };
                float c00 = S(x0, y0, z0) * (1 - tx) + S(x1, y0, z0) * tx;
                float c10 = S(x0, y1, z0) * (1 - tx) + S(x1, y1, z0) * tx;
                float c01 = S(x0, y0, z1) * (1 - tx) + S(x1, y0, z1) * tx;
                float c11 = S(x0, y1, z1) * (1 - tx) + S(x1, y1, z1) * tx;
                float c0 = c00 * (1 - ty) + c10 * ty;
                float c1 = c01 * (1 - ty) + c11 * ty;
                row[i] = c0 * (1 - tz) + c1 * tz;
            }
        }
    });
}

bool resample_volume(const VolumeF& src, const Mat4& dstIjk2Lps, int nx, int ny, int nz, VolumeF& out,
                     bool useGpu, ThreadPool* pool) {
    if (src.empty() || nx <= 0 || ny <= 0 || nz <= 0) return false;
    gpu::ResampleParams p;
    fill_params(src, dstIjk2Lps, nx, ny, nz, p);
    out.resize(nx, ny, nz, 0.f);
    out.ijk2lps = dstIjk2Lps;
    size_t n = out.size();
    if (useGpu && use_gpu_for(Kernel::Resample, n, n * 4 + src.size() * 4) &&
        gpu::resample(src.data.data(), p, out.data.data()))
        return true;
    resample_cpu(src, p, out, pool ? *pool : global_pool());
    return false;
}

// ------------------------------------------------------------------ MultiChannel helpers
static std::string upper_s(std::string s) {
    for (auto& c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}

int MultiChannel::index(const std::string& channelName) const {
    std::string u = upper_s(channelName);
    if (u.empty()) return -1;
    for (int c = 0; c < kNumChannels; c++)
        if (!name[c].empty() && upper_s(name[c]) == u) return c;
    return -1;
}

std::string MultiChannel::label(int c) const {
    if (c < 0 || c >= kNumChannels) return "?";
    return name[c].empty() ? "ch" + std::to_string(c) : name[c];
}

int MultiChannel::count() const {
    int n = 0;
    for (int c = 0; c < kNumChannels; c++) n += has[c] ? 1 : 0;
    return n;
}

void class_slot_map(const TissueConfig& cfg, const MultiChannel& mc, int map[kNumChannels]) {
    bool named = false;
    for (int c = 0; c < kNumChannels; c++) named = named || !mc.name[c].empty();
    for (int k = 0; k < kNumChannels; k++) {
        if (!named) map[k] = k;
        else map[k] = k < cfg.numChannels() ? mc.index(cfg.channels[(size_t)k].name) : -1;
    }
}

TissueClass class_in_mc_slots(const TissueClass& c, const TissueConfig& cfg, const MultiChannel& mc) {
    int map[kNumChannels];
    class_slot_map(cfg, mc, map);
    TissueClass r = c;
    for (int m = 0; m < kNumChannels; m++) {
        r.hasRange[m] = false;
        r.lo[m] = 0;
        r.hi[m] = kOpenRange;
    }
    for (int k = 0; k < kNumChannels; k++) {
        int m = map[k];
        if (m < 0 || !c.hasRange[k]) continue;
        r.hasRange[m] = true;
        r.lo[m] = c.lo[k];
        r.hi[m] = c.hi[k];
    }
    return r;
}

void apply_channel_names(const TissueConfig& cfg, MultiChannel& mc) {
    for (int c = 0; c < kNumChannels; c++) {
        bool in = c < cfg.numChannels();
        mc.name[c] = in ? cfg.channels[(size_t)c].name : std::string();
        mc.units[c] = in ? cfg.channels[(size_t)c].units : std::string();
    }
    mc.modality = cfg.modality;
}

// ------------------------------------------------------------------ stack selection
static std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
static bool is_3d(const Stack& s) {
    std::string d = lower(s.seriesDescription + " " + s.protocolName + " " + s.sequenceName);
    return d.find("3d") != std::string::npos || d.find("cube") != std::string::npos ||
           d.find("space") != std::string::npos || d.find("vista") != std::string::npos ||
           d.find("bravo") != std::string::npos || d.find("mprage") != std::string::npos;
}
static double iso_ratio(const Stack& s) {
    double a = std::min(s.pixelSpacingCol, std::min(s.pixelSpacingRow, s.sliceSpacing));
    double b = std::max(s.pixelSpacingCol, std::max(s.pixelSpacingRow, s.sliceSpacing));
    return a > 0 ? b / a : 99;
}
static double voxels_of(const Stack& s) { return (double)s.rows * s.cols * s.nslices; }
static bool usable(const Stack& s) { return s.nslices >= 8 && s.rows >= 64 && s.cols >= 64; }

// Reference-quality key, larger is better, lexicographic via a single double.
static double ref_key(const Stack& s) {
    double k = 0;
    k += (iso_ratio(s) <= 1.6 ? 4e9 : 0) + (is_3d(s) ? 2e9 : 0);
    k += (s.orientation == "SAG" ? 1e9 : 0);
    k += std::min(voxels_of(s), 9e8);
    return k;
}

static double overlap_fraction(const Stack& ref, const Stack& o) {
    Mat4 inv = o.ijk2lps.inverse();
    int hit = 0, tot = 0;
    for (int a = 0; a < 5; a++)
        for (int b = 0; b < 5; b++)
            for (int c = 0; c < 5; c++) {
                Vec3 p(ref.cols * (a + 0.5) / 5.0, ref.rows * (b + 0.5) / 5.0, ref.nslices * (c + 0.5) / 5.0);
                Vec3 q = inv.apply(ref.ijk2lps.apply(p));
                tot++;
                if (q.x >= -0.5 && q.y >= -0.5 && q.z >= -0.5 && q.x <= o.cols - 0.5 && q.y <= o.rows - 0.5 &&
                    q.z <= o.nslices - 0.5)
                    hit++;
            }
    return tot ? (double)hit / tot : 0;
}

static std::string describe(const Stack& s) {
    char b[256];
    if (is_ct_stack(s)) {
        std::snprintf(b, sizeof b, "stack %d \"%s\" ser %d %s %dx%dx%d %.2fx%.2fx%.2f mm CT", s.id,
                      (s.seriesDescription.empty() ? s.protocolName : s.seriesDescription).c_str(), s.seriesNumber,
                      s.orientation.c_str(), s.cols, s.rows, s.nslices, s.pixelSpacingCol, s.pixelSpacingRow,
                      s.sliceSpacing);
        return b;
    }
    std::snprintf(b, sizeof b, "stack %d \"%s\" ser %d %s %dx%dx%d %.2fx%.2fx%.2f mm TR %.0f TE %.1f TI %.0f", s.id,
                  (s.seriesDescription.empty() ? s.protocolName : s.seriesDescription).c_str(), s.seriesNumber,
                  s.orientation.c_str(), s.cols, s.rows, s.nslices, s.pixelSpacingCol, s.pixelSpacingRow,
                  s.sliceSpacing, s.tr, s.te, s.ti);
    return b;
}

bool assemble_channels(const std::vector<Stack>& stacks, const TissueConfig& cfg, MultiChannel& mc,
                       const int stackIds[kNumChannels], const PreprocessOptions& opt, std::string* log,
                       std::string* err, ThreadPool* pool) {
    Timer tm;
    const int nch = std::min(cfg.numChannels(), kNumChannels);
    if (nch <= 0) {
        if (err) *err = "tissue config has no channels";
        return false;
    }
    auto cname = [&](int c) { return cfg.channelName(c); };
    int chosen[kNumChannels] = {-1, -1, -1, -1};  // index into stacks
    std::vector<RoleInfo> roles(stacks.size());
    for (size_t i = 0; i < stacks.size(); i++) roles[i] = stack_role(stacks[i]);
    bool ctSlot[kNumChannels] = {false, false, false, false};
    for (int c = 0; c < nch; c++)
        for (auto& r : cfg.channels[(size_t)c].accept)
            if (r == "CT") ctSlot[c] = true;
    auto byId = [&](int id) -> int {
        for (size_t i = 0; i < stacks.size(); i++)
            if (stacks[i].id == id) return (int)i;
        return -1;
    };
    for (int c = 0; c < nch; c++)
        if (stackIds && stackIds[c] >= 0) {
            chosen[c] = byId(stackIds[c]);
            if (chosen[c] < 0) {
                if (err) *err = "no stack with id " + std::to_string(stackIds[c]) + " for channel " + cname(c);
                return false;
            }
        }
    auto used = [&](size_t i) {
        for (int o = 0; o < kNumChannels; o++)
            if (chosen[o] == (int)i) return true;
        return false;
    };
    // Priority of stack i for slot c: index of its role in the accept list (-1 = not a candidate).
    auto rolePrio = [&](int c, size_t i) -> int {
        if (roles[i].excluded) return -1;
        const auto& acc = cfg.channels[(size_t)c].accept;
        std::string rn = role_name(roles[i].role);
        for (size_t q = 0; q < acc.size(); q++)
            if (acc[q] == rn) return (int)q;
        return -1;
    };
    // Auto choice per slot: accepted role (earlier = better), then the reference-quality key
    // (no reference yet) or same orientation / overlap / isotropy / size (with a reference).
    auto pickAuto = [&](int c, const Stack* ref) {
        if (ctSlot[c]) {
            std::vector<Stack> pool2;
            std::vector<int> idx;
            for (size_t i = 0; i < stacks.size(); i++)
                if (!used(i) && rolePrio(c, i) >= 0) { pool2.push_back(stacks[i]); idx.push_back((int)i); }
            int b = choose_ct_stack(pool2, nullptr);
            chosen[c] = b >= 0 ? idx[(size_t)b] : -1;
            return;
        }
        int best = -1, bestPrio = 1 << 20;
        double bestKey = -1;
        for (size_t i = 0; i < stacks.size(); i++) {
            const Stack& s = stacks[i];
            if (!usable(s) || used(i)) continue;
            int pr = rolePrio(c, i);
            if (pr < 0) continue;
            double key = ref_key(s);
            if (ref) {
                double same = std::fabs(s.normal.dot(ref->normal)) > 0.9 ? 1 : 0;
                key = same * 1e12 + overlap_fraction(*ref, s) * 1e11 + (iso_ratio(s) <= 1.6 ? 1e10 : 0) +
                      std::min(voxels_of(s), 9e8);
            }
            if (pr < bestPrio || (pr == bestPrio && key > bestKey)) { bestPrio = pr; bestKey = key; best = (int)i; }
        }
        chosen[c] = best;
    };
    const int ref0 = (opt.refChannel >= 0 && opt.refChannel < nch) ? opt.refChannel : 0;
    if (chosen[ref0] < 0) pickAuto(ref0, nullptr);
    int refCh = chosen[ref0] >= 0 ? ref0 : -1;
    if (refCh < 0) {
        double best = -1;
        for (int c = 0; c < nch; c++)
            if (chosen[c] >= 0 && ref_key(stacks[chosen[c]]) > best) { best = ref_key(stacks[chosen[c]]); refCh = c; }
    }
    if (refCh < 0) {
        // the first channel is absent: try the others in config order
        for (int c = 0; c < nch && refCh < 0; c++) {
            if (c == ref0) continue;
            pickAuto(c, nullptr);
            if (chosen[c] >= 0) refCh = c;
        }
    }
    bool fallback = false;
    if (refCh < 0) {
        bool anyCt = false;
        for (int c = 0; c < nch; c++) anyCt = anyCt || ctSlot[c];
        if (anyCt) {
            if (err) *err = "no usable CT image stack (localizers, secondary captures, dose reports and stacks with "
                            "fewer than 8 slices are skipped)";
            return false;
        }
        // Nothing recognisable (e.g. converted data without timing tags or known keywords):
        // use the largest MR stack as a single reference channel in the first slot.
        int best = -1;
        for (int pass = 0; pass < 2 && best < 0; pass++)
            for (size_t i = 0; i < stacks.size(); i++) {
                const Stack& s = stacks[i];
                if (!usable(s) || is_ct_stack(s)) continue;
                if (pass == 0 && roles[i].excluded) continue;
                if (best < 0 || voxels_of(s) > voxels_of(stacks[(size_t)best])) best = (int)i;
            }
        if (best < 0) {
            if (err) *err = "no usable stack (>= 8 slices) found in this study";
            return false;
        }
        chosen[ref0] = best;
        refCh = ref0;
        fallback = true;
        logf(log, "WARNING: no stack matching the channels of preset %s recognised (no usable timing tags or series\n"
                  "         description keywords); using the largest stack as a single reference channel in the %s slot.\n"
                  "         Contrast is unknown: normalization QC is not applicable and the tissue ranges are not meaningful.\n",
             cfg.presetName.empty() ? "(custom)" : cfg.presetName.c_str(), cname(ref0).c_str());
    }
    const Stack& refStack = stacks[chosen[refCh]];
    for (int c = 0; c < nch; c++)
        if (chosen[c] < 0) pickAuto(c, &refStack);

    mc = MultiChannel();
    apply_channel_names(cfg, mc);
    mc.contrastUnknown = fallback;
    logf(log, "channel assembly (preset %s, %s): reference channel %s\n",
         cfg.presetName.empty() ? "(custom)" : cfg.presetName.c_str(), cfg.modality.c_str(), cname(refCh).c_str());
    VolumeF refVol;
    std::string e;
    LoadOptions lo;
    lo.maxVoxels = opt.maxVoxels;
    LoadReport lr;
    if (!load_stack(refStack, refVol, lo, &lr, &e, pool)) {
        if (err) *err = "loading reference stack: " + e;
        return false;
    }
    if (lr.blockInPlane > 1 || lr.blockSlice > 1)
        logf(log, "  reference stack %dx%dx%d exceeds the voxel cap (%zu M): block-averaged %dx%dx%d "
                  "(--max-voxels 0 = full resolution)\n",
             refStack.cols, refStack.rows, (int)refStack.slices.size(), opt.maxVoxels >> 20, lr.blockInPlane,
             lr.blockInPlane, lr.blockSlice);
    const Mat4 refM = refVol.ijk2lps;
    for (int c = 0; c < nch; c++) {
        if (chosen[c] < 0) {
            logf(log, "  %-4s: not found in this study\n", cname(c).c_str());
            continue;
        }
        const Stack& s = stacks[chosen[c]];
        mc.has[c] = true;
        mc.source[c] = describe(s);
        std::string why;
        if (fallback) why = "fallback: largest stack, contrast unknown";
        else if (stackIds && stackIds[c] >= 0) why = "forced by --stack " + cname(c) + "=" + std::to_string(s.id);
        else why = std::string("role ") + role_name(roles[(size_t)chosen[c]].role) + ": " + roles[(size_t)chosen[c]].reason;
        logf(log, "  %-4s <- %s: %s\n", cname(c).c_str(), describe(s).c_str(), why.c_str());
        if (c == refCh) {
            mc.ch[c] = refVol;
            logf(log, "  %-4s: %s (reference grid)\n", cname(c).c_str(), mc.source[c].c_str());
            continue;
        }
        VolumeF src;
        LoadReport lr2;
        if (!load_stack(s, src, lo, &lr2, &e, pool)) {
            if (err) *err = "loading stack for " + cname(c) + ": " + e;
            return false;
        }
        Timer t2;
        bool g = resample_volume(src, refM, refVol.nx, refVol.ny, refVol.nz, mc.ch[c], opt.useGpu, pool);
        size_t miss = 0;
        for (float v : mc.ch[c].data)
            if (!fin(v)) miss++;
        logf(log, "  %-4s: %s -> resampled on %s in %.2f s; coverage %.1f%% (%zu of %zu voxels have no data)\n",
             cname(c).c_str(), mc.source[c].c_str(), g ? "GPU" : "CPU", t2.sec(),
             100.0 * (1.0 - (double)miss / (double)mc.ch[c].size()), miss, mc.ch[c].size());
    }
    logf(log, "grid %dx%dx%d, voxel %.3fx%.3fx%.3f mm (%.2f s)\n", refVol.nx, refVol.ny, refVol.nz,
         refVol.spacing().x, refVol.spacing().y, refVol.spacing().z, tm.sec());
    return true;
}

// ------------------------------------------------------------------ noise / denoise
float estimate_noise_sigma(const VolumeF& v) {
    if (v.nx < 3 || v.ny < 3 || v.nz < 3) return 0;
    std::vector<float> r;
    size_t n = v.size();
    size_t stride = std::max<size_t>(1, n / 400000);
    if (stride % 2 == 0) stride++;
    for (size_t p = stride; p < n; p += stride) {
        int i = (int)(p % v.nx), j = (int)((p / v.nx) % v.ny), k = (int)(p / ((size_t)v.nx * v.ny));
        if (i < 1 || j < 1 || k < 1 || i >= v.nx - 1 || j >= v.ny - 1 || k >= v.nz - 1) continue;
        float c = v.data[p];
        float nb[6] = {v.data[p - 1], v.data[p + 1], v.data[p - v.nx], v.data[p + v.nx],
                       v.data[p - (size_t)v.nx * v.ny], v.data[p + (size_t)v.nx * v.ny]};
        bool ok = fin(c);
        float s = 0;
        for (float x : nb) { ok = ok && fin(x); s += x; }
        if (!ok) continue;
        r.push_back(std::fabs(c - s / 6.0f));
    }
    if (r.size() < 100) return 0;
    float mad = quantile(r, 0.5);  // median of |residual|
    // residual variance = sigma^2 * (1 + 1/6); median |N(0,s)| = 0.6745 s
    return (float)(mad / 0.6745 / std::sqrt(7.0 / 6.0));
}

static void diffuse_cpu(VolumeF& v, float K, int iters, float dt, ThreadPool& tp) {
    VolumeF tmp = v;
    VolumeF* a = &v;
    VolumeF* b = &tmp;
    const int nx = v.nx, ny = v.ny, nz = v.nz;
    const size_t sy = nx, sz = (size_t)nx * ny;
    const float invK2 = 1.0f / (K * K);
    for (int it = 0; it < iters; it++) {
        const float* in = a->data.data();
        float* out = b->data.data();
        tp.parallel_for(0, nz, [&](int64_t k) {
            for (int j = 0; j < ny; j++)
                for (int i = 0; i < nx; i++) {
                    size_t p = (size_t)k * sz + (size_t)j * sy + i;
                    float c = in[p];
                    if (!fin(c)) { out[p] = c; continue; }
                    float acc = 0;
                    auto nb = [&](bool ok, size_t q) {
                        if (!ok) return;
                        float x = in[q];
                        if (!fin(x)) return;
                        float d = x - c;
                        acc += d * std::exp(-d * d * invK2);
                    };
                    nb(i > 0, p - 1);
                    nb(i + 1 < nx, p + 1);
                    nb(j > 0, p - sy);
                    nb(j + 1 < ny, p + sy);
                    nb(k > 0, p - sz);
                    nb(k + 1 < nz, p + sz);
                    out[p] = c + dt * acc;
                }
        });
        std::swap(a, b);
    }
    if (a != &v) v.data.swap(tmp.data);
}

bool denoise_volume(VolumeF& v, float sigma, float strength, bool useGpu, ThreadPool* pool) {
    if (v.empty() || strength <= 0 || sigma <= 0) return false;
    if (useGpu && use_gpu_for(Kernel::Denoise, v.size(), v.size() * 8 + (64u << 20))) {
        gpu::NlmParams p;
        p.nx = v.nx; p.ny = v.ny; p.nz = v.nz;
        p.sigma = sigma;
        p.strength = strength;
        if (gpu::nlm_denoise(v.data.data(), p)) return true;
    }
    diffuse_cpu(v, std::max(1e-6f, 2.5f * sigma * strength), 5, 0.12f, pool ? *pool : global_pool());
    return false;
}

// ------------------------------------------------------------------ N4-style bias correction
namespace {
typedef std::complex<double> cd;
void fft(std::vector<cd>& a, bool inv) {
    size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; i++) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        double ang = 2 * M_PI / (double)len * (inv ? 1 : -1);
        cd wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            cd w(1);
            for (size_t j = 0; j < len / 2; j++) {
                cd u = a[i + j], t = a[i + j + len / 2] * w;
                a[i + j] = u + t;
                a[i + j + len / 2] = u - t;
                w *= wl;
            }
        }
    }
    if (inv)
        for (auto& x : a) x /= (double)n;
}

// One N4 sharpening step: returns for each masked value r the sharpened value E[u|r].
// Implements the histogram deconvolution of Tustison et al. (fwhm 0.15, Wiener noise 0.01).
struct Sharpener {
    int bins = 200;
    double fwhm = 0.15, noise = 0.01;
    void run(const std::vector<float>& r, double lo, double hi, std::vector<double>& E, double& slope) const {
        slope = (hi - lo) / (bins - 1);
        if (slope <= 0) slope = 1e-6;
        size_t pad = 1;
        while (pad < (size_t)bins * 2) pad <<= 1;
        std::vector<cd> H(pad, 0.0), G(pad, 0.0);
        for (float x : r) {
            double pos = (x - lo) / slope;
            int b = (int)std::floor(pos);
            double t = pos - b;
            if (b < 0) { b = 0; t = 0; }
            if (b >= bins - 1) { b = bins - 2; t = 1; }
            H[b] += cd(1 - t);
            H[b + 1] += cd(t);
        }
        double sd = fwhm / 2.3548 / slope;
        // kernel centred at 0 with wrap-around
        double s = 0;
        for (int i = -(int)(4 * sd) - 1; i <= (int)(4 * sd) + 1; i++) {
            double g = std::exp(-0.5 * i * i / (sd * sd));
            G[(size_t)((i + (long)pad) % (long)pad)] += cd(g);
            s += g;
        }
        for (auto& x : G) x /= s;
        std::vector<cd> Hf = H, Gf = G;
        fft(Hf, false);
        fft(Gf, false);
        std::vector<cd> U(pad);
        for (size_t i = 0; i < pad; i++)
            U[i] = std::conj(Gf[i]) / (std::norm(Gf[i]) + noise * noise) * Hf[i];
        fft(U, true);
        std::vector<cd> Ub(pad, 0.0), Nb(pad);
        for (size_t i = 0; i < pad; i++) Ub[i] = cd(std::max(0.0, U[i].real()));
        for (int b = 0; b < bins; b++) Nb[b] = Ub[b] * (lo + b * slope);
        std::vector<cd> Nf = Nb, Uf = Ub;
        fft(Nf, false);
        fft(Uf, false);
        for (size_t i = 0; i < pad; i++) { Nf[i] *= Gf[i]; Uf[i] *= Gf[i]; }
        fft(Nf, true);
        fft(Uf, true);
        E.assign(bins, 0.0);
        for (int b = 0; b < bins; b++) {
            double d = Uf[b].real();
            E[b] = d > 1e-9 ? Nf[b].real() / d : lo + b * slope;
        }
    }
};
}  // namespace

bool bias_correct_volume(VolumeF& v, std::string* log, float* fieldRatio, ThreadPool* pool) {
    if (v.empty()) return false;
    ThreadPool& tp = pool ? *pool : global_pool();
    int f[3];
    factors_for(v, 4.0, f);
    LowRes lr = downsample_mean(v, f[0], f[1], f[2], &tp);
    size_t N = lr.v.size();
    // foreground mask: above half the Otsu threshold of the (covered) low-res intensities
    std::vector<float> vals;
    for (size_t i = 0; i < N; i++)
        if (fin(lr.v[i]) && lr.cover[i] >= 0.5f) vals.push_back(lr.v[i]);
    if (vals.size() < 500) {
        logf(log, "    bias: too few voxels, skipped\n");
        return false;
    }
    std::vector<float> tmp = vals;
    float hiV = quantile(tmp, 0.995);
    std::vector<double> hist(256, 0.0);
    for (float x : vals) {
        int b = (int)(std::min(1.0f, std::max(0.0f, x / hiV)) * 255.0f);
        hist[b] += 1;
    }
    double thr = 0.5 * otsu_threshold(hist, 0, hiV);
    std::vector<uint8_t> mask(N, 0);
    std::vector<float> u(N, 0.f), w(N, 0.f);
    size_t nm = 0;
    for (size_t i = 0; i < N; i++)
        if (fin(lr.v[i]) && lr.cover[i] >= 0.5f && lr.v[i] > thr && lr.v[i] > 0) {
            mask[i] = 1;
            u[i] = std::log(lr.v[i]);
            w[i] = 1.f;
            nm++;
        }
    if (nm < 300) {
        logf(log, "    bias: mask too small (%zu), skipped\n", nm);
        return false;
    }
    Vec3 sp(lr.ijk2lps.col(0).norm(), lr.ijk2lps.col(1).norm(), lr.ijk2lps.col(2).norm());
    const double sigmaMm[3] = {45.0, 28.0, 18.0};
    const int levelIters[3] = {20, 15, 10};
    std::vector<float> field(N, 0.f), r(N), fit;
    Sharpener sh;
    std::vector<float> rv;
    for (int lev = 0; lev < 3; lev++) {
        int it;
        double lastChange = 0;
        for (it = 0; it < levelIters[lev]; it++) {
            rv.clear();
            double lo = 1e30, hi = -1e30;
            for (size_t i = 0; i < N; i++)
                if (mask[i]) {
                    r[i] = u[i] - field[i];
                    rv.push_back(r[i]);
                    lo = std::min<double>(lo, r[i]);
                    hi = std::max<double>(hi, r[i]);
                }
            std::vector<double> E;
            double slope;
            sh.run(rv, lo, hi, E, slope);
            std::vector<float> res(N, 0.f);
            for (size_t i = 0; i < N; i++)
                if (mask[i]) {
                    double pos = (r[i] - lo) / slope;
                    int b = std::min(sh.bins - 2, std::max(0, (int)pos));
                    double t = std::min(1.0, std::max(0.0, pos - b));
                    double e = E[b] * (1 - t) + E[b + 1] * t;
                    res[i] = (float)(r[i] - e);
                }
            normalized_gaussian(res, w, lr.nx, lr.ny, lr.nz, sigmaMm[lev] / sp.x, sigmaMm[lev] / sp.y,
                                sigmaMm[lev] / sp.z, 1e-3, fit, &tp);
            double s2 = 0;
            for (size_t i = 0; i < N; i++) {
                field[i] += fit[i];
                if (mask[i]) s2 += (double)fit[i] * fit[i];
            }
            lastChange = std::sqrt(s2 / (double)nm);
            if (lastChange < 1e-3) { it++; break; }
        }
        logf(log, "    bias level %d (sigma %.0f mm): %d iterations, last update rms %.4f\n", lev, sigmaMm[lev], it,
             lastChange);
    }
    // zero-mean log field inside the mask (keeps overall intensity scale)
    double mean = 0;
    for (size_t i = 0; i < N; i++)
        if (mask[i]) mean += field[i];
    mean /= (double)nm;
    double fmin = 1e30, fmax = -1e30;
    for (size_t i = 0; i < N; i++) {
        field[i] -= (float)mean;
        if (mask[i]) {
            fmin = std::min<double>(fmin, field[i]);
            fmax = std::max<double>(fmax, field[i]);
        }
    }
    if (fieldRatio) *fieldRatio = (float)std::exp(fmax - fmin);
    logf(log, "    bias field range (inside mask) %.3f .. %.3f (ratio %.3f)\n", std::exp(fmin), std::exp(fmax),
         std::exp(fmax - fmin));
    // apply: trilinear upsample of exp(field) in full-res index space
    std::vector<float> ef(N);
    for (size_t i = 0; i < N; i++) ef[i] = std::exp(field[i]);
    tp.parallel_for(0, v.nz, [&](int64_t k) {
        double zc = ((double)k - (lr.f[2] - 1) * 0.5) / lr.f[2];
        int z0 = (int)std::floor(zc);
        double tz = zc - z0;
        int za = std::min(std::max(z0, 0), lr.nz - 1), zb = std::min(std::max(z0 + 1, 0), lr.nz - 1);
        for (int j = 0; j < v.ny; j++) {
            double yc = ((double)j - (lr.f[1] - 1) * 0.5) / lr.f[1];
            int y0 = (int)std::floor(yc);
            double ty = yc - y0;
            int ya = std::min(std::max(y0, 0), lr.ny - 1), yb = std::min(std::max(y0 + 1, 0), lr.ny - 1);
            float* row = &v.data[((size_t)k * v.ny + j) * v.nx];
            for (int i = 0; i < v.nx; i++) {
                if (!fin(row[i])) continue;
                double xc = ((double)i - (lr.f[0] - 1) * 0.5) / lr.f[0];
                int x0 = (int)std::floor(xc);
                double tx = xc - x0;
                int xa = std::min(std::max(x0, 0), lr.nx - 1), xb = std::min(std::max(x0 + 1, 0), lr.nx - 1);
                auto E = [&](int a, int b, int c) { return ef[lr.index(a, b, c)]; };
                double c00 = E(xa, ya, za) * (1 - tx) + E(xb, ya, za) * tx;
                double c10 = E(xa, yb, za) * (1 - tx) + E(xb, yb, za) * tx;
                double c01 = E(xa, ya, zb) * (1 - tx) + E(xb, ya, zb) * tx;
                double c11 = E(xa, yb, zb) * (1 - tx) + E(xb, yb, zb) * tx;
                double val = (c00 * (1 - ty) + c10 * ty) * (1 - tz) + (c01 * (1 - ty) + c11 * ty) * tz;
                row[i] = (float)(row[i] / val);
            }
        }
    });
    return true;
}

bool preprocess_channels(MultiChannel& mc, const PreprocessOptions& opt, std::string* log, std::string* err,
                         ThreadPool* pool) {
    const bool ct = mc.isCT();
    const bool doDenoise = ct ? opt.ctDenoise : opt.denoise;
    const bool doBias = !ct && opt.biasCorrect;
    if (ct) logf(log, "  CT: no bias correction; denoise %s\n", doDenoise ? "on (--ct-denoise)" : "off");
    for (int c = 0; c < kNumChannels; c++) {
        if (!mc.has[c]) continue;
        VolumeF& v = mc.ch[c];
        const std::string cn = mc.label(c);
        if (v.empty()) {
            if (err) *err = "channel " + cn + " has no data";
            return false;
        }
        if (doDenoise && opt.denoiseStrength > 0) {
            Timer t;
            float sg = estimate_noise_sigma(v);
            bool g = denoise_volume(v, sg, opt.denoiseStrength, opt.useGpu, pool);
            logf(log, "  %-4s denoise (%s): noise sd %.2f, %.2f s\n", cn.c_str(),
                 g ? "GPU non-local means" : "CPU anisotropic diffusion", sg, t.sec());
        }
        if (doBias) {
            Timer t;
            float ratio = 0;
            logf(log, "  %-4s bias correction (simplified N4):\n", cn.c_str());
            bool ok = bias_correct_volume(v, log, &ratio, pool);
            logf(log, "  %-4s bias correction %s, %.2f s\n", cn.c_str(), ok ? "done" : "skipped", t.sec());
        }
    }
    mc.spatial.reset();
    mc.body = LabelVolume();
    return true;
}

}  // namespace dicom
