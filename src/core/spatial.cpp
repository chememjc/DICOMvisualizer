// spatial.cpp - anatomical hint masks for the lumbar spine (canal, conus, vertebral
// bodies, intervertebral discs, spine envelope, pre-vertebral region).
//
// All analysis runs on a ~1 mm low-resolution grid permuted/flipped into a canonical
// (L, P, S) axis order, so that it works for any patient orientation that is roughly
// axis aligned. Heuristics are documented inline; results are cached in the MultiChannel.
#include "spatial.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "bone_pipeline.h"
#include "proc_util.h"
#include "vol_morph.h"

namespace dicom {

using namespace pu;

namespace {

struct Canon {
    int n[3] = {0, 0, 0};       // canonical dims by world axis (0 = L/x, 1 = P/y, 2 = S/z)
    int vaxis[3] = {0, 1, 2};   // voxel axis that carries world axis w
    bool flip[3] = {false, false, false};
    double sp[3] = {1, 1, 1};   // mm per canonical voxel
    bool ok = false;
    size_t idx(int x, int y, int z) const { return ((size_t)z * n[1] + y) * n[0] + x; }
    size_t total() const { return (size_t)n[0] * n[1] * n[2]; }
};

Canon make_canon(const LowRes& lr) {
    Canon c;
    int dims[3] = {lr.nx, lr.ny, lr.nz};
    bool used[3] = {false, false, false};
    int axisOfWorld[3] = {-1, -1, -1};
    for (int a = 0; a < 3; a++) {
        Vec3 col = lr.ijk2lps.col(a);
        double best = -1;
        int w = 0;
        for (int q = 0; q < 3; q++)
            if (std::fabs(col[q]) > best) { best = std::fabs(col[q]); w = q; }
        if (used[w]) return c;
        used[w] = true;
        axisOfWorld[w] = a;
        c.flip[w] = col[w] < 0;
        c.sp[w] = col.norm();
    }
    for (int w = 0; w < 3; w++) {
        c.vaxis[w] = axisOfWorld[w];
        c.n[w] = dims[axisOfWorld[w]];
    }
    c.ok = true;
    return c;
}

// canonical -> voxel index of lowres grid
inline void canon_to_voxel(const Canon& c, int cx, int cy, int cz, int v[3]) {
    int cc[3] = {cx, cy, cz};
    for (int w = 0; w < 3; w++) v[c.vaxis[w]] = c.flip[w] ? c.n[w] - 1 - cc[w] : cc[w];
}
inline void voxel_to_canon(const Canon& c, int i, int j, int k, int cc[3]) {
    int v[3] = {i, j, k};
    for (int w = 0; w < 3; w++) {
        int q = v[c.vaxis[w]];
        cc[w] = c.flip[w] ? c.n[w] - 1 - q : q;
    }
}

typedef std::vector<uint8_t> Mask;

// 6-neighbour morphology on dims (X,Y,Z)
void dilate1(const Mask& a, Mask& o, int X, int Y, int Z) {
    o.assign(a.size(), 0);
    for (int z = 0; z < Z; z++)
        for (int y = 0; y < Y; y++)
            for (int x = 0; x < X; x++) {
                size_t p = ((size_t)z * Y + y) * X + x;
                uint8_t v = a[p];
                if (!v && x > 0) v = a[p - 1];
                if (!v && x + 1 < X) v = a[p + 1];
                if (!v && y > 0) v = a[p - X];
                if (!v && y + 1 < Y) v = a[p + X];
                if (!v && z > 0) v = a[p - (size_t)X * Y];
                if (!v && z + 1 < Z) v = a[p + (size_t)X * Y];
                o[p] = v;
            }
}
void erode1(const Mask& a, Mask& o, int X, int Y, int Z) {
    o.assign(a.size(), 0);
    for (int z = 0; z < Z; z++)
        for (int y = 0; y < Y; y++)
            for (int x = 0; x < X; x++) {
                size_t p = ((size_t)z * Y + y) * X + x;
                if (!a[p]) continue;
                bool v = true;
                if (x > 0) v = v && a[p - 1];
                if (x + 1 < X) v = v && a[p + 1];
                if (y > 0) v = v && a[p - X];
                if (y + 1 < Y) v = v && a[p + X];
                if (z > 0) v = v && a[p - (size_t)X * Y];
                if (z + 1 < Z) v = v && a[p + (size_t)X * Y];
                o[p] = v ? 1 : 0;
            }
}
void dilate_n(Mask& a, int n, int X, int Y, int Z) {
    Mask t;
    for (int i = 0; i < n; i++) { dilate1(a, t, X, Y, Z); a.swap(t); }
}
void erode_n(Mask& a, int n, int X, int Y, int Z) {
    Mask t;
    for (int i = 0; i < n; i++) { erode1(a, t, X, Y, Z); a.swap(t); }
}


// in-plane (x,y) 4-neighbour morphology applied slice by slice
void morph_xy(Mask& a, int n, bool dilate, int X, int Y, int Z) {
    Mask t(a.size());
    for (int it = 0; it < n; it++) {
        for (int z = 0; z < Z; z++)
            for (int y = 0; y < Y; y++)
                for (int x = 0; x < X; x++) {
                    size_t q = ((size_t)z * Y + y) * X + x;
                    uint8_t v = a[q];
                    auto nb = [&](bool ok, size_t r) { return ok ? a[r] : (uint8_t)(dilate ? 0 : 1); };
                    uint8_t n0 = nb(x > 0, q - 1), n1 = nb(x + 1 < X, q + 1), n2 = nb(y > 0, q - X), n3 = nb(y + 1 < Y, q + X);
                    if (dilate) t[q] = v | n0 | n1 | n2 | n3;
                    else t[q] = v & n0 & n1 & n2 & n3;
                }
        a.swap(t);
    }
}

struct Comp {
    size_t count = 0;
    int lo[3] = {1 << 30, 1 << 30, 1 << 30}, hi[3] = {-1, -1, -1};
    double sum[3] = {0, 0, 0};
};
// 6-connected component labelling; lab = 0 for background, 1..n otherwise.
int label_components(const Mask& m, int X, int Y, int Z, std::vector<int>& lab, std::vector<Comp>& comps) {
    lab.assign(m.size(), 0);
    comps.assign(1, Comp());
    std::vector<size_t> st;
    int nl = 0;
    for (size_t s = 0; s < m.size(); s++) {
        if (!m[s] || lab[s]) continue;
        nl++;
        comps.push_back(Comp());
        Comp& c = comps.back();
        st.push_back(s);
        lab[s] = nl;
        while (!st.empty()) {
            size_t p = st.back();
            st.pop_back();
            int x = (int)(p % X), y = (int)((p / X) % Y), z = (int)(p / ((size_t)X * Y));
            c.count++;
            int q[3] = {x, y, z};
            for (int a = 0; a < 3; a++) {
                c.lo[a] = std::min(c.lo[a], q[a]);
                c.hi[a] = std::max(c.hi[a], q[a]);
                c.sum[a] += q[a];
            }
            auto push = [&](size_t r) {
                if (m[r] && !lab[r]) { lab[r] = nl; st.push_back(r); }
            };
            if (x > 0) push(p - 1);
            if (x + 1 < X) push(p + 1);
            if (y > 0) push(p - X);
            if (y + 1 < Y) push(p + X);
            if (z > 0) push(p - (size_t)X * Y);
            if (z + 1 < Z) push(p + (size_t)X * Y);
        }
    }
    return nl;
}

// t: class with ranges in MultiChannel slots (class_in_mc_slots); v: values per slot.
bool in_box(const TissueClass* t, const float v[kNumChannels]) {
    if (!t) return false;
    for (int c = 0; c < kNumChannels; c++) {
        if (!t->hasRange[c]) continue;
        float x = v[c];
        if (x != x) continue;  // missing -> unconstrained
        if (x < t->lo[c] || x > t->hi[c]) return false;   // open ends are +-kOpenRange
    }
    return true;
}

std::string signature_of(const TissueConfig& cfg) {
    std::string s = cfg_uses_spine_hints(cfg) ? "spine;" : "body;";
    for (const auto& ch : cfg.channels) s += ch.name + ",";
    const char* names[] = {"csf", "spinal_cord", "marrow_fatty", "marrow_edema"};
    for (const char* n : names) {
        const TissueClass* t = cfg.byName(n);
        char b[200];
        if (!t) { s += "-;"; continue; }
        std::snprintf(b, sizeof b, "%s:", n);
        s += b;
        for (int c = 0; c < kNumChannels; c++) {
            std::snprintf(b, sizeof b, "%d,%g,%g;", t->hasRange[c] ? 1 : 0, t->lo[c], t->hi[c]);
            s += b;
        }
    }
    return s;
}

// median filter of a 1D profile (NaN-free, window 2r+1)
std::vector<double> median1d(const std::vector<double>& a, int r) {
    std::vector<double> o(a.size());
    for (int i = 0; i < (int)a.size(); i++) {
        std::vector<double> w;
        for (int q = std::max(0, i - r); q <= std::min((int)a.size() - 1, i + r); q++) w.push_back(a[q]);
        std::nth_element(w.begin(), w.begin() + (long)w.size() / 2, w.end());
        o[i] = w[w.size() / 2];
    }
    return o;
}

void convex_hull_fill(std::vector<std::pair<int, int>>& pts, Mask& m, int X, int Y, size_t zoff) {
    std::sort(pts.begin(), pts.end());
    pts.erase(std::unique(pts.begin(), pts.end()), pts.end());
    if (pts.size() < 3) {
        for (auto& p : pts) m[zoff + (size_t)p.second * X + p.first] = 1;
        return;
    }
    auto cross = [](const std::pair<int, int>& o, const std::pair<int, int>& a, const std::pair<int, int>& b) {
        return (long long)(a.first - o.first) * (b.second - o.second) - (long long)(a.second - o.second) * (b.first - o.first);
    };
    std::vector<std::pair<int, int>> h(2 * pts.size());
    size_t k = 0;
    for (size_t i = 0; i < pts.size(); i++) {
        while (k >= 2 && cross(h[k - 2], h[k - 1], pts[i]) <= 0) k--;
        h[k++] = pts[i];
    }
    for (size_t i = pts.size() - 1, t = k + 1; i > 0; i--) {
        while (k >= t && cross(h[k - 2], h[k - 1], pts[i - 1]) <= 0) k--;
        h[k++] = pts[i - 1];
    }
    h.resize(k - 1);
    int x0 = 1 << 30, x1 = -1, y0 = 1 << 30, y1 = -1;
    for (auto& p : pts) { x0 = std::min(x0, p.first); x1 = std::max(x1, p.first); y0 = std::min(y0, p.second); y1 = std::max(y1, p.second); }
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            bool in = true;
            for (size_t i = 0; i < h.size() && in; i++)
                if (cross(h[i], h[(i + 1) % h.size()], std::make_pair(x, y)) < 0) in = false;
            if (in) m[zoff + (size_t)y * X + x] = 1;
        }
}

}  // namespace

