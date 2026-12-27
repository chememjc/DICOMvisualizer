// ct_bone_gpu.h - CUDA entry point of the CT local half-maximum bone field (ct_bone_gpu.cu).
// Returns false when CUDA is not compiled in (ct_bone_gpu_stubs.cpp), no device is present,
// memory is short or a kernel failed; the caller then runs the CPU path (ct_bone.cpp),
// which is the reference implementation. No CUDA types appear here.
#pragma once
#include <cstddef>
#include <vector>

namespace dicom {
namespace gpu {

struct CtHalfmaxSlab {
    int nx = 0, ny = 0, nzBuf = 0;   // slab buffer (output slices plus halo)
    int outZ0 = 0, outZ1 = 0;        // output slices [outZ0, outZ1) within the buffer
    float tFloor = 200, tCeil = 900, bgLo = -1000, bgHi = 100;
    int rPeak[3] = {0, 0, 0}, rBg[3] = {0, 0, 0};
    // Gaussian taps per axis (x, y, z), odd length, as vm::gauss_kernel.
    std::vector<double> wPeak[3], wBg[3], wT[3];
    bool fieldOut = true;            // true: out = I - T; false: out = T
};

// in: nx*ny*nzBuf floats (host). out: nx*ny*(outZ1-outZ0) floats (host).
bool ct_halfmax_slab(const float* in, const CtHalfmaxSlab& p, float* out);

// Device memory needed for a slab buffer of n voxels.
inline size_t ct_halfmax_bytes(size_t n) { return n * sizeof(float) * 4; }

}  // namespace gpu
}  // namespace dicom
