// proc_util.h - internal helpers shared by the processing pipeline sources.
#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "platform.h"
#include "cpu_affinity.h"
#include "volume.h"

namespace dicom {
namespace pu {

inline bool fin(float v) { return v == v && v - v == 0.0f; }

struct Timer {
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    double sec() const {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    }
    void reset() { t0 = std::chrono::steady_clock::now(); }
};

// printf-style append to a log string.
void logf(std::string* log, const char* fmt, ...) DV_PRINTF_FORMAT(2, 3);

// q in [0,1]; v is reordered. Empty -> 0.
float quantile(std::vector<float>& v, double q);
// median / MAD-trimmed median (rounds of trimming at k*1.4826*MAD around the median).
float median_of(std::vector<float> v);
float trimmed_median(std::vector<float> v, double k, int rounds);

// Strided sample of finite voxels of vol (at most ~maxN values). If body != null only
// voxels whose body value equals bodyVal are used.
std::vector<float> sample_finite(const VolumeF& vol, size_t maxN, const LabelVolume* body = nullptr,
                                 int bodyVal = -1);

// Otsu threshold of a histogram over [lo,hi] (returns the threshold value).
double otsu_threshold(const std::vector<double>& hist, double lo, double hi);

// Block-mean downsample (finite voxels only). cover = fraction of finite voxels in block.
struct LowRes {
    int nx = 0, ny = 0, nz = 0;
    int f[3] = {1, 1, 1};
    std::vector<float> v;      // mean of finite voxels, NaN if none
    std::vector<float> cover;  // 0..1
    Mat4 ijk2lps;              // lowres voxel centre -> LPS
    size_t index(int i, int j, int k) const { return ((size_t)k * ny + j) * nx + i; }
};
LowRes downsample_mean(const VolumeF& vol, int fx, int fy, int fz, ThreadPool* pool);
// Factor giving about targetMm voxels on each axis.
void factors_for(const VolumeF& vol, double targetMm, int f[3]);

// Separable Gaussian blur of a float array (sigma in voxels per axis, <=0 skips axis).
void gaussian_blur(std::vector<float>& a, int nx, int ny, int nz, double sx, double sy, double sz,
                   ThreadPool* pool);
// Normalized convolution: out = G*(val*w) / G*w, 0 where G*w < minDen.
void normalized_gaussian(const std::vector<float>& val, const std::vector<float>& w, int nx, int ny,
                         int nz, double sx, double sy, double sz, double minDen, std::vector<float>& out,
                         ThreadPool* pool);

// Largest 6-connected component of a binary byte volume (in place: other voxels cleared).
// Returns its size in voxels.
size_t keep_largest_component(std::vector<uint8_t>& m, int nx, int ny, int nz);
// Fill holes (voxels not connected to the volume border through zero voxels) -> 1.
void fill_holes(std::vector<uint8_t>& m, int nx, int ny, int nz);

}  // namespace pu
}  // namespace dicom
