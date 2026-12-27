// gpu_stubs.cpp - GPU entry points when the library is built without CUDA.
#include "gpu_kernels.h"

#ifndef DV_HAVE_CUDA
namespace dicom {
namespace gpu {
bool resample(const float*, const ResampleParams&, float*) { return false; }
bool nlm_denoise(float*, const NlmParams&) { return false; }
bool classify(const float* const[kClassifyChannels], const uint16_t*, size_t, const ClassRowGpu*, int, uint8_t*, uint64_t,
              double*) {
    return false;
}
void release_classify_cache() {}
bool label_open(const uint8_t*, int, int, int, uint8_t*) { return false; }
bool marching_cubes(const float*, int, int, int, float, const uint8_t*, McOutput&) { return false; }
}  // namespace gpu
}  // namespace dicom
#endif
