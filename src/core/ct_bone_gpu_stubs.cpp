// ct_bone_gpu_stubs.cpp - CT bone field GPU entry point when the library is built without CUDA.
#include "ct_bone_gpu.h"

#ifndef DV_HAVE_CUDA
namespace dicom {
namespace gpu {
bool ct_halfmax_slab(const float*, const CtHalfmaxSlab&, float*) { return false; }
}  // namespace gpu
}  // namespace dicom
#endif
