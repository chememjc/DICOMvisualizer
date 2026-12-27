// proc_util.cpp - shared helpers for the processing pipeline.
#include "proc_util.h"

#include <cstdarg>
#include <cstdio>

namespace dicom {
namespace pu {

void logf(std::string* log, const char* fmt, ...) {
    if (!log) return;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    *log += buf;
}

float quantile(std::vector<float>& v, double q) {
    if (v.empty()) return 0;
    q = std::min(1.0, std::max(0.0, q));
    size_t k = (size_t)std::llround(q * (double)(v.size() - 1));
    std::nth_element(v.begin(), v.begin() + (long)k, v.end());
    return v[k];
}

float median_of(std::vector<float> v) { return quantile(v, 0.5); }

float trimmed_median(std::vector<float> v, double k, int rounds) {
    for (int r = 0; r < rounds && v.size() > 16; r++) {
        std::vector<float> c = v;
        float m = quantile(c, 0.5);
        for (auto& x : c) x = std::fabs(x - m);
        float mad = quantile(c, 0.5);
        double lim = k * 1.4826 * mad;
        if (lim <= 0) break;
        std::vector<float> keep;
        keep.reserve(v.size());
        for (float x : v)
            if (std::fabs(x - m) <= lim) keep.push_back(x);
        if (keep.size() < 16) break;
        v.swap(keep);
    }
    return median_of(v);
}

std::vector<float> sample_finite(const VolumeF& vol, size_t maxN, const LabelVolume* body, int bodyVal) {
    std::vector<float> out;
    size_t n = vol.size();
    if (!n) return out;
    size_t stride = std::max<size_t>(1, n / std::max<size_t>(1, maxN));
    if (stride > 1 && stride % 2 == 0) stride++;  // avoid aliasing with row length
    out.reserve(n / stride + 1);
    for (size_t i = 0; i < n; i += stride) {
        float v = vol.data[i];
        if (!fin(v)) continue;
        if (body && bodyVal >= 0 && (int)body->data[i] != bodyVal) continue;
        out.push_back(v);
    }
    return out;
}

double otsu_threshold(const std::vector<double>& h, double lo, double hi) {
    size_t n = h.size();
    double total = 0, sumAll = 0;
    for (size_t i = 0; i < n; i++) {
        total += h[i];
        sumAll += h[i] * (double)i;
    }
    if (total <= 0) return lo;
    double wB = 0, sumB = 0, best = -1;
    size_t bi = 0;
    for (size_t i = 0; i < n; i++) {
        wB += h[i];
        if (wB <= 0) continue;
        double wF = total - wB;
        if (wF <= 0) break;
        sumB += h[i] * (double)i;
        double mB = sumB / wB, mF = (sumAll - sumB) / wF;
        double between = wB * wF * (mB - mF) * (mB - mF);
        if (between > best) { best = between; bi = i; }
    }
    return lo + (hi - lo) * ((double)bi + 1.0) / (double)n;
}

void factors_for(const VolumeF& vol, double targetMm, int f[3]) {
    Vec3 sp = vol.spacing();
    for (int a = 0; a < 3; a++) {
        int v = (int)std::lround(targetMm / std::max(1e-6, sp[a]));
        f[a] = std::max(1, v);
    }
    f[0] = std::min(f[0], std::max(1, vol.nx));
    f[1] = std::min(f[1], std::max(1, vol.ny));
    f[2] = std::min(f[2], std::max(1, vol.nz));
}

LowRes downsample_mean(const VolumeF& vol, int fx, int fy, int fz, ThreadPool* pool) {
    LowRes lr;
    lr.f[0] = fx; lr.f[1] = fy; lr.f[2] = fz;
    lr.nx = (vol.nx + fx - 1) / fx;
    lr.ny = (vol.ny + fy - 1) / fy;
    lr.nz = (vol.nz + fz - 1) / fz;
    size_t N = (size_t)lr.nx * lr.ny * lr.nz;
    lr.v.assign(N, NAN);
    lr.cover.assign(N, 0.f);
    // lowres voxel centre in full-res index coords: (I*f + (f-1)/2)
    Mat4 M = Mat4::zero();
    for (int a = 0; a < 3; a++) {
        Vec3 c = vol.ijk2lps.col(a);
        M.setCol(a, c * (double)lr.f[a]);
    }
    Vec3 o = vol.ijk2lps.apply(Vec3((lr.f[0] - 1) * 0.5, (lr.f[1] - 1) * 0.5, (lr.f[2] - 1) * 0.5));
    M.setCol(3, o);
    M.m[3][3] = 1;
    lr.ijk2lps = M;
    ThreadPool& tp = pool ? *pool : global_pool();
    tp.parallel_for(0, lr.nz, [&](int64_t K) {
        for (int J = 0; J < lr.ny; J++)
            for (int I = 0; I < lr.nx; I++) {
                double s = 0;
                int cnt = 0, tot = 0;
                for (int k = K * fz; k < std::min(vol.nz, (int)(K + 1) * fz); k++)
                    for (int j = J * fy; j < std::min(vol.ny, (J + 1) * fy); j++) {
                        const float* row = &vol.data[((size_t)k * vol.ny + j) * vol.nx];
                        for (int i = I * fx; i < std::min(vol.nx, (I + 1) * fx); i++) {
                            tot++;
                            float x = row[i];
                            if (fin(x)) { s += x; cnt++; }
                        }
                    }
                size_t o2 = lr.index(I, J, (int)K);
                if (cnt) lr.v[o2] = (float)(s / cnt);
                lr.cover[o2] = tot ? (float)cnt / (float)tot : 0.f;
            }
    });
    return lr;
}

static void blur_axis(std::vector<float>& a, int nx, int ny, int nz, int axis, double sigma, ThreadPool* pool) {
    if (sigma <= 0.05) return;
    int r = std::max(1, (int)std::ceil(3.0 * sigma));
    std::vector<float> k(2 * r + 1);
    double s = 0;
    for (int i = -r; i <= r; i++) {
        k[i + r] = (float)std::exp(-0.5 * i * i / (sigma * sigma));
        s += k[i + r];
    }
    for (auto& x : k) x = (float)(x / s);
    ThreadPool& tp = pool ? *pool : global_pool();
    int n = axis == 0 ? nx : (axis == 1 ? ny : nz);
    size_t stride = axis == 0 ? 1 : (axis == 1 ? (size_t)nx : (size_t)nx * ny);
    // lines: iterate over the two other axes
    int64_t nlines = (int64_t)nx * ny * nz / n;
    tp.parallel_for_range(0, nlines, [&](int64_t b, int64_t e) {
        std::vector<float> line(n), res(n);
        for (int64_t L = b; L < e; L++) {
            size_t base;
            if (axis == 0) base = (size_t)L * nx;
            else if (axis == 1) { int64_t i = L % nx, kz = L / nx; base = (size_t)kz * nx * ny + i; }
            else base = (size_t)L;
            for (int i = 0; i < n; i++) line[i] = a[base + i * stride];
            for (int i = 0; i < n; i++) {
                double acc = 0;
                for (int t = -r; t <= r; t++) {
                    int q = i + t;
                    q = q < 0 ? 0 : (q >= n ? n - 1 : q);
                    acc += k[t + r] * line[q];
                }
                res[i] = (float)acc;
            }
            for (int i = 0; i < n; i++) a[base + i * stride] = res[i];
        }
    }, 16);
}

void gaussian_blur(std::vector<float>& a, int nx, int ny, int nz, double sx, double sy, double sz,
                   ThreadPool* pool) {
    blur_axis(a, nx, ny, nz, 0, sx, pool);
    blur_axis(a, nx, ny, nz, 1, sy, pool);
    blur_axis(a, nx, ny, nz, 2, sz, pool);
}

void normalized_gaussian(const std::vector<float>& val, const std::vector<float>& w, int nx, int ny, int nz,
                         double sx, double sy, double sz, double minDen, std::vector<float>& out,
                         ThreadPool* pool) {
    size_t n = val.size();
    std::vector<float> num(n), den(w);
    for (size_t i = 0; i < n; i++) num[i] = w[i] > 0 ? val[i] * w[i] : 0.f;
    gaussian_blur(num, nx, ny, nz, sx, sy, sz, pool);
    gaussian_blur(den, nx, ny, nz, sx, sy, sz, pool);
    out.assign(n, 0.f);
    for (size_t i = 0; i < n; i++) out[i] = den[i] >= minDen ? num[i] / den[i] : 0.f;
}

size_t keep_largest_component(std::vector<uint8_t>& m, int nx, int ny, int nz) {
    size_t N = m.size();
    std::vector<uint8_t> vis(N, 0);
    std::vector<size_t> stack, best;
    size_t bestSize = 0;
    std::vector<size_t> cur;
    for (size_t s = 0; s < N; s++) {
        if (!m[s] || vis[s]) continue;
        cur.clear();
        stack.clear();
        stack.push_back(s);
        vis[s] = 1;
        while (!stack.empty()) {
            size_t p = stack.back();
            stack.pop_back();
            cur.push_back(p);
            int i = (int)(p % nx), j = (int)((p / nx) % ny), k = (int)(p / ((size_t)nx * ny));
            auto push = [&](size_t q) {
                if (m[q] && !vis[q]) { vis[q] = 1; stack.push_back(q); }
            };
            if (i > 0) push(p - 1);
            if (i + 1 < nx) push(p + 1);
            if (j > 0) push(p - nx);
            if (j + 1 < ny) push(p + nx);
            if (k > 0) push(p - (size_t)nx * ny);
            if (k + 1 < nz) push(p + (size_t)nx * ny);
        }
        if (cur.size() > bestSize) { bestSize = cur.size(); best.swap(cur); }
    }
    std::fill(m.begin(), m.end(), 0);
    for (size_t p : best) m[p] = 1;
    return bestSize;
}

void fill_holes(std::vector<uint8_t>& m, int nx, int ny, int nz) {
    size_t N = m.size();
    std::vector<uint8_t> bg(N, 0);
    std::vector<size_t> st;
    auto seed = [&](size_t p) {
        if (!m[p] && !bg[p]) { bg[p] = 1; st.push_back(p); }
    };
    for (int k = 0; k < nz; k++)
        for (int j = 0; j < ny; j++)
            for (int i = 0; i < nx; i++)
                if (i == 0 || j == 0 || k == 0 || i == nx - 1 || j == ny - 1 || k == nz - 1)
                    seed(((size_t)k * ny + j) * nx + i);
    while (!st.empty()) {
        size_t p = st.back();
        st.pop_back();
        int i = (int)(p % nx), j = (int)((p / nx) % ny), k = (int)(p / ((size_t)nx * ny));
        if (i > 0) seed(p - 1);
        if (i + 1 < nx) seed(p + 1);
        if (j > 0) seed(p - nx);
        if (j + 1 < ny) seed(p + nx);
        if (k > 0) seed(p - (size_t)nx * ny);
        if (k + 1 < nz) seed(p + (size_t)nx * ny);
    }
    for (size_t p = 0; p < N; p++)
        if (!bg[p]) m[p] = 1;
}

}  // namespace pu
}  // namespace dicom
