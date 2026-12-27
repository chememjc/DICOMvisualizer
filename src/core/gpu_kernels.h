// gpu_kernels.h - thin C++ interface to the CUDA kernels (gpu_kernels.cu).
// Every function returns false when CUDA is not compiled in, no device is present or an
// error occurred; callers then run the CPU implementation. No CUDA types appear here.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dicom {
namespace gpu {

#ifdef DV_HAVE_CUDA
bool device_info(std::string& name, size_t& freeBytes, size_t& totalBytes);  // false if no device
void sync_and_reset_errors();
#else
inline bool device_info(std::string&, size_t&, size_t&) { return false; }
inline void sync_and_reset_errors() {}
#endif

// Resample: dst(i,j,k) for the dst grid, with source index = A * [i j k 1]^T (A row-major
// 3x4, doubles). Trilinear, NaN where the source index lies outside [-0.5, n-0.5].
struct ResampleParams {
    int snx, sny, snz, dnx, dny, dnz;
    double A[12];
};
bool resample(const float* src, const ResampleParams& p, float* dst);

// Non-local means (3D patch) in place on vol. NaN voxels are ignored/kept.
// searchR/patchR in voxels, sigma = noise sd, strength scales the filter parameter h.
struct NlmParams {
    int nx, ny, nz;
    int searchR = 2, patchR = 1;
    float sigma = 1.0f;
    float strength = 1.0f;
};
bool nlm_denoise(float* vol, const NlmParams& p);

// Box classifier rows (built by classify.cpp: build_rows). Ranges per channel slot; open
// ends are +-3e38. kClassifyChannels must equal dicom::kNumChannels (tissue.h).
constexpr int kClassifyChannels = 4;
struct ClassRowGpu {
    int id;
    uint8_t hasRange[kClassifyChannels];
    float lo[kClassifyChannels], hi[kClassifyChannels];
    uint16_t reqBits, forbBits;
    uint8_t minPresent;   // constrained channels that must have data for the row to match
    uint8_t pad2[3];
};
// norm: kClassifyChannels channel pointers (null for a missing channel), hint: per-voxel
// bit mask (may be null). rows must be sorted by descending priority (at most 64 rows,
// otherwise false is returned and the caller uses the CPU path). Output labels.
// cacheKey != 0 keeps the uploaded channel data on the device for later calls.
bool classify(const float* const norm[kClassifyChannels], const uint16_t* hint, size_t n, const ClassRowGpu* rows,
              int nrows, uint8_t* labels, uint64_t cacheKey, double* kernelMs);
void release_classify_cache();

// Morphological opening of a label volume with a 6-neighbour cross element (all labels at
// once; see segment_classify.cpp for the exact semantics). Returns false when unavailable.
bool label_open(const uint8_t* in, int nx, int ny, int nz, uint8_t* out);

// Marching cubes (indexed-edge two-pass). field is nx*ny*nz floats (x fastest). Output
// triangles use vertex ids ordered by (k,j,i,axis) of the crossing edge.
struct McOutput {
    std::vector<float> vert;      // xyz in grid index units
    std::vector<uint32_t> idx;
};
bool marching_cubes(const float* field, int nx, int ny, int nz, float iso, const uint8_t* triTable /*256*16*/,
                    McOutput& out);

}  // namespace gpu
}  // namespace dicom