bool cfg_uses_spine_hints(const TissueConfig& cfg) {
    if (cfg.region == "spine") return true;
    for (const auto& c : cfg.classes) {
        if (!c.enabled) continue;
        uint16_t rq = 0, fb = 0;
        if (hint_bits_for(c, rq, fb) && ((rq | fb) & ~(uint16_t)(HB_BODY | kBoneHintBits))) return true;
    }
    return false;
}

bool hint_bits_for(const TissueClass& c, uint16_t& req, uint16_t& forb) {
    req = 0;
    forb = 0;
    const std::string& s = c.spatial;
    if (s.empty()) return false;
    if (s == "outside_body") { forb = HB_BODY; return true; }
    if (s == "inside_body") { req = HB_BODY; return true; }
    if (s == "inside_canal") {
        req = HB_CANAL;
        if (c.name == "spinal_cord") forb = HB_CANAL_BELOW_CONUS;
        return true;
    }
    if (s == "inside_canal_below_conus") { req = HB_CANAL | HB_CANAL_BELOW_CONUS; return true; }
    if (s == "inside_canal_any") { req = HB_CANAL; return true; }
    if (s == "inside_spinal_column") { req = HB_COLUMN; return true; }
    if (s == "outside_spinal_column") { forb = HB_COLUMN | HB_CANAL; return true; }
    if (s == "inside_disc") { req = HB_DISC; return true; }
    if (s == "inside_vertebral_body") { req = HB_VERTEBRA; return true; }
    if (s == "outside_vertebral_body") { forb = HB_VERTEBRA; return true; }
    if (s == "outside_spine") { forb = HB_SPINE; return true; }
    if (s == "outside_canal") { forb = HB_CANAL; return true; }
    if (s == "spine_region") { req = HB_SPINE_REGION; return true; }
    if (s == "posterior_arch") { req = HB_ARCH; return true; }
    if (s == "anterior_to_vertebral_body") { req = HB_ANT_VB; return true; }
    if (s == "inside_bone") { req = HB_BONE; return true; }
    if (s == "outside_bone") { forb = HB_BONE; return true; }
    if (s == "inside_marrow") { req = HB_MARROW; return true; }
    if (s == "inside_bone_cortex") { req = HB_CORTEX; return true; }
    if (s == "adjacent_to_bone") { req = HB_NEAR_BONE; return true; }
    return false;
}

