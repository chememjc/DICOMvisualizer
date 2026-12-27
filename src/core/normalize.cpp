// normalize.cpp - body mask and intensity normalization (muscle ratio, reference tissue:
// muscle / white matter / percentile, CT identity HU).
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <mutex>

#include "json.h"
#include "proc_util.h"
#include "segment.h"
#include "spatial.h"

namespace dicom {

using namespace pu;

static const VolumeF* ref_volume(const MultiChannel& mc) {
    for (int c = 0; c < kNumChannels; c++)
        if (mc.has[c] && !mc.ch[c].empty()) return &mc.ch[c];
    return nullptr;
}

// Closing (radius 2, 6-neighbour), hole fill and largest component of a low-res mask.
static size_t morph_body(std::vector<uint8_t>& m, const LowRes& g) {
    const size_t N = m.size();
    std::vector<uint8_t> t(N);
    int nx = g.nx, ny = g.ny, nz = g.nz;
    auto dil = [&](const std::vector<uint8_t>& a, std::vector<uint8_t>& o) {
        o.assign(N, 0);
        for (int k = 0; k < nz; k++)
            for (int j = 0; j < ny; j++)
                for (int i = 0; i < nx; i++) {
                    size_t p = g.index(i, j, k);
                    uint8_t v = a[p];
                    if (!v && i > 0) v = a[p - 1];
                    if (!v && i + 1 < nx) v = a[p + 1];
                    if (!v && j > 0) v = a[p - nx];
                    if (!v && j + 1 < ny) v = a[p + nx];
                    if (!v && k > 0) v = a[p - (size_t)nx * ny];
                    if (!v && k + 1 < nz) v = a[p + (size_t)nx * ny];
                    o[p] = v;
                }
    };
    auto ero = [&](const std::vector<uint8_t>& a, std::vector<uint8_t>& o) {
        std::vector<uint8_t> inv(N);
        for (size_t i = 0; i < N; i++) inv[i] = a[i] ? 0 : 1;
        // pad: treat outside as foreground for erosion (keeps border-touching body intact)
        dil(inv, o);
        for (size_t i = 0; i < N; i++) o[i] = o[i] ? 0 : 1;
    };
    dil(m, t);
    dil(t, m);
    ero(m, t);
    ero(t, m);
    fill_holes(m, nx, ny, nz);
    return keep_largest_component(m, nx, ny, nz);
}

// Fill the holes of every slice (k plane) of a mask: background not 4-connected to the slice
// border becomes foreground. Returns the number of filled voxels.
static size_t fill_holes_slices(std::vector<uint8_t>& m, int nx, int ny, int nz, ThreadPool& tp) {
    std::atomic<size_t> filled{0};
    tp.parallel_for(0, nz, [&](int64_t k) {
        const size_t off = (size_t)k * nx * ny;
        std::vector<uint8_t> out((size_t)nx * ny, 0);   // 1 = background reached from the border
        std::vector<int> st;
        auto push = [&](int i, int j) {
            size_t q = (size_t)j * nx + i;
            if (m[off + q] || out[q]) return;
            out[q] = 1;
            st.push_back((int)q);
        };
        for (int i = 0; i < nx; i++) { push(i, 0); push(i, ny - 1); }
        for (int j = 0; j < ny; j++) { push(0, j); push(nx - 1, j); }
        while (!st.empty()) {
            int q = st.back();
            st.pop_back();
            int i = q % nx, j = q / nx;
            if (i > 0) push(i - 1, j);
            if (i + 1 < nx) push(i + 1, j);
            if (j > 0) push(i, j - 1);
            if (j + 1 < ny) push(i, j + 1);
        }
        size_t f = 0;
        for (size_t q = 0; q < (size_t)nx * ny; q++)
            if (!m[off + q] && !out[q]) { m[off + q] = 1; f++; }
        filled += f;
    });
    return filled;
}

float ct_body_threshold(const TissueConfig& cfg) {
    Json j;
    if (Json::parse(cfg.normJson.empty() ? "{}" : cfg.normJson, j) && j.isObject())
        return (float)j.get("body_threshold_hu").asNumber(-400.0);
    return -400.f;
}

// CT: HU > thr on a ~1 mm grid, closing, hole fill, largest component. On the full-resolution
// grid, voxels of boundary low-res cells are kept only if they are above the threshold (no
// blocky shell of outside air around the body).
static bool body_mask_ct(const MultiChannel& mc, LabelVolume& body, std::string* log, ThreadPool& tp, float thr) {
    const VolumeF* ref = ref_volume(mc);
    if (!ref) return false;
    int f[3];
    factors_for(*ref, 1.0, f);
    LowRes lr = downsample_mean(*ref, f[0], f[1], f[2], &tp);
    size_t N = lr.v.size();
    std::vector<uint8_t> m(N);
    for (size_t i = 0; i < N; i++) m[i] = (fin(lr.v[i]) && lr.v[i] > thr) ? 1 : 0;
    size_t sz = morph_body(m, lr);
    const int nx = lr.nx, ny = lr.ny, nz = lr.nz;
    // Air spaces that reach the outside only through the edge of the scanned volume (trachea and
    // lungs cut at the top slice, sinuses) are not 3-D holes: fill the holes of every slice too.
    size_t fill2d = fill_holes_slices(m, nx, ny, nz, tp);
    sz += fill2d;
    std::vector<uint8_t> edge(N, 0);
    for (int k = 0; k < nz; k++)
        for (int j = 0; j < ny; j++)
            for (int i = 0; i < nx; i++) {
                size_t p = lr.index(i, j, k);
                if (!m[p]) continue;
                bool e = (i > 0 && !m[p - 1]) || (i + 1 < nx && !m[p + 1]) || (j > 0 && !m[p - nx]) ||
                         (j + 1 < ny && !m[p + nx]) || (k > 0 && !m[p - (size_t)nx * ny]) ||
                         (k + 1 < nz && !m[p + (size_t)nx * ny]);
                edge[p] = e ? 1 : 0;
            }
    body.resize(ref->nx, ref->ny, ref->nz, 0);
    body.ijk2lps = ref->ijk2lps;
    tp.parallel_for(0, ref->nz, [&](int64_t k) {
        int K = std::min(nz - 1, (int)k / f[2]);
        for (int j = 0; j < ref->ny; j++) {
            int J = std::min(ny - 1, j / f[1]);
            size_t row = ((size_t)k * ref->ny + j) * ref->nx;
            for (int i = 0; i < ref->nx; i++) {
                size_t q = lr.index(std::min(nx - 1, i / f[0]), J, K);
                uint8_t v = m[q];
                if (v && edge[q]) {
                    float x = ref->data[row + i];
                    v = (fin(x) && x > thr) ? 1 : 0;
                }
                body.data[row + i] = v;
            }
        }
    });
    logf(log, "body mask (CT): HU > %.0f, closing, hole fill (3-D and per slice: %zu), largest component: %zu low-res "
         "voxels (%.1f%% of grid)\n", thr, fill2d, sz, 100.0 * (double)sz / (double)N);
    return true;
}

bool compute_body_mask(const MultiChannel& mc, LabelVolume& body, std::string* log, ThreadPool* pool,
                       float ctThresholdHu) {
    const VolumeF* ref = ref_volume(mc);
    if (!ref) return false;
    ThreadPool& tp = pool ? *pool : global_pool();
    if (mc.isCT()) return body_mask_ct(mc, body, log, tp, ctThresholdHu);
    int f[3];
    factors_for(*ref, 1.6, f);
    LowRes comb;
    bool first = true;
    for (int c = 0; c < kNumChannels; c++) {
        if (!mc.has[c] || mc.ch[c].empty()) continue;
        LowRes lr = downsample_mean(mc.ch[c], f[0], f[1], f[2], &tp);
        std::vector<float> vals;
        for (size_t i = 0; i < lr.v.size(); i += 3)
            if (fin(lr.v[i])) vals.push_back(lr.v[i]);
        float p99 = quantile(vals, 0.99);
        // Signed data: shift by the 1st percentile when it is negative (non-negative MR data keep
        // the plain x / P99 scaling).
        float p01 = quantile(vals, 0.01);
        float off = p01 < 0 ? p01 : 0.f;
        float scale = p99 - off;
        if (scale <= 0) continue;
        if (first) {
            comb = lr;
            for (auto& x : comb.v) x = fin(x) ? (x - off) / scale : 0.f;
            first = false;
        } else {
            for (size_t i = 0; i < lr.v.size(); i++)
                if (fin(lr.v[i])) comb.v[i] = std::max(comb.v[i], (lr.v[i] - off) / scale);
        }
    }
    if (first) return false;
    size_t N = comb.v.size();
    std::vector<float> vals;
    for (size_t i = 0; i < N; i++) vals.push_back(comb.v[i]);
    float hi = quantile(vals, 0.995);
    if (hi <= 0) return false;
    std::vector<double> hist(256, 0.0);
    for (size_t i = 0; i < N; i++) {
        int b = (int)(std::min(1.0f, comb.v[i] / hi) * 255.0f);
        hist[(size_t)std::max(0, b)] += 1;
    }
    double thr = 0.6 * otsu_threshold(hist, 0, hi);
    std::vector<uint8_t> m(N);
    for (size_t i = 0; i < N; i++) m[i] = comb.v[i] > thr ? 1 : 0;
    size_t sz = morph_body(m, comb);
    int nx = comb.nx, ny = comb.ny, nz = comb.nz;
    body.resize(ref->nx, ref->ny, ref->nz, 0);
    body.ijk2lps = ref->ijk2lps;
    tp.parallel_for(0, ref->nz, [&](int64_t k) {
        int K = std::min(nz - 1, (int)k / f[2]);
        for (int j = 0; j < ref->ny; j++) {
            int J = std::min(ny - 1, j / f[1]);
            uint8_t* row = &body.data[((size_t)k * ref->ny + j) * ref->nx];
            for (int i = 0; i < ref->nx; i++) row[i] = m[comb.index(std::min(nx - 1, i / f[0]), J, K)];
        }
    });
    logf(log, "body mask: threshold %.3f (of combined channel max), %zu low-res voxels (%.1f%% of grid)\n", thr, sz,
         100.0 * (double)sz / (double)N);
    return true;
}

namespace {
struct NormParams {
    std::string reference = "muscle";   // muscle | white_matter | percentile
    std::string refChannel = "T1";
    int bins = 256;
    double pLo = 1, pHi = 99.5;
    double fatFrac = 0.15, muscleLo = 0.25, muscleHi = 0.65, halfw = 0.15, posteriorFrac = 0.40;
    double trim = 1.5;
    int trimRounds = 2;
    bool qcCsf = false, qcFat = false;
    double qcCsfLo = 4, qcCsfHi = 30, qcFatLo = 2, qcFatHi = 3.5;
    bool altT2 = false;
    double altRatio = 6.0;
    // T2 muscle fallback (pelvis, T2-only studies): when the T1 fat/muscle search fails or there is
    // no T1, muscle = the most populated T2 mode between the t2_mode_percentiles of the body voxels
    // (low-intermediate T2: obturator internus, gluteal and pelvic floor muscle).
    bool t2Muscle = false;
    double t2PLo = 5, t2PHi = 60;
    // white matter (WhiteStripe-like)
    double wmHalfw = 0.05, wmTail = 0.05, wmPeakFrac = 0.10, wmT2MinPct = 15, wmCoreMm = 15;
    // percentile reference
    double pctLo = 40, pctHi = 60;
};
NormParams parse_params(const TissueConfig& cfg) {
    NormParams p;
    Json j;
    if (!Json::parse(cfg.normJson.empty() ? "{}" : cfg.normJson, j) || !j.isObject()) return p;
    p.reference = j.get("reference").asString(p.reference);
    if (cfg.normMethod == "muscle_ratio") p.reference = "muscle";
    const Json& mf = j.get("muscle_finder");
    p.bins = mf.get("histogram_bins").asInt(p.bins);
    p.pLo = mf.get("range_percentiles").at(0).asNumber(p.pLo);
    p.pHi = mf.get("range_percentiles").at(1).asNumber(p.pHi);
    p.fatFrac = mf.get("fat_mode_min_count_frac").asNumber(p.fatFrac);
    p.muscleLo = mf.get("muscle_center_frac_of_fat").at(0).asNumber(p.muscleLo);
    p.muscleHi = mf.get("muscle_center_frac_of_fat").at(1).asNumber(p.muscleHi);
    p.halfw = mf.get("mode_halfwidth_frac").asNumber(p.halfw);
    p.posteriorFrac = mf.get("posterior_fraction").asNumber(p.posteriorFrac);
    p.trim = mf.get("trim_mad").asNumber(p.trim);
    p.trimRounds = mf.get("trim_rounds").asInt(p.trimRounds);
    const Json& qc = j.get("qc");
    if (qc.get("csf_over_muscle_T2_p99").isArray()) {
        p.qcCsf = true;
        p.qcCsfLo = qc.get("csf_over_muscle_T2_p99").at(0).asNumber(p.qcCsfLo);
        p.qcCsfHi = qc.get("csf_over_muscle_T2_p99").at(1).asNumber(p.qcCsfHi);
    }
    if (qc.get("fat_over_muscle_T1").isArray()) {
        p.qcFat = true;
        p.qcFatLo = qc.get("fat_over_muscle_T1").at(0).asNumber(p.qcFatLo);
        p.qcFatHi = qc.get("fat_over_muscle_T1").at(1).asNumber(p.qcFatHi);
    }
    const Json& alt = j.get("alt_T2_reference");
    p.altT2 = alt.get("enabled").asBool(false);
    p.altRatio = alt.get("csf_to_muscle_ratio").asNumber(p.altRatio);
    p.refChannel = j.get("reference_channel").asString(p.refChannel);
    const Json& t2m = j.get("t2_muscle_fallback");
    p.t2Muscle = t2m.get("enabled").asBool(false);
    p.t2PLo = t2m.get("mode_percentiles").at(0).asNumber(p.t2PLo);
    p.t2PHi = t2m.get("mode_percentiles").at(1).asNumber(p.t2PHi);
    const Json& wm = j.get("white_matter");
    p.wmHalfw = wm.get("halfwidth_frac").asNumber(p.wmHalfw);
    p.wmTail = wm.get("exclude_top_frac").asNumber(p.wmTail);
    p.wmPeakFrac = wm.get("min_peak_frac").asNumber(p.wmPeakFrac);
    p.wmT2MinPct = wm.get("t2_min_percentile").asNumber(p.wmT2MinPct);
    p.wmCoreMm = wm.get("core_erosion_mm").asNumber(p.wmCoreMm);
    const Json& pc = j.get("percentile");
    p.pctLo = pc.get("range").at(0).asNumber(p.pctLo);
    p.pctHi = pc.get("range").at(1).asNumber(p.pctHi);
    return p;
}

std::string up(std::string s) {
    for (auto& c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}

// Reference channel slot: the configured one, then the given fallback names, then any channel.
int pick_ref_channel(const MultiChannel& mc, const std::string& want, std::initializer_list<const char*> order) {
    int c = mc.index(want);
    if (c >= 0 && mc.has[c]) return c;
    for (const char* n : order) {
        c = mc.index(n);
        if (c >= 0 && mc.has[c]) return c;
    }
    for (c = 0; c < kNumChannels; c++)
        if (mc.has[c]) return c;
    return -1;
}

// Binomial-smoothed histogram of x in [lo, hi] and its local maxima above 1% of the maximum.
void smoothed_hist(const std::vector<float>& samp, float lo, float hi, int bins, std::vector<double>& h,
                   std::vector<int>& peaks) {
    h.assign((size_t)bins, 0.0);
    for (float x : samp) {
        if (x < lo || x > hi) continue;
        h[(size_t)std::min(bins - 1, (int)((x - lo) / (hi - lo) * bins))] += 1;
    }
    for (int rep2 = 0; rep2 < 2; rep2++) {  // binomial smoothing [1 4 6 4 1]/16
        std::vector<double> s(h);
        for (int i = 0; i < bins; i++) {
            auto at = [&](int q) { return h[(size_t)std::min(bins - 1, std::max(0, q))]; };
            s[(size_t)i] = (at(i - 2) + 4 * at(i - 1) + 6 * at(i) + 4 * at(i + 1) + at(i + 2)) / 16.0;
        }
        h.swap(s);
    }
    double hmax = *std::max_element(h.begin(), h.end());
    peaks.clear();
    for (int i = 1; i < bins - 1; i++)
        if (h[(size_t)i] >= h[(size_t)i - 1] && h[(size_t)i] > h[(size_t)i + 1] && h[(size_t)i] > 0.01 * hmax) peaks.push_back(i);
}

// Per-channel medians inside a reference mask (reference channel: plain median, others:
// MAD-trimmed median), noise floor subtracted. Returns the mask size.
size_t mask_medians(const MultiChannel& mc, const std::vector<uint8_t>& cand, size_t comp, int rc, const NormParams& P,
                    NormalizationReport& rep, const char* what) {
    const size_t N = cand.size();
    size_t stride = std::max<size_t>(1, comp / 2000000);
    for (int c = 0; c < kNumChannels; c++) {
        if (!mc.has[c]) continue;
        std::vector<float> v;
        size_t cnt = 0;
        for (size_t p = 0; p < N; p++)
            if (cand[p]) {
                if ((cnt++ % stride) == 0) {
                    float x = mc.ch[c].data[p];
                    if (fin(x)) v.push_back(std::max(0.f, x - rep.noiseFloor[c]));
                }
            }
        float med = v.size() > 50 ? (c == rc ? median_of(v) : trimmed_median(v, P.trim, P.trimRounds)) : 0.f;
        rep.refRaw[c] = med;
        logf(&rep.log, "  %-4s: %s median %.2f above floor (%zu samples)%s\n", mc.label(c).c_str(), what, med, v.size(),
             v.size() <= 50 ? " -- NO COVERAGE of the reference mask" : "");
    }
    return comp;
}

// Percentile reference: per channel, median of the body voxels between P[lo] and P[hi].
void percentile_refs(const MultiChannel& mc, const NormParams& P, NormalizationReport& rep) {
    for (int c = 0; c < kNumChannels; c++) {
        if (!mc.has[c]) continue;
        std::vector<float> s = sample_finite(mc.ch[c], 4000000, &mc.body, 1);
        for (auto& x : s) x = std::max(0.f, x - rep.noiseFloor[c]);
        if (s.size() < 100) s = sample_finite(mc.ch[c], 4000000);
        std::vector<float> t = s;
        float a = quantile(t, P.pctLo / 100.0), b = quantile(t, P.pctHi / 100.0);
        std::vector<float> mid;
        for (float x : s)
            if (x >= a && x <= b) mid.push_back(x);
        rep.refRaw[c] = median_of(mid);
        logf(&rep.log, "  %-4s: percentile reference = median of body voxels between P%.0f (%.2f) and P%.0f (%.2f) = %.2f\n",
             mc.label(c).c_str(), P.pctLo, a, P.pctHi, b, rep.refRaw[c]);
    }
}

void fall_back_to_percentile(const MultiChannel& mc, const NormParams& P, NormalizationReport& rep, const std::string& why) {
    std::string w = "reference tissue (" + rep.reference + ") not found: " + why + "; using the percentile fallback";
    logf(&rep.log, "  WARNING: %s\n", w.c_str());
    rep.qcWarnings.push_back(w);
    rep.fallback = true;
    rep.qcPass = false;
    percentile_refs(mc, P, rep);
}

// Muscle finder (fat mode / muscle mode on the reference channel, optional posterior-40%
// constraint for the spine, erosion, largest component). Returns false if no muscle mode.
void muscle_mask_from_mode(MultiChannel& mc, int rc, const NormParams& P, bool posterior, float Mmode,
                           NormalizationReport& rep, std::vector<uint8_t>& cand, size_t& comp, bool& relaxed,
                           ThreadPool& tp);

bool find_muscle(MultiChannel& mc, int rc, const NormParams& P, bool posterior, NormalizationReport& rep,
                 std::vector<uint8_t>& cand, size_t& comp, float& F, int& fatBinOut, bool& relaxed, std::string& why,
                 ThreadPool& tp) {
    std::string& L = rep.log;
    const VolumeF& R = mc.ch[rc];
    const float nfR = rep.noiseFloor[rc];
    std::vector<float> samp = sample_finite(R, 4000000, &mc.body, 1);
    for (auto& x : samp) x = std::max(0.f, x - nfR);
    if (samp.size() < 1000) {
        why = "too few body voxels with data";
        return false;
    }
    std::vector<float> tmp = samp;
    float lo = quantile(tmp, P.pLo / 100.0), hi = quantile(tmp, P.pHi / 100.0);
    if (hi <= lo) hi = lo + 1;
    std::vector<double> h;
    std::vector<int> peaks;
    smoothed_hist(samp, lo, hi, P.bins, h, peaks);
    double hmax = *std::max_element(h.begin(), h.end());
    int fatBin = -1;
    for (int pk : peaks)
        if (h[(size_t)pk] >= P.fatFrac * hmax) fatBin = pk;  // brightest sufficiently populated mode
    auto binVal = [&](double b) { return lo + (b + 0.5) / P.bins * (hi - lo); };
    F = fatBin >= 0 ? (float)binVal(fatBin) : 0.f;
    fatBinOut = fatBin;
    auto findMuscle = [&](int fb) {
        int mb = -1;
        const double f = binVal(fb);
        for (int pk : peaks) {
            double v = binVal(pk);
            if (v >= P.muscleLo * f && v <= P.muscleHi * f && (mb < 0 || h[(size_t)pk] > h[(size_t)mb])) mb = pk;
        }
        return mb;
    };
    int musBin = fatBin >= 0 ? findMuscle(fatBin) : -1;
    logf(&L, "  muscle finder on %s: %zu body samples, histogram [%.1f, %.1f], %zu modes\n", mc.label(rc).c_str(),
         samp.size(), lo, hi, peaks.size());
    if (fatBin >= 0 && musBin < 0) {
        // Muscle-dominated field of view (shoulder, thigh) with surface-coil bias: the most populated
        // mode is muscle and the fat signal is spread into a weak bright mode. Retry with the fat
        // mode taken as the brightest mode holding at least a quarter of fat_mode_min_count_frac.
        int fb2 = -1;
        for (int pk : peaks)
            if (h[(size_t)pk] >= 0.25 * P.fatFrac * hmax && pk > fatBin) fb2 = pk;
        int mb2 = fb2 >= 0 ? findMuscle(fb2) : -1;
        if (mb2 >= 0) {
            logf(&L, "  no muscle mode below the fat mode %.1f; weak bright mode %.1f taken as fat (muscle-dominated "
                     "field of view)\n", binVal(fatBin), binVal(fb2));
            fatBin = fb2;
            musBin = mb2;
            F = (float)binVal(fatBin);
            fatBinOut = fatBin;
            rep.qcWarnings.push_back("weak fat mode (muscle-dominated field of view)");
        }
    }
    if (fatBin < 0) {
        why = "no fat mode in the " + mc.label(rc) + " histogram";
        return false;
    }
    if (musBin < 0) {
        char b[200];
        std::snprintf(b, sizeof b, "no muscle mode between %.2f and %.2f of the fat mode %.1f", P.muscleLo, P.muscleHi, F);
        why = b;
        return false;
    }
    float Mmode = (float)binVal(musBin);
    logf(&L, "  fat mode F = %.1f, muscle mode = %.1f (%.2f F)\n", F, Mmode, Mmode / F);
    muscle_mask_from_mode(mc, rc, P, posterior, Mmode, rep, cand, comp, relaxed, tp);
    return true;
}

// Muscle mask around a histogram mode of channel rc: +-halfw of the mode (posterior part of the
// body for the spine), two 6-neighbour erosions, largest component (relaxed when small).
void muscle_mask_from_mode(MultiChannel& mc, int rc, const NormParams& P, bool posterior, float Mmode,
                           NormalizationReport& rep, std::vector<uint8_t>& cand, size_t& comp, bool& relaxed,
                           ThreadPool& tp) {
    std::string& L = rep.log;
    const VolumeF& R = mc.ch[rc];
    const int nx = R.nx, ny = R.ny, nz = R.nz;
    const size_t N = R.size();
    const float nfR = rep.noiseFloor[rc];
    // spatial refinement: (spine: posterior part of body), +-halfw of the mode, eroded, largest component
    Mat4 M = mc.body.ijk2lps;
    double yThr = -1e300;
    if (posterior) {
        double ymin = 1e30, ymax = -1e30;
        std::mutex mtx;
        tp.parallel_for_range(0, nz, [&](int64_t kb, int64_t ke) {
            double a = 1e30, b = -1e30;
            for (int64_t k = kb; k < ke; k++)
                for (int j = 0; j < ny; j++)
                    for (int i = 0; i < nx; i += 4) {
                        if (!mc.body.data[((size_t)k * ny + j) * nx + i]) continue;
                        double y = M.m[1][0] * i + M.m[1][1] * j + M.m[1][2] * (double)k + M.m[1][3];
                        a = std::min(a, y);
                        b = std::max(b, y);
                    }
            std::lock_guard<std::mutex> lk(mtx);
            ymin = std::min(ymin, a);
            ymax = std::max(ymax, b);
        });
        yThr = ymax - P.posteriorFrac * (ymax - ymin);  // LPS +y = posterior
        logf(&L, "  muscle search restricted to the posterior %.0f%% of the body (region spine)\n", 100 * P.posteriorFrac);
    } else {
        logf(&L, "  muscle search over the whole body mask\n");
    }
    cand.assign(N, 0);
    float cLo = Mmode * (1 - P.halfw), cHi = Mmode * (1 + P.halfw);
    tp.parallel_for(0, nz, [&](int64_t k) {
        for (int j = 0; j < ny; j++)
            for (int i = 0; i < nx; i++) {
                size_t p = ((size_t)k * ny + j) * nx + i;
                if (!mc.body.data[p]) continue;
                float v = R.data[p];
                if (!fin(v)) continue;
                v = std::max(0.f, v - nfR);
                if (v < cLo || v > cHi) continue;
                if (posterior) {
                    double y = M.m[1][0] * i + M.m[1][1] * j + M.m[1][2] * (double)k + M.m[1][3];
                    if (y < yThr) continue;
                }
                cand[p] = 1;
            }
    });
    for (int it = 0; it < 2; it++) {  // 6-neighbour erosion removes partial-volume shells
        std::vector<uint8_t> o(N, 0);
        tp.parallel_for(1, nz - 1, [&](int64_t k) {
            for (int j = 1; j < ny - 1; j++)
                for (int i = 1; i < nx - 1; i++) {
                    size_t p = ((size_t)k * ny + j) * nx + i;
                    if (cand[p] && cand[p - 1] && cand[p + 1] && cand[p - nx] && cand[p + nx] &&
                        cand[p - (size_t)nx * ny] && cand[p + (size_t)nx * ny])
                        o[p] = 1;
                }
        });
        cand.swap(o);
    }
    comp = keep_largest_component(cand, nx, ny, nz);
    relaxed = false;
    if (comp < 500) {
        logf(&L, "  WARNING: muscle component small (%zu voxels); relaxing (no spatial/erosion constraints)\n", comp);
        rep.qcWarnings.push_back("muscle component small; spatial/erosion constraints relaxed");
        std::fill(cand.begin(), cand.end(), 0);
        for (size_t p = 0; p < N; p++) {
            float v = R.data[p];
            if (mc.body.data[p] && fin(v)) {
                v = std::max(0.f, v - nfR);
                if (v >= cLo && v <= cHi) cand[p] = 1;
            }
        }
        comp = std::count(cand.begin(), cand.end(), (uint8_t)1);
        relaxed = true;
    }
    logf(&L, "  muscle mask: %zu voxels (%.1f cm3)\n", comp, comp * std::fabs(M.det3()) / 1000.0);
}

// T2 muscle fallback (see NormParams::t2Muscle): the most populated smoothed-histogram mode of the
// body T2 values between the t2PLo and t2PHi percentiles.
bool find_muscle_t2(MultiChannel& mc, int rc, const NormParams& P, bool posterior, NormalizationReport& rep,
                    std::vector<uint8_t>& cand, size_t& comp, bool& relaxed, std::string& why, float& modeOut,
                    ThreadPool& tp) {
    std::string& L = rep.log;
    const float nf = rep.noiseFloor[rc];
    std::vector<float> samp = sample_finite(mc.ch[rc], 4000000, &mc.body, 1);
    for (auto& x : samp) x = std::max(0.f, x - nf);
    if (samp.size() < 1000) {
        why = "too few body voxels with T2 data";
        return false;
    }
    std::vector<float> tmp = samp;
    float lo = quantile(tmp, P.pLo / 100.0), hi = quantile(tmp, P.pHi / 100.0);
    float qLo = quantile(tmp, P.t2PLo / 100.0), qHi = quantile(tmp, P.t2PHi / 100.0);
    if (hi <= lo) hi = lo + 1;
    std::vector<double> h;
    std::vector<int> peaks;
    smoothed_hist(samp, lo, hi, P.bins, h, peaks);
    auto binVal = [&](double b) { return lo + (b + 0.5) / P.bins * (hi - lo); };
    int mb = -1;
    for (int pk : peaks) {
        double v = binVal(pk);
        if (v >= qLo && v <= qHi && (mb < 0 || h[(size_t)pk] > h[(size_t)mb])) mb = pk;
    }
    logf(&L, "  T2 muscle fallback on %s: %zu body samples, %zu modes, search P%.0f..P%.0f = [%.1f, %.1f]\n",
         mc.label(rc).c_str(), samp.size(), peaks.size(), P.t2PLo, P.t2PHi, qLo, qHi);
    if (mb < 0) {
        why = "no T2 mode between the body P" + std::to_string((int)P.t2PLo) + " and P" + std::to_string((int)P.t2PHi);
        return false;
    }
    const float Mmode = (float)binVal(mb);
    modeOut = Mmode;
    logf(&L, "  T2 muscle mode = %.1f (dominant low-intermediate T2 mode)\n", Mmode);
    muscle_mask_from_mode(mc, rc, P, posterior, Mmode, rep, cand, comp, relaxed, tp);
    return comp > 0;
}

// WhiteStripe-like white matter reference (Shinohara et al. 2014): mode of the smoothed
// body histogram on the reference channel; T1: the brightest large mode below the top
// exclude_top_frac tail; T2/FLAIR: the darkest large mode above the t2_min_percentile.
// In-plane (per slice) chamfer distance erosion of a mask by mm millimetres: voxels whose 2-D
// distance to the mask boundary is at least mm. Returns the number of core voxels.
size_t erode_inplane_mm(const LabelVolume& m, double mm, LabelVolume& core, ThreadPool& tp) {
    core = m;
    const int nx = m.nx, ny = m.ny, nz = m.nz;
    const double dx = m.ijk2lps.col(0).norm(), dy = m.ijk2lps.col(1).norm();
    const double dd = std::sqrt(dx * dx + dy * dy);
    std::atomic<size_t> n{0};
    tp.parallel_for(0, nz, [&](int64_t k) {
        const size_t off = (size_t)k * nx * ny;
        std::vector<double> d((size_t)nx * ny);
        for (size_t q = 0; q < (size_t)nx * ny; q++) d[q] = m.data[off + q] ? 1e30 : 0.0;
        auto relax = [&](int i, int j, int di, int dj, double w) {
            int a = i + di, b = j + dj;
            double o = (a < 0 || b < 0 || a >= nx || b >= ny) ? 0.0 : d[(size_t)b * nx + a];
            double& c = d[(size_t)j * nx + i];
            if (o + w < c) c = o + w;
        };
        for (int j = 0; j < ny; j++)
            for (int i = 0; i < nx; i++) {
                if (d[(size_t)j * nx + i] == 0.0) continue;
                relax(i, j, -1, 0, dx); relax(i, j, 0, -1, dy); relax(i, j, -1, -1, dd); relax(i, j, 1, -1, dd);
            }
        for (int j = ny - 1; j >= 0; j--)
            for (int i = nx - 1; i >= 0; i--) {
                if (d[(size_t)j * nx + i] == 0.0) continue;
                relax(i, j, 1, 0, dx); relax(i, j, 0, 1, dy); relax(i, j, 1, 1, dd); relax(i, j, -1, 1, dd);
            }
        size_t c = 0;
        for (size_t q = 0; q < (size_t)nx * ny; q++) {
            uint8_t v = d[q] >= mm ? 1 : 0;
            core.data[off + q] = v;
            c += v;
        }
        n += c;
    });
    return n;
}

bool find_white_matter(MultiChannel& mc, int rc, bool t1like, const NormParams& P, NormalizationReport& rep,
                       std::vector<uint8_t>& cand, size_t& comp, std::string& why, ThreadPool& tp) {
    std::string& L = rep.log;
    const VolumeF& R = mc.ch[rc];
    const size_t N = R.size();
    const float nfR = rep.noiseFloor[rc];
    // Search region: the body eroded in-plane by core_erosion_mm (drops the scalp fat, skull and
    // diploe, whose fat is brighter than white matter on T1); the whole body if the core is small.
    LabelVolume coreMask;
    const LabelVolume* region = &mc.body;
    if (P.wmCoreMm > 0) {
        size_t nb = (size_t)std::count(mc.body.data.begin(), mc.body.data.end(), (uint8_t)1);
        size_t nc = erode_inplane_mm(mc.body, P.wmCoreMm, coreMask, tp);
        if (nb && nc >= nb / 5) {
            region = &coreMask;
            logf(&L, "  white-matter search region: body eroded in-plane by %.0f mm (%.0f%% of the body)\n", P.wmCoreMm,
                 100.0 * (double)nc / (double)nb);
        } else {
            logf(&L, "  white-matter search region: whole body (in-plane %.0f mm core too small: %zu of %zu voxels)\n",
                 P.wmCoreMm, nc, nb);
        }
    }
    std::vector<float> samp = sample_finite(R, 4000000, region, 1);
    for (auto& x : samp) x = std::max(0.f, x - nfR);
    if (samp.size() < 1000) {
        why = "too few body voxels with data";
        return false;
    }
    std::vector<float> tmp = samp;
    float lo = quantile(tmp, 0.01);
    float hi = quantile(tmp, t1like ? 1.0 - P.wmTail : 0.995);
    float minV = t1like ? lo : quantile(tmp, P.wmT2MinPct / 100.0);
    if (hi <= lo) hi = lo + 1;
    const int bins = 200;
    std::vector<double> h;
    std::vector<int> peaks;
    smoothed_hist(samp, lo, hi, bins, h, peaks);
    double hmax = *std::max_element(h.begin(), h.end());
    auto binVal = [&](double b) { return lo + (b + 0.5) / bins * (hi - lo); };
    int sel = -1;
    for (int pk : peaks) {
        if (h[(size_t)pk] < P.wmPeakFrac * hmax) continue;
        double v = binVal(pk);
        if (v < minV) continue;
        if (sel < 0) sel = pk;
        else if (t1like ? pk > sel : pk < sel) sel = pk;
    }
    logf(&L, "  white-matter finder on %s (%s rule): %zu body samples, histogram [%.1f, %.1f], %zu modes\n",
         mc.label(rc).c_str(), t1like ? "T1: brightest large mode below the top tail" : "T2/FLAIR: darkest large tissue mode",
         samp.size(), lo, hi, peaks.size());
    if (sel < 0) {
        why = "no large histogram mode on " + mc.label(rc);
        return false;
    }
    float W = (float)binVal(sel);
    float cLo = W * (float)(1 - P.wmHalfw), cHi = W * (float)(1 + P.wmHalfw);
    cand.assign(N, 0);
    tp.parallel_for(0, R.nz, [&](int64_t k) {
        size_t b = (size_t)k * R.nx * R.ny, e = b + (size_t)R.nx * R.ny;
        for (size_t p = b; p < e; p++) {
            if (!region->data[p]) continue;
            float v = R.data[p];
            if (!fin(v)) continue;
            v = std::max(0.f, v - nfR);
            if (v >= cLo && v <= cHi) cand[p] = 1;
        }
    });
    comp = (size_t)std::count(cand.begin(), cand.end(), (uint8_t)1);
    logf(&L, "  white-matter mode W = %.1f; stripe +-%.0f%% -> %zu voxels (%.1f cm3)\n", W, 100 * P.wmHalfw, comp,
         comp * std::fabs(mc.body.ijk2lps.det3()) / 1000.0);
    if (comp < 500) {
        why = "white-matter stripe has only " + std::to_string(comp) + " voxels";
        return false;
    }
    return true;
}

bool normalize_ct(MultiChannel& mc, const TissueConfig& cfg, NormalizationReport& rep, std::string* err, ThreadPool& tp) {
    std::string& L = rep.log;
    rep.method = "ct_hu";
    rep.reference = "identity";
    rep.qcApplicable = false;
    float thr = ct_body_threshold(cfg);
    logf(&L, "normalization: method ct_hu (identity: normalized value = HU, NaN preserved)\n");
    if (!compute_body_mask(mc, mc.body, &L, &tp, thr)) {
        if (err) *err = "normalize: CT body mask failed";
        return false;
    }
    mc.spatial.reset();
    for (int c = 0; c < kNumChannels; c++) {
        if (!mc.has[c]) { mc.norm[c] = VolumeF(); continue; }
        mc.norm[c] = mc.ch[c];
        rep.noiseFloor[c] = 0;
        rep.refRaw[c] = 1;
        logf(&L, "  %-4s: copied as %s\n", mc.label(c).c_str(), mc.units[c].empty() ? "HU" : mc.units[c].c_str());
    }
    return true;
}
}  // namespace

bool normalize_channels(MultiChannel& mc, const TissueConfig& cfg, NormalizationReport& rep, std::string* err,
                        ThreadPool* pool) {
    Timer tm;
    const VolumeF* refv = ref_volume(mc);
    if (!refv) {
        if (err) *err = "normalize: no channels";
        return false;
    }
    ThreadPool& tp = pool ? *pool : global_pool();
    rep = NormalizationReport();
    const std::string method = cfg.normMethod;
    if (method == "ct_hu") return normalize_ct(mc, cfg, rep, err, tp);
    if (mc.isCT()) {
        if (err) *err = "normalize: CT data needs the ct_hu normalization method (config uses " + method + ")";
        return false;
    }
    if (method != "muscle_ratio" && method != "reference_tissue") {
        if (err) *err = "normalize: unknown normalization method '" + method + "'";
        return false;
    }
    NormParams P = parse_params(cfg);
    if (P.reference != "muscle" && P.reference != "white_matter" && P.reference != "percentile") {
        if (err) *err = "normalize: unknown reference tissue '" + P.reference + "'";
        return false;
    }
    rep.method = method;
    rep.reference = P.reference;
    std::string& L = rep.log;
    logf(&L, "normalization: method %s, reference %s (%s median = 1.0 in every channel)\n", method.c_str(),
         P.reference.c_str(), P.reference == "percentile" ? "body P40-P60" : P.reference.c_str());

    if (!compute_body_mask(mc, mc.body, &L, &tp)) {
        if (err) *err = "normalize: body mask failed";
        return false;
    }
    mc.spatial.reset();
    const int nx = refv->nx, ny = refv->ny, nz = refv->nz;
    const size_t N = refv->size();

    // 1. noise floor per channel: median of the lowest 20% of finite voxels outside the body
    for (int c = 0; c < kNumChannels; c++) {
        if (!mc.has[c]) continue;
        std::vector<float> out = sample_finite(mc.ch[c], 3000000, &mc.body, 0);
        float nf = 0;
        if (out.size() > 1000) {
            size_t k = out.size() / 5;
            std::nth_element(out.begin(), out.begin() + (long)k, out.end());
            out.resize(k);
            nf = median_of(out);
        } else {
            logf(&L, "  %-4s: too few voxels outside the body for a noise floor (%zu); using 0\n", mc.label(c).c_str(),
                 out.size());
        }
        rep.noiseFloor[c] = nf;
        logf(&L, "  %-4s: noise floor %.2f (median of lowest 20%% outside body, %zu samples)\n", mc.label(c).c_str(), nf,
             out.size());
    }

    // 2. reference tissue
    int rc = -1;
    bool musFound = false;
    float F = 0;
    int fatBin = -1;
    if (P.reference == "muscle") {
        rc = pick_ref_channel(mc, P.refChannel, {"T1", "PD", "T2", "FLAIR", "STIR"});
        if (up(mc.label(rc)) != up(P.refChannel))
            logf(&L, "  reference channel %s missing; using %s\n", P.refChannel.c_str(), mc.label(rc).c_str());
        rep.refChannel = mc.label(rc);
        std::vector<uint8_t> cand;
        size_t comp = 0;
        bool relaxed = false;
        std::string why;
        bool posterior = cfg.region == "spine";
        const int t2c = mc.index("T2");
        const bool haveT2c = t2c >= 0 && mc.has[t2c];
        const bool refIsT2 = up(mc.label(rc)) == "T2";
        bool t1Found = false;
        if (!(P.t2Muscle && refIsT2) && find_muscle(mc, rc, P, posterior, rep, cand, comp, F, fatBin, relaxed, why, tp)) {
            musFound = t1Found = true;
            mask_medians(mc, cand, comp, rc, P, rep, "muscle");
            if (relaxed) rep.qcPass = false;
        } else if (P.t2Muscle && haveT2c) {
            if (!refIsT2) logf(&L, "  %s muscle search failed (%s); trying the T2 muscle fallback\n", mc.label(rc).c_str(), why.c_str());
            std::string why2;
            const int fatRc = rc;
            float t2Mode = 0;
            if (find_muscle_t2(mc, t2c, P, posterior, rep, cand, comp, relaxed, why2, t2Mode, tp)) {
                musFound = true;
                rep.refChannel = mc.label(t2c);
                mask_medians(mc, cand, comp, t2c, P, rep, "muscle (T2 mode)");
                // channels with partial coverage (e.g. a dynamic T1 slab) that miss the muscle mask:
                // median over every body voxel in the T2 muscle band where the channel has data
                const float bLo = t2Mode * (1 - (float)P.halfw), bHi = t2Mode * (1 + (float)P.halfw);
                for (int c = 0; c < kNumChannels; c++) {
                    if (!mc.has[c] || c == t2c || rep.refRaw[c] > 0) continue;
                    std::vector<float> v;
                    for (size_t p = 0; p < N; p++) {
                        if (!mc.body.data[p]) continue;
                        float t = mc.ch[t2c].data[p], x = mc.ch[c].data[p];
                        if (!fin(t) || !fin(x)) continue;
                        t = std::max(0.f, t - rep.noiseFloor[t2c]);
                        if (t >= bLo && t <= bHi) v.push_back(std::max(0.f, x - rep.noiseFloor[c]));
                    }
                    if (v.size() > 50) {
                        rep.refRaw[c] = trimmed_median(v, P.trim, P.trimRounds);
                        logf(&L, "  %-4s: muscle median %.2f from the T2 muscle band where %s has data (%zu samples)\n",
                             mc.label(c).c_str(), rep.refRaw[c], mc.label(c).c_str(), v.size());
                    }
                }
                if (relaxed) rep.qcPass = false;
                rep.qcWarnings.push_back("muscle reference from the T2 mode (T2 muscle fallback)");
                // fat / muscle T1 QC from the T1 fat mode when one was found
                if (!refIsT2 && fatBin >= 0 && rep.refRaw[fatRc] > 0) rep.fatOverMuscleT1 = F / rep.refRaw[fatRc];
            } else {
                fall_back_to_percentile(mc, P, rep, why.empty() ? why2 : why + "; " + why2);
            }
        } else {
            fall_back_to_percentile(mc, P, rep, why);
        }
        if (t1Found) rep.fatOverMuscleT1 = (fatBin >= 0 && rep.refRaw[rc] > 0) ? F / rep.refRaw[rc] : 0.f;
    } else if (P.reference == "white_matter") {
        rc = pick_ref_channel(mc, P.refChannel, {"T1", "T1C", "T2", "FLAIR", "PD"});
        rep.refChannel = mc.label(rc);
        std::string n = up(mc.label(rc));
        bool t1like = n.compare(0, 2, "T1") == 0;
        std::vector<uint8_t> cand;
        size_t comp = 0;
        std::string why;
        if (find_white_matter(mc, rc, t1like, P, rep, cand, comp, why, tp)) mask_medians(mc, cand, comp, rc, P, rep, "white matter");
        else fall_back_to_percentile(mc, P, rep, why);
    } else {
        logf(&L, "  percentile reference (configured)\n");
        percentile_refs(mc, P, rep);
    }

    // 3. normalize
    for (int c = 0; c < kNumChannels; c++) {
        if (!mc.has[c]) continue;
        float Mc = rep.refRaw[c];
        if (!(Mc > 0)) {
            std::vector<float> s = sample_finite(mc.ch[c], 500000);
            float p99 = quantile(s, 0.99);
            Mc = std::max(1e-3f * p99, 1e-3f);
            logf(&L, "  %-4s: WARNING no reference value, using 0.1%% of P99 (%.3f)\n", mc.label(c).c_str(), Mc);
            rep.qcWarnings.push_back("no reference value for " + mc.label(c));
            rep.refRaw[c] = Mc;
            rep.qcPass = false;
        }
    }
    auto applyNorm = [&]() {
        for (int c = 0; c < kNumChannels; c++) {
            if (!mc.has[c]) { mc.norm[c] = VolumeF(); continue; }
            mc.norm[c].resize(nx, ny, nz, 0.f);
            mc.norm[c].ijk2lps = refv->ijk2lps;
            const float nf = rep.noiseFloor[c], inv = 1.0f / rep.refRaw[c];
            const float* src = mc.ch[c].data.data();
            float* dst = mc.norm[c].data.data();
            tp.parallel_for_range(0, (int64_t)N, [&](int64_t b, int64_t e) {
                for (int64_t p = b; p < e; p++) {
                    float v = src[p];
                    dst[p] = fin(v) ? std::max(0.f, v - nf) * inv : NAN;
                }
            }, 1 << 18);
        }
    };
    applyNorm();

    // 4. QC (muscle reference): CSF P99 on T2 in the canal (or the body) / muscle; fat / muscle
    const int t2 = mc.index("T2");
    const bool haveT2 = t2 >= 0 && mc.has[t2];
    bool csfOk = true, fatOk = true;
    if (musFound && P.qcCsf && haveT2) {
        std::string sl;
        std::shared_ptr<SpatialMasks> sm = get_spatial_masks(mc, cfg, &sl, &tp);
        L += sl;
        std::vector<float> v;
        size_t stride2 = 1;
        bool useCanal = sm && sm->canalFound;
        size_t cn = 0;
        if (useCanal)
            for (size_t p = 0; p < N; p++) cn += (sm->bits[p] & HB_CANAL) ? 1 : 0;
        if (useCanal) stride2 = std::max<size_t>(1, cn / 1000000);
        size_t cnt = 0;
        for (size_t p = 0; p < N; p++) {
            bool in = useCanal ? (sm->bits[p] & HB_CANAL) != 0 : (mc.body.data[p] != 0);
            if (!in) continue;
            if ((cnt++ % stride2) == 0 && fin(mc.norm[t2].data[p])) v.push_back(mc.norm[t2].data[p]);
            if (!useCanal && v.size() > 2000000) break;
        }
        rep.csfP99OverMuscleT2 = quantile(v, 0.99);
        logf(&L, "  QC: T2 P99 in %s = %.2f x muscle (expected %.0f-%.0f)\n", useCanal ? "canal" : "body",
             rep.csfP99OverMuscleT2, P.qcCsfLo, P.qcCsfHi);
        if (P.altT2 && useCanal && rep.csfP99OverMuscleT2 > 0) {
            float scale = (float)P.altRatio / rep.csfP99OverMuscleT2;
            rep.refRaw[t2] /= scale;
            logf(&L, "  alt_T2_reference enabled: T2 rescaled by %.3f so canal P99 = %.1f x muscle\n", scale, P.altRatio);
            applyNorm();
            rep.csfP99OverMuscleT2 = (float)P.altRatio;
            mc.spatial.reset();
        }
        csfOk = rep.csfP99OverMuscleT2 >= P.qcCsfLo && rep.csfP99OverMuscleT2 <= P.qcCsfHi;
        if (!csfOk) rep.qcWarnings.push_back("T2 P99 / muscle outside the expected range");
    }
    if (musFound && P.qcFat) {
        fatOk = rep.fatOverMuscleT1 >= P.qcFatLo && rep.fatOverMuscleT1 <= P.qcFatHi;
        logf(&L, "  QC: fat/muscle on %s = %.2f (expected %.1f-%.1f) -> %s; CSF/muscle T2 -> %s\n", mc.label(rc).c_str(),
             rep.fatOverMuscleT1, P.qcFatLo, P.qcFatHi, fatOk ? "ok" : "FLAG", csfOk ? "ok" : "FLAG");
        if (!fatOk) rep.qcWarnings.push_back("fat / muscle on " + mc.label(rc) + " outside the expected range");
    }
    if (P.reference == "percentile") {
        rep.qcApplicable = false;
        logf(&L, "  QC not applicable (percentile reference configured)\n");
    }
    rep.qcPass = rep.qcPass && csfOk && fatOk;
    if (rep.qcApplicable)
        logf(&L, "  QC %s (%.1f s)\n", rep.qcPass ? "PASS" : "FLAGGED for manual review of the reference ROI", tm.sec());
    {
        int nch = mc.count();
        if (mc.contrastUnknown || nch < 2) {
            rep.qcApplicable = false;
            rep.qcPass = true;
            rep.csfP99OverMuscleT2 = 0;
            rep.fatOverMuscleT1 = 0;
            logf(&L, "  QC not applicable (%s): the reference-ratio values above are not meaningful\n",
                 mc.contrastUnknown ? "unknown contrast, single fallback channel" : "single channel");
        }
    }
    return true;
}

}  // namespace dicom
