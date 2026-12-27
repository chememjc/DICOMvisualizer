// isolate.cpp - isolation tools on label volumes (see isolate.h, docs/isolation.md).
#include "isolate.h"

#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>

#include "cpu_affinity.h"
#include "json.h"
#include "vol_morph.h"

namespace dicom {

namespace {

ThreadPool& tp_of(ThreadPool* p) { return p ? *p : global_pool(); }

void spacing_of(const LabelVolume& v, double sp[3]) {
    Vec3 s = v.spacing();
    sp[0] = s.x > 0 ? s.x : 1.0;
    sp[1] = s.y > 0 ? s.y : 1.0;
    sp[2] = s.z > 0 ? s.z : 1.0;
}

bool ends_with(const std::string& s, const std::string& e) {
    return s.size() >= e.size() && s.compare(s.size() - e.size(), e.size(), e) == 0;
}

struct Run {
    int j, k, l, r;
};

// Scanline flood fill with a predicate in(q) (voxel belongs to the region) and a visited
// array; collects the runs of the component. Neighbour rows as in vm::flood_fill.
template <class Pred>
size_t flood_runs(const vm::Dims& d, int conn, size_t seed, Pred in, uint8_t* visited, std::vector<Run>& runs) {
    const int nx = d.nx, ny = d.ny, nz = d.nz;
    struct Seg {
        int j, k, x0, x1;
    };
    struct Nb {
        int dj, dk, e;
    };
    Nb nb[8];
    int nnb = 0;
    const int e4 = conn == 6 ? 0 : 1, ed = conn == 26 ? 1 : 0;
    nb[nnb++] = {-1, 0, e4};
    nb[nnb++] = {1, 0, e4};
    nb[nnb++] = {0, -1, e4};
    nb[nnb++] = {0, 1, e4};
    if (conn != 6) {
        nb[nnb++] = {-1, -1, ed};
        nb[nnb++] = {1, -1, ed};
        nb[nnb++] = {-1, 1, ed};
        nb[nnb++] = {1, 1, ed};
    }
    const size_t nxy = (size_t)nx * ny;
    std::vector<Seg> st;
    st.push_back({(int)((seed % nxy) / nx), (int)(seed / nxy), (int)(seed % nx), (int)(seed % nx)});
    size_t count = 0;
    while (!st.empty()) {
        Seg s = st.back();
        st.pop_back();
        size_t row = ((size_t)s.k * ny + s.j) * nx;
        int x = s.x0;
        while (x <= s.x1) {
            if (visited[row + x] || !in(row + x)) {
                x++;
                continue;
            }
            int l = x, r = x;
            while (l > 0 && !visited[row + l - 1] && in(row + l - 1)) l--;
            while (r + 1 < nx && !visited[row + r + 1] && in(row + r + 1)) r++;
            for (int q = l; q <= r; q++) visited[row + q] = 1;
            count += (size_t)(r - l + 1);
            runs.push_back({s.j, s.k, l, r});
            for (int q = 0; q < nnb; q++) {
                int j2 = s.j + nb[q].dj, k2 = s.k + nb[q].dk;
                if (j2 < 0 || j2 >= ny || k2 < 0 || k2 >= nz) continue;
                st.push_back({j2, k2, std::max(0, l - nb[q].e), std::min(nx - 1, r + nb[q].e)});
            }
            x = r + 2;
        }
    }
    return count;
}

int valid_conn(int c) { return (c == 6 || c == 18) ? c : 26; }

// Scanline flood fill on a single state array (1 = region, not visited; set to 2 when
// reached): one memory stream instead of mask + output, which matters on 100M-voxel
// volumes. Returns the voxel count; bb receives the inclusive bounding box.
size_t flood_inplace(uint8_t* st8, const vm::Dims& d, int conn, size_t seed, int bb[6]) {
    const int nx = d.nx, ny = d.ny, nz = d.nz;
    struct Seg {
        int j, k, x0, x1;
    };
    struct Nb {
        int dj, dk, e;
    };
    Nb nb[8];
    int nnb = 0;
    const int e4 = conn == 6 ? 0 : 1, ed = conn == 26 ? 1 : 0;
    nb[nnb++] = {-1, 0, e4};
    nb[nnb++] = {1, 0, e4};
    nb[nnb++] = {0, -1, e4};
    nb[nnb++] = {0, 1, e4};
    if (conn != 6) {
        nb[nnb++] = {-1, -1, ed};
        nb[nnb++] = {1, -1, ed};
        nb[nnb++] = {-1, 1, ed};
        nb[nnb++] = {1, 1, ed};
    }
    const size_t nxy = (size_t)nx * ny;
    bb[0] = nx, bb[1] = ny, bb[2] = nz, bb[3] = bb[4] = bb[5] = -1;
    std::vector<Seg> st;
    st.reserve(1 << 16);
    st.push_back({(int)((seed % nxy) / nx), (int)(seed / nxy), (int)(seed % nx), (int)(seed % nx)});
    size_t count = 0;
    while (!st.empty()) {
        Seg s = st.back();
        st.pop_back();
        uint8_t* m = st8 + ((size_t)s.k * ny + s.j) * nx;
        int x = s.x0;
        while (x <= s.x1) {
            if (m[x] != 1) {
                x++;
                continue;
            }
            int l = x, r = x;
            while (l > 0 && m[l - 1] == 1) l--;
            while (r + 1 < nx && m[r + 1] == 1) r++;
            std::memset(m + l, 2, (size_t)(r - l + 1));
            count += (size_t)(r - l + 1);
            bb[0] = std::min(bb[0], l);
            bb[3] = std::max(bb[3], r);
            bb[1] = std::min(bb[1], s.j);
            bb[4] = std::max(bb[4], s.j);
            bb[2] = std::min(bb[2], s.k);
            bb[5] = std::max(bb[5], s.k);
            for (int q = 0; q < nnb; q++) {
                int j2 = s.j + nb[q].dj, k2 = s.k + nb[q].dk;
                if (j2 < 0 || j2 >= ny || k2 < 0 || k2 >= nz) continue;
                st.push_back({j2, k2, std::max(0, l - nb[q].e), std::min(nx - 1, r + nb[q].e)});
            }
            x = r + 2;
        }
    }
    return count;
}

}  // namespace

// ================================================================ (1) seed component
bool isolate_component(const LabelVolume& labels, const ClassSelection& sel, const int seed[3],
                       const IsolateOptions& opt, LabelVolume& outMask, IsolateResult* res, ThreadPool* pool) {
    auto t0 = std::chrono::steady_clock::now();
    IsolateResult local;
    IsolateResult& R = res ? *res : local;
    R = IsolateResult();
    outMask = make_label_like(labels);
    const int conn = valid_conn(opt.connectivity);
    if (labels.empty() || !labels.inside(seed[0], seed[1], seed[2])) {
        R.message = "seed outside the volume";
        return false;
    }
    if (!sel(labels.at(seed[0], seed[1], seed[2]))) {
        R.message = "seed voxel is not in the selected classes";
        return false;
    }
    vm::Dims d(labels.nx, labels.ny, labels.nz);
    const size_t N = d.n();
    std::vector<uint8_t> mask(N);
    ThreadPool& tp = tp_of(pool);
    tp.parallel_for_range(0, (int64_t)N, [&](int64_t b, int64_t e) {
        const uint8_t* l = labels.data.data();
        for (int64_t q = b; q < e; q++) mask[q] = sel.on[l[q]] ? 1 : 0;
    }, 1 << 20);
    size_t sidx = d.idx(seed[0], seed[1], seed[2]);
    int bb[6];
    R.plainVoxels = flood_inplace(mask.data(), d, conn, sidx, bb);
    tp.parallel_for_range(0, (int64_t)N, [&](int64_t b, int64_t e) {
        uint8_t* o = outMask.data.data();
        for (int64_t q = b; q < e; q++) {
            o[q] = mask[q] == 2 ? 1 : 0;
            mask[q] = mask[q] ? 1 : 0;  // back to the plain selection mask
        }
    }, 1 << 20);
    for (int a = 0; a < 3; a++) R.seedUsed[a] = seed[a];
    for (int a = 0; a < 6; a++) R.bbox[a] = bb[a];
    double sp[3];
    spacing_of(labels, sp);
    const double voxMm3 = sp[0] * sp[1] * sp[2];
    R.voxels = R.plainVoxels;
    R.ok = true;
    if (opt.erodeMm > 0) {
        const double r = opt.erodeMm;
        // working box: component bbox + r (any non-selected voxel within r of the component lies inside)
        int lo[3], hi[3];
        for (int a = 0; a < 3; a++) {
            int m = (int)std::ceil(r / sp[a]) + 1;
            lo[a] = std::max(0, bb[a] - m);
            hi[a] = std::min(d.dim(a) - 1, bb[a + 3] + m);
        }
        vm::Dims s(hi[0] - lo[0] + 1, hi[1] - lo[1] + 1, hi[2] - lo[2] + 1);
        const size_t M = s.n();
        std::vector<uint8_t> plain(M), notSel(M);
        tp.parallel_for(0, s.nz, [&](int64_t k) {
            for (int j = 0; j < s.ny; j++)
                for (int i = 0; i < s.nx; i++) {
                    size_t q = s.idx(i, j, (int)k), g = d.idx(lo[0] + i, lo[1] + j, lo[2] + (int)k);
                    plain[q] = outMask.data[g];
                    notSel[q] = mask[g] ? 0 : 1;
                }
        });
        std::vector<float> dist;
        vm::edt_sq(notSel.data(), s, sp, dist, pool);
        const float r2 = (float)(r * r * (1.0 + 1e-6));
        std::vector<uint8_t> er(M);
        for (size_t q = 0; q < M; q++) er[q] = (plain[q] && dist[q] > r2) ? 1 : 0;
        std::vector<int32_t> elab;
        int ne = vm::label_components(er.data(), s, conn, elab, nullptr, pool);
        R.erodedComponents = ne;
        int si = seed[0] - lo[0], sj = seed[1] - lo[1], sk = seed[2] - lo[2];
        int32_t cs = elab[s.idx(si, sj, sk)];
        if (cs == 0 && ne > 0) {
            // nearest surviving voxel of the plain component within r of the seed
            double best = 1e300;
            int ext[3];
            for (int a = 0; a < 3; a++) ext[a] = (int)std::ceil(r / sp[a]);
            for (int k = std::max(0, sk - ext[2]); k <= std::min(s.nz - 1, sk + ext[2]); k++)
                for (int j = std::max(0, sj - ext[1]); j <= std::min(s.ny - 1, sj + ext[1]); j++)
                    for (int i = std::max(0, si - ext[0]); i <= std::min(s.nx - 1, si + ext[0]); i++) {
                        size_t q = s.idx(i, j, k);
                        if (!elab[q]) continue;
                        double dx = (i - si) * sp[0], dy = (j - sj) * sp[1], dz = (k - sk) * sp[2];
                        double dd = dx * dx + dy * dy + dz * dz;
                        if (dd <= r * r * (1 + 1e-9) && dd < best) {
                            best = dd;
                            cs = elab[q];
                            R.seedUsed[0] = lo[0] + i;
                            R.seedUsed[1] = lo[1] + j;
                            R.seedUsed[2] = lo[2] + k;
                        }
                    }
            if (cs) R.seedMoved = true;
        }
        if (cs == 0) {
            R.message = "seed region vanishes under the erosion; returning the plain component";
        } else if (ne == 1) {
            R.message = "erosion did not split the component";
        } else {
            std::vector<int32_t> rec;
            vm::competitive_reconstruct(plain.data(), s, sp, conn, elab, rec);
            size_t cnt = 0;
            int b2[6] = {d.nx, d.ny, d.nz, -1, -1, -1};
            for (int k = 0; k < s.nz; k++)
                for (int j = 0; j < s.ny; j++)
                    for (int i = 0; i < s.nx; i++) {
                        size_t q = s.idx(i, j, k);
                        if (!plain[q]) continue;
                        size_t g = d.idx(lo[0] + i, lo[1] + j, lo[2] + k);
                        if (rec[q] == cs) {
                            cnt++;
                            int c[3] = {lo[0] + i, lo[1] + j, lo[2] + k};
                            for (int a = 0; a < 3; a++) {
                                b2[a] = std::min(b2[a], c[a]);
                                b2[a + 3] = std::max(b2[a + 3], c[a]);
                            }
                        } else {
                            outMask.data[g] = 0;
                        }
                    }
            R.voxels = cnt;
            R.splitApplied = cnt != R.plainVoxels;
            for (int a = 0; a < 6; a++) R.bbox[a] = b2[a];
            char buf[160];
            std::snprintf(buf, sizeof(buf), "erosion split: %d eroded components, kept %zu of %zu voxels", ne, cnt,
                          R.plainVoxels);
            R.message = buf;
        }
    }
    R.volumeMm3 = (double)R.voxels * voxMm3;
    R.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return true;
}

// ================================================================ (2) ROI box
VoxelBox roi_box_from_voxels(const Vec3& a, const Vec3& b, int nx, int ny, int nz) {
    VoxelBox B;
    int n[3] = {nx, ny, nz};
    for (int ax = 0; ax < 3; ax++) {
        double mn = std::min(a[ax], b[ax]), mx = std::max(a[ax], b[ax]);
        int lo = (int)std::ceil(mn - 1e-9), hi = (int)std::floor(mx + 1e-9) + 1;
        B.lo[ax] = std::max(0, std::min(n[ax], lo));
        B.hi[ax] = std::max(0, std::min(n[ax], hi));
    }
    return B;
}

VoxelBox roi_box_from_lps(const Vec3& a, const Vec3& b, const Mat4& ijk2lps, int nx, int ny, int nz) {
    Mat4 inv = ijk2lps.inverse();
    Vec3 mn(1e300, 1e300, 1e300), mx(-1e300, -1e300, -1e300);
    for (int c = 0; c < 8; c++) {
        Vec3 p((c & 1) ? b.x : a.x, (c & 2) ? b.y : a.y, (c & 4) ? b.z : a.z);
        Vec3 v = inv.apply(p);
        for (int ax = 0; ax < 3; ax++) {
            mn[ax] = std::min(mn[ax], v[ax]);
            mx[ax] = std::max(mx[ax], v[ax]);
        }
    }
    return roi_box_from_voxels(mn, mx, nx, ny, nz);
}

LabelVolume roi_mask(const LabelVolume& ref, const VoxelBox& box) {
    LabelVolume m = make_label_like(ref);
    for (int k = box.lo[2]; k < box.hi[2]; k++)
        for (int j = box.lo[1]; j < box.hi[1]; j++)
            for (int i = box.lo[0]; i < box.hi[0]; i++) m.at(i, j, k) = 1;
    return m;
}

size_t roi_apply(LabelVolume& labels, const VoxelBox& box, uint8_t outsideValue) {
    size_t changed = 0;
    for (int k = 0; k < labels.nz; k++)
        for (int j = 0; j < labels.ny; j++) {
            bool rowIn = k >= box.lo[2] && k < box.hi[2] && j >= box.lo[1] && j < box.hi[1];
            uint8_t* row = &labels.data[labels.index(0, j, k)];
            for (int i = 0; i < labels.nx; i++) {
                bool in = rowIn && i >= box.lo[0] && i < box.hi[0];
                if (!in && row[i] != outsideValue) {
                    row[i] = outsideValue;
                    changed++;
                }
            }
        }
    return changed;
}

// ================================================================ (3) islands
IslandReport remove_islands(LabelVolume& labels, const ClassSelection& sel, const IslandOptions& opt,
                            ThreadPool* pool) {
    IslandReport rep;
    if (labels.empty()) return rep;
    (void)pool;
    vm::Dims d(labels.nx, labels.ny, labels.nz);
    const int conn = valid_conn(opt.connectivity);
    double sp[3];
    spacing_of(labels, sp);
    const double voxMm3 = sp[0] * sp[1] * sp[2];
    const size_t N = d.n();
    std::vector<uint8_t> visited(N, 0);
    uint8_t* L = labels.data.data();
    std::vector<Run> runs;
    const size_t nxy = (size_t)d.nx * d.ny;
    for (size_t p = 0; p < N; p++) {
        if (visited[p] || !sel.on[L[p]]) continue;
        const uint8_t c = L[p];
        runs.clear();
        size_t n = flood_runs(d, conn, p, [&](size_t q) { return L[q] == c; }, visited.data(), runs);
        if (!((double)n * voxMm3 < opt.minMm3)) continue;
        int target = 0;
        if (opt.reassignToNeighbour) {
            size_t hist[256] = {0};
            for (const Run& r : runs)
                for (int i = r.l; i <= r.r; i++) {
                    const int nb[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
                    for (auto& o : nb) {
                        int i2 = i + o[0], j2 = r.j + o[1], k2 = r.k + o[2];
                        if (i2 < 0 || j2 < 0 || k2 < 0 || i2 >= d.nx || j2 >= d.ny || k2 >= d.nz) continue;
                        uint8_t v = L[(size_t)k2 * nxy + (size_t)j2 * d.nx + i2];
                        if (v != c) hist[v]++;
                    }
                }
            size_t best = 0;
            for (int v = 0; v < 256; v++)
                if (hist[v] > best) {
                    best = hist[v];
                    target = v;
                }
        }
        for (const Run& r : runs) {
            uint8_t* row = L + (size_t)r.k * nxy + (size_t)r.j * d.nx;
            for (int i = r.l; i <= r.r; i++) row[i] = (uint8_t)target;
        }
        rep.componentsRemoved++;
        rep.voxelsChanged += n;
    }
    return rep;
}

// ================================================================ (4) holes
size_t fill_holes_per_class(LabelVolume& labels, const ClassSelection& sel, const HoleFillOptions& opt,
                            ThreadPool* pool) {
    if (labels.empty()) return 0;
    vm::Dims d(labels.nx, labels.ny, labels.nz);
    const size_t N = d.n();
    std::vector<size_t> hist = label_histogram(labels);
    ThreadPool& tp = tp_of(pool);
    size_t total = 0;
    std::vector<uint8_t> orig(N), m(N);
    for (int c = 1; c < 256; c++) {
        if (!sel.on[c] || hist[c] == 0) continue;
        tp.parallel_for_range(0, (int64_t)N, [&](int64_t b, int64_t e) {
            for (int64_t q = b; q < e; q++) m[q] = orig[q] = labels.data[q] == c ? 1 : 0;
        }, 1 << 20);
        if (opt.fill3d) vm::fill_holes_3d(m.data(), d, pool);
        if (opt.perSlice2d) {
            if (opt.sliceAxis >= 0 && opt.sliceAxis <= 2)
                vm::fill_holes_2d(m.data(), d, opt.sliceAxis, pool);
            else
                for (int a = 0; a < 3; a++) vm::fill_holes_2d(m.data(), d, a, pool);
        }
        std::mutex mtx;
        tp.parallel_for_range(0, (int64_t)N, [&](int64_t b, int64_t e) {
            size_t cnt = 0;
            for (int64_t q = b; q < e; q++)
                if (m[q] && !orig[q] && (opt.overwriteOtherClasses || labels.data[q] == 0)) {
                    labels.data[q] = (uint8_t)c;
                    cnt++;
                }
            std::lock_guard<std::mutex> lk(mtx);
            total += cnt;
        }, 1 << 20);
    }
    return total;
}

// ================================================================ (5) edits
void LabelEdits::reset(const LabelVolume& g) { reset(g.nx, g.ny, g.nz, g.ijk2lps); }

void LabelEdits::reset(int nx, int ny, int nz, const Mat4& m) {
    nx_ = nx;
    ny_ = ny;
    nz_ = nz;
    ijk2lps_ = m;
    clear();
}

void LabelEdits::clear() {
    ov_.clear();
    undo_.clear();
    redo_.clear();
    pending_.clear();
    pendingPos_.clear();
    inStroke_ = false;
}

void LabelEdits::set_state(uint64_t idx, int16_t s) {
    if (s < 0)
        ov_.erase(idx);
    else
        ov_[idx] = (uint8_t)s;
}

void LabelEdits::record(uint64_t idx, int16_t before, int16_t after) {
    auto it = pendingPos_.find(idx);
    if (it != pendingPos_.end()) {
        pending_[it->second].after = after;
    } else {
        pendingPos_[idx] = pending_.size();
        pending_.push_back({idx, before, after});
    }
}

void LabelEdits::commit_pending() {
    std::vector<Change> step;
    step.reserve(pending_.size());
    for (const Change& c : pending_)
        if (c.before != c.after) step.push_back(c);
    pending_.clear();
    pendingPos_.clear();
    if (step.empty()) return;
    undo_.push_back(std::move(step));
    redo_.clear();
}

void LabelEdits::begin_stroke() {
    if (inStroke_) commit_pending();
    inStroke_ = true;
}

void LabelEdits::end_stroke() {
    commit_pending();
    inStroke_ = false;
}

size_t LabelEdits::apply_brush(const LabelVolume& base, const Brush& b) {
    if (!compatible(base) || !(b.radiusMm > 0)) return 0;
    const double r = b.radiusMm;
    double A[3][3];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) A[i][j] = ijk2lps_.m[i][j];
    Mat4 lin = ijk2lps_;
    lin.m[0][3] = lin.m[1][3] = lin.m[2][3] = 0;
    Mat4 inv = lin.inverse();
    int lo[3], hi[3];
    int n[3] = {nx_, ny_, nz_};
    for (int a = 0; a < 3; a++) {
        double rowNorm = std::sqrt(inv.m[a][0] * inv.m[a][0] + inv.m[a][1] * inv.m[a][1] + inv.m[a][2] * inv.m[a][2]);
        double ext = r * rowNorm;
        lo[a] = std::max(0, (int)std::floor(b.center[a] - ext));
        hi[a] = std::min(n[a] - 1, (int)std::ceil(b.center[a] + ext));
    }
    Vec3 nrm = b.planeNormal.normalized();
    double halfThick = 0;
    for (int a = 0; a < 3; a++) halfThick += std::fabs(nrm.dot(ijk2lps_.col(a)));
    halfThick *= 0.5;
    const int16_t target = b.mode == BrushMode::Paint ? (int16_t)b.label
                                                      : (b.mode == BrushMode::EraseToBackground ? 0 : -1);
    size_t changed = 0;
    for (int k = lo[2]; k <= hi[2]; k++)
        for (int j = lo[1]; j <= hi[1]; j++)
            for (int i = lo[0]; i <= hi[0]; i++) {
                double dv[3] = {i - b.center.x, j - b.center.y, k - b.center.z};
                Vec3 w(A[0][0] * dv[0] + A[0][1] * dv[1] + A[0][2] * dv[2],
                       A[1][0] * dv[0] + A[1][1] * dv[1] + A[1][2] * dv[2],
                       A[2][0] * dv[0] + A[2][1] * dv[1] + A[2][2] * dv[2]);
                if (b.shape == BrushShape::Sphere) {
                    if (w.dot(w) > r * r * (1 + 1e-9)) continue;
                } else {
                    double dn = w.dot(nrm);
                    // half-open slab (-h, h] of one voxel thickness along the normal: exactly
                    // one layer of voxels for an axis-aligned plane, wherever the centre lies
                    const double eps = 1e-9 * halfThick;
                    if (!(dn > -halfThick + eps && dn <= halfThick + eps)) continue;
                    Vec3 t = w - nrm * dn;
                    if (t.dot(t) > r * r * (1 + 1e-9)) continue;
                }
                uint64_t idx = ((uint64_t)k * ny_ + j) * nx_ + i;
                int baseLab = base.data[idx];
                int16_t before = state(idx);
                int cur = before >= 0 ? before : baseLab;
                if (b.restrict && !b.restrictTo.on[cur]) continue;
                int16_t after = target;
                if (after >= 0 && after == baseLab) after = -1;  // same as base: no overlay needed
                if (after == before) continue;
                int effAfter = after >= 0 ? after : baseLab;
                if (effAfter != cur) changed++;
                record(idx, before, after);
                set_state(idx, after);
            }
    if (!inStroke_) commit_pending();
    return changed;
}

size_t LabelEdits::apply_volume(const LabelVolume& base, const LabelVolume& target) {
    if (!compatible(base) || !compatible(target)) return 0;
    size_t changed = 0;
    const size_t n = base.data.size();
    for (size_t idx = 0; idx < n; idx++) {
        int16_t before = state(idx);
        int cur = before >= 0 ? before : base.data[idx];
        int want = target.data[idx];
        if (want == cur) continue;
        int16_t after = want == base.data[idx] ? (int16_t)-1 : (int16_t)want;
        record(idx, before, after);
        set_state(idx, after);
        changed++;
    }
    if (!inStroke_) commit_pending();
    return changed;
}

bool LabelEdits::undo() {
    if (inStroke_) end_stroke();
    if (undo_.empty()) return false;
    std::vector<Change> step = std::move(undo_.back());
    undo_.pop_back();
    for (size_t q = step.size(); q-- > 0;) set_state(step[q].idx, step[q].before);
    redo_.push_back(std::move(step));
    return true;
}

bool LabelEdits::redo() {
    if (inStroke_) end_stroke();
    if (redo_.empty()) return false;
    std::vector<Change> step = std::move(redo_.back());
    redo_.pop_back();
    for (const Change& c : step) set_state(c.idx, c.after);
    undo_.push_back(std::move(step));
    return true;
}

void LabelEdits::merge_into(LabelVolume& labels) const {
    if (!compatible(labels)) return;
    for (const auto& kv : ov_) labels.data[kv.first] = kv.second;
}

LabelVolume LabelEdits::merged(const LabelVolume& base) const {
    LabelVolume o = base;
    merge_into(o);
    return o;
}

namespace {
const char kMagic[8] = {'D', 'V', 'L', 'E', 'D', 'I', 'T', '1'};

bool write_sidecar(const std::string& path, const std::string& encoding, int nx, int ny, int nz, size_t count,
                   const Mat4& m, std::string* err) {
    Json j = Json::object();
    j.set("format", "dicomviewer-label-edits");
    j.set("version", 1);
    j.set("encoding", encoding);
    Json dims = Json::array();
    dims.push(nx);
    dims.push(ny);
    dims.push(nz);
    j.set("dims", dims);
    Json aff = Json::array();
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) aff.push(m.m[r][c]);
    j.set("ijk2lps", aff);
    j.set("edited_voxels", count);
    std::ofstream f(path + ".json", std::ios::binary);
    if (!f) {
        if (err) *err = "cannot write " + path + ".json";
        return false;
    }
    f << j.dump(2) << "\n";
    return (bool)f;
}
}  // namespace

