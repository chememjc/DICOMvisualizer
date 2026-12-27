// compute_policy.cpp - GPU/CPU selection policy.
#include "compute_policy.h"

#include <cstdlib>
#include <fstream>
#include <sstream>

#include "gpu_kernels.h"
#include "json.h"
#include "platform.h"

namespace dicom {

const char* kernel_name(Kernel k) {
    static const char* n[] = {"resample", "denoise", "bias", "classify", "marching_cubes", "ct_bone"};
    return n[(int)k];
}

ComputePolicy::ComputePolicy() {
    // Defaults before any benchmark: GPU helps for the big kernels; bias estimation runs
    // on a downsampled grid and stays on the CPU.
    pol_[(int)Kernel::Resample].minVoxels = 4u << 20;
    pol_[(int)Kernel::Denoise].minVoxels = 1u << 20;
    pol_[(int)Kernel::Bias].gpuFaster = false;
    pol_[(int)Kernel::Classify].minVoxels = 4u << 20;
    pol_[(int)Kernel::MarchingCubes].minVoxels = 2u << 20;
    // CT half-maximum bone field: separable filters, about 3x faster on the GPU from 1 Mvoxel
    // (512 x 512 x 214: CPU 1.1 s, GPU 0.33 s; docs/ct_method.md)
    pol_[(int)Kernel::CtBone].minVoxels = 1u << 20;
}

ComputePolicy& ComputePolicy::instance() {
    static ComputePolicy p;
    if (!p.loaded_) {
        p.loaded_ = true;
        p.loadFile();
    }
    return p;
}

bool ComputePolicy::gpuAvailable() {
    if (avail_ < 0) {
        std::string n;
        size_t f, t;
        avail_ = gpu::device_info(n, f, t) ? 1 : 0;
    }
    return avail_ == 1;
}
std::string ComputePolicy::deviceName() {
    std::string n;
    size_t f, t;
    if (!gpu::device_info(n, f, t)) return "none";
    return n;
}
size_t ComputePolicy::freeVramBytes() {
    std::string n;
    size_t f = 0, t = 0;
    gpu::device_info(n, f, t);
    return f;
}
size_t ComputePolicy::totalVramBytes() {
    std::string n;
    size_t f = 0, t = 0;
    gpu::device_info(n, f, t);
    return t;
}

bool ComputePolicy::useGpu(Kernel k, size_t voxels, size_t bytesNeeded) {
    if (mode_ == GpuMode::ForceCpu) return false;
    if (!gpuAvailable()) return false;
    if (bytesNeeded && freeVramBytes() < bytesNeeded + (256u << 20)) return false;
    if (mode_ == GpuMode::ForceGpu) return true;
    const KernelPolicy& p = pol_[(int)k];
    return p.gpuFaster && voxels >= p.minVoxels;
}

std::string ComputePolicy::defaultPolicyPath() {
    if (const char* e = std::getenv("DV_POLICY_FILE"))
        if (*e) return e;
#ifdef _WIN32
    return plat::config_dir() + "/dicomviewer/compute_policy.json";
#else
    return plat::home_dir() + "/.config/dicomviewer/compute_policy.json";
#endif
}

bool ComputePolicy::loadFile(const std::string& path) {
    std::string p = path.empty() ? defaultPolicyPath() : path;
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    Json j;
    if (!Json::parse(ss.str(), j)) return false;
    const Json& ks = j.get("kernels");
    for (int i = 0; i < (int)Kernel::kCount; i++) {
        const Json& k = ks.get(kernel_name((Kernel)i));
        if (!k.isObject()) continue;
        pol_[i].gpuFaster = k.get("gpu_faster").asBool(pol_[i].gpuFaster);
        pol_[i].minVoxels = (size_t)k.get("min_voxels").asNumber((double)pol_[i].minVoxels);
    }
    return true;
}

bool ComputePolicy::saveFile(const std::string& path, std::string* err) const {
    std::string p = path.empty() ? defaultPolicyPath() : path;
    plat::make_parent_dirs(p);
    Json j = Json::object();
    Json ks = Json::object();
    for (int i = 0; i < (int)Kernel::kCount; i++) {
        Json k = Json::object();
        k.set("gpu_faster", pol_[i].gpuFaster);
        k.set("min_voxels", pol_[i].minVoxels);
        ks.set(kernel_name((Kernel)i), k);
    }
    j.set("kernels", ks);
    std::ofstream f(p, std::ios::binary);
    if (!f) {
        if (err) *err = "cannot write " + p;
        return false;
    }
    f << j.dump(2) << "\n";
    return true;
}

}  // namespace dicom
