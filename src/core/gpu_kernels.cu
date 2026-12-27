// gpu_kernels.cu - CUDA kernels: resampling, non-local means, box classifier, label
// opening, marching cubes. Every kernel has a CPU counterpart in the .cpp sources.
#include <cuda_runtime.h>
#include <thrust/device_ptr.h>
#include <thrust/execution_policy.h>
#include <thrust/scan.h>

#include <cmath>
#include <cstdio>
#include <cstring>

#include "gpu_kernels.h"

namespace dicom {
namespace gpu {

#define CK(x)                                    \
    do {                                         \
        cudaError_t e_ = (x);                    \
        if (e_ != cudaSuccess) {                 \
            std::fprintf(stderr, "[cuda] %s: %s\n", #x, cudaGetErrorString(e_)); \
            cudaGetLastError();                  \
            return false;                        \
        }                                        \
    } while (0)

template <class T>
struct DevBuf {
    T* p = nullptr;
    size_t n = 0;
    ~DevBuf() { if (p) cudaFree(p); }
    bool alloc(size_t cnt) {
        n = cnt;
        return cudaMalloc((void**)&p, cnt * sizeof(T)) == cudaSuccess;
    }
};

bool device_info(std::string& name, size_t& freeBytes, size_t& totalBytes) {
    int n = 0;
    if (cudaGetDeviceCount(&n) != cudaSuccess || n <= 0) { cudaGetLastError(); return false; }
    cudaDeviceProp prop;
    if (cudaGetDeviceProperties(&prop, 0) != cudaSuccess) { cudaGetLastError(); return false; }
    name = prop.name;
    if (cudaMemGetInfo(&freeBytes, &totalBytes) != cudaSuccess) { cudaGetLastError(); return false; }
    return true;
}
void sync_and_reset_errors() { cudaDeviceSynchronize(); cudaGetLastError(); }

// ------------------------------------------------------------------ resample
__global__ void k_resample(const float* __restrict__ src, ResampleParams p,
                           float* __restrict__ dst) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    int j = blockIdx.y * blockDim.y + threadIdx.y;
    int k = blockIdx.z;
    if (i >= p.dnx || j >= p.dny || k >= p.dnz) return;
    const double* A = p.A;
    double x = A[0] * i + A[1] * j + A[2] * k + A[3];
    double y = A[4] * i + A[5] * j + A[6] * k + A[7];
    double z = A[8] * i + A[9] * j + A[10] * k + A[11];
    size_t o = ((size_t)k * p.dny + j) * p.dnx + i;
    if (x < -0.5 || y < -0.5 || z < -0.5 || x > p.snx - 0.5 || y > p.sny - 0.5 || z > p.snz - 0.5) {
        dst[o] = __int_as_float(0x7fc00000);
        return;
    }
    x = fmin(fmax(x, 0.0), (double)(p.snx - 1));
    y = fmin(fmax(y, 0.0), (double)(p.sny - 1));
    z = fmin(fmax(z, 0.0), (double)(p.snz - 1));
    int x0 = (int)x, y0 = (int)y, z0 = (int)z;
    int x1 = min(x0 + 1, p.snx - 1), y1 = min(y0 + 1, p.sny - 1), z1 = min(z0 + 1, p.snz - 1);
    float tx = (float)(x - x0), ty = (float)(y - y0), tz = (float)(z - z0);
#define S(a, b, c) src[((size_t)(c) * p.sny + (b)) * p.snx + (a)]
    float c00 = S(x0, y0, z0) * (1 - tx) + S(x1, y0, z0) * tx;
    float c10 = S(x0, y1, z0) * (1 - tx) + S(x1, y1, z0) * tx;
    float c01 = S(x0, y0, z1) * (1 - tx) + S(x1, y0, z1) * tx;
    float c11 = S(x0, y1, z1) * (1 - tx) + S(x1, y1, z1) * tx;
#undef S
    float c0 = c00 * (1 - ty) + c10 * ty;
    float c1 = c01 * (1 - ty) + c11 * ty;
    dst[o] = c0 * (1 - tz) + c1 * tz;
}

bool resample(const float* src, const ResampleParams& p, float* dst) {
    size_t sn = (size_t)p.snx * p.sny * p.snz, dn = (size_t)p.dnx * p.dny * p.dnz;
    DevBuf<float> ds, dd;
    if (!ds.alloc(sn) || !dd.alloc(dn)) { cudaGetLastError(); return false; }
    CK(cudaMemcpy(ds.p, src, sn * 4, cudaMemcpyHostToDevice));
    dim3 b(32, 8, 1), g((p.dnx + 31) / 32, (p.dny + 7) / 8, p.dnz);
    k_resample<<<g, b>>>(ds.p, p, dd.p);
    CK(cudaGetLastError());
    CK(cudaMemcpy(dst, dd.p, dn * 4, cudaMemcpyDeviceToHost));
    return true;
}

// ------------------------------------------------------------------ non-local means
#define NB_X 8
#define NB_Y 8
#define NB_Z 4

__global__ void k_nlm(const float* __restrict__ in, float* __restrict__ out, int nx, int ny, int nz, int S, int P,
                      float sigma2, float h2) {
    extern __shared__ float tile[];
    const int H = S + P;
    const int tx = NB_X + 2 * H, ty = NB_Y + 2 * H, tz = NB_Z + 2 * H;
    int x0 = blockIdx.x * NB_X, y0 = blockIdx.y * NB_Y, z0 = blockIdx.z * NB_Z;
    int tid = (threadIdx.z * NB_Y + threadIdx.y) * NB_X + threadIdx.x;
    int nthreads = NB_X * NB_Y * NB_Z;
    for (int t = tid; t < tx * ty * tz; t += nthreads) {
        int a = t % tx, b = (t / tx) % ty, c = t / (tx * ty);
        int gx = x0 + a - H, gy = y0 + b - H, gz = z0 + c - H;
        float v = __int_as_float(0x7fc00000);
        if (gx >= 0 && gy >= 0 && gz >= 0 && gx < nx && gy < ny && gz < nz) v = in[((size_t)gz * ny + gy) * nx + gx];
        tile[t] = v;
    }
    __syncthreads();
    int gx = x0 + threadIdx.x, gy = y0 + threadIdx.y, gz = z0 + threadIdx.z;
    if (gx >= nx || gy >= ny || gz >= nz) return;
    int lx = threadIdx.x + H, ly = threadIdx.y + H, lz = threadIdx.z + H;
    float c = tile[(lz * ty + ly) * tx + lx];
    size_t o = ((size_t)gz * ny + gy) * nx + gx;
    if (c != c) { out[o] = c; return; }
    float acc = 0, wsum = 0, wmax = 0;
    for (int dz = -S; dz <= S; dz++)
        for (int dy = -S; dy <= S; dy++)
            for (int dx = -S; dx <= S; dx++) {
                if (dx == 0 && dy == 0 && dz == 0) continue;
                float centerNb = tile[((lz + dz) * ty + (ly + dy)) * tx + (lx + dx)];
                if (centerNb != centerNb) continue;
                float dsum = 0;
                int cnt = 0;
                for (int pz = -P; pz <= P; pz++)
                    for (int py = -P; py <= P; py++)
                        for (int px = -P; px <= P; px++) {
                            float a = tile[((lz + pz) * ty + (ly + py)) * tx + (lx + px)];
                            float b = tile[((lz + pz + dz) * ty + (ly + py + dy)) * tx + (lx + px + dx)];
                            if (a != a || b != b) continue;
                            float d = a - b;
                            dsum += d * d;
                            cnt++;
                        }
                if (cnt < 4) continue;
                float dist = dsum / (float)cnt;
                float w = __expf(-fmaxf(0.f, dist - 2.f * sigma2) / h2);
                acc += w * centerNb;
                wsum += w;
                wmax = fmaxf(wmax, w);
            }
    if (wmax <= 0) wmax = 1.f;
    acc += wmax * c;
    wsum += wmax;
    out[o] = acc / wsum;
}

bool nlm_denoise(float* vol, const NlmParams& p) {
    size_t n = (size_t)p.nx * p.ny * p.nz;
    DevBuf<float> din, dout;
    if (!din.alloc(n) || !dout.alloc(n)) { cudaGetLastError(); return false; }
    CK(cudaMemcpy(din.p, vol, n * 4, cudaMemcpyHostToDevice));
    int H = p.searchR + p.patchR;
    size_t smem = (size_t)(NB_X + 2 * H) * (NB_Y + 2 * H) * (NB_Z + 2 * H) * 4;
    dim3 b(NB_X, NB_Y, NB_Z), g((p.nx + NB_X - 1) / NB_X, (p.ny + NB_Y - 1) / NB_Y, (p.nz + NB_Z - 1) / NB_Z);
    float s2 = p.sigma * p.sigma;
    k_nlm<<<g, b, smem>>>(din.p, dout.p, p.nx, p.ny, p.nz, p.searchR, p.patchR, s2, s2 * p.strength);
    CK(cudaGetLastError());
    CK(cudaMemcpy(vol, dout.p, n * 4, cudaMemcpyDeviceToHost));
    return true;
}

// ------------------------------------------------------------------ classifier
__constant__ ClassRowGpu c_rows[64];

struct ChanPtrs {
    const float* p[kClassifyChannels];
};

__global__ void k_classify(ChanPtrs ch, const uint16_t* __restrict__ hint, size_t n, int nrows,
                           uint8_t* __restrict__ out) {
    size_t p = (size_t)blockIdx.x * blockDim.x + threadIdx.x;
    if (p >= n) return;
    const float nanv = __int_as_float(0x7fc00000);
    float v[kClassifyChannels];
#pragma unroll
    for (int c = 0; c < kClassifyChannels; c++) v[c] = ch.p[c] ? ch.p[c][p] : nanv;
    uint16_t h = hint ? hint[p] : 0;
    uint8_t lab = 0;
    for (int r = 0; r < nrows; r++) {
        const ClassRowGpu& row = c_rows[r];
        if ((h & row.reqBits) != row.reqBits) continue;
        if (h & row.forbBits) continue;
        bool ok = true;
        int present = 0;
        for (int c = 0; c < kClassifyChannels; c++) {
            if (!row.hasRange[c]) continue;
            float x = v[c];
            if (x != x) continue;
            present++;
            if (x < row.lo[c] || x > row.hi[c]) { ok = false; break; }
        }
        if (ok && present >= row.minPresent) { lab = (uint8_t)row.id; break; }
    }
    out[p] = lab;
}

namespace {
struct ClsCache {
    uint64_t key = 0, sum[kClassifyChannels] = {0, 0, 0, 0};
    float* d[kClassifyChannels] = {nullptr, nullptr, nullptr, nullptr};
    size_t n = 0;
} g_cache;

uint64_t checksum(const float* p, size_t n) {
    if (!p) return 0;
    uint64_t s = 1469598103934665603ULL;
    size_t step = n / 4099 + 1;
    for (size_t i = 0; i < n; i += step) {
        uint32_t b;
        std::memcpy(&b, p + i, 4);
        s = (s ^ b) * 1099511628211ULL;
    }
    return s;
}
void free_cache() {
    for (int c = 0; c < kClassifyChannels; c++)
        if (g_cache.d[c]) { cudaFree(g_cache.d[c]); g_cache.d[c] = nullptr; }
    g_cache.key = 0;
    g_cache.n = 0;
}
}  // namespace

void release_classify_cache() { free_cache(); }

bool classify(const float* const norm[kClassifyChannels], const uint16_t* hint, size_t n, const ClassRowGpu* rows,
              int nrows, uint8_t* labels, uint64_t cacheKey, double* kernelMs) {
    if (nrows > 64 || nrows < 0) return false;
    uint64_t sums[kClassifyChannels];
    bool hit = cacheKey && g_cache.key == cacheKey && g_cache.n == n;
    for (int c = 0; c < kClassifyChannels; c++) {
        sums[c] = checksum(norm[c], n);
        hit = hit && sums[c] == g_cache.sum[c] && (norm[c] != nullptr) == (g_cache.d[c] != nullptr);
    }
    if (!hit) {
        free_cache();
        for (int c = 0; c < kClassifyChannels; c++) {
            if (!norm[c]) continue;
            if (cudaMalloc((void**)&g_cache.d[c], n * 4) != cudaSuccess) { cudaGetLastError(); free_cache(); return false; }
            if (cudaMemcpy(g_cache.d[c], norm[c], n * 4, cudaMemcpyHostToDevice) != cudaSuccess) {
                cudaGetLastError();
                free_cache();
                return false;
            }
        }
        g_cache.key = cacheKey;
        g_cache.n = n;
        for (int c = 0; c < kClassifyChannels; c++) g_cache.sum[c] = sums[c];
    }
    DevBuf<uint16_t> dh;
    DevBuf<uint8_t> dl;
    if (!dl.alloc(n) || (hint && !dh.alloc(n))) { cudaGetLastError(); return false; }
    if (hint) CK(cudaMemcpy(dh.p, hint, n * 2, cudaMemcpyHostToDevice));
    CK(cudaMemcpyToSymbol(c_rows, rows, sizeof(ClassRowGpu) * (size_t)nrows));
    cudaEvent_t e0, e1;
    cudaEventCreate(&e0);
    cudaEventCreate(&e1);
    cudaEventRecord(e0);
    int B = 256;
    ChanPtrs cp;
    for (int c = 0; c < kClassifyChannels; c++) cp.p[c] = g_cache.d[c];
    k_classify<<<(unsigned)((n + B - 1) / B), B>>>(cp, hint ? dh.p : nullptr, n, nrows, dl.p);
    cudaEventRecord(e1);
    cudaError_t e = cudaEventSynchronize(e1);
    float ms = 0;
    cudaEventElapsedTime(&ms, e0, e1);
    cudaEventDestroy(e0);
    cudaEventDestroy(e1);
    if (e != cudaSuccess || cudaGetLastError() != cudaSuccess) { cudaGetLastError(); return false; }
    if (kernelMs) *kernelMs = ms;
    CK(cudaMemcpy(labels, dl.p, n, cudaMemcpyDeviceToHost));
    return true;
}

// ------------------------------------------------------------------ label opening
__global__ void k_core(const uint8_t* __restrict__ in, uint8_t* __restrict__ core, int nx, int ny, int nz) {
    int i = blockIdx.x * blockDim.x + threadIdx.x, j = blockIdx.y * blockDim.y + threadIdx.y, k = blockIdx.z;
    if (i >= nx || j >= ny || k >= nz) return;
    size_t sy = nx, sz = (size_t)nx * ny, p = k * sz + j * sy + i;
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
__global__ void k_grow(const uint8_t* __restrict__ in, const uint8_t* __restrict__ core, uint8_t* __restrict__ out,
                       int nx, int ny, int nz) {
    int i = blockIdx.x * blockDim.x + threadIdx.x, j = blockIdx.y * blockDim.y + threadIdx.y, k = blockIdx.z;
    if (i >= nx || j >= ny || k >= nz) return;
    size_t sy = nx, sz = (size_t)nx * ny, p = k * sz + j * sy + i;
    if (core[p] != 255) { out[p] = core[p]; return; }
    uint8_t cl[6];
    int nc = 0;
    if (i > 0 && core[p - 1] != 255) cl[nc++] = core[p - 1];
    if (i + 1 < nx && core[p + 1] != 255) cl[nc++] = core[p + 1];
    if (j > 0 && core[p - sy] != 255) cl[nc++] = core[p - sy];
    if (j + 1 < ny && core[p + sy] != 255) cl[nc++] = core[p + sy];
    if (k > 0 && core[p - sz] != 255) cl[nc++] = core[p - sz];
    if (k + 1 < nz && core[p + sz] != 255) cl[nc++] = core[p + sz];
    if (!nc) { out[p] = in[p]; return; }
    int bestc = 0;
    uint8_t bestl = 0;
    for (int a = 0; a < nc; a++) {
        int c = 0;
        for (int b = 0; b < nc; b++) c += cl[b] == cl[a];
        if (c > bestc || (c == bestc && cl[a] < bestl)) { bestc = c; bestl = cl[a]; }
    }
    out[p] = bestl;
}

bool label_open(const uint8_t* in, int nx, int ny, int nz, uint8_t* out) {
    size_t n = (size_t)nx * ny * nz;
    DevBuf<uint8_t> di, dc, dout;
    if (!di.alloc(n) || !dc.alloc(n) || !dout.alloc(n)) { cudaGetLastError(); return false; }
    CK(cudaMemcpy(di.p, in, n, cudaMemcpyHostToDevice));
    dim3 b(32, 8, 1), g((nx + 31) / 32, (ny + 7) / 8, nz);
    k_core<<<g, b>>>(di.p, dc.p, nx, ny, nz);
    k_grow<<<g, b>>>(di.p, dc.p, dout.p, nx, ny, nz);
    CK(cudaGetLastError());
    CK(cudaMemcpy(out, dout.p, n, cudaMemcpyDeviceToHost));
    return true;
}

// ------------------------------------------------------------------ marching cubes
// Cell corner offsets and edge definitions (shared convention with the CPU code).
__constant__ int8_t c_tri[256 * 16];
__constant__ int c_cornerOff[8][3] = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}};
__constant__ int c_edgeCorner[12][2] = {{0, 1}, {1, 2}, {3, 2}, {0, 3}, {4, 5}, {5, 6}, {7, 6}, {4, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
// base grid vertex offset and axis of every cube edge
__constant__ int c_edgeBase[12][4] = {{0, 0, 0, 0}, {1, 0, 0, 1}, {0, 1, 0, 0}, {0, 0, 0, 1}, {0, 0, 1, 0}, {1, 0, 1, 1},
                                      {0, 1, 1, 0}, {0, 0, 1, 1}, {0, 0, 0, 2}, {1, 0, 0, 2}, {1, 1, 0, 2}, {0, 1, 0, 2}};

__global__ void k_mc_flags(const float* __restrict__ f, int nx, int ny, int nz, float iso, uint8_t* flags,
                           uint32_t* cnt) {
    int i = blockIdx.x * blockDim.x + threadIdx.x, j = blockIdx.y * blockDim.y + threadIdx.y, k = blockIdx.z;
    if (i >= nx || j >= ny || k >= nz) return;
    size_t p = ((size_t)k * ny + j) * nx + i;
    bool in0 = f[p] >= iso;
    uint8_t fl = 0;
    if (i + 1 < nx && (f[p + 1] >= iso) != in0) fl |= 1;
    if (j + 1 < ny && (f[p + nx] >= iso) != in0) fl |= 2;
    if (k + 1 < nz && (f[p + (size_t)nx * ny] >= iso) != in0) fl |= 4;
    flags[p] = fl;
    cnt[p] = (fl & 1) + ((fl >> 1) & 1) + ((fl >> 2) & 1);
}

__global__ void k_mc_verts(const float* __restrict__ f, int nx, int ny, int nz, float iso, const uint8_t* flags,
                           const uint32_t* base, float* vert) {
    int i = blockIdx.x * blockDim.x + threadIdx.x, j = blockIdx.y * blockDim.y + threadIdx.y, k = blockIdx.z;
    if (i >= nx || j >= ny || k >= nz) return;
    size_t p = ((size_t)k * ny + j) * nx + i;
    uint8_t fl = flags[p];
    if (!fl) return;
    uint32_t id = base[p];
    float f0 = f[p];
    for (int a = 0; a < 3; a++) {
        if (!(fl & (1 << a))) continue;
        size_t q = p + (a == 0 ? 1 : (a == 1 ? (size_t)nx : (size_t)nx * ny));
        float t = (iso - f0) / (f[q] - f0);
        float* v = vert + (size_t)id * 3;
        v[0] = i + (a == 0 ? t : 0.f);
        v[1] = j + (a == 1 ? t : 0.f);
        v[2] = k + (a == 2 ? t : 0.f);
        id++;
    }
}

__device__ __forceinline__ int cell_case(const float* __restrict__ f, int nx, int ny, size_t p, float iso) {
    size_t sy = nx, sz = (size_t)nx * ny;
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
}

__global__ void k_mc_count(const float* __restrict__ f, int nx, int ny, int nz, float iso, uint32_t* tcnt) {
    int i = blockIdx.x * blockDim.x + threadIdx.x, j = blockIdx.y * blockDim.y + threadIdx.y, k = blockIdx.z;
    if (i >= nx - 1 || j >= ny - 1 || k >= nz - 1) return;
    size_t p = ((size_t)k * ny + j) * nx + i;
    int cs = cell_case(f, nx, ny, p, iso);
    int n = 0;
    while (n < 15 && c_tri[cs * 16 + n] >= 0) n++;
    size_t cell = ((size_t)k * (ny - 1) + j) * (nx - 1) + i;
    tcnt[cell] = n / 3;
}

__global__ void k_mc_tris(const float* __restrict__ f, int nx, int ny, int nz, float iso, const uint8_t* flags,
                          const uint32_t* base, const uint32_t* tbase, const uint32_t* tcnt, uint32_t* idx) {
    int i = blockIdx.x * blockDim.x + threadIdx.x, j = blockIdx.y * blockDim.y + threadIdx.y, k = blockIdx.z;
    if (i >= nx - 1 || j >= ny - 1 || k >= nz - 1) return;
    size_t cell = ((size_t)k * (ny - 1) + j) * (nx - 1) + i;
    uint32_t nt = tcnt[cell];
    if (!nt) return;
    size_t p = ((size_t)k * ny + j) * nx + i;
    int cs = cell_case(f, nx, ny, p, iso);
    uint32_t* o = idx + (size_t)tbase[cell] * 3;
    for (uint32_t t = 0; t < nt * 3; t++) {
        int e = c_tri[cs * 16 + t];
        int ii = i + c_edgeBase[e][0], jj = j + c_edgeBase[e][1], kk = k + c_edgeBase[e][2], a = c_edgeBase[e][3];
        size_t g = ((size_t)kk * ny + jj) * nx + ii;
        uint8_t fl = flags[g];
        o[t] = base[g] + __popc((unsigned)(fl & ((1 << a) - 1)));
    }
}

bool marching_cubes(const float* field, int nx, int ny, int nz, float iso, const uint8_t* triTable, McOutput& out) {
    size_t nv = (size_t)nx * ny * nz, nc = (size_t)(nx - 1) * (ny - 1) * (nz - 1);
    if (nx < 2 || ny < 2 || nz < 2) { out.vert.clear(); out.idx.clear(); return true; }
    DevBuf<float> df;
    DevBuf<uint8_t> dflags;
    DevBuf<uint32_t> dbase, dtc, dtb;
    if (!df.alloc(nv) || !dflags.alloc(nv) || !dbase.alloc(nv) || !dtc.alloc(nc) || !dtb.alloc(nc)) {
        cudaGetLastError();
        return false;
    }
    CK(cudaMemcpy(df.p, field, nv * 4, cudaMemcpyHostToDevice));
    CK(cudaMemcpyToSymbol(c_tri, triTable, 256 * 16));
    dim3 b(32, 8, 1), g((nx + 31) / 32, (ny + 7) / 8, nz);
    k_mc_flags<<<g, b>>>(df.p, nx, ny, nz, iso, dflags.p, dbase.p);
    CK(cudaGetLastError());
    uint32_t lastCnt = 0, lastBase = 0;
    CK(cudaMemcpy(&lastCnt, dbase.p + nv - 1, 4, cudaMemcpyDeviceToHost));
    thrust::exclusive_scan(thrust::device, thrust::device_ptr<uint32_t>(dbase.p), thrust::device_ptr<uint32_t>(dbase.p) + nv,
                           thrust::device_ptr<uint32_t>(dbase.p));
    CK(cudaMemcpy(&lastBase, dbase.p + nv - 1, 4, cudaMemcpyDeviceToHost));
    size_t V = (size_t)lastBase + lastCnt;
    out.vert.assign(V * 3, 0.f);
    out.idx.clear();
    if (V == 0) return true;
    DevBuf<float> dv;
    if (!dv.alloc(V * 3)) { cudaGetLastError(); return false; }
    k_mc_verts<<<g, b>>>(df.p, nx, ny, nz, iso, dflags.p, dbase.p, dv.p);
    dim3 gc((nx - 1 + 31) / 32, (ny - 1 + 7) / 8, nz - 1);
    k_mc_count<<<gc, b>>>(df.p, nx, ny, nz, iso, dtc.p);
    CK(cudaGetLastError());
    uint32_t lastT = 0, lastTB = 0;
    CK(cudaMemcpy(&lastT, dtc.p + nc - 1, 4, cudaMemcpyDeviceToHost));
    thrust::exclusive_scan(thrust::device, thrust::device_ptr<uint32_t>(dtc.p), thrust::device_ptr<uint32_t>(dtc.p) + nc,
                           thrust::device_ptr<uint32_t>(dtb.p));
    CK(cudaMemcpy(&lastTB, dtb.p + nc - 1, 4, cudaMemcpyDeviceToHost));
    // dtc was scanned? no: scan wrote into dtb, dtc still holds counts
    size_t T = (size_t)lastTB + lastT;
    out.idx.assign(T * 3, 0);
    if (T) {
        DevBuf<uint32_t> di;
        if (!di.alloc(T * 3)) { cudaGetLastError(); return false; }
        k_mc_tris<<<gc, b>>>(df.p, nx, ny, nz, iso, dflags.p, dbase.p, dtb.p, dtc.p, di.p);
        CK(cudaGetLastError());
        CK(cudaMemcpy(out.idx.data(), di.p, T * 3 * 4, cudaMemcpyDeviceToHost));
    }
    CK(cudaMemcpy(out.vert.data(), dv.p, V * 3 * 4, cudaMemcpyDeviceToHost));
    return true;
}

}  // namespace gpu
}  // namespace dicom