bool LabelEdits::save(const std::string& path, std::string* err) const {
    std::vector<std::pair<uint64_t, uint8_t>> e(ov_.begin(), ov_.end());
    std::sort(e.begin(), e.end());
    if (ends_with(path, ".nii") || ends_with(path, ".nii.gz")) {
        Volume<uint16_t> v(nx_, ny_, nz_, 0);
        v.ijk2lps = ijk2lps_;
        for (auto& kv : e) v.data[kv.first] = (uint16_t)(kv.second + 1);
        if (!write_nifti(path, v, err)) return false;
        return write_sidecar(path, "nifti uint16: value = label + 1 for edited voxels, 0 = not edited", nx_, ny_, nz_,
                             e.size(), ijk2lps_, err);
    }
    std::string buf;
    buf.append(kMagic, 8);
    auto put = [&](const void* p, size_t n) { buf.append((const char*)p, n); };
    uint32_t ver = 1;
    put(&ver, 4);
    int32_t dims[3] = {nx_, ny_, nz_};
    put(dims, 12);
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) put(&ijk2lps_.m[r][c], 8);
    uint64_t cnt = e.size();
    put(&cnt, 8);
    uint64_t prev = 0;
    for (auto& kv : e) {
        uint64_t delta = kv.first - prev;
        prev = kv.first;
        while (delta >= 0x80) {
            buf.push_back((char)((delta & 0x7f) | 0x80));
            delta >>= 7;
        }
        buf.push_back((char)delta);
        buf.push_back((char)kv.second);
    }
    gzFile f = gzopen(path.c_str(), "wb6");
    if (!f) {
        if (err) *err = "cannot write " + path;
        return false;
    }
    int w = gzwrite(f, buf.data(), (unsigned)buf.size());
    gzclose(f);
    if (w != (int)buf.size()) {
        if (err) *err = "write error " + path;
        return false;
    }
    return write_sidecar(path, "gzip binary: magic DVLEDIT1, u32 version, i32 dims[3], f64 ijk2lps[16], u64 count, "
                               "count x (varint index delta, u8 label)",
                         nx_, ny_, nz_, e.size(), ijk2lps_, err);
}

