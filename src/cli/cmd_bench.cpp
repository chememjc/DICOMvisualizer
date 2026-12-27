// cmd_bench.cpp - dicomproc bench: GPU vs CPU timings and the resulting compute policy.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>

#include "ct_bone.h"
#include "proc_common.h"
#include "segment.h"

using namespace dicom;

static double time_min(int reps, const std::function<void()>& fn) {
    double best = 1e30;
    for (int i = 0; i < reps; i++) {
        auto t0 = std::chrono::steady_clock::now();
        fn();
        best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    }
    return best;
}

static VolumeF phantom(int nx, int ny, int nz, float noise, uint32_t seed) {
    VolumeF v(nx, ny, nz, 0.f);
    v.ijk2lps = Mat4::identity();
    v.ijk2lps.m[0][0] = v.ijk2lps.m[1][1] = 0.5;
    v.ijk2lps.m[2][2] = 0.5;
    uint32_t s = seed;
    auto rnd = [&]() { s = s * 1664525u + 1013904223u; return ((s >> 8) & 0xFFFF) / 65535.0f - 0.5f; };
    for (int k = 0; k < nz; k++)
        for (int j = 0; j < ny; j++)
            for (int i = 0; i < nx; i++) {
                float dx = (i - nx / 2.f) / (nx * 0.35f), dy = (j - ny / 2.f) / (ny * 0.35f), dz = (k - nz / 2.f) / (nz * 0.35f);
                float r = dx * dx + dy * dy + dz * dz;
                float base = r < 1 ? 100.f + 40.f * std::sin(6 * dx) : 5.f;
                v.data[v.index(i, j, k)] = base + noise * (rnd() + rnd());
            }
    return v;
}

