// mr_bone.cpp - MRI marrow / cortex detection and smooth bone field (see mr_bone.h).
#include "platform.h"
#include "mr_bone.h"

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <mutex>

#include "cpu_affinity.h"
#include "vol_morph.h"

namespace dicom {

namespace {

ThreadPool& tp_of(ThreadPool* p) { return p ? *p : global_pool(); }
inline bool fin(float v) { return v == v && v - v == 0.0f; }

void logf(std::string& log, const char* fmt, ...) DV_PRINTF_FORMAT(2, 3);
void logf(std::string& log, const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    log += buf;
}

// closing = erosion of the dilation (radius r mm), in place
void close_mm(std::vector<uint8_t>& m, const vm::Dims& d, const double sp[3], double r, ThreadPool* pool) {
    if (!(r > 0)) return;
    std::vector<uint8_t> t;
    vm::dilate_mm(m.data(), d, sp, r, t, pool);
    vm::erode_mm(t.data(), d, sp, r, m, pool);
}

size_t count_set(const std::vector<uint8_t>& m) {
    size_t c = 0;
    for (uint8_t x : m) c += x != 0;
    return c;
}

}  // namespace

bool mr_bone_detect(const MrBoneInputs& in, const MrBoneParams& p, MrBoneResult& out, std::string* err,
                    ThreadPool* pool) {
    auto t0 = std::chrono::steady_clock::now();
    out = MrBoneResult();
    std::string& L = out.log;
    const VolumeF* chans[4] = {in.t1, in.t2, in.fs, in.pd};
    const VolumeF* ref = nullptr;
    for (auto c : chans)
        if (c && !c->empty()) {
            ref = c;
            break;
        }
    if (!ref) {
        if (err) *err = "mr bone: no input channel";
        return false;
    }
    for (auto c : chans)
        if (c && (c->nx != ref->nx || c->ny != ref->ny || c->nz != ref->nz)) {
            if (err) *err = "mr bone: channels are not on one grid";
            return false;
        }
    if (in.body && (in.body->nx != ref->nx || in.body->ny != ref->ny || in.body->nz != ref->nz)) {
        if (err) *err = "mr bone: body mask is not on the channel grid";
        return false;
    }
    const bool hT1 = in.t1 && !in.t1->empty(), hT2 = in.t2 && !in.t2->empty(), hFS = in.fs && !in.fs->empty(),
               hPD = in.pd && !in.pd->empty();
    if (!hT1 && !hT2 && !hPD) {
        if (err) *err = "mr bone: needs T1, T2 or PD (a fat-suppressed channel alone cannot show fat)";
        return false;
    }
    if (!hT1 && !hFS && !p.allowT2Only) {
        if (err) *err = "mr bone: T2/PD without T1 or a fat-suppressed channel cannot separate fat from fluid";
        return false;
    }
    out.mode = std::string(hT1 ? "T1" : "") + (hT2 ? (hT1 ? "+T2" : "T2") : "") +
               (hPD ? ((hT1 || hT2) ? "+PD" : "PD") : "") + (hFS ? "+FS" : "");
    ThreadPool& tp = tp_of(pool);
    vm::Dims d(ref->nx, ref->ny, ref->nz);
    const size_t N = d.n();
    double sp[3];
    {
        Vec3 s = ref->spacing();
        sp[0] = s.x > 0 ? s.x : 1;
        sp[1] = s.y > 0 ? s.y : 1;
        sp[2] = s.z > 0 ? s.z : 1;
    }
    const double voxMm3 = sp[0] * sp[1] * sp[2];
    const float NaN = std::numeric_limits<float>::quiet_NaN();
    logf(L, "mr bone: channels %s, grid %dx%dx%d, voxel %.2f x %.2f x %.2f mm\n", out.mode.c_str(), d.nx, d.ny, d.nz,
         sp[0], sp[1], sp[2]);

    // ---- body, depth below the skin
    std::vector<uint8_t> body(N), fat(N), low(N), red(N);
    for (size_t q = 0; q < N; q++) body[q] = in.body ? (in.body->data[q] != 0) : 1;
    std::vector<float> depth2;
    bool haveSkin = false;
    if (in.body) {
        std::vector<uint8_t> nb(N);
        for (size_t q = 0; q < N; q++) nb[q] = body[q] ? 0 : 1;
        vm::edt_sq(nb.data(), d, sp, depth2, pool);
        haveSkin = count_set(nb) > 0;
    }
    // ---- adaptive FS fat threshold: the suppressed subcutaneous fat of this study
    double fsFat = p.fsFatHi;
    double refT1 = NaN, refFS = NaN;  // medians of the bright subcutaneous fat
    if (haveSkin) {
        const float s2 = (float)(p.subcutDepthMm * p.subcutDepthMm);
        std::vector<float> v, vt;
        for (size_t q = 0; q < N; q += 2) {
            if (!body[q] || depth2[q] > s2) continue;
            float fs = hFS ? in.fs->data[q] : 0.f;
            if (!fin(fs)) continue;
            bool bright;
            if (hT1)
                bright = fin(in.t1->data[q]) && in.t1->data[q] >= 1.25 * p.t1FatLo;
            else if (hT2)
                bright = fin(in.t2->data[q]) && in.t2->data[q] >= 1.25 * p.t2FatLo;
            else
                bright = fin(in.pd->data[q]) && in.pd->data[q] >= 1.25 * p.pdFatLo;
            if (!bright) continue;
            if (hFS) v.push_back(fs);
            if (hT1) vt.push_back(in.t1->data[q]);
        }
        if (vt.size() >= 500) {
            std::nth_element(vt.begin(), vt.begin() + (long)(vt.size() / 2), vt.end());
            refT1 = vt[vt.size() / 2];
        }
        if (v.size() >= 500) {
            std::nth_element(v.begin(), v.begin() + (long)(v.size() / 2), v.end());
            refFS = v[v.size() / 2];
            if (p.fsAdaptive) fsFat = std::min(p.fsFatCap, std::max(p.fsFatHi, p.fsAdaptK * refFS));
            logf(L, "  FS of subcutaneous fat: median %.2f (%zu samples) -> FS fat threshold %.2f\n", refFS,
                 v.size(), fsFat);
        }
        if (fin((float)refT1)) logf(L, "  T1 of subcutaneous fat: median %.2f\n", refT1);
    }
    out.refT1 = refT1;
    out.refFS = refFS;
    out.fsFatHiUsed = fsFat;

    // ---- 1. fat-like and low-signal masks
    tp.parallel_for_range(0, (int64_t)N, [&](int64_t b, int64_t e) {
        for (int64_t q = b; q < e; q++) {
            uint8_t bd = body[q];
            fat[q] = low[q] = red[q] = 0;
            if (!bd) continue;
            float t1 = hT1 ? in.t1->data[q] : NaN, t2 = hT2 ? in.t2->data[q] : NaN, fs = hFS ? in.fs->data[q] : NaN,
                  pd = hPD ? in.pd->data[q] : NaN;
            bool f = false;
            if (hT1) {
                if (fin(t1) && t1 >= p.t1FatLo) {
                    f = true;
                    if (hFS && fin(fs))
                        f = fs <= fsFat;
                    else if (hT2 && fin(t2))
                        f = t2 >= p.t2FatLo;
                    else if (hPD && fin(pd))
                        f = pd >= p.pdFatLo;
                }
            } else {
                float br = hT2 ? t2 : pd;
                double thr = hT2 ? p.t2FatLo : p.pdFatLo;
                if (fin(br) && br >= thr) {
                    if (hFS)
                        f = fin(fs) && fs <= fsFat;
                    else
                        f = true;  // allowT2Only
                }
            }
            fat[q] = f;
            int nfin = 0;
            bool lw = true;
            if (fin(t1)) nfin++, lw = lw && t1 <= p.lowHi;
            if (fin(t2)) nfin++, lw = lw && t2 <= p.lowHi;
            if (fin(pd)) nfin++, lw = lw && pd <= p.lowHi;
            if (fin(fs)) nfin++, lw = lw && fs <= p.fsLowHi;
            low[q] = (nfin > 0 && lw && !f) ? 1 : 0;
            // red-marrow-like (T1 redT1Lo..t1FatLo) and red/fat partial-volume mixtures (T1 above
            // that but FS too high for the fat rule); accepted only inside the marrow envelope
            if (hT1 && fin(t1) && t1 >= p.redT1Lo && !(hFS && fin(fs) && fs > p.redFsHi)) red[q] = 1;
        }
    }, 1 << 18);
    out.fatVoxels = (long long)count_set(fat);
    out.lowVoxels = (long long)count_set(low);
    logf(L, "  fat-like %.1f cm3, low-signal %.1f cm3\n", out.fatVoxels * voxMm3 / 1000, out.lowVoxels * voxMm3 / 1000);

    // ---- 2. depth below the skin and the outer (subcutaneous) fat layer
    std::vector<uint8_t> outer(N, 0);
    if (haveSkin) {
        const float s2 = (float)(p.subcutDepthMm * p.subcutDepthMm), t2 = (float)(p.skinTouchMm * p.skinTouchMm);
        std::vector<uint8_t> shallow(N);
        std::vector<size_t> seeds;
        for (size_t q = 0; q < N; q++) {
            shallow[q] = (fat[q] && depth2[q] <= s2) ? 1 : 0;
            if (shallow[q] && depth2[q] <= t2) seeds.push_back(q);
        }
        vm::flood_fill(shallow.data(), d, 6, seeds, outer.data(), 1, nullptr);
    } else {
        logf(L, "  no body surface in the grid: subcutaneous-fat test skipped\n");
    }
    out.outerFatVoxels = (long long)count_set(outer);
    logf(L, "  outer fat layer (depth <= %.0f mm, touching the skin): %.1f cm3\n", p.subcutDepthMm,
         out.outerFatVoxels * voxMm3 / 1000);

    // ---- candidate components
    std::vector<uint8_t> cand(N);
    for (size_t q = 0; q < N; q++) cand[q] = (fat[q] && !outer[q]) ? 1 : 0;
    const bool rays = p.rimMethod == MrRimMethod::Rays;
    std::vector<float> encl;
    if (rays) {
        // Directional enclosure: from every candidate voxel 26 rays walk through fat-like
        // voxels. A ray is "rimmed" when, within rimReachVox voxels after leaving the fat, it
        // meets a dark voxel (any channel <= rimDarkHi, not fat) AND that dark run is thin
        // (the ray leaves it within cortexMaxMm into non-dark body tissue): a cortex-like
        // shell, not a large dark region (air, coil fall-off, bowel gas). Rays that leave
        // the grid, or are still in fat after maxRayMm, are not counted; rays that leave the
        // body count as not rimmed. enclosure = rimmed / counted.
        std::vector<int8_t> code(N);
        tp.parallel_for_range(0, (int64_t)N, [&](int64_t b, int64_t e) {
            for (int64_t q = b; q < e; q++) {
                if (!body[q]) {
                    code[q] = 3;
                    continue;
                }
                if (fat[q]) {
                    code[q] = 1;
                    continue;
                }
                bool dk = false;
                for (const VolumeF* c : chans) {
                    if (!c || c->empty()) continue;
                    float v = c->data[q];
                    if (fin(v) && v <= p.rimDarkHi) dk = true;
                }
                code[q] = dk ? 2 : 0;
            }
        }, 1 << 18);
        int off[26][3];
        const int nd = vm::neighbour_offsets(26, off);
        int maxSteps[26], thinSteps[26];
        for (int o = 0; o < nd; o++) {
            double len = std::sqrt(std::pow(off[o][0] * sp[0], 2) + std::pow(off[o][1] * sp[1], 2) +
                                   std::pow(off[o][2] * sp[2], 2));
            maxSteps[o] = std::max(1, (int)std::ceil(p.maxRayMm / len));
            thinSteps[o] = std::max(1, (int)std::ceil(p.cortexMaxMm / len));
        }
        encl.assign(N, 0.f);
        const int reach = std::max(1, p.rimReachVox);
        tp.parallel_for(0, d.nz, [&](int64_t k) {
            for (int j = 0; j < d.ny; j++)
                for (int i = 0; i < d.nx; i++) {
                    size_t q0 = d.idx(i, j, (int)k);
                    if (!cand[q0]) continue;
                    int rimmed = 0, counted = 0;
                    for (int o = 0; o < nd; o++) {
                        int x = i, y = j, z = (int)k;
                        // 0 undecided, 1 rimmed, 2 not rimmed, 3 not counted
                        int res = 0, s = 0;
                        auto step = [&]() {
                            x += off[o][0];
                            y += off[o][1];
                            z += off[o][2];
                            return x >= 0 && y >= 0 && z >= 0 && x < d.nx && y < d.ny && z < d.nz;
                        };
                        // walk through fat
                        while (true) {
                            if (++s > maxSteps[o]) {
                                res = 3;
                                break;
                            }
                            if (!step()) {
                                res = 3;
                                break;
                            }
                            if (code[d.idx(x, y, z)] != 1) break;
                        }
                        if (res == 0) {
                            // look for a dark voxel among the next `reach` voxels
                            int r = 0;
                            bool found = false;
                            while (true) {
                                int c = code[d.idx(x, y, z)];
                                if (c == 2) {
                                    found = true;
                                    break;
                                }
                                if (c == 3) break;
                                if (++r >= reach) break;
                                if (!step()) {
                                    res = 3;
                                    break;
                                }
                            }
                            if (res == 0 && !found) res = 2;
                            if (res == 0) {
                                // the dark run must be thin
                                int t = 0;
                                while (res == 0) {
                                    if (!step()) {
                                        res = 3;
                                        break;
                                    }
                                    int c = code[d.idx(x, y, z)];
                                    if (c == 3) res = 2;
                                    else if (c != 2) res = 1;
                                    else if (++t >= thinSteps[o]) res = 2;
                                }
                            }
                        }
                        if (res == 1) rimmed++;
                        if (res == 1 || res == 2) counted++;
                    }
                    encl[q0] = counted ? (float)rimmed / (float)counted : 0.f;
                }
        });
        // the per-voxel enclosure is speckled (noise in the dark shell); average it over the
        // candidate fat with a normalized Gaussian (enclosureSigmaMm) and keep the voxels at
        // or above enclosureFrac
        std::vector<float> num(N), den(N);
        for (size_t q = 0; q < N; q++) {
            num[q] = cand[q] ? encl[q] : 0.f;
            den[q] = cand[q] ? 1.f : 0.f;
        }
        const double sv[3] = {p.enclosureSigmaMm / sp[0], p.enclosureSigmaMm / sp[1], p.enclosureSigmaMm / sp[2]};
        vm::gauss_separable(num, d, sv, vm::Boundary::Nearest, pool);
        vm::gauss_separable(den, d, sv, vm::Boundary::Nearest, pool);
        size_t ns = 0;
        for (size_t q = 0; q < N; q++) {
            float e = (cand[q] && den[q] > 1e-6f) ? num[q] / den[q] : 0.f;
            encl[q] = cand[q] ? e : 0.f;
            cand[q] = cand[q] && e >= p.enclosureFrac;
            ns += cand[q];
        }
        logf(L, "  ray enclosure (smoothed %.1f mm): %.1f cm3 of fat with enclosure >= %.2f\n", p.enclosureSigmaMm,
             ns * voxMm3 / 1000, p.enclosureFrac);
    }
    std::vector<int32_t> lab;
    int ncomp = 0;
    std::vector<int64_t> sizes;
    if (p.splitMm > 0) {
        std::vector<uint8_t> er;
        vm::erode_mm(cand.data(), d, sp, p.splitMm, er, pool);
        std::vector<int32_t> elab;
        int ne = vm::label_components(er.data(), d, 6, elab, nullptr, pool);
        vm::competitive_reconstruct(cand.data(), d, sp, 6, elab, lab);
        std::vector<uint8_t> rest(N);
        for (size_t q = 0; q < N; q++) rest[q] = (cand[q] && !lab[q]) ? 1 : 0;
        std::vector<int32_t> rl;
        int nr = vm::label_components(rest.data(), d, 6, rl, nullptr, pool);
        for (size_t q = 0; q < N; q++)
            if (rl[q]) lab[q] = ne + rl[q];
        ncomp = ne + nr;
        sizes.assign(ncomp + 1, 0);
        for (size_t q = 0; q < N; q++) sizes[lab[q]]++;
        sizes[0] = 0;
        logf(L, "  erosion split %.1f mm: %d cores, %d small remnants\n", p.splitMm, ne, nr);
    } else {
        ncomp = vm::label_components(cand.data(), d, 6, lab, &sizes, pool);
    }
    out.candidates = ncomp;
    // big components get a compact index
    std::vector<int32_t> big(ncomp + 1, -1);
    std::vector<int32_t> bigIds;
    for (int c = 1; c <= ncomp; c++)
        if ((double)sizes[c] * voxMm3 >= p.minMarrowMm3) {
            big[c] = (int32_t)bigIds.size();
            bigIds.push_back(c);
        }
    const size_t nb = bigIds.size();
    // dilated low-signal mask (rim reach)
    std::vector<uint8_t> lowD;
    if (p.rimReachVox > 1) {
        const double one[3] = {1, 1, 1};
        vm::dilate_mm(low.data(), d, one, p.rimReachVox - 1, lowD, pool);
        for (size_t q = 0; q < N; q++) lowD[q] = lowD[q] && body[q];
    } else {
        lowD = low;
    }
    std::vector<int64_t> shell(nb, 0), rim(nb, 0), contact(nb, 0);
    std::vector<double> enclSum(nb, 0.0);
    std::vector<float> minD2(nb, vm::kEdtInf);
    std::mutex mtx;
    tp.parallel_for_range(0, d.nz, [&](int64_t kb, int64_t ke) {
        std::vector<int64_t> sh(nb, 0), ri(nb, 0), co(nb, 0);
        std::vector<double> es(nb, 0.0);
        std::vector<float> md(nb, vm::kEdtInf);
        const size_t nxy = (size_t)d.nx * d.ny;
        for (int64_t k = kb; k < ke; k++)
            for (int j = 0; j < d.ny; j++)
                for (int i = 0; i < d.nx; i++) {
                    size_t q = d.idx(i, j, (int)k);
                    int32_t lq = lab[q];
                    if (lq && big[lq] >= 0) {
                        if (haveSkin) md[big[lq]] = std::min(md[big[lq]], depth2[q]);
                        if (rays) es[big[lq]] += encl[q];
                    }
                    int32_t seen[6];
                    int ns = 0;
                    auto visit = [&](size_t q2) {
                        int32_t l2 = lab[q2];
                        if (!l2 || l2 == lq || big[l2] < 0) return;
                        for (int s = 0; s < ns; s++)
                            if (seen[s] == l2) return;
                        seen[ns++] = l2;
                    };
                    if (i > 0) visit(q - 1);
                    if (i + 1 < d.nx) visit(q + 1);
                    if (j > 0) visit(q - d.nx);
                    if (j + 1 < d.ny) visit(q + d.nx);
                    if (k > 0) visit(q - nxy);
                    if (k + 1 < d.nz) visit(q + nxy);
                    for (int s = 0; s < ns; s++) {
                        int b = big[seen[s]];
                        sh[b]++;
                        ri[b] += lowD[q];
                        co[b] += outer[q];
                    }
                }
        std::lock_guard<std::mutex> lk(mtx);
        for (size_t b = 0; b < nb; b++) {
            shell[b] += sh[b];
            rim[b] += ri[b];
            contact[b] += co[b];
            enclSum[b] += es[b];
            minD2[b] = std::min(minD2[b], md[b]);
        }
    }, 2);
    // component medians of T1 and FS relative to the subcutaneous fat
    const bool testT1 = hT1 && fin((float)refT1) && refT1 > 0 && p.marrowT1MaxRel > 0;
    const bool testFS = hFS && fin((float)refFS) && refFS > 0 && p.marrowFsMinRel > 0;
    std::vector<double> medT1(nb, NaN), medFS(nb, NaN);
    if (testT1 || testFS) {
        std::vector<std::vector<float>> a1(nb), a2(nb);
        for (size_t q = 0; q < N; q++) {
            int32_t lq = lab[q];
            if (!lq || big[lq] < 0) continue;
            if (testT1 && fin(in.t1->data[q])) a1[big[lq]].push_back(in.t1->data[q]);
            if (testFS && fin(in.fs->data[q])) a2[big[lq]].push_back(in.fs->data[q]);
        }
        auto med = [&](std::vector<float>& v) -> double {
            if (v.empty()) return NaN;
            std::nth_element(v.begin(), v.begin() + (long)(v.size() / 2), v.end());
            return v[v.size() / 2];
        };
        for (size_t b = 0; b < nb; b++) {
            medT1[b] = med(a1[b]);
            medFS[b] = med(a2[b]);
        }
    }
    std::vector<uint8_t> isMarrow(ncomp + 1, 0);
    for (size_t b = 0; b < nb; b++) {
        MrBoneComponent mc;
        int c = bigIds[b];
        mc.voxels = sizes[c];
        mc.mm3 = sizes[c] * voxMm3;
        mc.rimFrac = shell[b] ? (double)rim[b] / shell[b] : 0;
        mc.enclosure = sizes[c] ? enclSum[b] / (double)sizes[c] : 0;
        mc.contactFrac = shell[b] ? (double)contact[b] / shell[b] : 0;
        mc.minDepthMm = haveSkin ? std::sqrt((double)minD2[b]) : -1;
        mc.marrow = (rays || mc.rimFrac >= p.rimFrac) && mc.contactFrac <= p.subcutContactFrac;
        if (testT1 && fin((float)medT1[b])) {
            mc.t1Rel = medT1[b] / refT1;
            if (mc.t1Rel > p.marrowT1MaxRel) mc.marrow = false;
        }
        if (testFS && fin((float)medFS[b])) {
            mc.fsRel = medFS[b] / refFS;
            if (mc.fsRel < p.marrowFsMinRel) mc.marrow = false;
        }
        isMarrow[c] = mc.marrow;
        out.marrowComponents += mc.marrow;
        out.components.push_back(mc);
    }
    std::sort(out.components.begin(), out.components.end(),
              [](const MrBoneComponent& a, const MrBoneComponent& b) { return a.voxels > b.voxels; });
    logf(L, "  %d %s components, %zu >= %.0f mm3, %d marrow (%s, contact <= %.2f)\n", ncomp,
         rays ? "enclosed-fat" : "fat", nb, p.minMarrowMm3, out.marrowComponents,
         rays ? "ray enclosure" : "boundary rim", p.subcutContactFrac);
    for (size_t i = 0; i < out.components.size() && i < 12; i++) {
        const MrBoneComponent& c = out.components[i];
        logf(L, "    comp %7.1f cm3  rim %.2f  enclosure %.2f  contact %.2f  T1/fat %.2f  FS/fat %.2f  depth %5.1f mm  %s\n",
             c.mm3 / 1000, c.rimFrac, c.enclosure, c.contactFrac, c.t1Rel, c.fsRel, c.minDepthMm,
             c.marrow ? "MARROW" : "-");
    }
    // field-of-view edge: small marrow components touching the coverage boundary (grid border or
    // a voxel where a used channel has no data) are enclosed-fat fragments cut by the field of view
    if (p.edgeKeepMm3 > 0 && out.marrowComponents > 0) {
        std::vector<uint8_t> touch(ncomp + 1, 0);
        auto covered = [&](size_t q) {
            for (const VolumeF* c : chans)
                if (c && !c->empty() && !fin(c->data[q])) return false;
            return true;
        };
        const size_t nxy = (size_t)d.nx * d.ny;
        for (int k = 0; k < d.nz; k++)
            for (int j = 0; j < d.ny; j++)
                for (int i = 0; i < d.nx; i++) {
                    size_t q = d.idx(i, j, k);
                    int32_t lq = lab[q];
                    if (!lq || !isMarrow[lq] || touch[lq]) continue;
                    bool t = i == 0 || j == 0 || k == 0 || i + 1 == d.nx || j + 1 == d.ny || k + 1 == d.nz;
                    if (!t) t = !covered(q - 1) || !covered(q + 1) || !covered(q - d.nx) || !covered(q + d.nx) ||
                                !covered(q - nxy) || !covered(q + nxy);
                    if (t) touch[lq] = 1;
                }
        for (int c = 1; c <= ncomp; c++)
            if (isMarrow[c] && touch[c] && (double)sizes[c] * voxMm3 < p.edgeKeepMm3) {
                isMarrow[c] = 0;
                out.edgeDropped++;
                out.edgeDroppedMm3 += (double)sizes[c] * voxMm3;
                out.marrowComponents--;
            }
        logf(L, "  field-of-view edge: %d marrow component(s) (%.1f cm3) touching the coverage boundary dropped "
                "(< %.1f cm3)\n", out.edgeDropped, out.edgeDroppedMm3 / 1000, p.edgeKeepMm3 / 1000);
    }
    std::vector<uint8_t> M(N);
    for (size_t q = 0; q < N; q++) M[q] = isMarrow[lab[q]];
    lab.clear();
    lab.shrink_to_fit();

    // geodesic growth of the marrow through fat-like / red-marrow-like voxels (not outer fat,
    // not low signal): the enclosure test keeps only the well-enclosed core of each marrow
    // cavity; this restores its periphery without crossing the dark cortex
    if (p.marrowGrowMm > 0) {
        const double smin = std::min(sp[0], std::min(sp[1], sp[2]));
        const int steps = (int)std::lround(p.marrowGrowMm / smin);
        std::vector<size_t> front;
        for (size_t q = 0; q < N; q++)
            if (M[q]) front.push_back(q);
        size_t grown = 0;
        const size_t nxy = (size_t)d.nx * d.ny;
        for (int it = 0; it < steps && !front.empty(); it++) {
            std::vector<size_t> next;
            for (size_t q : front) {
                int i = (int)(q % d.nx), j = (int)((q / d.nx) % d.ny), k = (int)(q / nxy);
                auto tryq = [&](size_t q2) {
                    if (M[q2] || !body[q2] || outer[q2] || low[q2] || !(fat[q2] || red[q2])) return;
                    M[q2] = 1;
                    next.push_back(q2);
                    grown++;
                };
                if (i > 0) tryq(q - 1);
                if (i + 1 < d.nx) tryq(q + 1);
                if (j > 0) tryq(q - d.nx);
                if (j + 1 < d.ny) tryq(q + d.nx);
                if (k > 0) tryq(q - nxy);
                if (k + 1 < d.nz) tryq(q + nxy);
            }
            front.swap(next);
        }
        logf(L, "  marrow grown %.1f mm through fat/red-marrow-like voxels: +%.1f cm3\n", p.marrowGrowMm,
             grown * voxMm3 / 1000);
    }
    // marrow envelope: per marrow component the holes per slice (three orientations) and in 3-D,
    // then the closing of gaps <= envelopeCloseMm and a 3-D hole fill; red-marrow-like and fat
    // voxels inside it join the marrow
    std::vector<uint8_t> env = M;
    if (p.fillSlices) {
        std::vector<int32_t> cl;
        std::vector<int64_t> cs;
        int nc = vm::label_components(M.data(), d, 26, cl, &cs, pool);
        std::vector<int> bb((size_t)(nc + 1) * 6);
        for (int c = 1; c <= nc; c++) {
            int* b = &bb[(size_t)c * 6];
            b[0] = d.nx; b[1] = d.ny; b[2] = d.nz; b[3] = b[4] = b[5] = -1;
        }
        for (int k = 0; k < d.nz; k++)
            for (int j = 0; j < d.ny; j++)
                for (int i = 0; i < d.nx; i++) {
                    int32_t c = cl[d.idx(i, j, k)];
                    if (!c) continue;
                    int* b = &bb[(size_t)c * 6];
                    b[0] = std::min(b[0], i); b[1] = std::min(b[1], j); b[2] = std::min(b[2], k);
                    b[3] = std::max(b[3], i); b[4] = std::max(b[4], j); b[5] = std::max(b[5], k);
                }
        size_t filled = 0;
        std::mutex fm;
        tp.parallel_for(1, (int64_t)nc + 1, [&](int64_t c) {
            const int* b = &bb[(size_t)c * 6];
            // one voxel of padding: cavities open to the component's bounding box stay open
            const int x0 = b[0] - 1, y0 = b[1] - 1, z0 = b[2] - 1;
            vm::Dims sd(b[3] - b[0] + 3, b[4] - b[1] + 3, b[5] - b[2] + 3);
            std::vector<uint8_t> sub(sd.n(), 0);
            for (int k = 1; k + 1 < sd.nz; k++)
                for (int j = 1; j + 1 < sd.ny; j++)
                    for (int i = 1; i + 1 < sd.nx; i++)
                        sub[sd.idx(i, j, k)] = cl[d.idx(x0 + i, y0 + j, z0 + k)] == (int32_t)c;
            std::vector<uint8_t> orig = sub;
            for (int ax = 0; ax < 3; ax++) vm::fill_holes_2d(sub.data(), sd, ax, nullptr);
            vm::fill_holes_3d(sub.data(), sd, nullptr);
            std::lock_guard<std::mutex> lk(fm);
            for (int k = 1; k + 1 < sd.nz; k++)
                for (int j = 1; j + 1 < sd.ny; j++)
                    for (int i = 1; i + 1 < sd.nx; i++) {
                        size_t s2 = sd.idx(i, j, k);
                        if (!sub[s2] || orig[s2]) continue;
                        size_t q = d.idx(x0 + i, y0 + j, z0 + k);
                        if (!env[q] && body[q]) {
                            env[q] = 1;
                            filled++;
                        }
                    }
        });
        out.fillAddedMm3 = filled * voxMm3;
        logf(L, "  marrow fill (per component, slices in 3 orientations and 3-D): +%.1f cm3 in %d component(s)\n",
             out.fillAddedMm3 / 1000, nc);
    }
    {
        std::vector<uint8_t> f = env;
        close_mm(env, d, sp, p.envelopeCloseMm, pool);
        for (size_t q = 0; q < N; q++) env[q] = env[q] || f[q];
    }
    vm::fill_holes_3d(env.data(), d, pool);
    size_t added = 0;
    for (size_t q = 0; q < N; q++) {
        env[q] = env[q] || M[q];
        if (env[q] && !M[q] && !low[q] && body[q] && (fat[q] || red[q])) {
            M[q] = 1;
            added++;
        }
    }
    logf(L, "  marrow envelope %.1f cm3 (gaps <= %.1f mm closed); %.1f cm3 red-marrow-like / fat voxels added inside it\n",
         count_set(env) * voxMm3 / 1000, p.envelopeCloseMm, added * voxMm3 / 1000);

    // ---- 3. cortex: the dark rim outside the marrow envelope (study-adaptive threshold) plus a
    // minimum shell
    std::vector<uint8_t> cort(N, 0);
    {
        // dark thresholds per channel (T1, T2, FS, PD)
        double thr[4];
        for (int c = 0; c < 4; c++) {
            thr[c] = c == 2 ? p.fsLowHi : p.lowHi;
            if (!chans[c] || chans[c]->empty()) {
                thr[c] = 0;
                continue;
            }
            if (!p.rimAdaptive) continue;
            std::vector<float> v;
            size_t stride = std::max<size_t>(1, N / 2000000);
            for (size_t q = 0; q < N; q += stride)
                if (body[q] && fin(chans[c]->data[q])) v.push_back(chans[c]->data[q]);
            if (v.size() < 1000) continue;
            size_t kq = (size_t)std::min<double>((double)v.size() - 1, p.rimDarkPct / 100.0 * (double)v.size());
            std::nth_element(v.begin(), v.begin() + (long)kq, v.end());
            double P = v[kq];
            thr[c] = std::max(thr[c], P + p.rimAdaptFrac * (1.0 - P));
        }
        for (int c = 0; c < 4; c++) out.rimThr[c] = thr[c];
        logf(L, "  cortex dark threshold (x reference)%s: T1 %.2f, T2 %.2f, FS %.2f, PD %.2f\n",
             p.rimAdaptive ? " (adaptive)" : "", thr[0], thr[1], thr[2], thr[3]);
        std::vector<float> de;
        vm::edt_sq(env.data(), d, sp, de, pool);
        const float c2 = (float)(p.cortexMaxMm * p.cortexMaxMm);
        std::vector<uint8_t> shellM(N, 0);
        tp.parallel_for_range(0, (int64_t)N, [&](int64_t b, int64_t e) {
            for (int64_t q = b; q < e; q++) {
                if (!body[q] || env[q] || fat[q] || de[q] > c2) continue;
                int nfin = 0;
                bool dk = true;
                for (int c = 0; c < 4 && dk; c++) {
                    if (!chans[c] || chans[c]->empty()) continue;
                    float v = chans[c]->data[q];
                    if (!fin(v)) continue;
                    nfin++;
                    dk = v <= thr[c];
                }
                shellM[q] = (nfin > 0 && dk) ? 1 : 0;
            }
        }, 1 << 18);
        // inner layer: shell voxels 6-adjacent to the envelope
        std::vector<uint8_t> adj(N, 0);
        std::vector<size_t> seeds;
        const size_t nxy = (size_t)d.nx * d.ny;
        auto envAdj = [&](size_t q, int i, int j, int k) {
            return (i > 0 && env[q - 1]) || (i + 1 < d.nx && env[q + 1]) || (j > 0 && env[q - d.nx]) ||
                   (j + 1 < d.ny && env[q + d.nx]) || (k > 0 && env[q - nxy]) || (k + 1 < d.nz && env[q + nxy]);
        };
        for (int k = 0; k < d.nz; k++)
            for (int j = 0; j < d.ny; j++)
                for (int i = 0; i < d.nx; i++) {
                    size_t q = d.idx(i, j, k);
                    if (!shellM[q]) continue;
                    if (envAdj(q, i, j, k)) {
                        adj[q] = 1;
                        seeds.push_back(q);
                    }
                }
        vm::flood_fill(shellM.data(), d, 26, seeds, cort.data(), 1, nullptr);
        if (p.cortexOpen) {
            std::vector<uint8_t> op = cort;
            vm::open_box2(op, d, pool);
            for (size_t q = 0; q < N; q++) op[q] = op[q] || (cort[q] && adj[q]);
            std::fill(cort.begin(), cort.end(), 0);
            vm::flood_fill(op.data(), d, 26, seeds, cort.data(), 1, nullptr);
        }
        if (p.cortexMinMm3 > 0) {
            std::vector<int32_t> cl;
            std::vector<int64_t> cs;
            vm::label_components(cort.data(), d, 26, cl, &cs, pool);
            for (size_t q = 0; q < N; q++)
                if (cl[q] && (double)cs[cl[q]] * voxMm3 < p.cortexMinMm3) cort[q] = 0;
        }
        size_t rimV = count_set(cort), shellV = 0;
        // minimum shell: minShellVox 6-neighbour layers around the marrow envelope (inside the body)
        if (p.minShellVox > 0) {
            std::vector<uint8_t> grown = env;
            for (int it = 0; it < p.minShellVox; it++) {
                std::vector<uint8_t> nx2 = grown;
                tp.parallel_for(0, d.nz, [&](int64_t k) {
                    for (int j = 0; j < d.ny; j++)
                        for (int i = 0; i < d.nx; i++) {
                            size_t q = d.idx(i, j, (int)k);
                            if (grown[q] || !body[q]) continue;
                            bool a = (i > 0 && grown[q - 1]) || (i + 1 < d.nx && grown[q + 1]) ||
                                     (j > 0 && grown[q - d.nx]) || (j + 1 < d.ny && grown[q + d.nx]) ||
                                     (k > 0 && grown[q - nxy]) || (k + 1 < d.nz && grown[q + nxy]);
                            if (a) nx2[q] = 1;
                        }
                });
                grown.swap(nx2);
            }
            for (size_t q = 0; q < N; q++)
                if (grown[q] && !env[q] && !cort[q]) {
                    cort[q] = 1;
                    shellV++;
                }
        }
        out.shellMm3 = shellV * voxMm3;
        logf(L, "  cortex: dark rim %.1f cm3 (within %.1f mm, connected to the envelope), minimum shell +%.1f cm3\n",
             rimV * voxMm3 / 1000, p.cortexMaxMm, out.shellMm3 / 1000);
    }

    // ---- 4. bone envelope and field
    std::vector<uint8_t> benv(N);
    for (size_t q = 0; q < N; q++) benv[q] = (M[q] || cort[q]) ? 1 : 0;
    close_mm(benv, d, sp, p.boneCloseMm, pool);
    vm::fill_holes_3d(benv.data(), d, pool);
    for (size_t q = 0; q < N; q++) benv[q] = benv[q] || M[q] || cort[q];

    auto toLabel = [&](const std::vector<uint8_t>& m, LabelVolume& o) {
        o.resize(d.nx, d.ny, d.nz, 0);
        o.ijk2lps = ref->ijk2lps;
        std::memcpy(o.data.data(), m.data(), N);
    };
    toLabel(M, out.marrow);
    toLabel(cort, out.cortex);
    toLabel(benv, out.envelope);
    toLabel(env, out.marrowEnvelope);
    out.field.resize(d.nx, d.ny, d.nz, 0.f);
    out.field.ijk2lps = ref->ijk2lps;
    for (size_t q = 0; q < N; q++) out.field.data[q] = benv[q] ? 1.f : 0.f;
    double sig[3] = {p.sigmaMm / sp[0], p.sigmaMm / sp[1], p.sigmaMm / sp[2]};
    vm::gauss_separable(out.field.data, d, sig, vm::Boundary::Nearest, pool);

    // ---- 5. outline
    std::vector<uint8_t> ol(N, 0);
    {
        const size_t nxy = (size_t)d.nx * d.ny;
        tp.parallel_for(0, d.nz, [&](int64_t k) {
            for (int j = 0; j < d.ny; j++)
                for (int i = 0; i < d.nx; i++) {
                    size_t q = d.idx(i, j, (int)k);
                    if (!benv[q]) continue;
                    bool b = (i > 0 && !benv[q - 1]) || (i + 1 < d.nx && !benv[q + 1]) ||
                             (j > 0 && !benv[q - d.nx]) || (j + 1 < d.ny && !benv[q + d.nx]) ||
                             (k > 0 && !benv[q - nxy]) || (k + 1 < d.nz && !benv[q + nxy]);
                    ol[q] = b;
                }
        });
    }
    toLabel(ol, out.outline);
    out.marrowMm3 = count_set(M) * voxMm3;
    out.cortexMm3 = count_set(cort) * voxMm3;
    out.envelopeMm3 = count_set(benv) * voxMm3;
    out.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    logf(L, "  marrow %.1f cm3, cortex %.1f cm3, bone envelope %.1f cm3 (%.2f s)\n", out.marrowMm3 / 1000,
         out.cortexMm3 / 1000, out.envelopeMm3 / 1000, out.seconds);
    return true;
}

}  // namespace dicom