bool LabelEdits::load(const std::string& path, std::string* err) {
    if (ends_with(path, ".nii") || ends_with(path, ".nii.gz")) {
        Volume<uint16_t> v;
        if (!read_nifti(path, v, err)) return false;
        reset(v.nx, v.ny, v.nz, v.ijk2lps);
        for (size_t q = 0; q < v.size(); q++)
            if (v.data[q] > 0) {
                if (v.data[q] > 256) {
                    if (err) *err = "invalid edit value in " + path;
                    clear();
                    return false;
                }
                ov_[q] = (uint8_t)(v.data[q] - 1);
            }
        return true;
    }
    gzFile f = gzopen(path.c_str(), "rb");
    if (!f) {
        if (err) *err = "cannot open " + path;
        return false;
    }
    std::string buf;
    char tmp[1 << 16];
    int r;
    while ((r = gzread(f, tmp, sizeof(tmp))) > 0) buf.append(tmp, (size_t)r);
    gzclose(f);
    size_t pos = 0;
    auto get = [&](void* p, size_t n) {
        if (pos + n > buf.size()) return false;
        std::memcpy(p, buf.data() + pos, n);
        pos += n;
        return true;
    };
    char magic[8];
    uint32_t ver = 0;
    int32_t dims[3];
    Mat4 m;
    uint64_t cnt = 0;
    bool ok = get(magic, 8) && std::memcmp(magic, kMagic, 8) == 0 && get(&ver, 4) && ver == 1 && get(dims, 12);
    for (int a = 0; a < 4 && ok; a++)
        for (int c = 0; c < 4 && ok; c++) ok = get(&m.m[a][c], 8);
    ok = ok && get(&cnt, 8);
    if (!ok || dims[0] <= 0 || dims[1] <= 0 || dims[2] <= 0) {
        if (err) *err = "not a label edit file: " + path;
        return false;
    }
    reset(dims[0], dims[1], dims[2], m);
    const uint64_t N = (uint64_t)dims[0] * dims[1] * dims[2];
    uint64_t idx = 0;
    for (uint64_t q = 0; q < cnt; q++) {
        uint64_t delta = 0;
        int shift = 0;
        while (true) {
            if (pos >= buf.size() || shift > 63) {
                if (err) *err = "truncated label edit file: " + path;
                clear();
                return false;
            }
            uint8_t c = (uint8_t)buf[pos++];
            delta |= (uint64_t)(c & 0x7f) << shift;
            shift += 7;
            if (!(c & 0x80)) break;
        }
        idx += delta;
        if (pos >= buf.size() || idx >= N) {
            if (err) *err = "corrupt label edit file: " + path;
            clear();
            return false;
        }
        ov_[idx] = (uint8_t)buf[pos++];
    }
    return true;
}

}  // namespace dicom
