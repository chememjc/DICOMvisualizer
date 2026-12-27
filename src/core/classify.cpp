// classify.cpp - multi-channel box classifier (GPU + CPU), label morphology, component
// cleanup, class statistics and histograms.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <mutex>

#include "bone_pipeline.h"
#include "compute_policy.h"
#include "gpu_kernels.h"
#include "proc_util.h"
#include "segment.h"
#include "spatial.h"
#include "vol_morph.h"

namespace dicom {

using namespace pu;

static_assert(gpu::kClassifyChannels == kNumChannels, "GPU classifier row layout must match kNumChannels");

namespace {

// Rows in descending priority. Ranges are re-indexed from config channel slots to
// MultiChannel slots by channel name; ranges on channels absent from the data are dropped
// (unconstrained). Disabled classes produce no row.
std::vector<gpu::ClassRowGpu> build_rows(const TissueConfig& cfg, const MultiChannel& mc, bool useHints, bool canalOk,
                                         int minPresent, int nChannels) {
    std::vector<const TissueClass*> cl;
    for (auto& c : cfg.classes)
        if (c.enabled && c.assignedBy.empty()) cl.push_back(&c);   // assigned_by: not a range class
    std::stable_sort(cl.begin(), cl.end(), [](const TissueClass* a, const TissueClass* b) {
        if (a->priority != b->priority) return a->priority > b->priority;
        return a->id < b->id;
    });
    std::vector<gpu::ClassRowGpu> rows;
    for (const TissueClass* c0 : cl) {
        TissueClass cm = class_in_mc_slots(*c0, cfg, mc);
        const TissueClass* c = &cm;
        gpu::ClassRowGpu r;
        std::memset(&r, 0, sizeof r);
        r.id = c->id;
        for (int ch = 0; ch < kNumChannels; ch++) {
            r.hasRange[ch] = c->hasRange[ch] ? 1 : 0;
            r.lo[ch] = range_lo_open(c->lo[ch]) ? -3.0e38f : c->lo[ch];
            r.hi[ch] = range_hi_open(c->hi[ch]) ? 3.0e38f : c->hi[ch];
        }
        int nc = 0;
        for (int ch = 0; ch < kNumChannels; ch++) nc += c->hasRange[ch] ? 1 : 0;
        r.minPresent = (uint8_t)std::max(0, std::min(std::min(minPresent, nc), nChannels));
        if (c->allowSingleChannel) r.minPresent = std::min<uint8_t>(r.minPresent, 1);
        uint16_t rq = 0, fb = 0;
        if (useHints && hint_bits_for(*c, rq, fb)) {
            if (!canalOk) {   // no spine masks: only the body and the MRI bone hints can be honoured
                rq &= (uint16_t)(HB_BODY | kBoneHintBits);
                fb &= (uint16_t)(HB_BODY | kBoneHintBits);
            }
            if (mc.bone.empty() && c->assignedBy.empty()) {   // no MRI bone detection: bone hints are ignored
                rq &= (uint16_t)~kBoneHintBits;
                fb &= (uint16_t)~kBoneHintBits;
            }
            if (c->id != 0) rq |= HB_BODY;   // every tissue class lives inside the (hole-filled) body
            r.reqBits = rq;
            r.forbBits = fb;
        } else if (useHints && c->id != 0) {
            r.reqBits = HB_BODY;
        }
        rows.push_back(r);
    }
    return rows;
}

inline bool row_match(const gpu::ClassRowGpu& r, const float v[kNumChannels], uint16_t hint) {
    if ((hint & r.reqBits) != r.reqBits) return false;
    if (hint & r.forbBits) return false;
    int present = 0;
    for (int c = 0; c < kNumChannels; c++) {
        if (!r.hasRange[c]) continue;
        float x = v[c];
        if (x != x) continue;
        present++;
        if (x < r.lo[c] || x > r.hi[c]) return false;
    }
    return present >= r.minPresent;
}

void classify_cpu(const float* const norm[kNumChannels], const uint16_t* hint, size_t n,
                  const std::vector<gpu::ClassRowGpu>& rows, uint8_t* labels, ThreadPool& tp) {
    const float nanv = NAN;
    tp.parallel_for_range(0, (int64_t)n, [&](int64_t b, int64_t e) {
        for (int64_t p = b; p < e; p++) {
            float v[kNumChannels];
            for (int c = 0; c < kNumChannels; c++) v[c] = norm[c] ? norm[c][p] : nanv;
            uint16_t h = hint ? hint[p] : 0;
            uint8_t lab = 0;
            for (const auto& r : rows)
                if (row_match(r, v, h)) { lab = (uint8_t)r.id; break; }
            labels[p] = lab;
        }
    }, 1 << 18);
}

// Opening step (see segment.h docs): voxel keeps its label if all 6 neighbours agree
// ("core"); non-core voxels adopt the majority label of their core neighbours (ties ->
// lowest label), or keep their label if no core neighbour exists.
void label_open_cpu(const uint8_t* in, int nx, int ny, int nz, uint8_t* out, ThreadPool& tp) {
    std::vector<uint8_t> core((size_t)nx * ny * nz);
    const size_t sy = nx, sz = (size_t)nx * ny;
    tp.parallel_for(0, nz, [&](int64_t k) {
        for (int j = 0; j < ny; j++)
            for (int i = 0; i < nx; i++) {
                size_t p = (size_t)k * sz + (size_t)j * sy + i;
                uint8_t l = in[p];
                bool same = true;
                if (i > 0) same = same && in[p - 1] == l;
                if (i + 1 < nx) same = same && in[p + 1] == l;
                if (j > 0) same = same && in[p - sy] == l;
                if (j + 1 < ny) same = same && in[p + sy] == l;
                if (k > 0) same = same && in[p - sz] == l;
                if (k + 1 < nz) same = same && in[p + sz] == l;
                core[p] = same ? l : 255;
            }
    });
    tp.parallel_for(0, nz, [&](int64_t k) {
        for (int j = 0; j < ny; j++)
            for (int i = 0; i < nx; i++) {
                size_t p = (size_t)k * sz + (size_t)j * sy + i;
                if (core[p] != 255) { out[p] = core[p]; continue; }
                uint8_t cl[6];
                int nc = 0;
                if (i > 0 && core[p - 1] != 255) cl[nc++] = core[p - 1];
                if (i + 1 < nx && core[p + 1] != 255) cl[nc++] = core[p + 1];
                if (j > 0 && core[p - sy] != 255) cl[nc++] = core[p - sy];
                if (j + 1 < ny && core[p + sy] != 255) cl[nc++] = core[p + sy];
                if (k > 0 && core[p - sz] != 255) cl[nc++] = core[p - sz];
                if (k + 1 < nz && core[p + sz] != 255) cl[nc++] = core[p + sz];
                if (!nc) { out[p] = in[p]; continue; }
                int bestc = 0;
                uint8_t bestl = 0;
                for (int a = 0; a < nc; a++) {
                    int c = 0;
                    for (int b = 0; b < nc; b++) c += cl[b] == cl[a];
                    if (c > bestc || (c == bestc && cl[a] < bestl)) { bestc = c; bestl = cl[a]; }
                }
                out[p] = bestl;
            }
    });
}


// 3-D majority (mode) filter on labels, radius r (cube). Ties keep the centre label if it is
// among the winners, otherwise the lowest label.
void label_majority(LabelVolume& lab, int r, ThreadPool& tp) {
    const int nx = lab.nx, ny = lab.ny, nz = lab.nz;
    std::vector<uint8_t> out(lab.size());
    const size_t sy = nx, sz = (size_t)nx * ny;
    const uint8_t* in = lab.data.data();
    tp.parallel_for(0, nz, [&](int64_t k) {
        std::vector<uint16_t> cnt(256);
        for (int j = 0; j < ny; j++)
            for (int i = 0; i < nx; i++) {
                size_t p = (size_t)k * sz + (size_t)j * sy + i;
                uint8_t c = in[p];
                if (i > 0 && j > 0 && k > 0 && i + 1 < nx && j + 1 < ny && k + 1 < nz && in[p - 1] == c && in[p + 1] == c &&
                    in[p - sy] == c && in[p + sy] == c && in[p - sz] == c && in[p + sz] == c) {
                    out[p] = c;   // interior fast path
                    continue;
                }
                int k0 = std::max(0, (int)k - r), k1 = std::min(nz - 1, (int)k + r), j0 = std::max(0, j - r),
                    j1 = std::min(ny - 1, j + r), i0 = std::max(0, i - r), i1 = std::min(nx - 1, i + r);
                uint8_t seen[343];
                int ns = 0;
                for (int kk = k0; kk <= k1; kk++)
                    for (int jj = j0; jj <= j1; jj++)
                        for (int ii = i0; ii <= i1; ii++) {
                            uint8_t l = in[(size_t)kk * sz + (size_t)jj * sy + ii];
                            if (!cnt[l]) seen[ns++] = l;
                            cnt[l]++;
                        }
                int best = -1;
                uint8_t bl = c;
                for (int a = 0; a < ns; a++) {
                    uint8_t l = seen[a];
                    int v = cnt[l];
                    if (v > best || (v == best && l != bl && (l == c || (bl != c && l < bl)))) { best = v; bl = l; }
                }
                for (int a = 0; a < ns; a++) cnt[seen[a]] = 0;
                out[p] = bl;
            }
    });
    lab.data.swap(out);
}

// Remove connected components (same label, 6-connectivity) smaller than minVox.
void component_cleanup(LabelVolume& lab, const std::vector<int>& minVoxBy, ThreadPool& tp) {
    const int nx = lab.nx, ny = lab.ny, nz = lab.nz;
    const size_t N = lab.size(), sy = nx, sz = (size_t)nx * ny;
    std::vector<int32_t> parent(N);
    auto find = [&](int32_t a) {
        while (parent[a] != a) { parent[a] = parent[parent[a]]; a = parent[a]; }
        return a;
    };
    // slab-parallel union-find: each slab is processed independently, then boundaries merged
    int nslab = std::max(1, std::min(tp.size(), nz / 4));
    std::vector<int> zb(nslab + 1);
    for (int s = 0; s <= nslab; s++) zb[s] = (int)((int64_t)nz * s / nslab);
    tp.parallel_for(0, nslab, [&](int64_t s) {
        for (int k = zb[s]; k < zb[s + 1]; k++)
            for (int j = 0; j < ny; j++)
                for (int i = 0; i < nx; i++) {
                    size_t p = (size_t)k * sz + (size_t)j * sy + i;
                    parent[p] = (int32_t)p;
                    uint8_t l = lab.data[p];
                    if (i > 0 && lab.data[p - 1] == l) { int32_t a = find((int32_t)p), b = find((int32_t)(p - 1)); if (a != b) parent[std::max(a, b)] = std::min(a, b); }
                    if (j > 0 && lab.data[p - sy] == l) { int32_t a = find((int32_t)p), b = find((int32_t)(p - sy)); if (a != b) parent[std::max(a, b)] = std::min(a, b); }
                    if (k > zb[s] && lab.data[p - sz] == l) { int32_t a = find((int32_t)p), b = find((int32_t)(p - sz)); if (a != b) parent[std::max(a, b)] = std::min(a, b); }
                }
    });
    for (int s = 1; s < nslab; s++) {
        int k = zb[s];
        for (int j = 0; j < ny; j++)
            for (int i = 0; i < nx; i++) {
                size_t p = (size_t)k * sz + (size_t)j * sy + i;
                if (lab.data[p] == lab.data[p - sz]) {
                    int32_t a = find((int32_t)p), b = find((int32_t)(p - sz));
                    if (a != b) parent[std::max(a, b)] = std::min(a, b);
                }
            }
    }
    std::vector<int32_t> cnt(N, 0);
    for (size_t p = 0; p < N; p++) cnt[find((int32_t)p)]++;
    std::vector<uint8_t> removed(N, 0);
    size_t nrem = 0;
    for (size_t p = 0; p < N; p++)
        if (lab.data[p] != 0 && cnt[find((int32_t)p)] < minVoxBy[lab.data[p]]) { removed[p] = 1; nrem++; }
    if (!nrem) return;
    // reassign removed voxels by iterative neighbour majority
    for (int it = 0; it < 6 && nrem; it++) {
        std::vector<std::pair<size_t, uint8_t>> upd;
        for (size_t p = 0; p < N; p++) {
            if (!removed[p]) continue;
            int i = (int)(p % nx), j = (int)((p / nx) % ny), k = (int)(p / sz);
            uint8_t cl[6];
            int nc = 0;
            auto add = [&](bool ok, size_t q) { if (ok && !removed[q]) cl[nc++] = lab.data[q]; };
            add(i > 0, p - 1); add(i + 1 < nx, p + 1); add(j > 0, p - sy); add(j + 1 < ny, p + sy);
            add(k > 0, p - sz); add(k + 1 < nz, p + sz);
            if (!nc) continue;
            int bc = 0; uint8_t bl = 0;
            for (int a = 0; a < nc; a++) {
                int c = 0;
                for (int b = 0; b < nc; b++) c += cl[b] == cl[a];
                if (c > bc || (c == bc && cl[a] < bl)) { bc = c; bl = cl[a]; }
            }
            upd.push_back({p, bl});
        }
        for (auto& u : upd) { lab.data[u.first] = u.second; removed[u.first] = 0; nrem--; }
    }
    for (size_t p = 0; p < N; p++)
        if (removed[p]) lab.data[p] = 0;
}

// 6-connected components of the voxels with key[p] != 0 (neighbours join when their keys are
// equal). root[p] = representative index (fully compressed); voxels with key 0 get -1.
void key_components(const std::vector<uint8_t>& key, int nx, int ny, int nz, std::vector<int32_t>& root,
                    ThreadPool& tp) {
    const size_t N = key.size(), sy = nx, sz = (size_t)nx * ny;
    root.assign(N, -1);
    auto find = [&](int32_t a) {
        while (root[a] != a) { root[a] = root[root[a]]; a = root[a]; }
        return a;
    };
    auto unite = [&](size_t p, size_t q) {
        int32_t a = find((int32_t)p), b = find((int32_t)q);
        if (a != b) root[std::max(a, b)] = std::min(a, b);
    };
    int nslab = std::max(1, std::min(tp.size(), nz / 4));
    std::vector<int> zb(nslab + 1);
    for (int s = 0; s <= nslab; s++) zb[s] = (int)((int64_t)nz * s / nslab);
    tp.parallel_for(0, nslab, [&](int64_t s) {
        for (int k = zb[s]; k < zb[s + 1]; k++)
            for (int j = 0; j < ny; j++)
                for (int i = 0; i < nx; i++) {
                    size_t p = (size_t)k * sz + (size_t)j * sy + i;
                    uint8_t l = key[p];
                    if (!l) continue;
                    root[p] = (int32_t)p;
                    if (i > 0 && key[p - 1] == l) unite(p, p - 1);
                    if (j > 0 && key[p - sy] == l) unite(p, p - sy);
                    if (k > zb[s] && key[p - sz] == l) unite(p, p - sz);
                }
    });
    for (int s = 1; s < nslab; s++) {
        int k = zb[s];
        for (int j = 0; j < ny; j++)
            for (int i = 0; i < nx; i++) {
                size_t p = (size_t)k * sz + (size_t)j * sy + i;
                if (key[p] && key[p] == key[p - sz]) unite(p, p - sz);
            }
    }
    for (size_t p = 0; p < N; p++)
        if (root[p] >= 0) root[p] = find((int32_t)p);
}

}  // namespace

void classify_release_gpu_cache() { gpu::release_classify_cache(); }

SegmentOptions resolve_segment_options(const SegmentOptions& opt, const TissueConfig& cfg, std::string* source) {
    SegmentOptions r = opt;
    const SegmentDefaults& d = cfg.segment;
    std::string src;
    auto pick_i = [&](const char* name, int& v, int preset, int def) {
        const char* from = "cli";
        if (v < 0) {
            if (preset >= 0) { v = preset; from = "preset"; }
            else { v = def; from = "default"; }
        }
        char b[96];
        std::snprintf(b, sizeof b, "%s%s=%d (%s)", src.empty() ? "" : ", ", name, v, from);
        src += b;
    };
    auto pick_d = [&](const char* name, double& v, double preset, double def) {
        const char* from = "cli";
        if (v < 0) {
            if (preset >= 0) { v = preset; from = "preset"; }
            else { v = def; from = "default"; }
        }
        char b[96];
        std::snprintf(b, sizeof b, "%s%s=%g (%s)", src.empty() ? "" : ", ", name, v, from);
        src += b;
    };
    pick_i("morphOpenRadius", r.morphOpenRadius, d.morphOpenRadius, kDefaultMorphOpenRadius);
    pick_i("majorityRadius", r.majorityRadius, d.majorityRadius, kDefaultMajorityRadius);
    pick_d("minComponentMm3", r.minComponentMm3, d.minComponentMm3, kDefaultMinComponentMm3);
    pick_d("componentFrac", r.componentFrac, d.componentFrac, kDefaultComponentFrac);
    pick_i("minPresentChannels", r.minPresentChannels, d.minPresentChannels, kDefaultMinPresentChannels);
    if (source) *source = src;
    return r;
}

size_t apply_connectivity_rules(const MultiChannel& mc, const TissueConfig& cfg, LabelVolume& labels,
                                const uint16_t* hint, bool useHints, bool canalOk, int minPresent, std::string* log,
                                ThreadPool* pool) {
    ThreadPool& tp = pool ? *pool : global_pool();
    std::vector<const TissueClass*> rules;
    for (const auto& c : cfg.classes)
        if (c.enabled && c.connectivity.enabled && c.id != 0) rules.push_back(&c);
    if (rules.empty() || labels.empty()) return 0;
    std::stable_sort(rules.begin(), rules.end(), [](const TissueClass* a, const TissueClass* b) {
        if (a->priority != b->priority) return a->priority > b->priority;
        return a->id < b->id;
    });
    const size_t N = labels.size();
    const float* norm[kNumChannels] = {nullptr, nullptr, nullptr, nullptr};
    int nChannels = 0;
    for (int c = 0; c < kNumChannels; c++)
        if (mc.has[c] && mc.norm[c].size() == N) { norm[c] = mc.norm[c].data.data(); nChannels++; }
    std::vector<gpu::ClassRowGpu> rows = build_rows(cfg, mc, useHints && hint, canalOk, minPresent, nChannels);
    const double vox = std::fabs(labels.ijk2lps.det3());
    size_t total = 0;
    std::vector<uint8_t> key(N);
    std::vector<int32_t> root;
    for (const TissueClass* rc : rules) {
        const ConnectivityRule& R = rc->connectivity;
        bool inWith[256] = {false};
        for (const auto& w : R.with)
            if (const TissueClass* t = cfg.byName(w))
                if (t->id != rc->id) inWith[t->id] = true;
        const uint8_t cid = (uint8_t)rc->id;
        // classes with a mesh_field range: voxels that match the class ranges except the field
        // (partial volume just outside the half-maximum surface) connect the union without counting
        const int fch = rc->meshField.empty() ? -1 : mc.index(rc->meshField);
        const bool connectors = fch >= 0 && rc->hasRange[fch] && norm[fch];
        auto connector = [&](size_t p) {
            float fv = norm[fch][p];
            if (fv == fv && fv >= rc->lo[fch] && fv <= rc->hi[fch]) return false;
            for (int c = 0; c < kNumChannels; c++) {
                if (!rc->hasRange[c] || c == fch || !norm[c]) continue;
                float v = norm[c][p];
                if (!(v == v && v >= rc->lo[c] && v <= rc->hi[c])) return false;
            }
            return true;
        };
        size_t nCls = 0;
        for (size_t p = 0; p < N; p++) {
            uint8_t l = labels.data[p];
            key[p] = (l == cid || inWith[l] || (connectors && connector(p))) ? 1 : 0;
            nCls += l == cid;
        }
        if (!nCls) continue;
        key_components(key, labels.nx, labels.ny, labels.nz, root, tp);
        // per component: union, class and "with" voxel counts (keyed by root index)
        std::vector<int32_t> roots;
        std::vector<int64_t> cntAll, cntCls, cntWith;
        // re-encode root[] in place as component slots: the representative is the smallest index
        // of its component, so it is visited first; slot s is stored as -(s + 2), -1 = not in mask
        for (size_t p = 0; p < N; p++) {
            int32_t r = root[p];
            if (r == -1) continue;
            int32_t s;
            if ((size_t)r == p) {
                s = (int32_t)roots.size();
                roots.push_back(r);
                cntAll.push_back(0);
                cntCls.push_back(0);
                cntWith.push_back(0);
                root[p] = -(s + 2);
            } else {
                root[p] = root[(size_t)r];
                s = -root[p] - 2;
            }
            cntAll[(size_t)s]++;
            if (labels.data[p] == cid) cntCls[(size_t)s]++;
            else if (inWith[labels.data[p]]) cntWith[(size_t)s]++;
        }
        std::vector<uint8_t> keep(roots.size(), 0);
        size_t nKeep = 0, nDrop = 0;
        double keptMm3 = 0;
        for (size_t s = 0; s < roots.size(); s++) {
            if (!cntCls[s]) continue;
            double all = (double)cntAll[s] * vox, cls = (double)cntCls[s] * vox, wth = (double)cntWith[s] * vox;
            bool ok = all >= R.minComponentMm3 && cls >= R.minClassMm3 &&
                      (double)cntCls[s] >= R.minFraction * (double)cntAll[s] && wth >= R.requireWithMm3;
            keep[s] = ok;
            if (ok) { nKeep++; keptMm3 += cls; }
            else nDrop++;
        }
        int fb = 0;
        if (!R.fallback.empty())
            if (const TissueClass* f = cfg.byName(R.fallback)) fb = f->id;
        std::atomic<size_t> moved{0};
        tp.parallel_for_range(0, (int64_t)N, [&](int64_t b, int64_t e) {
            size_t mv = 0;
            for (int64_t p = b; p < e; p++) {
                if (labels.data[p] != cid) continue;
                if (keep[(size_t)(-root[(size_t)p] - 2)]) continue;
                float v[kNumChannels];
                for (int c = 0; c < kNumChannels; c++) v[c] = norm[c] ? norm[c][p] : NAN;
                uint16_t h = hint ? hint[p] : 0;
                uint8_t lab = 0;
                for (const auto& r : rows) {
                    if (r.id == cid) continue;
                    if (row_match(r, v, h)) { lab = (uint8_t)r.id; break; }
                }
                if (!lab) lab = (uint8_t)fb;
                labels.data[p] = lab;
                mv++;
            }
            moved += mv;
        }, 1 << 18);
        total += moved;
        logf(log, "classify: connectivity rule of %s: %zu component(s) kept (%.1f cm3), %zu rejected; %zu voxels (%.1f cm3) re-classified\n",
             rc->name.c_str(), nKeep, keptMm3 / 1000.0, nDrop, (size_t)moved, (double)moved * vox / 1000.0);
    }
    return total;
}

// Spatial-hint gate of the classification rows: the field band and the field fallback only give
// a class where its row would accept the voxel's hint bits (e.g. inside the body).
struct HintGate {
    const uint16_t* hint = nullptr;
    uint16_t req[256] = {0}, forb[256] = {0};
    HintGate(const uint16_t* h, const std::vector<gpu::ClassRowGpu>& rows) : hint(h) {
        for (const auto& r : rows)
            if (r.id >= 0 && r.id < 256) req[r.id] = r.reqBits, forb[r.id] = r.forbBits;
    }
    bool ok(int id, size_t p) const {
        if (!hint) return true;
        const uint16_t b = hint[p];
        return (b & req[id]) == req[id] && !(b & forb[id]);
    }
};

static size_t apply_field_band(const MultiChannel& mc, const TissueConfig& cfg, LabelVolume& labels,
                               const HintGate& gate, std::string* log, ThreadPool& tp);
static size_t apply_field_fallback(const MultiChannel& mc, const TissueConfig& cfg, LabelVolume& labels,
                                   const HintGate& gate, std::string* log, ThreadPool& tp);

bool classify(const MultiChannel& mc, const TissueConfig& cfg, LabelVolume& labels, const SegmentOptions& opt0,
              std::string* log, std::string* err, ThreadPool* pool) {
    Timer total;
    std::string optSrc;
    const SegmentOptions opt = resolve_segment_options(opt0, cfg, &optSrc);
    logf(log, "classify options: %s\n", optSrc.c_str());
    ThreadPool& tp = pool ? *pool : global_pool();
    const VolumeF* ref = nullptr;
    const float* norm[kNumChannels] = {nullptr, nullptr, nullptr, nullptr};
    for (int c = 0; c < kNumChannels; c++)
        if (mc.has[c] && !mc.norm[c].empty()) {
            norm[c] = mc.norm[c].data.data();
            if (!ref) ref = &mc.norm[c];
        }
    if (!ref) {
        if (err) *err = "classify: no normalized channels (run normalize_channels first)";
        return false;
    }
    for (int c = 0; c < kNumChannels; c++)
        if (norm[c] && mc.norm[c].size() != ref->size()) {
            if (err) *err = "classify: channel grids differ";
            return false;
        }
    const size_t N = ref->size();
    int nChannels = 0;
    for (int c = 0; c < kNumChannels; c++) nChannels += norm[c] ? 1 : 0;
    SegmentTiming tmg;
    // spatial hints
    std::shared_ptr<SpatialMasks> sm;
    Timer t;
    if (opt.applySpatialHints) {
        sm = get_spatial_masks(mc, cfg, log, &tp);
    }
    tmg.spatialSec = t.sec();
    bool canalOk = sm && sm->canalFound;
    const uint16_t* hint = (sm && sm->bits.size() == N) ? sm->bits.data() : nullptr;
    std::vector<gpu::ClassRowGpu> rows = build_rows(cfg, mc, opt.applySpatialHints && hint, canalOk, opt.minPresentChannels, nChannels);
    if (opt.applySpatialHints && !canalOk && cfg_uses_spine_hints(cfg))
        logf(log, "classify: anatomical masks unavailable (canal not found) - spatial hints other than 'body' ignored\n");
    for (int c = 0; c < kNumChannels; c++)
        if (norm[c]) {
            long long miss = 0;
            for (size_t p = 0; p < N; p += 7) miss += fin(norm[c][p]) ? 0 : 1;
            tmg.missingVoxels[c] = miss * 7;
            if (miss)
                logf(log, "classify: channel %s has no data for ~%.1f%% of voxels; class ranges on it are unconstrained there\n",
                     mc.label(c).c_str(), 100.0 * (double)miss * 7.0 / (double)N);
        }
    labels.nx = ref->nx; labels.ny = ref->ny; labels.nz = ref->nz;
    labels.ijk2lps = ref->ijk2lps;
    labels.data.resize(N);
    t.reset();
    bool g = false;
    // hint bits for the GPU: it only needs them through the row table
    if (opt.useGpu && use_gpu_for(Kernel::Classify, N, N * 5)) {
        uint64_t key = 1469598103934665603ULL;   // cache key from pointers/sizes
        for (int c = 0; c < kNumChannels; c++) key = (key ^ (uint64_t)(uintptr_t)norm[c]) * 1099511628211ULL;
        key = (key ^ N) * 1099511628211ULL;
        g = gpu::classify(norm, hint, N, rows.data(), (int)rows.size(), labels.data.data(), key, &tmg.gpuKernelMs);
    }
    if (!g) classify_cpu(norm, hint, N, rows, labels.data.data(), tp);
    tmg.boxSec = t.sec();
    tmg.usedGpu = g;
    const HintGate gate(opt.applySpatialHints ? hint : nullptr, rows);
    apply_field_band(mc, cfg, labels, gate, log, tp);
    if (opt.applyConnectivity)
        apply_connectivity_rules(mc, cfg, labels, hint, opt.applySpatialHints && hint, canalOk, opt.minPresentChannels, log, &tp);
    apply_field_fallback(mc, cfg, labels, gate, log, tp);

    // post_filter false (tissue.h): remember the classified voxels of those classes
    bool keepCls[256] = {false};
    bool anyKeep = false;
    // (only while the class's spatial hint is in effect: a bone hint without a usable MRI bone
    // detection is ignored, and the unrestricted class is post-filtered like the others)
    for (const auto& c : cfg.classes)
        if (c.enabled && !c.postFilter && c.id > 0 && !(is_bone_hint(c.spatial) && mc.bone.size() != N))
            keepCls[c.id] = anyKeep = true;
    std::vector<uint8_t> keepLab;
    if (anyKeep && (opt.morphOpenRadius > 0 || opt.majorityRadius > 0 || opt.minComponentMm3 > 0 ||
                    opt.componentFrac > 0 || opt.minComponentVoxels > 1)) {
        keepLab.assign(N, 0);
        tp.parallel_for(0, (int64_t)labels.nz, [&](int64_t k) {
            const size_t a = (size_t)k * labels.nx * labels.ny, b = a + (size_t)labels.nx * labels.ny;
            for (size_t p = a; p < b; p++)
                if (keepCls[labels.data[p]]) keepLab[p] = labels.data[p];
        });
    }
    t.reset();
    if (opt.morphOpenRadius > 0) {
        std::vector<uint8_t> tmpv(N);
        for (int r = 0; r < opt.morphOpenRadius; r++) {
            bool gm = opt.useGpu && use_gpu_for(Kernel::Classify, N, N * 3) &&
                      gpu::label_open(labels.data.data(), labels.nx, labels.ny, labels.nz, tmpv.data());
            if (!gm) label_open_cpu(labels.data.data(), labels.nx, labels.ny, labels.nz, tmpv.data(), tp);
            labels.data.swap(tmpv);
        }
    }
    if (opt.majorityRadius > 0) label_majority(labels, std::min(3, opt.majorityRadius), tp);
    tmg.morphSec = t.sec();
    t.reset();
    {
        double voxMm3 = std::fabs(labels.ijk2lps.det3());
        std::vector<size_t> hist = label_histogram(labels);
        std::vector<int> minVox(256, 0);
        bool any = false;
        for (int l = 1; l < 256; l++) {
            double mm3 = std::max(opt.minComponentMm3, opt.componentFrac * (double)hist[l] * voxMm3);
            long long v = std::max<long long>(opt.minComponentVoxels, (long long)std::ceil(mm3 / std::max(1e-9, voxMm3)));
            minVox[l] = (int)std::min<long long>(v, 1 << 30);
            any = any || minVox[l] > 1;
        }
        if (any) component_cleanup(labels, minVox, tp);
    }
    tmg.componentSec = t.sec();
    if (!keepLab.empty()) {
        std::atomic<size_t> restored{0};
        tp.parallel_for(0, (int64_t)labels.nz, [&](int64_t k) {
            const size_t a = (size_t)k * labels.nx * labels.ny, b = a + (size_t)labels.nx * labels.ny;
            size_t loc = 0;
            for (size_t p = a; p < b; p++)
                if (keepLab[p] && labels.data[p] != keepLab[p]) {
                    labels.data[p] = keepLab[p];
                    loc++;
                }
            restored += loc;
        });
        logf(log, "classify: %.2f cm3 of post_filter=false classes restored after the post-filters\n",
             restored.load() * std::fabs(labels.ijk2lps.det3()) / 1000.0);
    }
    // MRI bone detection: marrow / cortex masks override and refine the bone classes (after the
    // post-filters, so a one-voxel cortex survives)
    if (mc.bone.size() == N) {
        MrBoneSettings bs;
        std::string be;
        if (mr_bone_settings(cfg, bs, &be) && bs.classes)
            apply_mr_bone_classes(mc, cfg, labels, sm && sm->bits.size() == N ? &sm->bits : nullptr, log);
    }
    tmg.totalSec = total.sec();
    logf(log, "classify (%s): spatial %.2f s, box %.3f s%s, morphology %.3f s, components %.3f s, total %.2f s\n",
         g ? "GPU" : "CPU", tmg.spatialSec, tmg.boxSec,
         g ? (std::string(" (kernel ") + std::to_string(tmg.gpuKernelMs) + " ms)").c_str() : "", tmg.morphSec,
         tmg.componentSec, tmg.totalSec);
    if (opt.timing) *opt.timing = tmg;
    return true;
}

// field_band_mm classes (tissue.h): deep candidates (class ranges without the mesh_field channel)
// get the class; the field range then only shapes the boundary band.
static size_t apply_field_band(const MultiChannel& mc, const TissueConfig& cfg, LabelVolume& labels,
                               const HintGate& gate, std::string* log, ThreadPool& tp) {
    const size_t N = labels.size();
    size_t total = 0;
    int prio[256];
    for (int i = 0; i < 256; i++) prio[i] = -1;
    for (const auto& c : cfg.classes)
        if (c.enabled) prio[c.id] = c.priority;
    const int nx = labels.nx, ny = labels.ny, nz = labels.nz;
    for (const auto& c : cfg.classes) {
        if (!c.enabled || !(c.fieldBandMm > 0)) continue;
        const int fieldCh = c.meshField.empty() ? -1 : mc.index(c.meshField);
        if (fieldCh < 0 || !mc.has[fieldCh] || !c.hasRange[fieldCh]) continue;   // no field constraint
        bool anyRange = false;
        for (int k = 0; k < kNumChannels; k++)
            if (c.hasRange[k] && k != fieldCh && mc.has[k] && mc.norm[k].size() == N) anyRange = true;
        if (!anyRange) continue;
        Timer tc;
        bool inU[256] = {false};   // the bone: this class, its connectivity partners, classes on the same field
        inU[c.id] = true;
        for (const auto& w : c.connectivity.with)
            if (const TissueClass* t = cfg.byName(w)) inU[t->id] = true;
        for (const auto& t : cfg.classes)
            if (t.enabled && !t.meshField.empty() && mc.index(t.meshField) == fieldCh) inU[t.id] = true;
        auto cand = [&](size_t p) {
            uint8_t l = labels.data[p];
            if (l == c.id || (l && prio[l] >= c.priority) || !gate.ok(c.id, p)) return false;
            for (int q = 0; q < kNumChannels; q++) {
                if (!c.hasRange[q] || q == fieldCh || !mc.has[q] || mc.norm[q].size() != N) continue;
                float v = mc.norm[q].data[p];
                if (!(v == v && v >= c.lo[q] && v <= c.hi[q])) return false;
            }
            return true;
        };
        // bounding box of the union (class + with classes + candidates), padded by the band
        int lo[3] = {nx, ny, nz}, hi[3] = {-1, -1, -1};
        std::mutex mu;
        tp.parallel_for(0, nz, [&](int64_t k) {
            int l0[3] = {nx, ny, nz}, h0[3] = {-1, -1, -1};
            for (int j = 0; j < ny; j++)
                for (int i = 0; i < nx; i++) {
                    size_t p = ((size_t)k * ny + j) * nx + i;
                    if (!inU[labels.data[p]] && !cand(p)) continue;
                    int x[3] = {i, j, (int)k};
                    for (int a = 0; a < 3; a++) { l0[a] = std::min(l0[a], x[a]); h0[a] = std::max(h0[a], x[a]); }
                }
            if (h0[0] < 0) return;
            std::lock_guard<std::mutex> g(mu);
            for (int a = 0; a < 3; a++) { lo[a] = std::min(lo[a], l0[a]); hi[a] = std::max(hi[a], h0[a]); }
        });
        if (hi[0] < 0) continue;
        Vec3 sv = labels.spacing();
        const double sp[3] = {sv.x > 0 ? sv.x : 1, sv.y > 0 ? sv.y : 1, sv.z > 0 ? sv.z : 1};
        const int n3[3] = {nx, ny, nz};
        for (int a = 0; a < 3; a++) {
            int pad = (int)std::ceil(c.fieldBandMm / sp[a]) + 1;
            lo[a] = std::max(0, lo[a] - pad);
            hi[a] = std::min(n3[a] - 1, hi[a] + pad);
        }
        const int sx = hi[0] - lo[0] + 1, sy = hi[1] - lo[1] + 1, sz = hi[2] - lo[2] + 1;
        const size_t M = (size_t)sx * sy * sz;
        auto gidx = [&](int i, int j, int k) { return ((size_t)(k + lo[2]) * ny + (j + lo[1])) * nx + (i + lo[0]); };
        std::vector<uint8_t> U(M), C(M);
        tp.parallel_for(0, sz, [&](int64_t k) {
            for (int j = 0; j < sy; j++)
                for (int i = 0; i < sx; i++) {
                    size_t q = ((size_t)k * sy + j) * sx + i, p = gidx(i, j, (int)k);
                    C[q] = cand(p) ? 1 : 0;
                    U[q] = (inU[labels.data[p]] || C[q]) ? 1 : 0;
                }
        });
        // filled union (cavities and per-slice holes in all orientations) and its exterior
        vm::Dims d(sx, sy, sz);
        std::vector<uint8_t> F = U;
        vm::fill_holes_3d(F.data(), d, &tp);
        for (int a = 0; a < 3; a++) {
            std::vector<uint8_t> g = U;
            vm::fill_holes_2d(g.data(), d, a, &tp);
            for (size_t q = 0; q < M; q++) F[q] |= g[q];
        }
        for (size_t q = 0; q < M; q++) F[q] = F[q] ? 0 : 1;   // exterior
        std::vector<float> d2;
        std::atomic<size_t> filled{0};
        const double vox = std::fabs(labels.ijk2lps.det3()) / 1000.0;
        {
            vm::edt_sq(F.data(), d, sp, d2, &tp);
            const float b2 = (float)(c.fieldBandMm * c.fieldBandMm);
            tp.parallel_for(0, sz, [&](int64_t k) {
                size_t loc = 0;
                for (int j = 0; j < sy; j++)
                    for (int i = 0; i < sx; i++) {
                        size_t q = ((size_t)k * sy + j) * sx + i;
                        if (!C[q] || d2[q] <= b2) continue;
                        labels.data[gidx(i, j, (int)k)] = (uint8_t)c.id;
                        C[q] = 0;
                        loc++;
                    }
                filled += loc;
            });
            logf(log, "field band %s: %.2f cm3 deeper than %.1f mm inside the bone re-labelled (%s range applies at "
                      "the boundary only; %.2f s)\n",
                 c.name.c_str(), filled.load() * vox, c.fieldBandMm, c.meshField.c_str(), tc.sec());
        }
        total += filled.load();
    }
    return total;
}

// field_fallback (tissue.h), after the connectivity rules: voxels in the class ranges except a
// failed mesh_field range, near the accepted bone, get the fallback class.
static size_t apply_field_fallback(const MultiChannel& mc, const TissueConfig& cfg, LabelVolume& labels,
                                   const HintGate& gate, std::string* log, ThreadPool& tp) {
    const size_t N = labels.size();
    size_t total = 0;
    int prio[256];
    for (int i = 0; i < 256; i++) prio[i] = -1;
    for (const auto& c : cfg.classes)
        if (c.enabled) prio[c.id] = c.priority;
    const int nx = labels.nx, ny = labels.ny, nz = labels.nz;
    Vec3 sv = labels.spacing();
    const double sp[3] = {sv.x > 0 ? sv.x : 1, sv.y > 0 ? sv.y : 1, sv.z > 0 ? sv.z : 1};
    const double spMax = std::max(sp[0], std::max(sp[1], sp[2]));
    // partial-volume layer: two voxels along the coarsest axis (thick slices smear bone across
    // two slices; a narrower layer leaves 150-700 HU partial-volume voxels as contrast-enhanced)
    const double pvMm = 2.0 * spMax;
    auto active = [&](const TissueClass& c, int& fieldCh) {
        const TissueClass* fb = c.fieldFallback.empty() ? nullptr : cfg.byName(c.fieldFallback);
        fieldCh = c.meshField.empty() ? -1 : mc.index(c.meshField);
        return c.enabled && fb && fb->enabled && fieldCh >= 0 && mc.has[fieldCh] && c.hasRange[fieldCh] &&
               mc.norm[fieldCh].size() == N;
    };
    // the distance map to the bone union is shared by the classes with the same union (the
    // fallback class is never part of it, so the union does not change between them)
    double nearAll = 0;
    for (const auto& c : cfg.classes) {
        int fc;
        if (active(c, fc)) nearAll = std::max(nearAll, std::max(c.fieldBandMm, pvMm));
    }
    bool cacheU[256] = {false};
    bool cached = false;
    int lo[3] = {nx, ny, nz}, hi[3] = {-1, -1, -1};
    std::vector<uint8_t> Bn;
    std::vector<float> d2;
    for (const auto& c : cfg.classes) {
        int fieldCh = -1;
        if (!active(c, fieldCh)) continue;
        const TissueClass* fb = cfg.byName(c.fieldFallback);
        Timer tc;
        bool inU[256] = {false};
        inU[c.id] = true;
        for (const auto& w : c.connectivity.with)
            if (const TissueClass* t = cfg.byName(w)) inU[t->id] = true;
        for (const auto& t : cfg.classes)
            if (t.enabled && !t.meshField.empty() && mc.index(t.meshField) == fieldCh) inU[t.id] = true;
        const double nearMm = std::max(c.fieldBandMm, pvMm);
        const bool reuse = cached && std::memcmp(inU, cacheU, sizeof(inU)) == 0;
        if (!reuse) {
            // bounding box of the union, padded by the largest fallback distance
            std::memcpy(cacheU, inU, sizeof(inU));
            cached = false;
            lo[0] = nx; lo[1] = ny; lo[2] = nz;
            hi[0] = hi[1] = hi[2] = -1;
            std::mutex mu;
            tp.parallel_for(0, nz, [&](int64_t k) {
                int l0[3] = {nx, ny, nz}, h0[3] = {-1, -1, -1};
                for (int j = 0; j < ny; j++)
                    for (int i = 0; i < nx; i++) {
                        if (!inU[labels.data[((size_t)k * ny + j) * nx + i]]) continue;
                        int x[3] = {i, j, (int)k};
                        for (int a = 0; a < 3; a++) { l0[a] = std::min(l0[a], x[a]); h0[a] = std::max(h0[a], x[a]); }
                    }
                if (h0[0] < 0) return;
                std::lock_guard<std::mutex> g(mu);
                for (int a = 0; a < 3; a++) { lo[a] = std::min(lo[a], l0[a]); hi[a] = std::max(hi[a], h0[a]); }
            });
            if (hi[0] < 0) continue;
            const int n3[3] = {nx, ny, nz};
            for (int a = 0; a < 3; a++) {
                int pad = (int)std::ceil(nearAll / sp[a]) + 1;
                lo[a] = std::max(0, lo[a] - pad);
                hi[a] = std::min(n3[a] - 1, hi[a] + pad);
            }
        }
        const int sx = hi[0] - lo[0] + 1, sy = hi[1] - lo[1] + 1, sz = hi[2] - lo[2] + 1;
        const size_t M = (size_t)sx * sy * sz;
        auto gidx = [&](int i, int j, int k) { return ((size_t)(k + lo[2]) * ny + (j + lo[1])) * nx + (i + lo[0]); };
        if (!reuse) {
            Bn.assign(M, 0);
            tp.parallel_for(0, sz, [&](int64_t k) {
                for (int j = 0; j < sy; j++)
                    for (int i = 0; i < sx; i++) Bn[((size_t)k * sy + j) * sx + i] = inU[labels.data[gidx(i, j, (int)k)]];
            });
            vm::edt_sq(Bn.data(), vm::Dims(sx, sy, sz), sp, d2, &tp);
            cached = true;
        }
        const float n2 = (float)(nearMm * nearMm);
        std::atomic<size_t> fell{0};
        tp.parallel_for(0, sz, [&](int64_t k) {
            size_t loc = 0;
            for (int j = 0; j < sy; j++)
                for (int i = 0; i < sx; i++) {
                    size_t q = ((size_t)k * sy + j) * sx + i;
                    if (Bn[q] || d2[q] > n2) continue;
                    size_t p = gidx(i, j, (int)k);
                    uint8_t l = labels.data[p];
                    if ((l && prio[l] >= c.priority) || !gate.ok(fb->id, p)) continue;
                    float fv = mc.norm[fieldCh].data[p];
                    if (fv == fv && fv >= c.lo[fieldCh] && fv <= c.hi[fieldCh]) continue;   // field range passed
                    bool ok = true;
                    for (int ch = 0; ch < kNumChannels && ok; ch++) {
                        if (!c.hasRange[ch] || ch == fieldCh || !mc.has[ch] || mc.norm[ch].size() != N) continue;
                        float v = mc.norm[ch].data[p];
                        ok = v == v && v >= c.lo[ch] && v <= c.hi[ch];
                    }
                    if (!ok) continue;
                    labels.data[p] = (uint8_t)fb->id;
                    loc++;
                }
            fell += loc;
        });
        logf(log, "field fallback %s: %.2f cm3 in the %s range outside the %s surface (within %.1f mm of the bone) "
                  "-> %s (%.2f s)\n",
             c.name.c_str(), fell.load() * std::fabs(labels.ijk2lps.det3()) / 1000.0, c.name.c_str(),
             c.meshField.c_str(), nearMm, fb->name.c_str(), tc.sec());
        total += fell.load();
    }
    return total;
}

size_t apply_mr_bone_classes(const MultiChannel& mc, const TissueConfig& cfg, LabelVolume& labels,
                             const std::vector<uint16_t>* hintBits, std::string* log) {
    MrBoneSettings s;
    std::string e;
    if (!mr_bone_settings(cfg, s, &e)) {
        logf(log, "mr bone classes: invalid settings (%s)\n", e.c_str());
        return 0;
    }
    const size_t N = labels.size();
    if (mc.bone.size() != N || !N) return 0;
    const TissueClass* mcls = s.marrowClass.empty() ? nullptr : cfg.byName(s.marrowClass);
    const TissueClass* ccls = s.cortexClass.empty() ? nullptr : cfg.byName(s.cortexClass);
    if (mcls && !mcls->enabled) mcls = nullptr;
    if (ccls && !ccls->enabled) ccls = nullptr;
    if (!mcls && !ccls) {
        logf(log, "mr bone classes: the preset has no marrow or cortex class\n");
        return 0;
    }
    bool keep[256] = {false};
    for (const auto& n : s.keepClasses)
        if (const TissueClass* t = cfg.byName(n)) keep[t->id] = true;
    const uint8_t mid = mcls ? (uint8_t)mcls->id : 0, cid = ccls ? (uint8_t)ccls->id : 0;
    // re-classification rows without the marrow / cortex classes (refine)
    int nChannels = 0;
    const float* norm[kNumChannels] = {nullptr, nullptr, nullptr, nullptr};
    for (int c = 0; c < kNumChannels; c++)
        if (mc.has[c] && mc.norm[c].size() == N) {
            norm[c] = mc.norm[c].data.data();
            nChannels++;
        }
    const SegmentOptions so = resolve_segment_options(SegmentOptions(), cfg);
    const uint16_t* hint = hintBits && hintBits->size() == N ? hintBits->data() : nullptr;
    std::shared_ptr<SpatialMasks> sm = mc.spatial;
    bool canalOk = sm && sm->canalFound;
    std::vector<gpu::ClassRowGpu> rows = build_rows(cfg, mc, hint != nullptr, canalOk, so.minPresentChannels, nChannels);
    size_t toMarrow = 0, toCortex = 0, refined = 0;
    const bool haveBody = mc.body.size() == N;
    // distance to the bone envelope (refine only marrow-class voxels farther than refine_mm)
    std::vector<float> d2;
    if (s.refine && s.refineMm > 0 && mcls) {
        std::vector<uint8_t> env(N);
        for (size_t p = 0; p < N; p++) env[p] = mc.bone.data[p] ? 1 : 0;
        Vec3 sv = labels.spacing();
        const double sp[3] = {sv.x > 0 ? sv.x : 1, sv.y > 0 ? sv.y : 1, sv.z > 0 ? sv.z : 1};
        vm::edt_sq(env.data(), vm::Dims(labels.nx, labels.ny, labels.nz), sp, d2, nullptr);
    }
    const float r2 = (float)(s.refineMm * s.refineMm);
    // refine only when the detection covers a fair part of the range-based marrow class
    bool refine = s.refine;
    if (refine && mcls) {
        size_t rangeMarrow = 0, space = 0;
        for (size_t p = 0; p < N; p++) {
            rangeMarrow += labels.data[p] == mid;
            space += mc.bone.data[p] == kBoneMarrow || mc.bone.data[p] == kBoneMarrowSpace;
        }
        if ((double)space < s.refineMinRatio * (double)rangeMarrow) {
            refine = false;
            logf(log, "mr bone classes: detected marrow space %.1f cm3 < %.2f x the %s class (%.1f cm3): no refinement\n",
                 space * std::fabs(labels.ijk2lps.det3()) / 1000.0, s.refineMinRatio, mcls->name.c_str(),
                 rangeMarrow * std::fabs(labels.ijk2lps.det3()) / 1000.0);
        }
    }
    for (size_t p = 0; p < N; p++) {
        uint8_t l = labels.data[p], b = mc.bone.data[p];
        if (keep[l]) continue;
        if (haveBody && !mc.body.data[p]) continue;
        if ((b == kBoneMarrow || b == kBoneMarrowSpace) && mcls) {
            if (l != mid) { labels.data[p] = mid; toMarrow++; }
            continue;
        }
        if (b == kBoneCortex && ccls) {
            if (l != cid) { labels.data[p] = cid; toCortex++; }
            continue;
        }
        if (!refine || !l || (l != mid && l != cid)) continue;
        if (l == mid && !d2.empty() && d2[p] <= r2) continue;   // near the detected bone: keep
        // a marrow / cortex label outside the detected bone: the next matching class
        float v[kNumChannels];
        for (int c = 0; c < kNumChannels; c++) v[c] = norm[c] ? norm[c][p] : NAN;
        uint16_t h = hint ? hint[p] : 0;
        uint8_t nl = 0;
        for (const auto& r : rows) {
            if (r.id == mid || r.id == cid) continue;
            if (row_match(r, v, h)) { nl = (uint8_t)r.id; break; }
        }
        labels.data[p] = nl;
        refined++;
    }
    const double vox = std::fabs(labels.ijk2lps.det3()) / 1000.0;
    logf(log, "mr bone classes: %.1f cm3 -> %s, %.1f cm3 -> %s, %.1f cm3 of %s/%s outside the detected bone re-classified "
              "(kept: %zu classes)\n",
         toMarrow * vox, mcls ? mcls->name.c_str() : "-", toCortex * vox, ccls ? ccls->name.c_str() : "-", refined * vox,
         mcls ? mcls->name.c_str() : "-", ccls ? ccls->name.c_str() : "-", s.keepClasses.size());
    return toMarrow + toCortex + refined;
}

std::vector<ClassStats> class_statistics(const MultiChannel& mc, const LabelVolume& labels) {
    struct Acc {
        long long n = 0;
        double s[kNumChannels] = {0, 0, 0, 0}, s2[kNumChannels] = {0, 0, 0, 0};
        long long nc[kNumChannels] = {0, 0, 0, 0};
    };
    ThreadPool& tp = global_pool();
    int T = tp.size() + 1;
    std::vector<std::vector<Acc>> acc(T, std::vector<Acc>(256));
    std::atomic<int> slot{0};
    size_t N = labels.size();
    int64_t chunk = 1 << 20;
    int64_t nchunks = ((int64_t)N + chunk - 1) / chunk;
    tp.parallel_for(0, nchunks, [&](int64_t c) {
        int my = slot.fetch_add(1) % T;
        (void)my;
        std::vector<Acc> local(256);
        size_t b = (size_t)c * chunk, e = std::min(N, b + (size_t)chunk);
        for (size_t p = b; p < e; p++) {
            Acc& a = local[labels.data[p]];
            a.n++;
            for (int ch = 0; ch < kNumChannels; ch++) {
                if (!mc.has[ch] || mc.norm[ch].size() != N) continue;
                float v = mc.norm[ch].data[p];
                if (!fin(v)) continue;
                a.nc[ch]++;
                a.s[ch] += v;
                a.s2[ch] += (double)v * v;
            }
        }
        static std::mutex mtx;
        std::lock_guard<std::mutex> lk(mtx);
        for (int l = 0; l < 256; l++) {
            Acc& d = acc[0][l];
            d.n += local[l].n;
            for (int ch = 0; ch < kNumChannels; ch++) {
                d.nc[ch] += local[l].nc[ch];
                d.s[ch] += local[l].s[ch];
                d.s2[ch] += local[l].s2[ch];
            }
        }
    });
    double vox = std::fabs(labels.ijk2lps.det3());
    std::vector<ClassStats> out;
    for (int l = 0; l < 256; l++) {
        const Acc& a = acc[0][l];
        if (!a.n) continue;
        ClassStats s;
        s.id = l;
        s.voxels = a.n;
        s.volumeMm3 = (double)a.n * vox;
        for (int ch = 0; ch < kNumChannels; ch++) {
            if (!a.nc[ch]) continue;
            double m = a.s[ch] / (double)a.nc[ch];
            s.mean[ch] = m;
            s.sd[ch] = std::sqrt(std::max(0.0, a.s2[ch] / (double)a.nc[ch] - m * m));
        }
        out.push_back(s);
    }
    return out;
}

std::vector<double> channel_histogram(const MultiChannel& mc, int ch, float lo, float hi, int bins,
                                      const LabelVolume* labels, int onlyLabel) {
    std::vector<double> h((size_t)std::max(1, bins), 0.0);
    if (ch < 0 || ch >= kNumChannels || !mc.has[ch] || mc.norm[ch].empty() || hi <= lo) return h;
    const VolumeF& v = mc.norm[ch];
    size_t N = v.size();
    bool useL = labels && onlyLabel >= 0 && labels->size() == N;
    ThreadPool& tp = global_pool();
    std::mutex mtx;
    float scale = (float)bins / (hi - lo);
    int64_t chunk = 1 << 20, nch = ((int64_t)N + chunk - 1) / chunk;
    tp.parallel_for(0, nch, [&](int64_t c) {
        std::vector<double> loc(h.size(), 0.0);
        size_t b = (size_t)c * chunk, e = std::min(N, b + (size_t)chunk);
        for (size_t p = b; p < e; p++) {
            float x = v.data[p];
            if (!fin(x) || x < lo || x >= hi) continue;
            if (useL && labels->data[p] != (uint8_t)onlyLabel) continue;
            loc[std::min(bins - 1, (int)((x - lo) * scale))] += 1;
        }
        std::lock_guard<std::mutex> lk(mtx);
        for (size_t i = 0; i < h.size(); i++) h[i] += loc[i];
    });
    return h;
}

}  // namespace dicom
