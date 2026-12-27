// mesh.cpp - marching cubes (CPU + GPU, identical topology), mesh smoothing, QEM
// decimation, normals, label -> mesh extraction.
#include "mesh.h"

#ifdef _MSC_VER
#include <intrin.h>
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <mutex>
#include <queue>
#include <unordered_map>

#include "compute_policy.h"
#include "gpu_kernels.h"
#include "proc_util.h"

namespace dicom {

static inline int bit_count(unsigned v) {
#ifdef _MSC_VER
    return (int)__popcnt(v);
#else
    return __builtin_popcount(v);
#endif
}


using namespace pu;

// ------------------------------------------------------------------ tables
static const int kCorner[8][3] = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}};
static const int kEdgeCorner[12][2] = {{0, 1}, {1, 2}, {3, 2}, {0, 3}, {4, 5}, {5, 6}, {7, 6}, {4, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
static const int kEdgeBase[12][4] = {{0, 0, 0, 0}, {1, 0, 0, 1}, {0, 1, 0, 0}, {0, 0, 0, 1}, {0, 0, 1, 0}, {1, 0, 1, 1},
                                     {0, 1, 1, 0}, {0, 0, 1, 1}, {0, 0, 0, 2}, {1, 0, 0, 2}, {1, 1, 0, 2}, {0, 1, 0, 2}};
static const int kFaces[6][4] = {{0, 1, 2, 3}, {4, 5, 6, 7}, {0, 1, 5, 4}, {3, 2, 6, 7}, {0, 3, 7, 4}, {1, 2, 6, 5}};

static int edge_between(int a, int b) {
    for (int e = 0; e < 12; e++)
        if ((kEdgeCorner[e][0] == a && kEdgeCorner[e][1] == b) || (kEdgeCorner[e][0] == b && kEdgeCorner[e][1] == a)) return e;
    return -1;
}

// Tables are built from face-consistent contour tracing: on each cube face the crossing
// edges are paired (ambiguous faces separate the inside corners), the resulting closed
// loops are fan-triangulated and oriented outward. Because the face rule depends only on
// the four face corner signs, neighbouring cells always agree => watertight output.
static void build_table(int8_t* tab) {
    std::memset(tab, -1, 256 * 16);
    for (int cs = 0; cs < 256; cs++) {
        bool in[8];
        for (int c = 0; c < 8; c++) in[c] = (cs >> c) & 1;
        int nb[12][2];
        int deg[12] = {0};
        for (int f = 0; f < 6; f++) {
            int ce[4], cc[4];
            for (int i = 0; i < 4; i++) {
                cc[i] = kFaces[f][i];
                ce[i] = edge_between(kFaces[f][i], kFaces[f][(i + 1) % 4]);
            }
            std::vector<int> cr;  // crossing positions i (edge i between corner i and i+1)
            for (int i = 0; i < 4; i++)
                if (in[cc[i]] != in[cc[(i + 1) % 4]]) cr.push_back(i);
            auto link = [&](int a, int b) {
                nb[a][deg[a]++] = b;
                nb[b][deg[b]++] = a;
            };
            if (cr.size() == 2) link(ce[cr[0]], ce[cr[1]]);
            else if (cr.size() == 4) {
                if (in[cc[0]]) { link(ce[3], ce[0]); link(ce[1], ce[2]); }
                else { link(ce[0], ce[1]); link(ce[2], ce[3]); }
            }
        }
        bool vis[12] = {false};
        int nt = 0;
        for (int s = 0; s < 12; s++) {
            if (!deg[s] || vis[s]) continue;
            std::vector<int> cyc;
            int prev = -1, cur = s;
            while (!vis[cur]) {
                vis[cur] = true;
                cyc.push_back(cur);
                int nx = nb[cur][0] != prev ? nb[cur][0] : nb[cur][1];
                if (nb[cur][0] == nb[cur][1]) nx = nb[cur][0];
                prev = cur;
                cur = nx;
            }
            if (cyc.size() < 3) continue;
            double nrm[3] = {0, 0, 0}, d[3] = {0, 0, 0};
            auto mid = [&](int e, double* m) {
                for (int a = 0; a < 3; a++) m[a] = 0.5 * (kCorner[kEdgeCorner[e][0]][a] + kCorner[kEdgeCorner[e][1]][a]);
            };
            for (size_t i = 0; i < cyc.size(); i++) {
                double a[3], b[3];
                mid(cyc[i], a);
                mid(cyc[(i + 1) % cyc.size()], b);
                nrm[0] += (a[1] - b[1]) * (a[2] + b[2]);
                nrm[1] += (a[2] - b[2]) * (a[0] + b[0]);
                nrm[2] += (a[0] - b[0]) * (a[1] + b[1]);
                int c0 = kEdgeCorner[cyc[i]][0], c1 = kEdgeCorner[cyc[i]][1];
                int ci = in[c0] ? c0 : c1, co = in[c0] ? c1 : c0;
                for (int k = 0; k < 3; k++) d[k] += kCorner[co][k] - kCorner[ci][k];
            }
            if (nrm[0] * d[0] + nrm[1] * d[1] + nrm[2] * d[2] < 0) std::reverse(cyc.begin(), cyc.end());
            for (size_t i = 1; i + 1 < cyc.size(); i++) {
                if (nt >= 5) break;
                tab[cs * 16 + nt * 3 + 0] = (int8_t)cyc[0];
                tab[cs * 16 + nt * 3 + 1] = (int8_t)cyc[i];
                tab[cs * 16 + nt * 3 + 2] = (int8_t)cyc[i + 1];
                nt++;
            }
        }
    }
}

const int8_t* marching_cubes_table() {
    static int8_t tab[256 * 16];
    static bool built = false;
    static std::mutex m;
    std::lock_guard<std::mutex> lk(m);
    if (!built) { build_table(tab); built = true; }
    return tab;
}

// ------------------------------------------------------------------ CPU marching cubes
static void mc_cpu(const std::vector<float>& f, int nx, int ny, int nz, float iso, std::vector<float>& verts,
                   std::vector<uint32_t>& idx, ThreadPool& tp) {
    const int8_t* tab = marching_cubes_table();
    const size_t sy = nx, sz = (size_t)nx * ny, nv = f.size();
    std::vector<uint8_t> flags(nv);
    std::vector<uint32_t> base(nv);
    int nslab = std::max(1, std::min(std::max(1, tp.size() * 2), nz));
    std::vector<int> zb(nslab + 1);
    for (int s = 0; s <= nslab; s++) zb[s] = (int)((int64_t)nz * s / nslab);
    std::vector<uint64_t> slabSum(nslab, 0);
    tp.parallel_for(0, nslab, [&](int64_t s) {
        uint64_t sum = 0;
        for (int k = zb[s]; k < zb[s + 1]; k++)
            for (int j = 0; j < ny; j++)
                for (int i = 0; i < nx; i++) {
                    size_t p = (size_t)k * sz + (size_t)j * sy + i;
                    bool in0 = f[p] >= iso;
                    uint8_t fl = 0;
                    if (i + 1 < nx && (f[p + 1] >= iso) != in0) fl |= 1;
                    if (j + 1 < ny && (f[p + sy] >= iso) != in0) fl |= 2;
                    if (k + 1 < nz && (f[p + sz] >= iso) != in0) fl |= 4;
                    flags[p] = fl;
                    base[p] = (uint32_t)sum;  // slab-local prefix for now
                    sum += (fl & 1) + ((fl >> 1) & 1) + ((fl >> 2) & 1);
                }
        slabSum[s] = sum;
    });
    std::vector<uint64_t> off(nslab + 1, 0);
    for (int s = 0; s < nslab; s++) off[s + 1] = off[s] + slabSum[s];
    tp.parallel_for(0, nslab, [&](int64_t s) {
        size_t b = (size_t)zb[s] * sz, e = (size_t)zb[s + 1] * sz;
        for (size_t p = b; p < e; p++) base[p] += (uint32_t)off[s];
    });
    size_t V = (size_t)off[nslab];
    verts.assign(V * 3, 0.f);
    tp.parallel_for(0, nslab, [&](int64_t s) {
        for (int k = zb[s]; k < zb[s + 1]; k++)
            for (int j = 0; j < ny; j++)
                for (int i = 0; i < nx; i++) {
                    size_t p = (size_t)k * sz + (size_t)j * sy + i;
                    uint8_t fl = flags[p];
                    if (!fl) continue;
                    uint32_t id = base[p];
                    float f0 = f[p];
                    for (int a = 0; a < 3; a++) {
                        if (!(fl & (1 << a))) continue;
                        size_t q = p + (a == 0 ? 1 : (a == 1 ? sy : sz));
                        float t = (iso - f0) / (f[q] - f0);
                        float* v = &verts[(size_t)id * 3];
                        v[0] = i + (a == 0 ? t : 0.f);
                        v[1] = j + (a == 1 ? t : 0.f);
                        v[2] = k + (a == 2 ? t : 0.f);
                        id++;
                    }
                }
    });
    auto cellCase = [&](size_t p) {
        int c = 0;
        c |= (f[p] >= iso) << 0;
        c |= (f[p + 1] >= iso) << 1;
        c |= (f[p + sy + 1] >= iso) << 2;
        c |= (f[p + sy] >= iso) << 3;
        c |= (f[p + sz] >= iso) << 4;
        c |= (f[p + sz + 1] >= iso) << 5;
        c |= (f[p + sz + sy + 1] >= iso) << 6;
        c |= (f[p + sz + sy] >= iso) << 7;
        return c;
    };
    if (nz < 2 || nx < 2 || ny < 2) { idx.clear(); return; }
    int cslab = std::max(1, std::min(nslab, nz - 1));
    std::vector<int> cb(cslab + 1);
    for (int s = 0; s <= cslab; s++) cb[s] = (int)((int64_t)(nz - 1) * s / cslab);
    std::vector<uint64_t> tcount(cslab, 0);
    tp.parallel_for(0, cslab, [&](int64_t s) {
        uint64_t c = 0;
        for (int k = cb[s]; k < cb[s + 1]; k++)
            for (int j = 0; j < ny - 1; j++)
                for (int i = 0; i < nx - 1; i++) {
                    int cs = cellCase((size_t)k * sz + (size_t)j * sy + i);
                    int n = 0;
                    while (n < 15 && tab[cs * 16 + n] >= 0) n++;
                    c += n / 3;
                }
        tcount[s] = c;
    });
    std::vector<uint64_t> toff(cslab + 1, 0);
    for (int s = 0; s < cslab; s++) toff[s + 1] = toff[s] + tcount[s];
    idx.assign((size_t)toff[cslab] * 3, 0);
    tp.parallel_for(0, cslab, [&](int64_t s) {
        size_t o = (size_t)toff[s] * 3;
        for (int k = cb[s]; k < cb[s + 1]; k++)
            for (int j = 0; j < ny - 1; j++)
                for (int i = 0; i < nx - 1; i++) {
                    size_t p = (size_t)k * sz + (size_t)j * sy + i;
                    int cs = cellCase(p);
                    for (int t = 0; t < 15 && tab[cs * 16 + t] >= 0; t++) {
                        int e = tab[cs * 16 + t];
                        size_t g = (size_t)(k + kEdgeBase[e][2]) * sz + (size_t)(j + kEdgeBase[e][1]) * sy + (i + kEdgeBase[e][0]);
                        int a = kEdgeBase[e][3];
                        idx[o++] = base[g] + (uint32_t)bit_count((unsigned)(flags[g] & ((1 << a) - 1)));
                    }
                }
    });
}

bool marching_cubes_field(const std::vector<float>& field, int nx, int ny, int nz, float iso, bool useGpu,
                          std::vector<float>& verts, std::vector<uint32_t>& idx, bool* usedGpu, ThreadPool* pool) {
    if (usedGpu) *usedGpu = false;
    if ((size_t)nx * ny * nz != field.size()) return false;
    if (nx < 2 || ny < 2 || nz < 2) { verts.clear(); idx.clear(); return true; }
    if (useGpu && use_gpu_for(Kernel::MarchingCubes, field.size(), field.size() * 14)) {
        static std::mutex gm;
        std::lock_guard<std::mutex> lk(gm);
        gpu::McOutput o;
        if (gpu::marching_cubes(field.data(), nx, ny, nz, iso, (const uint8_t*)marching_cubes_table(), o)) {
            verts.swap(o.vert);
            idx.swap(o.idx);
            if (usedGpu) *usedGpu = true;
            return true;
        }
    }
    mc_cpu(field, nx, ny, nz, iso, verts, idx, pool ? *pool : global_pool());
    return true;
}

// ------------------------------------------------------------------ mesh processing
void mesh_compute_normals(Mesh& m) {
    size_t nv = m.vertexCount();
    std::vector<double> n(nv * 3, 0.0);
    for (size_t t = 0; t + 2 < m.idx.size(); t += 3) {
        uint32_t a = m.idx[t], b = m.idx[t + 1], c = m.idx[t + 2];
        Vec3 pa(m.pos[a * 3], m.pos[a * 3 + 1], m.pos[a * 3 + 2]), pb(m.pos[b * 3], m.pos[b * 3 + 1], m.pos[b * 3 + 2]),
            pc(m.pos[c * 3], m.pos[c * 3 + 1], m.pos[c * 3 + 2]);
        Vec3 fn = (pb - pa).cross(pc - pa);  // area-weighted
        for (uint32_t v : {a, b, c}) { n[v * 3] += fn.x; n[v * 3 + 1] += fn.y; n[v * 3 + 2] += fn.z; }
    }
    m.nrm.assign(nv * 3, 0.f);
    for (size_t v = 0; v < nv; v++) {
        Vec3 q(n[v * 3], n[v * 3 + 1], n[v * 3 + 2]);
        q = q.normalized();
        if (q.norm() == 0) q = Vec3(0, 0, 1);
        m.nrm[v * 3] = (float)q.x; m.nrm[v * 3 + 1] = (float)q.y; m.nrm[v * 3 + 2] = (float)q.z;
    }
}

void mesh_taubin_smooth(Mesh& m, int iterations, float lambda, float mu, ThreadPool* pool) {
    mesh_taubin_smooth_locked(m, iterations, lambda, mu, std::vector<uint8_t>(), pool);
}

void mesh_taubin_smooth_locked(Mesh& m, int iterations, float lambda, float mu, const std::vector<uint8_t>& locked,
                               ThreadPool* pool) {
    size_t nv = m.vertexCount();
    if (iterations <= 0 || nv == 0) return;
    const bool useLock = locked.size() == nv;
    ThreadPool& tp = pool ? *pool : global_pool();
    std::vector<uint32_t> start(nv + 1, 0), nbr;
    {
        std::vector<std::pair<uint32_t, uint32_t>> e;
        e.reserve(m.idx.size() * 2);
        for (size_t t = 0; t + 2 < m.idx.size(); t += 3)
            for (int k = 0; k < 3; k++) {
                uint32_t a = m.idx[t + k], b = m.idx[t + (k + 1) % 3];
                e.push_back({a, b});
                e.push_back({b, a});
            }
        std::sort(e.begin(), e.end());
        e.erase(std::unique(e.begin(), e.end()), e.end());
        for (auto& p : e) start[p.first + 1]++;
        for (size_t i = 0; i < nv; i++) start[i + 1] += start[i];
        nbr.resize(e.size());
        for (size_t i = 0; i < e.size(); i++) nbr[i] = e[i].second;
    }
    std::vector<float> tmp(m.pos.size());
    auto step = [&](float w) {
        tp.parallel_for_range(0, (int64_t)nv, [&](int64_t b, int64_t e) {
            for (int64_t v = b; v < e; v++) {
                uint32_t s = start[v], t = start[v + 1];
                if (s == t || (useLock && locked[(size_t)v])) {
                    for (int a = 0; a < 3; a++) tmp[v * 3 + a] = m.pos[v * 3 + a];
                    continue;
                }
                double acc[3] = {0, 0, 0};
                for (uint32_t q = s; q < t; q++)
                    for (int a = 0; a < 3; a++) acc[a] += m.pos[(size_t)nbr[q] * 3 + a];
                for (int a = 0; a < 3; a++) {
                    double avg = acc[a] / (double)(t - s);
                    tmp[v * 3 + a] = (float)(m.pos[v * 3 + a] + w * (avg - m.pos[v * 3 + a]));
                }
            }
        }, 4096);
        m.pos.swap(tmp);
    };
    for (int i = 0; i < iterations; i++) { step(lambda); step(mu); }
}

void mesh_remove_small_components(Mesh& m, int minTriangles) {
    if (minTriangles <= 0 || m.idx.empty()) return;
    size_t nv = m.vertexCount();
    std::vector<uint32_t> par(nv);
    for (size_t i = 0; i < nv; i++) par[i] = (uint32_t)i;
    auto find = [&](uint32_t a) { while (par[a] != a) { par[a] = par[par[a]]; a = par[a]; } return a; };
    for (size_t t = 0; t + 2 < m.idx.size(); t += 3)
        for (int k = 1; k < 3; k++) {
            uint32_t a = find(m.idx[t]), b = find(m.idx[t + k]);
            if (a != b) par[a] = b;
        }
    std::vector<uint32_t> cnt(nv, 0);
    for (size_t t = 0; t + 2 < m.idx.size(); t += 3) cnt[find(m.idx[t])]++;
    std::vector<uint32_t> ni;
    for (size_t t = 0; t + 2 < m.idx.size(); t += 3)
        if (cnt[find(m.idx[t])] >= (uint32_t)minTriangles)
            for (int k = 0; k < 3; k++) ni.push_back(m.idx[t + k]);
    std::vector<int64_t> remap(nv, -1);
    std::vector<float> np;
    for (auto& v : ni) {
        if (remap[v] < 0) {
            remap[v] = (int64_t)(np.size() / 3);
            for (int a = 0; a < 3; a++) np.push_back(m.pos[(size_t)v * 3 + a]);
        }
        v = (uint32_t)remap[v];
    }
    m.pos.swap(np);
    m.idx.swap(ni);
    m.nrm.clear();
}

MeshTopology mesh_topology(const Mesh& m) {
    MeshTopology r;
    std::unordered_map<uint64_t, std::pair<int, int>> e;  // key (min,max) -> (count fwd, count bwd)
    e.reserve(m.idx.size());
    for (size_t t = 0; t + 2 < m.idx.size(); t += 3)
        for (int k = 0; k < 3; k++) {
            uint64_t a = m.idx[t + k], b = m.idx[t + (k + 1) % 3];
            uint64_t key = (std::min(a, b) << 32) | std::max(a, b);
            auto& c = e[key];
            if (a < b) c.first++;
            else c.second++;
        }
    r.edges = e.size();
    for (auto& kv : e) {
        int tot = kv.second.first + kv.second.second;
        if (tot == 1) r.openEdges++;
        else if (tot != 2) r.nonManifoldEdges++;
        else if (kv.second.first != 1) r.inconsistentEdges++;
    }
    return r;
}

double mesh_signed_volume(const Mesh& m) {
    double v = 0;
    for (size_t t = 0; t + 2 < m.idx.size(); t += 3) {
        const float* a = &m.pos[(size_t)m.idx[t] * 3];
        const float* b = &m.pos[(size_t)m.idx[t + 1] * 3];
        const float* c = &m.pos[(size_t)m.idx[t + 2] * 3];
        Vec3 pa(a[0], a[1], a[2]), pb(b[0], b[1], b[2]), pc(c[0], c[1], c[2]);
        v += pa.dot(pb.cross(pc)) / 6.0;
    }
    return v;
}

// ---- quadric error metric decimation
namespace {
typedef std::array<double, 10> Quad;
inline void quad_add_plane(Quad& q, double a, double b, double c, double d, double w) {
    q[0] += w * a * a; q[1] += w * a * b; q[2] += w * a * c; q[3] += w * a * d;
    q[4] += w * b * b; q[5] += w * b * c; q[6] += w * b * d;
    q[7] += w * c * c; q[8] += w * c * d; q[9] += w * d * d;
}
inline double quad_eval(const Quad& q, const double* p) {
    double x = p[0], y = p[1], z = p[2];
    return q[0] * x * x + 2 * q[1] * x * y + 2 * q[2] * x * z + 2 * q[3] * x + q[4] * y * y + 2 * q[5] * y * z + 2 * q[6] * y +
           q[7] * z * z + 2 * q[8] * z + q[9];
}
struct HeapE {
    double cost;
    int a, b, va, vb;
    bool operator<(const HeapE& o) const { return cost > o.cost; }
};
}  // namespace

void mesh_decimate_qem(Mesh& m, float keepRatio) {
    size_t nv = m.vertexCount(), nf = m.triangleCount();
    if (keepRatio >= 0.999f || nf < 8) return;
    size_t target = std::max<size_t>(4, (size_t)(nf * keepRatio));
    std::vector<double> P(nv * 3);
    for (size_t i = 0; i < nv * 3; i++) P[i] = m.pos[i];
    std::vector<std::array<int, 3>> F(nf);
    std::vector<char> fdead(nf, 0), vdead(nv, 0);
    std::vector<std::vector<int>> vf(nv);
    std::vector<Quad> Q(nv);
    for (auto& q : Q) q.fill(0.0);
    for (size_t t = 0; t < nf; t++) {
        F[t] = {(int)m.idx[t * 3], (int)m.idx[t * 3 + 1], (int)m.idx[t * 3 + 2]};
        Vec3 a(P[F[t][0] * 3], P[F[t][0] * 3 + 1], P[F[t][0] * 3 + 2]), b(P[F[t][1] * 3], P[F[t][1] * 3 + 1], P[F[t][1] * 3 + 2]),
            c(P[F[t][2] * 3], P[F[t][2] * 3 + 1], P[F[t][2] * 3 + 2]);
        Vec3 n = (b - a).cross(c - a);
        double area2 = n.norm();
        if (area2 > 0) {
            n = n / area2;
            double d = -n.dot(a);
            for (int k = 0; k < 3; k++) quad_add_plane(Q[F[t][k]], n.x, n.y, n.z, d, area2 * 0.5);
        }
        for (int k = 0; k < 3; k++) vf[F[t][k]].push_back((int)t);
    }
    std::vector<int> ver(nv, 0);
    auto neighbors = [&](int v, std::vector<int>& out) {
        out.clear();
        for (int f : vf[v]) {
            if (fdead[f]) continue;
            for (int k = 0; k < 3; k++)
                if (F[f][k] != v) out.push_back(F[f][k]);
        }
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
    };
    auto optimal = [&](int a, int b, double* p) -> double {
        Quad q;
        for (int i = 0; i < 10; i++) q[i] = Q[a][i] + Q[b][i];
        // solve A p = -b
        double A[3][3] = {{q[0], q[1], q[2]}, {q[1], q[4], q[5]}, {q[2], q[5], q[7]}};
        double rhs[3] = {-q[3], -q[6], -q[8]};
        double det = A[0][0] * (A[1][1] * A[2][2] - A[1][2] * A[2][1]) - A[0][1] * (A[1][0] * A[2][2] - A[1][2] * A[2][0]) +
                     A[0][2] * (A[1][0] * A[2][1] - A[1][1] * A[2][0]);
        double mid[3] = {(P[a * 3] + P[b * 3]) / 2, (P[a * 3 + 1] + P[b * 3 + 1]) / 2, (P[a * 3 + 2] + P[b * 3 + 2]) / 2};
        double best = 1e300;
        auto tryp = [&](const double* c) {
            double e = quad_eval(q, c);
            if (e < best) { best = e; p[0] = c[0]; p[1] = c[1]; p[2] = c[2]; }
        };
        tryp(mid);
        tryp(&P[a * 3]);
        tryp(&P[b * 3]);
        if (std::fabs(det) > 1e-12) {
            double s[3];
            for (int c = 0; c < 3; c++) {
                double M[3][3];
                for (int i = 0; i < 3; i++)
                    for (int j = 0; j < 3; j++) M[i][j] = (j == c) ? rhs[i] : A[i][j];
                s[c] = (M[0][0] * (M[1][1] * M[2][2] - M[1][2] * M[2][1]) - M[0][1] * (M[1][0] * M[2][2] - M[1][2] * M[2][0]) +
                        M[0][2] * (M[1][0] * M[2][1] - M[1][1] * M[2][0])) / det;
            }
            double edge = std::sqrt((P[a * 3] - P[b * 3]) * (P[a * 3] - P[b * 3]) + (P[a * 3 + 1] - P[b * 3 + 1]) * (P[a * 3 + 1] - P[b * 3 + 1]) +
                                    (P[a * 3 + 2] - P[b * 3 + 2]) * (P[a * 3 + 2] - P[b * 3 + 2]));
            double dd = std::sqrt((s[0] - mid[0]) * (s[0] - mid[0]) + (s[1] - mid[1]) * (s[1] - mid[1]) + (s[2] - mid[2]) * (s[2] - mid[2]));
            if (dd < 2.0 * edge) tryp(s);  // reject far-away optimal points
        }
        return std::max(0.0, best);
    };
    std::priority_queue<HeapE> heap;
    {
        std::vector<std::pair<int, int>> edges;
        for (size_t t = 0; t < nf; t++)
            for (int k = 0; k < 3; k++) {
                int a = F[t][k], b = F[t][(k + 1) % 3];
                edges.push_back({std::min(a, b), std::max(a, b)});
            }
        std::sort(edges.begin(), edges.end());
        edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
        double p[3];
        for (auto& e : edges) heap.push({optimal(e.first, e.second, p), e.first, e.second, 0, 0});
    }
    size_t alive = nf;
    std::vector<int> na, nb, common;
    while (alive > target && !heap.empty()) {
        HeapE h = heap.top();
        heap.pop();
        int a = h.a, b = h.b;
        if (vdead[a] || vdead[b] || ver[a] != h.va || ver[b] != h.vb) continue;
        neighbors(a, na);
        neighbors(b, nb);
        common.clear();
        std::set_intersection(na.begin(), na.end(), nb.begin(), nb.end(), std::back_inserter(common));
        int shared = 0;
        for (int f : vf[a]) {
            if (fdead[f]) continue;
            if (F[f][0] == b || F[f][1] == b || F[f][2] == b) shared++;
        }
        if (shared != 2 || common.size() != 2) continue;  // link condition (closed 2-manifold)
        double p[3];
        optimal(a, b, p);
        bool bad = false;
        for (int side = 0; side < 2 && !bad; side++) {
            int v = side ? b : a;
            for (int f : vf[v]) {
                if (fdead[f]) continue;
                bool hasA = F[f][0] == a || F[f][1] == a || F[f][2] == a, hasB = F[f][0] == b || F[f][1] == b || F[f][2] == b;
                if (hasA && hasB) continue;
                if (side == 1 && hasA) continue;
                Vec3 q[3], q2[3];
                for (int k = 0; k < 3; k++) {
                    int vi = F[f][k];
                    q[k] = Vec3(P[vi * 3], P[vi * 3 + 1], P[vi * 3 + 2]);
                    q2[k] = (vi == a || vi == b) ? Vec3(p[0], p[1], p[2]) : q[k];
                }
                Vec3 n1 = (q[1] - q[0]).cross(q[2] - q[0]), n2 = (q2[1] - q2[0]).cross(q2[2] - q2[0]);
                double l1 = n1.norm(), l2 = n2.norm();
                if (l2 < 1e-12 * (l1 + 1e-30) || n1.dot(n2) < 0.2 * l1 * l2) { bad = true; break; }
            }
        }
        if (bad) continue;
        P[a * 3] = p[0]; P[a * 3 + 1] = p[1]; P[a * 3 + 2] = p[2];
        for (int i = 0; i < 10; i++) Q[a][i] += Q[b][i];
        vdead[b] = 1;
        ver[a]++;
        ver[b]++;
        for (int f : vf[b]) {
            if (fdead[f]) continue;
            for (int k = 0; k < 3; k++)
                if (F[f][k] == b) F[f][k] = a;
            bool deg = F[f][0] == F[f][1] || F[f][1] == F[f][2] || F[f][0] == F[f][2];
            if (deg) { fdead[f] = 1; alive--; }
            else vf[a].push_back(f);
        }
        for (int f : vf[a])
            if (!fdead[f] && (F[f][0] == F[f][1] || F[f][1] == F[f][2] || F[f][0] == F[f][2])) { fdead[f] = 1; alive--; }
        vf[b].clear();
        // compact vf[a]
        std::vector<int> nl;
        for (int f : vf[a])
            if (!fdead[f]) nl.push_back(f);
        std::sort(nl.begin(), nl.end());
        nl.erase(std::unique(nl.begin(), nl.end()), nl.end());
        vf[a].swap(nl);
        neighbors(a, na);
        double pp[3];
        for (int n : na) {
            HeapE e{optimal(a, n, pp), std::min(a, n), std::max(a, n), 0, 0};
            e.va = ver[e.a];
            e.vb = ver[e.b];
            heap.push(e);
        }
    }
    // compact
    std::vector<int64_t> remap(nv, -1);
    std::vector<float> np;
    std::vector<uint32_t> ni;
    for (size_t t = 0; t < nf; t++) {
        if (fdead[t]) continue;
        for (int k = 0; k < 3; k++) {
            int v = F[t][k];
            if (remap[v] < 0) {
                remap[v] = (int64_t)(np.size() / 3);
                for (int a = 0; a < 3; a++) np.push_back((float)P[v * 3 + a]);
            }
            ni.push_back((uint32_t)remap[v]);
        }
    }
    m.pos.swap(np);
    m.idx.swap(ni);
    mesh_compute_normals(m);
}

// ------------------------------------------------------------------ label -> mesh
namespace {
struct Bbox {
    int lo[3] = {1 << 30, 1 << 30, 1 << 30}, hi[3] = {-1, -1, -1};
    bool empty() const { return hi[0] < 0; }
};

// Build the smoothed field for one label inside its bounding box.
bool build_field(const LabelVolume& L, int label, const Bbox& bb, const MeshOptions& opt, std::vector<float>& field,
                 int dims[3], int& pad, int& ds, ThreadPool& tp) {
    ds = std::max(1, opt.downsample);
    double sig = opt.preSmoothSigma > 0 ? opt.preSmoothSigma / ds : 0;
    pad = 2 + (int)std::ceil(3.0 * sig);
    for (int a = 0; a < 3; a++) dims[a] = (bb.hi[a] - bb.lo[a]) / ds + 1 + 2 * pad;
    size_t n = (size_t)dims[0] * dims[1] * dims[2];
    field.assign(n, 0.f);
    const float inv = 1.0f / (float)(ds * ds * ds);
    tp.parallel_for(0, dims[2], [&](int64_t z) {
        int zs = bb.lo[2] + ((int)z - pad) * ds;
        for (int y = 0; y < dims[1]; y++) {
            int ys = bb.lo[1] + (y - pad) * ds;
            for (int x = 0; x < dims[0]; x++) {
                int xs = bb.lo[0] + (x - pad) * ds;
                int cnt = 0;
                for (int k = zs; k < zs + ds; k++)
                    for (int j = ys; j < ys + ds; j++) {
                        if (k < 0 || j < 0 || k >= L.nz || j >= L.ny) continue;
                        for (int i = xs; i < xs + ds; i++)
                            if (i >= 0 && i < L.nx && L.data[((size_t)k * L.ny + j) * L.nx + i] == label) cnt++;
                    }
                field[((size_t)z * dims[1] + y) * dims[0] + x] = cnt * inv;
            }
        }
    });
    if (sig > 0) gaussian_blur(field, dims[0], dims[1], dims[2], sig, sig, sig, &tp);
    return true;
}

Mesh extract_one(const LabelVolume& L, int label, const Bbox& bb, const MeshOptions& opt0, bool* usedGpu,
                 ThreadPool& tp) {
    Mesh m;
    m.label = label;
    if (bb.empty()) return m;
    MeshOptions opt = opt0;
    std::vector<float> verts;
    std::vector<uint32_t> idx;
    int pad = 0, ds = 1;
    for (int attempt = 0; attempt < 2; attempt++) {
        std::vector<float> field;
        int dims[3];
        build_field(L, label, bb, opt, field, dims, pad, ds, tp);
        marching_cubes_field(field, dims[0], dims[1], dims[2], opt.isoLevel, opt.useGpu, verts, idx, usedGpu, &tp);
        // Very large surfaces: re-extract on a coarser grid (cheap) instead of running QEM
        // over millions of triangles; the cap is reached with ~2x headroom for the final QEM.
        size_t T = idx.size() / 3;
        if (attempt == 0 && opt.maxTriangles > 0 && opt.downsample == 1 && T > (size_t)opt.maxTriangles * 3) {
            int nds = (int)std::lround(std::sqrt((double)T / (2.0 * opt.maxTriangles)));
            opt.downsample = std::min(6, std::max(2, nds));
            continue;
        }
        break;
    }
    // grid index -> source voxel index -> LPS
    size_t nv = verts.size() / 3;
    m.pos.resize(nv * 3);
    const Mat4& M = L.ijk2lps;
    for (size_t v = 0; v < nv; v++) {
        double sx = bb.lo[0] + (verts[v * 3] - pad) * ds + (ds - 1) * 0.5;
        double sy = bb.lo[1] + (verts[v * 3 + 1] - pad) * ds + (ds - 1) * 0.5;
        double sz = bb.lo[2] + (verts[v * 3 + 2] - pad) * ds + (ds - 1) * 0.5;
        Vec3 w = M.apply(Vec3(sx, sy, sz));
        m.pos[v * 3] = (float)w.x; m.pos[v * 3 + 1] = (float)w.y; m.pos[v * 3 + 2] = (float)w.z;
    }
    m.idx.swap(idx);
    if (M.det3() < 0)
        for (size_t t = 0; t + 2 < m.idx.size(); t += 3) std::swap(m.idx[t + 1], m.idx[t + 2]);
    if (opt.minComponentTriangles > 0) mesh_remove_small_components(m, opt.minComponentTriangles);
    mesh_taubin_smooth(m, opt.smoothIterations, opt.smoothLambda, opt.smoothMu, &tp);
    float ratio = opt.decimateRatio;
    if (opt.maxTriangles > 0 && m.triangleCount() > (size_t)opt.maxTriangles)
        ratio = std::min(ratio, (float)opt.maxTriangles / (float)m.triangleCount());
    if (ratio < 0.999f) mesh_decimate_qem(m, ratio);
    mesh_compute_normals(m);
    return m;
}

// Field mesh of one class (see extract_field_mesh in mesh.h). bb = bounding box of the label.
Mesh extract_field_one(const LabelVolume& L, int label, const Bbox& bb, const VolumeF& F, float iso, int dilate,
                       const MeshOptions& opt, bool* usedGpu, FieldMeshStats* st, ThreadPool& tp) {
    Mesh m;
    m.label = label;
    if (bb.empty()) return m;
    dilate = std::max(1, dilate);
    const int n[3] = {L.nx, L.ny, L.nz};
    int lo[3], dims[3];
    for (int a = 0; a < 3; a++) {
        lo[a] = std::max(-1, bb.lo[a] - dilate - 1);              // one layer outside the volume at most
        int hi = std::min(n[a], bb.hi[a] + dilate + 1);
        dims[a] = hi - lo[a] + 1;
    }
    const size_t NS = (size_t)dims[0] * dims[1] * dims[2];
    auto sidx = [&](int i, int j, int k) { return ((size_t)k * dims[1] + j) * dims[0] + i; };
    auto inVol = [&](int x, int y, int z) { return x >= 0 && y >= 0 && z >= 0 && x < n[0] && y < n[1] && z < n[2]; };
    // class membership and the dilated region (separable box max = 26-neighbourhood dilation)
    std::vector<uint8_t> inL(NS, 0), D(NS, 0), cons(NS, 0);
    tp.parallel_for(0, dims[2], [&](int64_t k) {
        for (int j = 0; j < dims[1]; j++)
            for (int i = 0; i < dims[0]; i++) {
                int x = lo[0] + i, y = lo[1] + j, z = lo[2] + (int)k;
                if (inVol(x, y, z) && L.data[((size_t)z * n[1] + y) * n[0] + x] == label) inL[sidx(i, j, (int)k)] = 1;
            }
    });
    D = inL;
    for (int a = 0; a < 3; a++) {
        std::vector<uint8_t> t2(NS, 0);
        const size_t st2 = a == 0 ? 1 : (a == 1 ? (size_t)dims[0] : (size_t)dims[0] * dims[1]);
        tp.parallel_for(0, dims[2], [&](int64_t k) {
            for (int j = 0; j < dims[1]; j++)
                for (int i = 0; i < dims[0]; i++) {
                    size_t q = sidx(i, j, (int)k);
                    int c = a == 0 ? i : (a == 1 ? j : (int)k);
                    uint8_t v = 0;
                    for (int r = -dilate; r <= dilate && !v; r++) {
                        int c2 = c + r;
                        if (c2 < 0 || c2 >= dims[a]) continue;
                        v = D[(size_t)((int64_t)q + (int64_t)r * (int64_t)st2)];
                    }
                    t2[q] = v;
                }
        });
        D.swap(t2);
    }
    // magnitude scale for missing values and the epsilon
    double sum = 0;
    size_t cnt = 0;
    for (int k = 0; k < dims[2]; k++)
        for (int j = 0; j < dims[1]; j++)
            for (int i = 0; i < dims[0]; i++) {
                int x = lo[0] + i, y = lo[1] + j, z = lo[2] + k;
                if (!D[sidx(i, j, k)] || !inVol(x, y, z)) continue;
                float f = F.data[((size_t)z * n[1] + y) * n[0] + x];
                if (f == f) { sum += std::fabs((double)f - iso); cnt++; }
            }
    const float scale = cnt ? (float)std::max(1e-6, sum / (double)cnt) : 1.f;
    const float eps = 1e-4f * scale;
    std::vector<float> g(NS);
    tp.parallel_for(0, dims[2], [&](int64_t k) {
        for (int j = 0; j < dims[1]; j++)
            for (int i = 0; i < dims[0]; i++) {
                size_t q = sidx(i, j, (int)k);
                if (!D[q]) { g[q] = -scale; continue; }
                int x = lo[0] + i, y = lo[1] + j, z = lo[2] + (int)k;
                bool iv = inVol(x, y, z);
                int cx = std::min(n[0] - 1, std::max(0, x)), cy = std::min(n[1] - 1, std::max(0, y)),
                    cz = std::min(n[2] - 1, std::max(0, z));
                float f = F.data[((size_t)cz * n[1] + cy) * n[0] + cx];
                float mag = f == f ? std::fabs(f - iso) : scale;
                mag = std::max(mag, eps);
                bool in = inL[q] != 0;
                g[q] = in ? mag : -mag;
                cons[q] = (iv && f == f && ((f >= iso) == in)) ? 1 : 0;
            }
    });
    inL.clear();
    D.clear();
    // marching cubes (coarser point sampling for very large surfaces)
    std::vector<float> verts;
    std::vector<uint32_t> idx;
    int ds = std::max(1, opt.downsample);
    for (int attempt = 0; attempt < 2; attempt++) {
        if (ds == 1) {
            marching_cubes_field(g, dims[0], dims[1], dims[2], 0.f, opt.useGpu, verts, idx, usedGpu, &tp);
        } else {
            int dd[3];
            for (int a = 0; a < 3; a++) dd[a] = (dims[a] - 1) / ds + 1;
            std::vector<float> gs((size_t)dd[0] * dd[1] * dd[2]);
            for (int k = 0; k < dd[2]; k++)
                for (int j = 0; j < dd[1]; j++)
                    for (int i = 0; i < dd[0]; i++) gs[((size_t)k * dd[1] + j) * dd[0] + i] = g[sidx(i * ds, j * ds, k * ds)];
            marching_cubes_field(gs, dd[0], dd[1], dd[2], 0.f, opt.useGpu, verts, idx, usedGpu, &tp);
        }
        size_t T = idx.size() / 3;
        if (attempt == 0 && ds == 1 && opt.maxTriangles > 0 && T > (size_t)opt.maxTriangles * 3) {
            ds = std::min(6, std::max(2, (int)std::lround(std::sqrt((double)T / (2.0 * opt.maxTriangles)))));
            continue;
        }
        break;
    }
    const size_t nv = verts.size() / 3;
    std::vector<uint8_t> locked(nv, 0);
    size_t nLocked = 0;
    if (ds == 1) {
        for (size_t v = 0; v < nv; v++) {
            const float* p = &verts[v * 3];
            int ax = 0;
            double best = -1;
            int c[3];
            for (int a = 0; a < 3; a++) {
                double fl = std::floor((double)p[a]), fr = (double)p[a] - fl;
                double dist = std::min(fr, 1.0 - fr);
                c[a] = (int)std::lround((double)p[a]);
                if (dist > best) { best = dist; ax = a; }
            }
            int c0[3] = {c[0], c[1], c[2]}, c1[3] = {c[0], c[1], c[2]};
            c0[ax] = (int)std::floor((double)p[ax]);
            c1[ax] = c0[ax] + 1;
            bool ok = true;
            for (int* cc : {c0, c1}) {
                if (cc[0] < 0 || cc[1] < 0 || cc[2] < 0 || cc[0] >= dims[0] || cc[1] >= dims[1] || cc[2] >= dims[2] ||
                    !cons[sidx(cc[0], cc[1], cc[2])])
                    ok = false;
            }
            locked[v] = ok;
            nLocked += ok;
        }
    }
    m.pos.resize(nv * 3);
    const Mat4& M = L.ijk2lps;
    for (size_t v = 0; v < nv; v++) {
        Vec3 w = M.apply(Vec3(lo[0] + verts[v * 3] * ds, lo[1] + verts[v * 3 + 1] * ds, lo[2] + verts[v * 3 + 2] * ds));
        m.pos[v * 3] = (float)w.x; m.pos[v * 3 + 1] = (float)w.y; m.pos[v * 3 + 2] = (float)w.z;
    }
    m.idx.swap(idx);
    if (M.det3() < 0)
        for (size_t t = 0; t + 2 < m.idx.size(); t += 3) std::swap(m.idx[t + 1], m.idx[t + 2]);
    if (opt.minComponentTriangles > 0 && nLocked == 0) mesh_remove_small_components(m, opt.minComponentTriangles);
    mesh_taubin_smooth_locked(m, opt.smoothIterations, opt.smoothLambda, opt.smoothMu, locked, &tp);
    float ratio = opt.decimateRatio;
    if (opt.maxTriangles > 0 && m.triangleCount() > (size_t)opt.maxTriangles)
        ratio = std::min(ratio, (float)opt.maxTriangles / (float)m.triangleCount());
    if (ratio < 0.999f) mesh_decimate_qem(m, ratio);
    mesh_compute_normals(m);
    if (st) {
        st->vertices = nv;
        st->locked = nLocked;
        st->downsample = ds;
        st->iso = iso;
    }
    return m;
}

std::vector<Bbox> all_bboxes(const LabelVolume& L, ThreadPool& tp) {
    std::vector<Bbox> out(256);
    std::mutex mtx;
    tp.parallel_for(0, L.nz, [&](int64_t k) {
        std::vector<Bbox> loc(256);
        for (int j = 0; j < L.ny; j++) {
            const uint8_t* row = &L.data[((size_t)k * L.ny + j) * L.nx];
            for (int i = 0; i < L.nx; i++) {
                Bbox& b = loc[row[i]];
                b.lo[0] = std::min(b.lo[0], i); b.hi[0] = std::max(b.hi[0], i);
                b.lo[1] = std::min(b.lo[1], j); b.hi[1] = std::max(b.hi[1], j);
                b.lo[2] = std::min<int>(b.lo[2], (int)k); b.hi[2] = std::max<int>(b.hi[2], (int)k);
            }
        }
        std::lock_guard<std::mutex> lk(mtx);
        for (int l = 0; l < 256; l++)
            for (int a = 0; a < 3; a++) {
                out[l].lo[a] = std::min(out[l].lo[a], loc[l].lo[a]);
                out[l].hi[a] = std::max(out[l].hi[a], loc[l].hi[a]);
            }
    });
    return out;
}
}  // namespace

bool extract_label_mesh(const LabelVolume& labels, int label, Mesh& out, const MeshOptions& opt, std::string* err) {
    if (labels.empty() || label < 0 || label > 255) {
        if (err) *err = "extract_label_mesh: bad input";
        return false;
    }
    ThreadPool& tp = global_pool();
    std::vector<Bbox> bb = all_bboxes(labels, tp);
    out = extract_one(labels, label, bb[label], opt, nullptr, tp);
    return true;
}

bool extract_field_mesh(const LabelVolume& labels, int label, const VolumeF& field, float iso, int dilate, Mesh& out,
                        const MeshOptions& opt, FieldMeshStats* stats, std::string* err) {
    if (labels.empty() || label < 0 || label > 255 || field.nx != labels.nx || field.ny != labels.ny ||
        field.nz != labels.nz) {
        if (err) *err = "extract_field_mesh: bad input (field and labels must share the grid)";
        return false;
    }
    ThreadPool& tp = global_pool();
    std::vector<Bbox> bb = all_bboxes(labels, tp);
    out = extract_field_one(labels, label, bb[label], field, iso, dilate, opt, nullptr, stats, tp);
    return true;
}

bool extract_all_meshes(const LabelVolume& labels, const TissueConfig& cfg, std::vector<Mesh>& out,
                        const MeshOptions& opt, std::string* log, std::string* err) {
    return extract_all_meshes(labels, cfg, out, opt, nullptr, log, err);
}

bool extract_all_meshes(const LabelVolume& labels, const TissueConfig& cfg, std::vector<Mesh>& out,
                        const MeshOptions& opt, const std::vector<MeshField>* fields, std::string* log,
                        std::string* err) {
    if (labels.empty()) {
        if (err) *err = "extract_all_meshes: empty labels";
        return false;
    }
    ThreadPool& tp = global_pool();
    std::vector<Bbox> bb = all_bboxes(labels, tp);
    std::vector<const TissueClass*> todo;
    for (auto& c : cfg.classes)
        if (c.id != 0 && !bb[c.id].empty()) todo.push_back(&c);
    std::sort(todo.begin(), todo.end(), [&](const TissueClass* a, const TissueClass* b) {
        auto vol = [&](int id) { double v = 1; for (int k = 0; k < 3; k++) v *= bb[id].hi[k] - bb[id].lo[k] + 1; return v; };
        return vol(a->id) > vol(b->id);
    });
    std::vector<Mesh> res(todo.size());
    std::vector<double> secs(todo.size(), 0);
    std::vector<char> gpuUsed(todo.size(), 0);
    // field per class (mesh_field)
    auto lowerS = [](std::string x) {
        for (auto& ch : x) ch = (char)std::tolower((unsigned char)ch);
        return x;
    };
    std::vector<const MeshField*> fieldOf(todo.size(), nullptr);
    std::vector<FieldMeshStats> fstats(todo.size());
    for (size_t i = 0; i < todo.size(); i++) {
        const TissueClass* c = todo[i];
        if (c->meshField.empty()) continue;
        if (fields)
            for (const MeshField& f : *fields)
                if (lowerS(f.name) == lowerS(c->meshField) && f.field && f.field->nx == labels.nx &&
                    f.field->ny == labels.ny && f.field->nz == labels.nz) {
                    fieldOf[i] = &f;
                    break;
                }
        if (!fieldOf[i])
            logf(log, "  mesh %-14s mesh_field %s not available: label mesh\n", c->name.c_str(), c->meshField.c_str());
    }
    // memory budget (bytes) for concurrently built fields
    const double budget = 6e9;
    double used = 0;
    std::mutex mtx;
    std::condition_variable cv;
    tp.parallel_for(0, (int64_t)todo.size(), [&](int64_t i) {
        const TissueClass* c = todo[i];
        double vox = 1;
        for (int k = 0; k < 3; k++) vox *= (bb[c->id].hi[k] - bb[c->id].lo[k] + 1) / (double)std::max(1, opt.downsample) + 12;
        double need = std::min(vox * 14.0, budget);
        {
            std::unique_lock<std::mutex> lk(mtx);
            cv.wait(lk, [&] { return used == 0 || used + need <= budget; });
            used += need;
        }
        Timer t;
        bool g = false;
        if (fieldOf[i]) {
            float iso = std::isfinite(c->meshIso) ? c->meshIso : fieldOf[i]->defaultIso;
            res[i] = extract_field_one(labels, c->id, bb[c->id], *fieldOf[i]->field, iso, c->meshDilate, opt, &g,
                                       &fstats[i], tp);
        } else {
            res[i] = extract_one(labels, c->id, bb[c->id], opt, &g, tp);
        }
        secs[i] = t.sec();
        gpuUsed[i] = g;
        {
            std::lock_guard<std::mutex> lk(mtx);
            used -= need;
        }
        cv.notify_all();
    }, 1);
    out.clear();
    for (size_t i = 0; i < todo.size(); i++) {
        Mesh& m = res[i];
        m.name = todo[i]->name;
        m.label = todo[i]->id;
        for (int k = 0; k < 3; k++) m.rgba[k] = todo[i]->color[k];
        m.rgba[3] = (uint8_t)std::lround(std::min(1.f, std::max(0.f, todo[i]->opacity)) * 255.f);
        if (fieldOf[i]) {
            const FieldMeshStats& fs = fstats[i];
            logf(log, "  mesh %-14s %9zu verts %9zu tris (%s, %.2f s; field %s iso %g, %.1f%% of %zu vertices on the field "
                      "crossing%s)\n",
                 m.name.c_str(), m.vertexCount(), m.triangleCount(), gpuUsed[i] ? "GPU MC" : "CPU MC", secs[i],
                 fieldOf[i]->name.c_str(), fs.iso, fs.vertices ? 100.0 * fs.locked / fs.vertices : 0.0, fs.vertices,
                 fs.downsample > 1 ? ", coarse grid" : "");
        } else {
            logf(log, "  mesh %-14s %9zu verts %9zu tris (%s, %.2f s)\n", m.name.c_str(), m.vertexCount(),
                 m.triangleCount(), gpuUsed[i] ? "GPU MC" : "CPU MC", secs[i]);
        }
        if (m.triangleCount() == 0 && !m.name.empty()) continue;
        out.push_back(std::move(m));
    }
    std::sort(out.begin(), out.end(), [](const Mesh& a, const Mesh& b) { return a.label < b.label; });
    return true;
}

}  // namespace dicom