static int run_bench(const std::vector<std::string>& args, const GlobalOpts&) {
    Args a(args, {"--size", "--policy"});
    int sz = std::atoi(a.get("--size", "1").c_str());  // 1 = 512x512x210, 2 = 256x256x105 ...
    int nx = 512 / sz, ny = 512 / sz, nz = 210 / sz;
    ComputePolicy& P = ComputePolicy::instance();
    std::printf("device: %s, VRAM free %.0f MiB of %.0f MiB, grid %dx%dx%d (%.1f Mvox)\n", P.deviceName().c_str(),
                P.freeVramBytes() / 1048576.0, P.totalVramBytes() / 1048576.0, nx, ny, nz, (double)nx * ny * nz / 1e6);
    bool have = P.gpuAvailable();
    struct Row { const char* name; double cpu, gpu; Kernel k; };
    std::vector<Row> rows;
    auto cpuMode = [&] { P.setMode(GpuMode::ForceCpu); };
    auto gpuMode = [&] { P.setMode(GpuMode::ForceGpu); };

    VolumeF thick = phantom(nx, ny, 19, 4.f, 7);
    thick.ijk2lps.m[2][2] = 4.5;
    thick.ijk2lps.m[2][3] = 20;
    Mat4 gridM = Mat4::identity();
    gridM.m[0][0] = gridM.m[1][1] = gridM.m[2][2] = 0.5;
    {   // resample
        VolumeF o;
        Row r{"resample", 0, -1, Kernel::Resample};
        cpuMode();
        r.cpu = time_min(2, [&] { resample_volume(thick, gridM, nx, ny, nz, o, true); });
        if (have) { gpuMode(); r.gpu = time_min(3, [&] { resample_volume(thick, gridM, nx, ny, nz, o, true); }); }
        rows.push_back(r);
    }
    VolumeF base = phantom(nx, ny, nz, 6.f, 3);
    {   // denoise
        Row r{"denoise", 0, -1, Kernel::Denoise};
        float sg = estimate_noise_sigma(base);
        cpuMode();
        r.cpu = time_min(2, [&] { VolumeF c = base; denoise_volume(c, sg, 1.f, true); });
        if (have) { gpuMode(); r.gpu = time_min(2, [&] { VolumeF c = base; denoise_volume(c, sg, 1.f, true); }); }
        rows.push_back(r);
    }
    {   // bias (CPU only)
        Row r{"bias", 0, -1, Kernel::Bias};
        cpuMode();
        r.cpu = time_min(1, [&] { VolumeF c = base; bias_correct_volume(c, nullptr); });
        rows.push_back(r);
    }
    {   // classify
        MultiChannel mc;
        TissueConfig cfg;
        load_default_tissue_config(cfg, nullptr);
        apply_channel_names(cfg, mc);
        for (int c = 0; c < cfg.numChannels(); c++) {
            mc.has[c] = true;
            mc.norm[c] = phantom(nx, ny, nz, 40.f, 11 + c);
            for (auto& x : mc.norm[c].data) x = std::fabs(x) * 0.04f;
        }
        LabelVolume lab;
        SegmentOptions so;
        so.applySpatialHints = false;
        so.morphOpenRadius = 0;
        so.minComponentVoxels = 0;
        Row r{"classify(box)", 0, -1, Kernel::Classify};
        cpuMode();
        so.useGpu = false;
        r.cpu = time_min(2, [&] { classify(mc, cfg, lab, so, nullptr, nullptr); });
        if (have) {
            gpuMode();
            so.useGpu = true;
            classify(mc, cfg, lab, so, nullptr, nullptr);  // upload/cache
            double kms = 0;
            r.gpu = time_min(3, [&] { SegmentTiming t; so.timing = &t; classify(mc, cfg, lab, so, nullptr, nullptr); kms = t.gpuKernelMs; });
            std::printf("classify: GPU box stage (cached device data) %.1f ms, pure kernel %.2f ms\n", r.gpu * 1000, kms);
            classify_release_gpu_cache();
        }
        rows.push_back(r);
    }
    {   // marching cubes on a sphere field
        int n = 256 / sz;
        std::vector<float> f((size_t)n * n * n);
        for (int k = 0; k < n; k++)
            for (int j = 0; j < n; j++)
                for (int i = 0; i < n; i++) {
                    float d = std::sqrt((i - n / 2.f) * (i - n / 2.f) + (j - n / 2.f) * (j - n / 2.f) + (k - n / 2.f) * (k - n / 2.f));
                    f[((size_t)k * n + j) * n + i] = 0.5f + 0.1f * (n * 0.35f - d);
                }
        std::vector<float> v;
        std::vector<uint32_t> idx;
        Row r{"marching_cubes", 0, -1, Kernel::MarchingCubes};
        cpuMode();
        r.cpu = time_min(2, [&] { marching_cubes_field(f, n, n, n, 0.5f, true, v, idx); });
        size_t tc = idx.size() / 3;
        if (have) {
            gpuMode();
            r.gpu = time_min(3, [&] { marching_cubes_field(f, n, n, n, 0.5f, true, v, idx); });
            std::printf("marching cubes: %zu triangles CPU, %zu GPU\n", tc, idx.size() / 3);
        }
        rows.push_back(r);
    }
    {   // CT half-maximum bone field on a HU phantom (soft tissue, bone shell, noise)
        VolumeF hu = phantom(nx, ny, nz, 30.f, 21);
        for (auto& x : hu.data) x = x * 12.f - 600.f;   // about -540 HU outside, 600..1700 HU inside
        CtBoneParams cp;
        cp.noiseAdaptiveFloor = true;
        VolumeF f;
        Row r{"ct_bone", 0, -1, Kernel::CtBone};
        cpuMode();
        cp.compute = CtCompute::Cpu;
        r.cpu = time_min(1, [&] { ct_bone_field(hu, f, cp); });
        if (have) {
            gpuMode();
            cp.compute = CtCompute::Gpu;
            CtBoneReport rep;
            r.gpu = time_min(2, [&] { ct_bone_field(hu, f, cp, &rep); });
            if (!rep.usedGpu) r.gpu = -1;   // not enough VRAM: no measurement
        }
        rows.push_back(r);
    }
    P.setMode(GpuMode::Auto);
    std::printf("\n%-16s %10s %10s %8s  %s\n", "kernel", "CPU (s)", "GPU (s)", "speedup", "policy");
    for (auto& r : rows) {
        bool gpuWins = r.gpu >= 0 && r.gpu < r.cpu;
        if (r.gpu >= 0) P.kernel(r.k).gpuFaster = gpuWins;
        if (r.gpu >= 0) std::printf("%-16s %10.3f %10.3f %7.1fx  %s\n", r.name, r.cpu, r.gpu, r.cpu / r.gpu, gpuWins ? "GPU" : "CPU");
        else std::printf("%-16s %10.3f %10s %8s  CPU\n", r.name, r.cpu, "n/a", "-");
    }
    if (!a.flag("--no-write")) {
        std::string path = a.get("--policy", ComputePolicy::defaultPolicyPath());
        std::string err;
        if (P.saveFile(path, &err)) std::printf("policy written to %s\n", path.c_str());
        else std::fprintf(stderr, "warning: %s\n", err.c_str());
    }
    return 0;
}

static CommandRegistrar reg_bench({"bench", "time GPU vs CPU kernels and write the compute policy",
    "usage: dicomproc bench [--size N] [--policy file] [--no-write]\n\n"
    "Times resample, denoise (GPU NLM vs CPU diffusion), bias, box classify, marching cubes and the CT\n"
    "half-maximum bone field (ct_bone) on a\n"
    "512x512x210 phantom (--size N divides each dimension), prints a table and stores per-kernel\n"
    "GPU/CPU choices in ~/.config/dicomviewer/compute_policy.json (or $DV_POLICY_FILE).\n", run_bench});
