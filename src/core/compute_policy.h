// compute_policy.h - decides per kernel whether the GPU (CUDA) path is used.
//
// Rules: GPU is used when (a) the library was built with CUDA and a device exists,
// (b) the caller allows it, (c) the problem is at least `minVoxels` for that kernel (small
// problems are faster on the CPU because of launch/transfer overhead), (d) enough VRAM
// is free for the kernel's working set, and (e) the measured policy (written by
// `dicomproc bench`) does not say the CPU is faster. A global override (force_gpu/
// force_cpu) is used by tests and benchmarks.
#pragma once
#include <cstddef>
#include <string>

namespace dicom {

enum class Kernel : int { Resample = 0, Denoise = 1, Bias = 2, Classify = 3, MarchingCubes = 4, CtBone = 5, kCount = 6 };
const char* kernel_name(Kernel k);

enum class GpuMode { Auto, ForceGpu, ForceCpu };

struct KernelPolicy {
    bool gpuFaster = true;           // measured at the benchmark size
    size_t minVoxels = 1u << 20;     // below this the CPU path is used
};

class ComputePolicy {
public:
    static ComputePolicy& instance();

    // True if built with CUDA and a CUDA device was found (cached).
    bool gpuAvailable();
    std::string deviceName();
    size_t freeVramBytes();
    size_t totalVramBytes();

    void setMode(GpuMode m) { mode_ = m; }
    GpuMode mode() const { return mode_; }

    KernelPolicy& kernel(Kernel k) { return pol_[(int)k]; }
    const KernelPolicy& kernel(Kernel k) const { return pol_[(int)k]; }

    // Main decision. bytesNeeded: device working set estimate (0 = ignore).
    bool useGpu(Kernel k, size_t voxels, size_t bytesNeeded = 0);

    // Policy file (JSON). Default location: $DV_POLICY_FILE or ~/.config/dicomviewer/compute_policy.json
    static std::string defaultPolicyPath();
    bool loadFile(const std::string& path = std::string());
    bool saveFile(const std::string& path = std::string(), std::string* err = nullptr) const;

private:
    ComputePolicy();
    GpuMode mode_ = GpuMode::Auto;
    KernelPolicy pol_[(int)Kernel::kCount];
    int avail_ = -1;
    bool loaded_ = false;
};

inline bool use_gpu_for(Kernel k, size_t voxels, size_t bytesNeeded = 0) {
    return ComputePolicy::instance().useGpu(k, voxels, bytesNeeded);
}

}  // namespace dicom
