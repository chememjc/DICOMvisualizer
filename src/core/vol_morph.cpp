// vol_morph.cpp - see vol_morph.h.
#include "vol_morph.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>

#include "cpu_affinity.h"

namespace dicom {
namespace vm {

namespace {

ThreadPool& tp_of(ThreadPool* p) { return p ? *p : global_pool(); }

inline int bidx(int x, int n, Boundary b) {
    if (x >= 0 && x < n) return x;
    if (b == Boundary::Nearest) return x < 0 ? 0 : n - 1;
    int p = 2 * n;
    x %= p;
    if (x < 0) x += p;
    return x < n ? x : p - 1 - x;
}

// Layout of a 1-D pass: element (o, p, i) is at o*oStride + p*pStride + i, with o the
// outer (independent) index, p the position along the filtered axis and i in [0, rowLen).
struct AxisLayout {
    int nOuter, nPos, rowLen;
    size_t oStride, pStride;
    // For axis x the outer index runs over all rows; we map o -> row start directly.
};

AxisLayout layout_for(const Dims& d, int axis) {
    AxisLayout L;
    if (axis == 0) {
        L.nOuter = d.ny * d.nz;
        L.nPos = d.nx;
        L.rowLen = 1;
        L.oStride = (size_t)d.nx;
        L.pStride = 1;
    } else if (axis == 1) {
        L.nOuter = d.nz;
        L.nPos = d.ny;
        L.rowLen = d.nx;
        L.oStride = (size_t)d.nx * d.ny;
        L.pStride = (size_t)d.nx;
    } else {
        L.nOuter = d.ny;
        L.nPos = d.nz;
        L.rowLen = d.nx;
        L.oStride = (size_t)d.nx;
        L.pStride = (size_t)d.nx * d.ny;
    }
    return L;
}

}  // namespace

// ---------------------------------------------------------------- Gaussian
std::vector<double> gauss_kernel(double sigma, double truncate) {
    if (!(sigma > 0)) return std::vector<double>(1, 1.0);
    int R = (int)(truncate * sigma + 0.5);
    std::vector<double> w(2 * R + 1);
    double s = 0;
    for (int t = -R; t <= R; t++) {
        w[t + R] = std::exp(-0.5 * (double)t * t / (sigma * sigma));
        s += w[t + R];
    }
    for (auto& x : w) x /= s;
    return w;
}

void gauss_axis(const float* src, float* dst, const Dims& d, int axis, const std::vector<double>& w, Boundary b,
                ThreadPool* pool) {
    const int R = (int)w.size() / 2;
    const float qnan = std::numeric_limits<float>::quiet_NaN();
    if (R == 0) {
        std::memcpy(dst, src, d.n() * sizeof(float));
        return;
    }
    AxisLayout L = layout_for(d, axis);
    ThreadPool& tp = tp_of(pool);
    if (axis == 0) {
        const int n = d.nx;
        tp.parallel_for_range(0, L.nOuter, [&](int64_t ob, int64_t oe) {
            for (int64_t o = ob; o < oe; o++) {
                const float* s = src + (size_t)o * L.oStride;
                float* t = dst + (size_t)o * L.oStride;
                for (int x = 0; x < n; x++) {
                    double acc = 0, ws = 0;
                    if (x - R >= 0 && x + R < n) {
                        const float* p = s + x - R;
                        for (int q = 0; q <= 2 * R; q++) {
                            float v = p[q];
                            double vf = (v == v) ? (double)v : 0.0;
                            double wf = (v == v) ? w[q] : 0.0;
                            acc += w[q] * vf;
                            ws += wf;
                        }
                    } else {
                        for (int q = 0; q <= 2 * R; q++) {
                            float v = s[bidx(x + q - R, n, b)];
                            double vf = (v == v) ? (double)v : 0.0;
                            double wf = (v == v) ? w[q] : 0.0;
                            acc += w[q] * vf;
                            ws += wf;
                        }
                    }
                    t[x] = ws > 0 ? (float)(acc / ws) : qnan;
                }
            }
        }, 16);
        return;
    }
    const int rl = L.rowLen;
    tp.parallel_for_range(0, (int64_t)L.nOuter * L.nPos, [&](int64_t tb, int64_t te) {
        std::vector<double> acc(rl), ws(rl);
        for (int64_t task = tb; task < te; task++) {
            int o = (int)(task / L.nPos), p = (int)(task % L.nPos);
            std::fill(acc.begin(), acc.end(), 0.0);
            std::fill(ws.begin(), ws.end(), 0.0);
            for (int q = 0; q <= 2 * R; q++) {
                const float* s = src + (size_t)o * L.oStride + (size_t)bidx(p + q - R, L.nPos, b) * L.pStride;
                const double wq = w[q];
                for (int i = 0; i < rl; i++) {
                    float v = s[i];
                    double vf = (v == v) ? (double)v : 0.0;
                    double wf = (v == v) ? wq : 0.0;
                    acc[i] += wq * vf;
                    ws[i] += wf;
                }
            }
            float* t = dst + (size_t)o * L.oStride + (size_t)p * L.pStride;
            for (int i = 0; i < rl; i++) t[i] = ws[i] > 0 ? (float)(acc[i] / ws[i]) : qnan;
        }
    }, 4);
}

void gauss_separable(std::vector<float>& a, const Dims& d, const double sigmaVox[3], Boundary b, ThreadPool* pool) {
    std::vector<float> tmp;
    for (int ax = 0; ax < 3; ax++) {
        if (!(sigmaVox[ax] > 0) || d.dim(ax) < 2) continue;
        std::vector<double> w = gauss_kernel(sigmaVox[ax]);
        if (w.size() < 2) continue;
        tmp.resize(a.size());
        gauss_axis(a.data(), tmp.data(), d, ax, w, b, pool);
        a.swap(tmp);
    }
}

// ---------------------------------------------------------------- van Herk / Gil-Werman
void minmax_axis(const float* src, float* dst, const Dims& d, int axis, int r, bool isMax, ThreadPool* pool) {
    if (r <= 0) {
        std::memcpy(dst, src, d.n() * sizeof(float));
        return;
    }
    const float pad = isMax ? -std::numeric_limits<float>::infinity() : std::numeric_limits<float>::infinity();
    const float qnan = std::numeric_limits<float>::quiet_NaN();
    AxisLayout L = layout_for(d, axis);
    const int w = 2 * r + 1;
    const int n = L.nPos;
    const int Lp = n + 2 * r;
    const int rl = L.rowLen;
    // Padded sequence value at padded position q (0..Lp-1): src at p = q - r, pad outside;
    // NaN is replaced by the pad value so it never wins.
    ThreadPool& tp = tp_of(pool);
    tp.parallel_for_range(0, L.nOuter, [&](int64_t ob, int64_t oe) {
        std::vector<float> g((size_t)Lp * rl), h((size_t)Lp * rl);
        for (int64_t o = ob; o < oe; o++) {
            const float* base = src + (size_t)o * L.oStride;
            auto load = [&](int q, float* outRow) {
                int p = q - r;
                if (p < 0 || p >= n) {
                    for (int i = 0; i < rl; i++) outRow[i] = pad;
                } else {
                    const float* s = base + (size_t)p * L.pStride;
                    for (int i = 0; i < rl; i++) {
                        float v = s[i];
                        outRow[i] = (v == v) ? v : pad;
                    }
                }
            };
            // g: running extreme from block start; h: running extreme to block end.
            for (int q = 0; q < Lp; q++) {
                float* gq = &g[(size_t)q * rl];
                load(q, gq);
                if (q % w != 0) {
                    const float* gp = gq - rl;
                    if (isMax)
                        for (int i = 0; i < rl; i++) gq[i] = gq[i] > gp[i] ? gq[i] : gp[i];
                    else
                        for (int i = 0; i < rl; i++) gq[i] = gq[i] < gp[i] ? gq[i] : gp[i];
                }
            }
            for (int q = Lp - 1; q >= 0; q--) {
                float* hq = &h[(size_t)q * rl];
                load(q, hq);
                if ((q + 1) % w != 0 && q + 1 < Lp) {
                    const float* hn = hq + rl;
                    if (isMax)
                        for (int i = 0; i < rl; i++) hq[i] = hq[i] > hn[i] ? hq[i] : hn[i];
                    else
                        for (int i = 0; i < rl; i++) hq[i] = hq[i] < hn[i] ? hq[i] : hn[i];
                }
            }
            float* obase = dst + (size_t)o * L.oStride;
            for (int p = 0; p < n; p++) {
                // window in padded coordinates: [p, p + 2r]
                const float* hp = &h[(size_t)p * rl];
                const float* gp = &g[(size_t)(p + 2 * r) * rl];
                float* t = obase + (size_t)p * L.pStride;
                for (int i = 0; i < rl; i++) {
                    float v = isMax ? (hp[i] > gp[i] ? hp[i] : gp[i]) : (hp[i] < gp[i] ? hp[i] : gp[i]);
                    t[i] = (v == pad) ? qnan : v;
                }
            }
        }
    }, axis == 0 ? 64 : 1);
}

// ---------------------------------------------------------------- EDT
namespace {
// 1-D squared distance transform of sampled function f (INF = no feature), positions p*sp.
void dt1d(const float* f, int n, double sp, float* out, int* v, double* z) {
    int k = -1;
    for (int q = 0; q < n; q++) {
        if (f[q] >= kEdtInf) continue;
        double fq = f[q], xq = q * sp;
        if (k < 0) {
            k = 0;
            v[0] = q;
            z[0] = -1e300;
            z[1] = 1e300;
            continue;
        }
        double s;
        while (true) {
            int vk = v[k];
            double xv = vk * sp;
            s = ((fq + xq * xq) - ((double)f[vk] + xv * xv)) / (2.0 * (xq - xv));
            if (s <= z[k] && k > 0) {
                k--;
                continue;
            }
            break;
        }
        if (s <= z[k]) {  // k == 0 and the new parabola dominates everywhere
            v[0] = q;
            z[0] = -1e300;
            z[1] = 1e300;
            continue;
        }
        k++;
        v[k] = q;
        z[k] = s;
        z[k + 1] = 1e300;
    }
    if (k < 0) {
        for (int p = 0; p < n; p++) out[p] = kEdtInf;
        return;
    }
    k = 0;
    for (int p = 0; p < n; p++) {
        double xp = p * sp;
        while (z[k + 1] < xp) k++;
        double dx = xp - v[k] * sp;
        out[p] = (float)(dx * dx + f[v[k]]);
    }
}
}  // namespace

void edt_sq(const uint8_t* feature, const Dims& d, const double sp[3], std::vector<float>& out, ThreadPool* pool) {
    const int nx = d.nx, ny = d.ny, nz = d.nz;
    out.resize(d.n());
    ThreadPool& tp = tp_of(pool);
    // x pass
    tp.parallel_for_range(0, (int64_t)ny * nz, [&](int64_t b, int64_t e) {
        std::vector<float> f(nx), o(nx);
        std::vector<int> v(nx + 1);
        std::vector<double> z(nx + 2);
        for (int64_t r = b; r < e; r++) {
            const uint8_t* m = feature + (size_t)r * nx;
            for (int i = 0; i < nx; i++) f[i] = m[i] ? 0.f : kEdtInf;
            dt1d(f.data(), nx, sp[0], o.data(), v.data(), z.data());
            std::memcpy(&out[(size_t)r * nx], o.data(), nx * sizeof(float));
        }
    }, 64);
    // y pass (per slice, columns at stride nx)
    if (ny > 1)
        tp.parallel_for(0, nz, [&](int64_t k) {
            std::vector<float> f(ny), o(ny);
            std::vector<int> v(ny + 1);
            std::vector<double> z(ny + 2);
            float* s = &out[(size_t)k * nx * ny];
            for (int i = 0; i < nx; i++) {
                for (int j = 0; j < ny; j++) f[j] = s[(size_t)j * nx + i];
                dt1d(f.data(), ny, sp[1], o.data(), v.data(), z.data());
                for (int j = 0; j < ny; j++) s[(size_t)j * nx + i] = o[j];
            }
        });
    // z pass (per row j: gather an nz x nx block)
    if (nz > 1)
        tp.parallel_for(0, ny, [&](int64_t j) {
            std::vector<float> blk((size_t)nz * nx), f(nz), o(nz);
            std::vector<int> v(nz + 1);
            std::vector<double> z(nz + 2);
            for (int k = 0; k < nz; k++)
                std::memcpy(&blk[(size_t)k * nx], &out[((size_t)k * ny + j) * nx], nx * sizeof(float));
            for (int i = 0; i < nx; i++) {
                for (int k = 0; k < nz; k++) f[k] = blk[(size_t)k * nx + i];
                dt1d(f.data(), nz, sp[2], o.data(), v.data(), z.data());
                for (int k = 0; k < nz; k++) blk[(size_t)k * nx + i] = o[k];
            }
            for (int k = 0; k < nz; k++)
                std::memcpy(&out[((size_t)k * ny + j) * nx], &blk[(size_t)k * nx], nx * sizeof(float));
        });
}

// ---------------------------------------------------------------- neighbours
int neighbour_offsets(int conn, int off[26][3]) {
    int c = 0;
    for (int dz = -1; dz <= 1; dz++)
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) {
                int a = std::abs(dx) + std::abs(dy) + std::abs(dz);
                if (a == 0) continue;
                if (conn == 6 && a > 1) continue;
                if (conn == 18 && a > 2) continue;
                off[c][0] = dx;
                off[c][1] = dy;
                off[c][2] = dz;
                c++;
            }
    return c;
}

namespace {
// Neighbour rows (dj, dk) and x-extension e for the run based algorithms.
struct RowNb {
    int dj, dk, e;
};
int row_neighbours(int conn, RowNb out[8]) {
    int c = 0;
    const int e4 = conn == 6 ? 0 : 1;
    const int ed = conn == 26 ? 1 : 0;
    out[c++] = {-1, 0, e4};
    out[c++] = {1, 0, e4};
    out[c++] = {0, -1, e4};
    out[c++] = {0, 1, e4};
    if (conn != 6) {
        out[c++] = {-1, -1, ed};
        out[c++] = {1, -1, ed};
        out[c++] = {-1, 1, ed};
        out[c++] = {1, 1, ed};
    }
    return c;
}

struct Seg {
    int j, k, x0, x1;
};

size_t flood_segments(const uint8_t* mask, const Dims& d, int conn, std::vector<Seg>& stack, uint8_t* out,
                      uint8_t mark, int* bbox) {
    const int nx = d.nx, ny = d.ny, nz = d.nz;
    RowNb nb[8];
    int nnb = row_neighbours(conn, nb);
    if (nz == 1) {  // 2-D: drop the k neighbours
        int c = 0;
        for (int q = 0; q < nnb; q++)
            if (nb[q].dk == 0) nb[c++] = nb[q];
        nnb = c;
    }
    size_t count = 0;
    int bb[6] = {nx, ny, nz, -1, -1, -1};
    while (!stack.empty()) {
        Seg s = stack.back();
        stack.pop_back();
        size_t row = ((size_t)s.k * ny + s.j) * nx;
        const uint8_t* m = mask + row;
        uint8_t* o = out + row;
        int x = s.x0;
        while (x <= s.x1) {
            if (!m[x] || o[x]) {
                x++;
                continue;
            }
            int l = x, r = x;
            while (l > 0 && m[l - 1] && !o[l - 1]) l--;
            while (r + 1 < nx && m[r + 1] && !o[r + 1]) r++;
            for (int q = l; q <= r; q++) o[q] = mark;
            count += (size_t)(r - l + 1);
            if (bbox) {
                bb[0] = std::min(bb[0], l);
                bb[3] = std::max(bb[3], r);
                bb[1] = std::min(bb[1], s.j);
                bb[4] = std::max(bb[4], s.j);
                bb[2] = std::min(bb[2], s.k);
                bb[5] = std::max(bb[5], s.k);
            }
            for (int q = 0; q < nnb; q++) {
                int j2 = s.j + nb[q].dj, k2 = s.k + nb[q].dk;
                if (j2 < 0 || j2 >= ny || k2 < 0 || k2 >= nz) continue;
                stack.push_back({j2, k2, std::max(0, l - nb[q].e), std::min(nx - 1, r + nb[q].e)});
            }
            x = r + 2;
        }
    }
    if (bbox)
        for (int q = 0; q < 6; q++) bbox[q] = bb[q];
    return count;
}
}  // namespace

size_t flood_fill(const uint8_t* mask, const Dims& d, int conn, const std::vector<size_t>& seeds, uint8_t* out,
                  uint8_t mark, int* bbox) {
    std::vector<Seg> st;
    const size_t nxy = (size_t)d.nx * d.ny;
    for (size_t s : seeds) {
        if (s >= d.n() || !mask[s] || out[s]) continue;
        int k = (int)(s / nxy), j = (int)((s % nxy) / d.nx), i = (int)(s % d.nx);
        st.push_back({j, k, i, i});
    }
    if (mark == 0) mark = 1;
    return flood_segments(mask, d, conn, st, out, mark, bbox);
}

// ---------------------------------------------------------------- CC labelling
int label_components(const uint8_t* mask, const Dims& d, int conn, std::vector<int32_t>& labels,
                     std::vector<int64_t>* sizes, ThreadPool* pool) {
    const int nx = d.nx, ny = d.ny, nz = d.nz;
    const int64_t nrows = (int64_t)ny * nz;
    ThreadPool& tp = tp_of(pool);
    std::vector<int64_t> cnt(nrows + 1, 0);
    tp.parallel_for_range(0, nrows, [&](int64_t b, int64_t e) {
        for (int64_t r = b; r < e; r++) {
            const uint8_t* m = mask + (size_t)r * nx;
            int64_t c = 0;
            for (int i = 0; i < nx; i++)
                if (m[i] && (i == 0 || !m[i - 1])) c++;
            cnt[r + 1] = c;
        }
    }, 256);
    for (int64_t r = 0; r < nrows; r++) cnt[r + 1] += cnt[r];
    const int64_t nruns = cnt[nrows];
    std::vector<int32_t> rx0(nruns), rx1(nruns);
    tp.parallel_for_range(0, nrows, [&](int64_t b, int64_t e) {
        for (int64_t r = b; r < e; r++) {
            const uint8_t* m = mask + (size_t)r * nx;
            int64_t c = cnt[r];
            int i = 0;
            while (i < nx) {
                if (!m[i]) {
                    i++;
                    continue;
                }
                int s = i;
                while (i < nx && m[i]) i++;
                rx0[c] = s;
                rx1[c] = i - 1;
                c++;
            }
        }
    }, 256);
    std::vector<int64_t> parent(nruns);
    for (int64_t q = 0; q < nruns; q++) parent[q] = q;
    auto find = [&](int64_t a) {
        while (parent[a] != a) {
            parent[a] = parent[parent[a]];
            a = parent[a];
        }
        return a;
    };
    auto unite = [&](int64_t a, int64_t b) {
        a = find(a);
        b = find(b);
        if (a == b) return;
        if (a < b)
            parent[b] = a;
        else
            parent[a] = b;
    };
    // previous rows only: (dj=-1,dk=0), (dj in -1..1, dk=-1) depending on conn
    RowNb all[8];
    int na = row_neighbours(conn, all);
    RowNb prev[8];
    int np = 0;
    for (int q = 0; q < na; q++)
        if (all[q].dk < 0 || (all[q].dk == 0 && all[q].dj < 0)) prev[np++] = all[q];
    for (int k = 0; k < nz; k++)
        for (int j = 0; j < ny; j++) {
            int64_t r = (int64_t)k * ny + j;
            if (cnt[r] == cnt[r + 1]) continue;
            for (int q = 0; q < np; q++) {
                int j2 = j + prev[q].dj, k2 = k + prev[q].dk;
                if (j2 < 0 || j2 >= ny || k2 < 0) continue;
                int64_t r2 = (int64_t)k2 * ny + j2;
                int64_t a = cnt[r], ae = cnt[r + 1], bq = cnt[r2], be = cnt[r2 + 1];
                const int e = prev[q].e;
                while (a < ae && bq < be) {
                    if (rx1[bq] + e < rx0[a])
                        bq++;
                    else if (rx1[a] + e < rx0[bq])
                        a++;
                    else {
                        unite(a, bq);
                        if (rx1[a] < rx1[bq])
                            a++;
                        else
                            bq++;
                    }
                }
            }
        }
    std::vector<int32_t> runLabel(nruns);
    int nlab = 0;
    for (int64_t q = 0; q < nruns; q++) {
        int64_t root = find(q);
        if (root == q)
            runLabel[q] = ++nlab;
        else
            runLabel[q] = runLabel[root];
    }
    if (sizes) {
        sizes->assign(nlab + 1, 0);
        for (int64_t q = 0; q < nruns; q++) (*sizes)[runLabel[q]] += rx1[q] - rx0[q] + 1;
    }
    labels.assign(d.n(), 0);
    tp.parallel_for_range(0, nrows, [&](int64_t b, int64_t e) {
        for (int64_t r = b; r < e; r++) {
            int32_t* l = &labels[(size_t)r * nx];
            for (int64_t q = cnt[r]; q < cnt[r + 1]; q++)
                for (int i = rx0[q]; i <= rx1[q]; i++) l[i] = runLabel[q];
        }
    }, 256);
    return nlab;
}

// ---------------------------------------------------------------- holes
size_t fill_holes_3d(uint8_t* m, const Dims& d, ThreadPool* pool) {
    const int nx = d.nx, ny = d.ny, nz = d.nz;
    const size_t N = d.n();
    std::vector<uint8_t> bg(N), reach(N, 0);
    ThreadPool& tp = tp_of(pool);
    tp.parallel_for_range(0, (int64_t)N, [&](int64_t b, int64_t e) {
        for (int64_t p = b; p < e; p++) bg[p] = m[p] ? 0 : 1;
    }, 1 << 20);
    std::vector<Seg> st;
    for (int k = 0; k < nz; k++)
        for (int j = 0; j < ny; j++) {
            if (j == 0 || j == ny - 1 || k == 0 || k == nz - 1)
                st.push_back({j, k, 0, nx - 1});
            else {
                st.push_back({j, k, 0, 0});
                st.push_back({j, k, nx - 1, nx - 1});
            }
        }
    flood_segments(bg.data(), d, 6, st, reach.data(), 1, nullptr);
    size_t filled = 0;
    std::mutex mtx;
    tp.parallel_for_range(0, (int64_t)N, [&](int64_t b, int64_t e) {
        size_t c = 0;
        for (int64_t p = b; p < e; p++)
            if (bg[p] && !reach[p]) {
                m[p] = 1;
                c++;
            }
        std::lock_guard<std::mutex> lk(mtx);
        filled += c;
    }, 1 << 20);
    return filled;
}

size_t fill_holes_2d(uint8_t* m, const Dims& d, int axis, ThreadPool* pool) {
    // slice orthogonal to axis: (u, v) = the two other axes, u fastest in memory order
    int au = axis == 0 ? 1 : 0, av = axis == 2 ? 1 : 2;
    const int nu = d.dim(au), nv = d.dim(av), ns = d.dim(axis);
    const size_t st[3] = {1, (size_t)d.nx, (size_t)d.nx * d.ny};
    size_t filled = 0;
    std::mutex mtx;
    tp_of(pool).parallel_for(0, ns, [&](int64_t s) {
        Dims d2(nu, nv, 1);
        std::vector<uint8_t> bg((size_t)nu * nv), reach((size_t)nu * nv, 0);
        auto addr = [&](int u, int v) { return (size_t)s * st[axis] + (size_t)u * st[au] + (size_t)v * st[av]; };
        for (int v = 0; v < nv; v++)
            for (int u = 0; u < nu; u++) bg[(size_t)v * nu + u] = m[addr(u, v)] ? 0 : 1;
        std::vector<Seg> sg;
        for (int v = 0; v < nv; v++) {
            if (v == 0 || v == nv - 1)
                sg.push_back({v, 0, 0, nu - 1});
            else {
                sg.push_back({v, 0, 0, 0});
                sg.push_back({v, 0, nu - 1, nu - 1});
            }
        }
        flood_segments(bg.data(), d2, 6, sg, reach.data(), 1, nullptr);
        size_t c = 0;
        for (int v = 0; v < nv; v++)
            for (int u = 0; u < nu; u++) {
                size_t q = (size_t)v * nu + u;
                if (bg[q] && !reach[q]) {
                    m[addr(u, v)] = 1;
                    c++;
                }
            }
        std::lock_guard<std::mutex> lk(mtx);
        filled += c;
    });
    return filled;
}

// ---------------------------------------------------------------- morphology
void dilate_mm(const uint8_t* in, const Dims& d, const double sp[3], double r, std::vector<uint8_t>& out,
               ThreadPool* pool) {
    std::vector<float> dist;
    edt_sq(in, d, sp, dist, pool);
    const float r2 = (float)(r * r * (1.0 + 1e-6));
    out.resize(d.n());
    tp_of(pool).parallel_for_range(0, (int64_t)d.n(), [&](int64_t b, int64_t e) {
        for (int64_t p = b; p < e; p++) out[p] = dist[p] <= r2 ? 1 : 0;
    }, 1 << 20);
}

void erode_mm(const uint8_t* in, const Dims& d, const double sp[3], double r, std::vector<uint8_t>& out,
              ThreadPool* pool) {
    const size_t N = d.n();
    std::vector<uint8_t> inv(N);
    ThreadPool& tp = tp_of(pool);
    tp.parallel_for_range(0, (int64_t)N, [&](int64_t b, int64_t e) {
        for (int64_t p = b; p < e; p++) inv[p] = in[p] ? 0 : 1;
    }, 1 << 20);
    std::vector<float> dist;
    edt_sq(inv.data(), d, sp, dist, pool);
    const float r2 = (float)(r * r * (1.0 + 1e-6));
    out.resize(N);
    tp.parallel_for_range(0, (int64_t)N, [&](int64_t b, int64_t e) {
        for (int64_t p = b; p < e; p++) out[p] = (in[p] && dist[p] > r2) ? 1 : 0;
    }, 1 << 20);
}

void open_box2(std::vector<uint8_t>& m, const Dims& d, ThreadPool* pool) {
    const int nx = d.nx, ny = d.ny, nz = d.nz;
    std::vector<uint8_t> e(d.n(), 0);
    ThreadPool& tp = tp_of(pool);
    auto at = [&](const std::vector<uint8_t>& a, int i, int j, int k) -> uint8_t {
        if (i < 0 || j < 0 || k < 0 || i >= nx || j >= ny || k >= nz) return 0;
        return a[d.idx(i, j, k)];
    };
    const int kmax = nz > 1 ? 1 : 0, jmax = ny > 1 ? 1 : 0;
    tp.parallel_for(0, nz, [&](int64_t k) {
        for (int j = 0; j < ny; j++)
            for (int i = 0; i < nx; i++) {
                uint8_t v = 1;
                for (int c = 0; c <= kmax && v; c++)
                    for (int b = 0; b <= jmax && v; b++)
                        for (int a = 0; a <= 1 && v; a++) v = at(m, i + a, j + b, (int)k + c) ? 1 : 0;
                e[d.idx(i, j, (int)k)] = v;
            }
    });
    tp.parallel_for(0, nz, [&](int64_t k) {
        for (int j = 0; j < ny; j++)
            for (int i = 0; i < nx; i++) {
                uint8_t v = 0;
                for (int c = 0; c <= kmax && !v; c++)
                    for (int b = 0; b <= jmax && !v; b++)
                        for (int a = 0; a <= 1 && !v; a++) v = at(e, i - a, j - b, (int)k - c) ? 1 : 0;
                m[d.idx(i, j, (int)k)] = v;
            }
    });
}

// ---------------------------------------------------------------- competitive reconstruction
void competitive_reconstruct(const uint8_t* mask, const Dims& d, const double sp[3], int conn,
                             const std::vector<int32_t>& seedLabel, std::vector<int32_t>& labels) {
    const size_t N = d.n();
    labels.assign(N, 0);
    int off[26][3];
    const int no = neighbour_offsets(conn, off);
    double q = std::min(sp[0], std::min(sp[1], sp[2])) / 8.0;
    int cost[26];
    int maxc = 1;
    for (int o = 0; o < no; o++) {
        double len = std::sqrt(std::pow(off[o][0] * sp[0], 2) + std::pow(off[o][1] * sp[1], 2) +
                               std::pow(off[o][2] * sp[2], 2));
        cost[o] = std::max(1, (int)std::lround(len / q));
        maxc = std::max(maxc, cost[o]);
    }
    const uint32_t INF = 0xffffffffu;
    std::vector<uint32_t> dist(N, INF);
    const int nb = maxc + 1;
    std::vector<std::vector<size_t>> bucket(nb);
    size_t pending = 0;
    for (size_t p = 0; p < N; p++)
        if (seedLabel[p] && mask[p]) {
            dist[p] = 0;
            labels[p] = seedLabel[p];
            bucket[0].push_back(p);
            pending++;
        }
    const int nx = d.nx, ny = d.ny, nz = d.nz;
    const size_t nxy = (size_t)nx * ny;
    uint64_t cur = 0;
    std::vector<size_t> work;
    while (pending > 0) {
        std::vector<size_t>& bk = bucket[cur % nb];
        if (bk.empty()) {
            cur++;
            continue;
        }
        work.swap(bk);
        bk.clear();
        for (size_t p : work) {
            pending--;
            if (dist[p] != (uint32_t)cur) continue;  // stale entry
            int k = (int)(p / nxy), j = (int)((p % nxy) / nx), i = (int)(p % nx);
            int32_t lab = labels[p];
            for (int o = 0; o < no; o++) {
                int i2 = i + off[o][0], j2 = j + off[o][1], k2 = k + off[o][2];
                if (i2 < 0 || j2 < 0 || k2 < 0 || i2 >= nx || j2 >= ny || k2 >= nz) continue;
                size_t p2 = ((size_t)k2 * ny + j2) * nx + i2;
                if (!mask[p2]) continue;
                uint32_t nd = (uint32_t)cur + (uint32_t)cost[o];
                if (nd < dist[p2] || (nd == dist[p2] && lab < labels[p2])) {
                    bool fresh = nd < dist[p2];
                    dist[p2] = nd;
                    labels[p2] = lab;
                    if (fresh) {
                        bucket[nd % nb].push_back(p2);
                        pending++;
                    }
                }
            }
        }
        work.clear();
        // stay on the same bucket if new entries with distance == cur were added (cost >= 1, so none)
        cur++;
    }
}

}  // namespace vm
}  // namespace dicom
