// ct_bone_gpu.cu - CUDA path of the CT local half-maximum bone field. Mirrors cpu_slab in
// ct_bone.cpp operation by operation (same tap order, double accumulation of the NaN-aware
// Gaussian, exact max/min, same float clipping), so CPU and GPU agree to float rounding.
#include <cuda_runtime.h>

#include <cmath>
#include <cstdio>
#include <vector>

#include "ct_bone_gpu.h"

namespace dicom {
namespace gpu {

namespace {

#define CKB(x)                                                                    \
    do {                                                                          \
        cudaError_t e_ = (x);                                                     \
        if (e_ != cudaSuccess) {                                                  \
            std::fprintf(stderr, "[cuda] %s: %s\n", #x, cudaGetErrorString(e_)); \
            cudaGetLastError();                                                   \
            return false;                                                         \
        }                                                                         \
    } while (0)

template <class T>
struct Buf {
    T* p = nullptr;
    ~Buf() {
        if (p) cudaFree(p);
    }
    bool alloc(size_t n) { return cudaMalloc((void**)&p, n * sizeof(T)) == cudaSuccess; }
};

struct Geo {
    int nx, ny, nz;
};

__device__ __forceinline__ int clampi(int x, int n) { return x < 0 ? 0 : (x >= n ? n - 1 : x); }

// NaN-aware Gaussian along one axis (nearest boundary). Taps visited from -R to +R.
__global__ void k_gauss(const float* __restrict__ src, float* __restrict__ dst, Geo g, int axis,
                        const double* __restrict__ w, int R) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    int j = blockIdx.y;
    int k = blockIdx.z;
    if (i >= g.nx) return;
    int n = axis == 0 ? g.nx : (axis == 1 ? g.ny : g.nz);
    int p = axis == 0 ? i : (axis == 1 ? j : k);
    double acc = 0.0, ws = 0.0;
    for (int q = 0; q <= 2 * R; q++) {
        int pp = clampi(p + q - R, n);
        int ii = axis == 0 ? pp : i, jj = axis == 1 ? pp : j, kk = axis == 2 ? pp : k;
        float v = src[((size_t)kk * g.ny + jj) * g.nx + ii];
        double wq = w[q];
        double vf = (v == v) ? (double)v : 0.0;
        double wf = (v == v) ? wq : 0.0;
        acc += wq * vf;
        ws += wf;
    }
    dst[((size_t)k * g.ny + j) * g.nx + i] = ws > 0 ? (float)(acc / ws) : __int_as_float(0x7fc00000);
}

// Running max/min over [p - r, p + r] clipped to the array; NaN ignored, NaN if all NaN.
__global__ void k_minmax(const float* __restrict__ src, float* __restrict__ dst, Geo g, int axis, int r, int isMax) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    int j = blockIdx.y;
    int k = blockIdx.z;
    if (i >= g.nx) return;
    int n = axis == 0 ? g.nx : (axis == 1 ? g.ny : g.nz);
    int p = axis == 0 ? i : (axis == 1 ? j : k);
    const float pad = isMax ? -INFINITY : INFINITY;
    float m = pad;
    int a = max(0, p - r), b = min(n - 1, p + r);
    for (int pp = a; pp <= b; pp++) {
        int ii = axis == 0 ? pp : i, jj = axis == 1 ? pp : j, kk = axis == 2 ? pp : k;
        float v = src[((size_t)kk * g.ny + jj) * g.nx + ii];
        if (v == v) m = isMax ? (v > m ? v : m) : (v < m ? v : m);
    }
    dst[((size_t)k * g.ny + j) * g.nx + i] = (m == pad) ? __int_as_float(0x7fc00000) : m;
}

__device__ __forceinline__ float clipf(float v, float lo, float hi) {
    if (!(v == v)) return v;
    return v < lo ? lo : (v > hi ? hi : v);
}

__global__ void k_combine(float* __restrict__ P, const float* __restrict__ B, size_t n, float bgLo, float bgHi,
                          float tFloor, float tCeil) {
    size_t q = (size_t)blockIdx.x * blockDim.x + threadIdx.x;
    if (q >= n) return;
    float bg = clipf(B[q], bgLo, bgHi);
    float s = __fadd_rn(P[q], bg);
    P[q] = clipf(__fmul_rn(0.5f, s), tFloor, tCeil);
}

__global__ void k_out(const float* __restrict__ in, const float* __restrict__ T, float* __restrict__ out,
                      size_t off, size_t n, int fieldOut) {
    size_t q = (size_t)blockIdx.x * blockDim.x + threadIdx.x;
    if (q >= n) return;
    float t = T[off + q];
    out[q] = fieldOut ? __fsub_rn(in[off + q], t) : t;
}

struct Ctx {
    Geo g;
    dim3 grid, block;
    double* dw = nullptr;
};

// Separable Gaussian: src -> out, using tmp. Returns the buffer holding the result.
float* gauss3(const Ctx& c, float* src, float* a, float* b, const std::vector<double> w[3], const int woff[3]) {
    float* s = src;
    for (int ax = 0; ax < 3; ax++) {
        int R = (int)w[ax].size() / 2;
        if (R == 0) continue;
        float* dst = (s == a) ? b : a;
        k_gauss<<<c.grid, c.block>>>(s, dst, c.g, ax, c.dw + woff[ax], R);
        s = dst;
    }
    return s;
}

}  // namespace

bool ct_halfmax_slab(const float* in, const CtHalfmaxSlab& p, float* out) {
    int ndev = 0;
    if (cudaGetDeviceCount(&ndev) != cudaSuccess || ndev <= 0) {
        cudaGetLastError();
        return false;
    }
    const size_t n = (size_t)p.nx * p.ny * p.nzBuf;
    const size_t nxy = (size_t)p.nx * p.ny;
    if (n == 0 || p.outZ1 <= p.outZ0) return false;
    // weights: peak x/y/z, bg x/y/z, T x/y/z
    std::vector<double> hw;
    int offPeak[3], offBg[3], offT[3];
    for (int a = 0; a < 3; a++) {
        offPeak[a] = (int)hw.size();
        hw.insert(hw.end(), p.wPeak[a].begin(), p.wPeak[a].end());
    }
    for (int a = 0; a < 3; a++) {
        offBg[a] = (int)hw.size();
        hw.insert(hw.end(), p.wBg[a].begin(), p.wBg[a].end());
    }
    for (int a = 0; a < 3; a++) {
        offT[a] = (int)hw.size();
        hw.insert(hw.end(), p.wT[a].begin(), p.wT[a].end());
    }
    Buf<double> dw;
    Buf<float> dIn, dA, dB, dC;
    if (!dw.alloc(hw.size() + 1) || !dIn.alloc(n) || !dA.alloc(n) || !dB.alloc(n) || !dC.alloc(n)) {
        cudaGetLastError();
        return false;
    }
    CKB(cudaMemcpy(dw.p, hw.data(), hw.size() * sizeof(double), cudaMemcpyHostToDevice));
    CKB(cudaMemcpy(dIn.p, in, n * sizeof(float), cudaMemcpyHostToDevice));
    Ctx c;
    c.g = {p.nx, p.ny, p.nzBuf};
    c.block = dim3(128, 1, 1);
    c.grid = dim3((p.nx + 127) / 128, p.ny, p.nzBuf);
    c.dw = dw.p;

    // peak: Gaussian then running max
    float* P = gauss3(c, dIn.p, dA.p, dB.p, p.wPeak, offPeak);
    float* other = (P == dA.p) ? dB.p : dA.p;
    if (P == dIn.p) {  // no smoothing: copy so the input stays intact
        CKB(cudaMemcpy(dA.p, dIn.p, n * sizeof(float), cudaMemcpyDeviceToDevice));
        P = dA.p;
        other = dB.p;
    }
    for (int ax = 0; ax < 3; ax++) {
        int dim = ax == 0 ? p.nx : (ax == 1 ? p.ny : p.nzBuf);
        if (p.rPeak[ax] <= 0 || dim < 2) continue;
        k_minmax<<<c.grid, c.block>>>(P, other, c.g, ax, p.rPeak[ax], 1);
        float* t = P;
        P = other;
        other = t;
    }
    // background: Gaussian then running min, using the two buffers not holding P
    float* f1 = other;
    float* f2 = dC.p;
    float* Bg = gauss3(c, dIn.p, f1, f2, p.wBg, offBg);
    if (Bg == dIn.p) {
        CKB(cudaMemcpy(f1, dIn.p, n * sizeof(float), cudaMemcpyDeviceToDevice));
        Bg = f1;
    }
    float* Bo = (Bg == f1) ? f2 : f1;
    for (int ax = 0; ax < 3; ax++) {
        int dim = ax == 0 ? p.nx : (ax == 1 ? p.ny : p.nzBuf);
        if (p.rBg[ax] <= 0 || dim < 2) continue;
        k_minmax<<<c.grid, c.block>>>(Bg, Bo, c.g, ax, p.rBg[ax], 0);
        float* t = Bg;
        Bg = Bo;
        Bo = t;
    }
    const int tb = 256;
    k_combine<<<(unsigned)((n + tb - 1) / tb), tb>>>(P, Bg, n, p.bgLo, p.bgHi, p.tFloor, p.tCeil);
    // T smoothing: P -> (Bg/Bo buffers)
    float* T = gauss3(c, P, Bg, Bo, p.wT, offT);
    size_t off = (size_t)p.outZ0 * nxy, cnt = (size_t)(p.outZ1 - p.outZ0) * nxy;
    float* dOut = (T == Bg) ? Bo : Bg;
    if (T == P) dOut = Bg;
    k_out<<<(unsigned)((cnt + tb - 1) / tb), tb>>>(dIn.p, T, dOut, off, cnt, p.fieldOut ? 1 : 0);
    CKB(cudaGetLastError());
    CKB(cudaMemcpy(out, dOut, cnt * sizeof(float), cudaMemcpyDeviceToHost));
    return true;
}

}  // namespace gpu
}  // namespace dicom