static std::shared_ptr<SpatialMasks> build_spatial_masks(const MultiChannel& mc, const TissueConfig& cfg,
                                                         std::string* log, ThreadPool* pool);

static double adjacent_mm_of(const TissueConfig& cfg) {
    MrBoneSettings s;
    return mr_bone_settings(cfg, s, nullptr) ? s.adjacentMm : 3.0;
}

static bool cfg_uses_hint(const TissueConfig& cfg, const char* h) {
    for (const auto& c : cfg.classes)
        if (c.enabled && c.spatial == h) return true;
    return false;
}

// Bone bits from mc.bone (cleared first).
static void add_bone_bits(const MultiChannel& mc, const TissueConfig& cfg, SpatialMasks& sm, std::string* log,
                          ThreadPool* pool) {
    const size_t N = sm.bits.size();
    for (size_t p = 0; p < N; p++) sm.bits[p] &= (uint16_t)~kBoneHintBits;
    if (mc.bone.size() != N || N == 0) return;
    size_t nb = 0;
    for (size_t p = 0; p < N; p++) {
        uint8_t c = mc.bone.data[p];
        if (!c) continue;
        nb++;
        uint16_t b = HB_BONE;
        if (c == kBoneMarrow || c == kBoneMarrowSpace) b |= HB_MARROW;
        if (c == kBoneCortex) b |= HB_CORTEX;
        sm.bits[p] |= b;
    }
    if (cfg_uses_hint(cfg, "adjacent_to_bone") && nb) {
        const double mm = adjacent_mm_of(cfg);
        std::vector<uint8_t> env(N);
        for (size_t p = 0; p < N; p++) env[p] = mc.bone.data[p] ? 1 : 0;
        Vec3 s = mc.bone.spacing();
        const double sp[3] = {s.x > 0 ? s.x : 1, s.y > 0 ? s.y : 1, s.z > 0 ? s.z : 1};
        std::vector<float> d2;
        vm::edt_sq(env.data(), vm::Dims(mc.bone.nx, mc.bone.ny, mc.bone.nz), sp, d2, pool);
        const float r2 = (float)(mm * mm);
        size_t nn = 0;
        for (size_t p = 0; p < N; p++)
            if (d2[p] <= r2) {
                sm.bits[p] |= HB_NEAR_BONE;
                nn++;
            }
        logf(log, "spatial: adjacent_to_bone = within %.1f mm of the MRI bone envelope (%.1f cm3)\n", mm,
             nn * std::fabs(mc.bone.ijk2lps.det3()) / 1000.0);
    }
}

std::shared_ptr<SpatialMasks> get_spatial_masks(const MultiChannel& mc, const TissueConfig& cfg, std::string* log,
                                                ThreadPool* pool) {
    const std::string base = signature_of(cfg);
    char bsig[96];
    std::snprintf(bsig, sizeof bsig, "|bone:%u:%zu:%g", mc.boneVersion, mc.bone.size(), adjacent_mm_of(cfg));
    const std::string full = base + bsig;
    if (mc.spatial && mc.spatial->signature == full) return mc.spatial;
    std::shared_ptr<SpatialMasks> sm;
    if (mc.spatial && mc.spatial->baseSignature == base) {
        sm = mc.spatial;   // spine masks still valid: only the bone bits change (updated in place)
    } else {
        mc.spatial.reset();
        sm = build_spatial_masks(mc, cfg, log, pool);
        sm->baseSignature = base;
    }
    add_bone_bits(mc, cfg, *sm, log, pool);
    sm->signature = full;
    mc.spatial = sm;
    return sm;
}

static std::shared_ptr<SpatialMasks> build_spatial_masks(const MultiChannel& mc, const TissueConfig& cfg,
                                                         std::string* log, ThreadPool* pool) {
    std::string sig = signature_of(cfg);
    if (mc.spatial && mc.spatial->signature == sig) return mc.spatial;
    Timer tm;
    auto sm = std::make_shared<SpatialMasks>();
    std::string& L = sm->log;
    sm->signature = sig;
    const VolumeF* ref = nullptr;
    for (int c = 0; c < kNumChannels; c++)
        if (mc.has[c] && !mc.norm[c].empty()) { ref = &mc.norm[c]; break; }
    if (!ref) {
        mc.spatial = sm;
        return sm;
    }
    ThreadPool& tp = pool ? *pool : global_pool();
    sm->nx = ref->nx; sm->ny = ref->ny; sm->nz = ref->nz;
    size_t N = ref->size();
    sm->bits.assign(N, 0);
    bool haveBody = mc.body.size() == N;
    if (haveBody)
        for (size_t p = 0; p < N; p++) sm->bits[p] = mc.body.data[p] ? HB_BODY : 0;

    if (!cfg_uses_spine_hints(cfg)) {
        logf(&L, "spatial: preset %s uses no anatomical (spine) hints; body mask only\n",
             cfg.presetName.empty() ? "(custom)" : cfg.presetName.c_str());
        mc.spatial = sm;
        if (log) *log += L;
        return sm;
    }
    // channel slots used by the spine analysis (by name; identity for unnamed data)
    int map[kNumChannels];
    {
        TissueConfig names;
        for (const char* n : {"T2", "T1", "STIR"}) names.channels.push_back(default_channel_spec(n));
        class_slot_map(names, mc, map);
    }
    const int CT2 = map[0], CT1 = map[1], CSTIR = map[2];
    // ---- low-res canonical grids
    int f[3];
    factors_for(*ref, 1.0, f);
    LowRes lrs[kNumChannels];
    bool have[kNumChannels];
    for (int c = 0; c < kNumChannels; c++) {
        have[c] = mc.has[c] && !mc.norm[c].empty();
        if (have[c]) lrs[c] = downsample_mean(mc.norm[c], f[0], f[1], f[2], &tp);
    }
    auto haveCh = [&](int c) { return c >= 0 && have[c]; };
    int first = -1;
    for (int c : {CT2, CT1, CSTIR})
        if (first < 0 && haveCh(c)) first = c;
    for (int c = 0; c < kNumChannels && first < 0; c++)
        if (have[c]) first = c;
    Canon cn = make_canon(lrs[first]);
    if (!cn.ok || !haveCh(CT2)) {
        logf(&L, "spatial: %s; anatomical hints disabled\n", !cn.ok ? "volume axes are not axis-aligned" : "no T2 channel");
        mc.spatial = sm;
        if (log) *log += L;
        return sm;
    }
    const int X = cn.n[0], Y = cn.n[1], Z = cn.n[2];
    const size_t NC = cn.total();
    std::vector<float> cv[kNumChannels];
    for (int c = 0; c < kNumChannels; c++) {
        if (!have[c]) continue;
        cv[c].assign(NC, NAN);
        for (int k = 0; k < lrs[c].nz; k++)
            for (int j = 0; j < lrs[c].ny; j++)
                for (int i = 0; i < lrs[c].nx; i++) {
                    int cc[3];
                    voxel_to_canon(cn, i, j, k, cc);
                    cv[c][cn.idx(cc[0], cc[1], cc[2])] = lrs[c].v[lrs[c].index(i, j, k)];
                }
    }
    auto vals = [&](size_t p, float v[kNumChannels]) {
        for (int c = 0; c < kNumChannels; c++) v[c] = have[c] ? cv[c][p] : NAN;
    };
    const double dx = cn.sp[0], dy = cn.sp[1], dz = cn.sp[2];
    auto mmToVox = [&](double mm, int ax) { return std::max(1, (int)std::lround(mm / cn.sp[ax])); };

    // class ranges re-indexed to MultiChannel slots
    TissueClass csfM, cordM, fatM, edM;
    auto remap = [&](const char* n, TissueClass& dst) -> const TissueClass* {
        const TissueClass* t = cfg.byName(n);
        if (!t) return nullptr;
        dst = class_in_mc_slots(*t, cfg, mc);
        return &dst;
    };
    const TissueClass* tCsf = remap("csf", csfM);
    const TissueClass* tCord = remap("spinal_cord", cordM);
    const TissueClass* tFat = remap("marrow_fatty", fatM);
    const TissueClass* tEd = remap("marrow_edema", edM);

    // ---- A1/A2: CSF candidates -> canal tube
    Mask C0(NC, 0);
    TissueClass csfDef;
    if (!tCsf) {
        csfDef.hasRange[CT2] = true; csfDef.lo[CT2] = 3.5f; csfDef.hi[CT2] = kOpenRange;
        if (CT1 >= 0) { csfDef.hasRange[CT1] = true; csfDef.lo[CT1] = 0; csfDef.hi[CT1] = 0.9f; }
        tCsf = &csfDef;
    }
    size_t nC0 = 0;
    for (size_t p = 0; p < NC; p++) {
        float v[kNumChannels];
        vals(p, v);
        if (v[CT2] != v[CT2]) continue;
        if (in_box(tCsf, v)) { C0[p] = 1; nC0++; }
    }
    Mask C1 = C0;
    erode_n(C1, 1, X, Y, Z);
    std::vector<int> lab;
    std::vector<Comp> comps;
    int nl = label_components(C1, X, Y, Z, lab, comps);
    // body centre in x (for the centred-tube preference)
    double bx = 0;
    size_t bn = 0;
    {
        std::vector<uint8_t> bm(NC, 0);
        if (haveBody) {
            // downsample body into canonical grid by sampling the full-res mask at block centres
            for (int k = 0; k < lrs[first].nz; k++)
                for (int j = 0; j < lrs[first].ny; j++)
                    for (int i = 0; i < lrs[first].nx; i++) {
                        int fi = std::min(ref->nx - 1, i * f[0] + f[0] / 2), fj = std::min(ref->ny - 1, j * f[1] + f[1] / 2),
                            fk = std::min(ref->nz - 1, k * f[2] + f[2] / 2);
                        int cc[3];
                        voxel_to_canon(cn, i, j, k, cc);
                        bm[cn.idx(cc[0], cc[1], cc[2])] = mc.body.data[((size_t)fk * ref->ny + fj) * ref->nx + fi];
                    }
        }
        for (size_t p = 0; p < NC; p++)
            if (bm[p]) { bx += (double)(p % X); bn++; }
        bx = bn ? bx / (double)bn : X * 0.5;
    }
    {   // diagnostic: the tallest candidate tubes
        std::vector<std::pair<double, int>> tall;
        for (int c = 1; c <= nl; c++) tall.push_back({(comps[c].hi[2] - comps[c].lo[2] + 1) * dz, c});
        std::sort(tall.rbegin(), tall.rend());
        for (size_t i = 0; i < tall.size() && i < 6; i++) {
            const Comp& cp = comps[tall[i].second];
            logf(&L, "  csf-candidate %d: %zu vox, extent L %.0f P %.0f S %.0f mm, centre L-idx %.0f (body centre %.0f)\n", tall[i].second,
                 cp.count, (cp.hi[0] - cp.lo[0] + 1) * dx, (cp.hi[1] - cp.lo[1] + 1) * dy, tall[i].first, cp.sum[0] / cp.count, bx);
        }
    }
    int best = 0;
    double bestScore = -1e30;
    for (int c = 1; c <= nl; c++) {
        const Comp& cp = comps[c];
        double zext = (cp.hi[2] - cp.lo[2] + 1) * dz, xext = (cp.hi[0] - cp.lo[0] + 1) * dx, yext = (cp.hi[1] - cp.lo[1] + 1) * dy;
        if (zext < 30 || cp.count < 200) continue;
        if (xext > 60 || yext > 50) continue;
        double cx = cp.sum[0] / cp.count;
        if (std::fabs(cx - bx) * dx > 30.0) continue;   // the canal lies near the L-R centre of the FOV
        double score = zext - 0.5 * std::fabs(cx - bx) * dx + 1e-6 * (double)cp.count;
        if (score > bestScore) { bestScore = score; best = c; }
    }
    if (!best) {
        logf(&L, "spatial: no canal-like CSF tube found (%zu CSF-candidate voxels, %d components); hints limited to body\n",
             nC0, nl);
        mc.spatial = sm;
        if (log) *log += L;
        return sm;
    }
    Mask S(NC, 0);
    for (size_t p = 0; p < NC; p++) S[p] = lab[p] == best;
    {   // undo the erosion inside C0
        Mask t;
        dilate1(S, t, X, Y, Z);
        for (size_t p = 0; p < NC; p++) S[p] = (t[p] && C0[p]) || S[p];
    }
    // ---- A3: per-slice convex hull
    Mask canal(NC, 0);
    int zlo = Z, zhi = -1;
    std::vector<double> xcz(Z, -1), yaz(Z, -1), ypz(Z, -1);
    {
        std::vector<std::vector<std::pair<int, int>>> pts(Z);
        for (int z = 0; z < Z; z++)
            for (int y = 0; y < Y; y++)
                for (int x = 0; x < X; x++)
                    if (S[cn.idx(x, y, z)]) pts[z].push_back({x, y});
        for (int z = 0; z < Z; z++) {
            if (pts[z].size() < 3) continue;
            zlo = std::min(zlo, z);
            zhi = std::max(zhi, z);
        }
        // Track the tube beyond the eroded core (stenosis / thin CSF): follow CSF-candidate voxels
        // inside a window around the previous slice's centre, bridging gaps of up to 25 mm.
        auto track = [&](int zs, int dir) {
            double sx = 0, sy = 0, mnx = 1e9, mxx = -1e9, mny = 1e9, mxy = -1e9;
            for (auto& q : pts[zs]) { sx += q.first; sy += q.second; mnx = std::min<double>(mnx, q.first); mxx = std::max<double>(mxx, q.first); mny = std::min<double>(mny, q.second); mxy = std::max<double>(mxy, q.second); }
            double xc = sx / pts[zs].size(), yc = sy / pts[zs].size();
            double hx = std::max(6.0 / dx, (mxx - mnx) / 2.0) + 3.0 / dx, hy = std::max(5.0 / dy, (mxy - mny) / 2.0) + 3.0 / dy;
            hx = std::min(hx, 12.0 / dx);
            hy = std::min(hy, 14.0 / dy);
            int gap = 0;
            int last = zs;
            for (int z = zs + dir; z >= 0 && z < Z; z += dir) {
                std::vector<std::pair<int, int>> got;
                double gx = 0, gy = 0;
                for (int y = std::max(0, (int)(yc - hy)); y <= std::min(Y - 1, (int)(yc + hy)); y++)
                    for (int x = std::max(0, (int)(xc - hx)); x <= std::min(X - 1, (int)(xc + hx)); x++)
                        if (C0[cn.idx(x, y, z)]) { got.push_back({x, y}); gx += x; gy += y; }
                if (got.size() >= 6) {
                    pts[z] = got;
                    xc = 0.6 * xc + 0.4 * gx / got.size();
                    yc = 0.6 * yc + 0.4 * gy / got.size();
                    gap = 0;
                    last = z;
                } else {
                    if (++gap * dz > 25.0) break;
                    pts[z] = pts[z - dir];
                }
            }
            // drop the trailing bridged slices that never reconnected
            for (int z = last + dir; z >= 0 && z < Z && !pts[z].empty() && z != zs; z += dir) {
                if (pts[z] == pts[z - dir] || true) pts[z].clear();
                if (z == zs) break;
            }
        };
        if (zhi >= zlo) {
            int a = zlo, b = zhi;
            if (pts[b].size() >= 3) track(b, 1);
            if (pts[a].size() >= 3) track(a, -1);
            zlo = Z; zhi = -1;
            for (int z = 0; z < Z; z++)
                if (pts[z].size() >= 3) { zlo = std::min(zlo, z); zhi = std::max(zhi, z); }
        }
        for (int z = zlo; z <= zhi; z++) {
            if (pts[z].size() < 3) continue;
            convex_hull_fill(pts[z], canal, X, Y, cn.idx(0, 0, z));
        }
        // fill thin gaps in z by copying the previous non-empty slice
        int last = -1;
        for (int z = zlo; z <= zhi; z++) {
            bool any = false;
            for (int y = 0; y < Y && !any; y++)
                for (int x = 0; x < X; x++)
                    if (canal[cn.idx(x, y, z)]) { any = true; break; }
            if (any) { last = z; continue; }
            if (last >= 0)
                for (size_t q = 0; q < (size_t)X * Y; q++) canal[cn.idx(0, 0, z) + q] = canal[cn.idx(0, 0, last) + q];
        }
        Mask t = canal;
        dilate1(canal, t, X, Y, Z);   // include the dural wall
        for (int z = 0; z < Z; z++) {
            if (z < zlo || z > zhi) {
                for (size_t q = 0; q < (size_t)X * Y; q++) t[cn.idx(0, 0, z) + q] = 0;
            }
        }
        canal.swap(t);
        for (int z = zlo; z <= zhi; z++) {
            double sx = 0, ymin = 1e30, ymax = -1;
            size_t cnt = 0;
            for (int y = 0; y < Y; y++)
                for (int x = 0; x < X; x++)
                    if (canal[cn.idx(x, y, z)]) { sx += x; ymin = std::min<double>(ymin, y); ymax = std::max<double>(ymax, y); cnt++; }
            if (cnt) { xcz[z] = sx / cnt; yaz[z] = ymin; ypz[z] = ymax; }
        }
    }
    sm->canalFound = true;
    sm->canalLengthMm = (zhi - zlo + 1) * dz;
    // fill/extend and smooth the centreline profile
    auto extend = [&](std::vector<double>& a) {
        int lastv = -1;
        for (int z = 0; z < Z; z++) {
            if (a[z] >= 0) lastv = z;
            else if (lastv >= 0) a[z] = a[lastv];
        }
        int nxt = -1;
        for (int z = Z - 1; z >= 0; z--) {
            if (a[z] >= 0) nxt = z;
            else if (nxt >= 0) a[z] = a[nxt];
        }
    };
    extend(xcz);
    extend(yaz);
    extend(ypz);
    xcz = median1d(xcz, mmToVox(6, 2));
    yaz = median1d(yaz, mmToVox(6, 2));
    ypz = median1d(ypz, mmToVox(6, 2));

    // ---- A4: conus level (opened cord-like blob inside the canal)
    int conusZ = zhi + 1;  // canonical z index of the conus tip; canal below it is cauda equina
    if (tCord && haveCh(CT1)) {
        Mask cordLike(NC, 0);
        size_t nco = 0;
        for (size_t p = 0; p < NC; p++) {
            if (!canal[p]) continue;
            float v[kNumChannels];
            vals(p, v);
            if (in_box(tCord, v) && !in_box(tCsf, v)) { cordLike[p] = 1; nco++; }
        }
        Mask op = cordLike;
        int r = mmToVox(2.0, 0);
        erode_n(op, r, X, Y, Z);
        std::vector<int> lab2;
        std::vector<Comp> comps2;
        int n2 = label_components(op, X, Y, Z, lab2, comps2);
        int bc = 0;
        size_t bestN = 0;
        for (int c = 1; c <= n2; c++) {
            double zext = (comps2[c].hi[2] - comps2[c].lo[2] + 1) * dz;
            if (zext >= 12 && comps2[c].count > bestN) { bestN = comps2[c].count; bc = c; }
        }
        if (bc) {
            conusZ = comps2[bc].lo[2];
            logf(&L, "spatial: cord-like blob %.0f mm long (tip at canonical z %d)\n",
                 (comps2[bc].hi[2] - comps2[bc].lo[2] + 1) * dz, conusZ);
        } else {
            logf(&L, "spatial: no cord blob (%zu cord-like voxels in canal); whole canal treated as cauda equina\n", nco);
            conusZ = zhi + 1;
        }
    }
    Mask canalBelow(NC, 0);
    for (int z = zlo; z <= zhi; z++)
        if (z < conusZ)
            for (size_t q = 0; q < (size_t)X * Y; q++) canalBelow[cn.idx(0, 0, z) + q] = canal[cn.idx(0, 0, z) + q];

    // ---- A5: vertebral bodies from the midline sagittal footprint
    Mask V0(NC, 0);
    for (size_t p = 0; p < NC; p++) {
        float v[kNumChannels];
        vals(p, v);
        if (v[CT2] != v[CT2]) continue;
        if (in_box(tFat, v) || in_box(tEd, v)) V0[p] = 1;
    }
    const int bandHalf = mmToVox(6, 0);
    const double depthMm = 55;
    std::vector<uint8_t> foot((size_t)Y * Z, 0);
    for (int z = 0; z < Z; z++) {
        int xc = (int)std::lround(xcz[z]);
        int ya = (int)std::lround(yaz[z]);
        int y0 = std::max(0, ya - (int)std::lround(depthMm / dy));
        for (int y = y0; y <= std::min(Y - 1, ya + 1); y++) {
            int cnt = 0, tot = 0;
            for (int x = std::max(0, xc - bandHalf); x <= std::min(X - 1, xc + bandHalf); x++) {
                tot++;
                cnt += V0[cn.idx(x, y, z)] && !C0[cn.idx(x, y, z)];
            }
            if (tot && cnt * 2 >= tot) foot[(size_t)z * Y + y] = 1;
        }
    }
    Mask foot0 = foot;
    erode_n(foot, mmToVox(2, 1), Y, Z, 1);
    std::vector<int> lab2;
    std::vector<Comp> comps2;
    int n2 = label_components(foot, Y, Z, 1, lab2, comps2);
    Mask footKeep(foot.size(), 0);
    int nv = 0;
    std::vector<double> vertZc;   // canonical z centroids of the kept footprints
    for (int c = 1; c <= n2; c++) {
        double area = (double)comps2[c].count * dy * dz;
        if (area < 100) continue;
        nv++;
        vertZc.push_back(comps2[c].sum[1] / (double)comps2[c].count);
        for (size_t q = 0; q < foot.size(); q++)
            if (lab2[q] == c) footKeep[q] = 1;
    }
    {   // geodesic dilation back into the un-eroded footprint
        for (int i = 0; i < mmToVox(2, 1) + 1; i++) {
            Mask t;
            dilate1(footKeep, t, Y, Z, 1);
            for (size_t q = 0; q < foot.size(); q++) footKeep[q] = t[q] && foot0[q];
        }
    }
    Mask E(NC, 0), V(NC, 0);
    const int latHalf = mmToVox(32, 0);
    for (int z = 0; z < Z; z++) {
        int xc = (int)std::lround(xcz[z]);
        for (int y = 0; y < Y; y++) {
            if (!footKeep[(size_t)z * Y + y]) continue;
            for (int x = std::max(0, xc - latHalf); x <= std::min(X - 1, xc + latHalf); x++) E[cn.idx(x, y, z)] = 1;
        }
    }
    for (size_t p = 0; p < NC; p++) V[p] = E[p] && V0[p] && !C0[p];
    {
        Mask t = V;
        erode_n(t, 1, X, Y, Z);
        dilate_n(t, 1, X, Y, Z);  // opening
        for (size_t p = 0; p < NC; p++) t[p] = t[p] && V[p];
        V.swap(t);
        // closing inside E (fills the cortical rim / dark lesions)
        morph_xy(V, 4, true, X, Y, Z);
        for (size_t p = 0; p < NC; p++) V[p] = V[p] && E[p];
        morph_xy(V, 4, false, X, Y, Z);
        for (size_t p = 0; p < NC; p++) V[p] = V[p] && E[p];
    }
    // drop tiny pieces
    {
        std::vector<int> l3;
        std::vector<Comp> c3;
        int n3 = label_components(V, X, Y, Z, l3, c3);
        std::vector<uint8_t> keepC(n3 + 1, 0);
        int cntV = 0;
        for (int c = 1; c <= n3; c++)
            if ((double)c3[c].count * dx * dy * dz >= 3000.0) { keepC[c] = 1; cntV++; }
        for (size_t p = 0; p < NC; p++) V[p] = l3[p] && keepC[l3[p]];
        sm->vertebraCount = cntV;
        logf(&L, "spatial: %d vertebral-body components (%d midline footprints)\n", cntV, nv);
    }

    // ---- A6: discs = gaps between consecutive vertebral-body footprints in the midline
    // sagittal plane (reliable: the footprints are filled 2-D regions), extruded laterally over
    // the x-extent of the adjacent vertebral bodies.
    Mask D(NC, 0);
    {
        const int minGap = std::max(1, mmToVox(2.0, 2)), maxGap = mmToVox(22.0, 2);
        // footprint widened in y (anterior/posterior) so the gaps cover the disc rim
        Mask fd = footKeep;
        for (int it = 0; it < mmToVox(3.0, 1); it++) {
            Mask t2(fd.size(), 0);
            for (int z = 0; z < Z; z++)
                for (int y = 0; y < Y; y++) {
                    size_t q = (size_t)z * Y + y;
                    uint8_t v = fd[q];
                    if (!v && y > 0) v = fd[q - 1];
                    if (!v && y + 1 < Y) v = fd[q + 1];
                    t2[q] = v;
                }
            fd.swap(t2);
        }
        Mask gap2(fd.size(), 0);
        for (int y = 0; y < Y; y++) {
            int lastEnd = -1;
            bool inRun = false;
            for (int z = 0; z < Z; z++) {
                bool v = fd[(size_t)z * Y + y];
                if (v) {
                    if (!inRun && lastEnd >= 0) {
                        int gp = z - lastEnd - 1;
                        if (gp >= minGap && gp <= maxGap)
                            for (int q = lastEnd + 1; q < z; q++) gap2[(size_t)q * Y + y] = 1;
                    }
                    inRun = true;
                    lastEnd = z;
                } else {
                    inRun = false;
                }
            }
        }
        for (size_t q = 0; q < gap2.size(); q++) gap2[q] = gap2[q] && !footKeep[q];
        std::vector<int> gl;
        std::vector<Comp> gc;
        int ng = label_components(gap2, Y, Z, 1, gl, gc);
        const int margin = mmToVox(6.0, 2);
        int cntD = 0;
        // footprint sizes: a disc is only labelled between two plausibly sized vertebral bodies
        std::vector<int> fl;
        std::vector<Comp> fcs;
        int nf = label_components(footKeep, Y, Z, 1, fl, fcs);
        std::vector<std::pair<double, double>> fz;   // (centroid z, area)
        std::vector<double> areas;
        for (int c = 1; c <= nf; c++) {
            fz.push_back({fcs[c].sum[1] / (double)fcs[c].count, (double)fcs[c].count});
            areas.push_back((double)fcs[c].count);
        }
        std::sort(fz.begin(), fz.end());
        double medArea = 0;
        if (!areas.empty()) { std::sort(areas.begin(), areas.end()); medArea = areas[areas.size() / 2]; }
        for (int c = 1; c <= ng; c++) {
            if ((double)gc[c].count * dy * dz < 60.0) continue;   // tiny sliver
            double zc = gc[c].sum[1] / (double)gc[c].count;
            int fi = -1;
            for (size_t i = 0; i + 1 < fz.size(); i++)
                if (fz[i].first < zc && zc < fz[i + 1].first) { fi = (int)i; break; }
            if (fi < 0 || fz[fi].second < 0.45 * medArea || fz[fi + 1].second < 0.45 * medArea) continue;
            // lateral extent = intersection of the extents of the bodies above and below the gap
            int lo2[2] = {X, X}, hi2[2] = {-1, -1};
            for (int side = 0; side < 2; side++) {
                int za = side ? gc[c].hi[1] + 1 : std::max(0, gc[c].lo[1] - margin);
                int zb = side ? std::min(Z - 1, gc[c].hi[1] + margin) : gc[c].lo[1] - 1;
                for (int z = za; z <= zb; z++)
                    for (int y = gc[c].lo[0]; y <= gc[c].hi[0]; y++)
                        for (int x = 0; x < X; x++)
                            if (V[cn.idx(x, y, z)]) { lo2[side] = std::min(lo2[side], x); hi2[side] = std::max(hi2[side], x); }
            }
            int xlo = std::max(lo2[0], lo2[1]), xhi = std::min(hi2[0], hi2[1]);
            if (hi2[0] < 0 || hi2[1] < 0 || xhi < xlo) continue;
            double xmid = 0.5 * (xlo + xhi), xh = 0.5 * (xhi - xlo) + 1;
            for (int z = gc[c].lo[1]; z <= gc[c].hi[1]; z++)
                for (int y = gc[c].lo[0]; y <= gc[c].hi[0]; y++) {
                    if (gl[(size_t)z * Y + y] != c) continue;
                    for (int x = xlo; x <= xhi; x++) {
                        // elliptical lateral outline (disc is oval in the axial plane)
                        double u = (x - xmid) / xh;
                        if (u * u > 1.0) continue;
                        size_t q = cn.idx(x, y, z);
                        if (!V[q] && !canal[q]) D[q] = 1;
                    }
                }
            cntD++;
        }
        sm->discCount = cntD;
        logf(&L, "spatial: %d disc components\n", cntD);
    }

    // ---- A7/A8: spine envelope and pre-vertebral region
    Mask spine(NC, 0), ant(NC, 0);
    for (size_t p = 0; p < NC; p++) spine[p] = V[p] || D[p] || canal[p];
    dilate_n(spine, mmToVox(4.0, 0), X, Y, Z);
    // spine region: bodies, discs and canal dilated by ~8 mm plus the posterior elements
    // (a prism behind the canal: laminae, facets, spinous process)
    Mask sreg(NC, 0), arch(NC, 0);
    for (size_t p = 0; p < NC; p++) sreg[p] = V[p] || D[p] || canal[p];
    dilate_n(sreg, mmToVox(8.0, 0), X, Y, Z);
    // posterior arch: prism around/behind the canal (pedicles beside it, laminae and facets
    // around it, spinous process behind it), minus canal, bodies and discs
    {
        Mask cd = canal;
        dilate_n(cd, 1, X, Y, Z);
        for (int z = 0; z < Z; z++) {
            if (z < zlo - mmToVox(10, 2) || z > zhi + mmToVox(10, 2)) continue;
            int xc = (int)std::lround(xcz[z]);
            int y0 = std::max(0, (int)std::lround(yaz[z] - 4.0 / dy));
            int yMid = std::min(Y - 1, (int)std::lround(ypz[z] + 36.0 / dy));    // spinous process (midline)
            int yLat = std::min(Y - 1, (int)std::lround(ypz[z] + 18.0 / dy));    // pedicles / facets / laminae (lateral)
            for (int y = y0; y <= yMid; y++)
                for (int x = std::max(0, xc - (int)std::lround(30.0 / dx)); x <= std::min(X - 1, xc + (int)std::lround(30.0 / dx)); x++) {
                    size_t q = cn.idx(x, y, z);
                    sreg[q] = 1;
                    bool mid = std::fabs((x - xc) * dx) <= 9.0;
                    if (!cd[q] && !V[q] && !D[q] && (mid || y <= yLat)) arch[q] = 1;
                }
        }
    }
    {
        std::vector<double> yv(Z, -1);
        for (int z = 0; z < Z; z++) {
            int ym = Y;
            for (int y = 0; y < Y && ym == Y; y++)
                for (int x = 0; x < X; x++)
                    if (V[cn.idx(x, y, z)]) { ym = y; break; }
            if (ym < Y) yv[z] = ym;
        }
        std::vector<double> yv2 = yv;
        int r = mmToVox(10, 2);
        for (int z = 0; z < Z; z++) {   // moving minimum over +-10 mm bridges the discs
            double m = -1;
            for (int q = std::max(0, z - r); q <= std::min(Z - 1, z + r); q++)
                if (yv[q] >= 0 && (m < 0 || yv[q] < m)) m = yv[q];
            yv2[z] = m;
        }
        int depth = (int)std::lround(45.0 / dy), lat = (int)std::lround(55.0 / dx);
        for (int z = 0; z < Z; z++) {
            if (yv2[z] < 0) continue;
            int xc = (int)std::lround(xcz[z]);
            for (int y = std::max(0, (int)yv2[z] - depth); y < (int)yv2[z]; y++)
                for (int x = std::max(0, xc - lat); x <= std::min(X - 1, xc + lat); x++) ant[cn.idx(x, y, z)] = 1;
        }
    }

    // ---- spinal column band (any spine level): in front of the canal along its whole length,
    // depth 30 mm, +-20 mm left/right of the canal centre (vertebral bodies and discs without
    // the lumbar body/disc detection; used by the cervical/thoracic preset)
    Mask column(NC, 0);
    {
        int depth = (int)std::lround(30.0 / dy), lat = (int)std::lround(20.0 / dx);
        for (int z = zlo; z <= zhi; z++) {
            if (yaz[z] < 0 || xcz[z] < 0) continue;
            int xc = (int)std::lround(xcz[z]), ya = (int)std::lround(yaz[z]);
            for (int y = std::max(0, ya - depth); y < ya; y++)
                for (int x = std::max(0, xc - lat); x <= std::min(X - 1, xc + lat); x++) {
                    size_t q = cn.idx(x, y, z);
                    if (!canal[q]) column[q] = 1;
                }
        }
    }

    // ---- back to the full-resolution grid
    std::vector<uint16_t> lb(lrs[first].v.size(), 0);  // low-res voxel order bit field
    for (int k = 0; k < lrs[first].nz; k++)
        for (int j = 0; j < lrs[first].ny; j++)
            for (int i = 0; i < lrs[first].nx; i++) {
                int cc[3];
                voxel_to_canon(cn, i, j, k, cc);
                size_t p = cn.idx(cc[0], cc[1], cc[2]);
                uint16_t b = 0;
                if (canal[p]) b |= HB_CANAL;
                if (canalBelow[p]) b |= HB_CANAL_BELOW_CONUS;
                if (D[p]) b |= HB_DISC;
                if (V[p]) b |= HB_VERTEBRA;
                if (spine[p]) b |= HB_SPINE;
                if (ant[p]) b |= HB_ANT_VB;
                if (sreg[p]) b |= HB_SPINE_REGION;
                if (arch[p]) b |= HB_ARCH;
                if (column[p]) b |= HB_COLUMN;
                lb[lrs[first].index(i, j, k)] = b;
            }
    const LowRes& lf = lrs[first];
    tp.parallel_for(0, ref->nz, [&](int64_t k) {
        int K = std::min(lf.nz - 1, (int)k / f[2]);
        for (int j = 0; j < ref->ny; j++) {
            int J = std::min(lf.ny - 1, j / f[1]);
            uint16_t* row = &sm->bits[((size_t)k * ref->ny + j) * ref->nx];
            for (int i = 0; i < ref->nx; i++) row[i] |= lb[lf.index(std::min(lf.nx - 1, i / f[0]), J, K)];
        }
    });
    {   // vertebral body / disc level heights in LPS z
        std::sort(vertZc.begin(), vertZc.end());
        auto zWorld = [&](double cz) {
            int v[3];
            canon_to_voxel(cn, 0, 0, std::min(Z - 1, std::max(0, (int)std::lround(cz))), v);
            return lf.ijk2lps.apply(Vec3(v[0], v[1], v[2])).z;
        };
        for (double z : vertZc) sm->vertebraZ.push_back(zWorld(z));
        for (size_t i = 0; i + 1 < vertZc.size(); i++) sm->discLevelZ.push_back(zWorld(0.5 * (vertZc[i] + vertZc[i + 1])));
        std::sort(sm->vertebraZ.begin(), sm->vertebraZ.end());
        std::sort(sm->discLevelZ.begin(), sm->discLevelZ.end());
    }
    {   // conus z in LPS
        int v[3];
        canon_to_voxel(cn, 0, 0, std::min(Z - 1, conusZ), v);
        Vec3 w = lf.ijk2lps.apply(Vec3(v[0], v[1], v[2]));
        sm->conusZ = w.z;
    }
    logf(&L, "spatial: canal %.0f mm long, centre x-index %.0f; conus tip z = %.1f mm; %d vertebrae, %d discs (%.2f s)\n",
         sm->canalLengthMm, xcz[(zlo + zhi) / 2], sm->conusZ, sm->vertebraCount, sm->discCount, tm.sec());
    mc.spatial = sm;
    if (log) *log += L;
    return sm;
}

}  // namespace dicom
