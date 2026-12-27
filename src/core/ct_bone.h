// ct_bone.h - CT bone surface field (local half-maximum) and label-free CT analysis.
//
// Physics (docs/ct_method.md): a CT image is the attenuation map blurred by the scanner
// PSF plus noise. At a step edge between plateaus P (bone) and B (soft tissue or air) a
// symmetric blur passes through (P + B) / 2 exactly at the true boundary, independent of
// the PSF width. A fixed threshold below that level moves the surface outward (about
// 0.2 mm per face at 226 HU for a 0.4 mm FWHM PSF); a plate thinner than the PSF never
// reaches its plateau, so a high fixed threshold erases it. The local half-maximum
// estimates P and B around every voxel:
//
//   P(x) = max over a cube of half-width r_peak of G(sigma_peak) * I
//   B(x) = clip(min over a cube of half-width r_bg of G(bg_sigma) * I, bg_lo, bg_hi)
//   T(x) = G(sigma_t) * clip((P + B) / 2, T_floor, T_ceil)
//   field(x) = I(x) - T(x)            (> 0 inside bone; surface = zero level)
//
// Every kernel size is given in mm and converted per axis with the voxel spacing
// (anisotropic voxels are respected). Port of ctscans ctpipe/iso.py (threshold_field,
// local_halfmax_field, noise_raised_floor); the results match it to float precision for
// NaN-free input. NaN voxels (outside the scan coverage) are ignored by every filter and
// stay NaN in the field.
//
// Implementation: separable 1-D passes (NaN-aware Gaussian with double accumulation,
// van Herk / Gil-Werman running max/min), computed in z slabs with an exact halo so that
// the result does not depend on the slab size, parallel over the ThreadPool. A CUDA path
// (ct_bone_gpu.cu) produces the same field within 1e-3 HU and is selected by the compute
// policy (ComputePolicy mode / GPU availability / problem size).
#pragma once
#include <cmath>
#include <string>
#include <vector>

#include "volume.h"

namespace dicom {

class ThreadPool;

enum class CtBoneMethod { LocalHalfMax, Global };
enum class CtCompute { Auto, Cpu, Gpu };

struct CtBoneParams {
    CtBoneMethod method = CtBoneMethod::LocalHalfMax;
    double globalLevelHu = 226.0;  // Global method: field = I - level

    double rPeakMm = 0.8;      // half-width of the peak (max) cube
    double rBgMm = 1.0;        // half-width of the background (min) cube
    double sigmaPeakMm = 0.15; // Gaussian pre-smoothing before the max filter
    double bgSigmaMm = 0.25;   // Gaussian pre-smoothing before the min filter
    double sigmaTMm = 0.4;     // Gaussian smoothing of the threshold field
    double bgLoHu = -1000.0, bgHiHu = 100.0;  // clip of the background estimate
    double tFloorHu = 200.0, tCeilHu = 900.0; // clip of the half-max threshold

    // Noise-adaptive floor (ctscans iso.noise_raised_floor): when the soft-tissue noise sd
    // exceeds noiseTargetHu, T_floor = max(T_floor, soft-tissue mean + floorKSd * sd).
    bool noiseAdaptiveFloor = false;
    double noiseTargetHu = 40.0;
    double floorKSd = 4.0;
    double noiseBoxMm = 40.0;  // central sub-box used for the noise estimate (0 = whole volume)

    CtCompute compute = CtCompute::Auto;
    size_t minGpuVoxels = (size_t)1 << 20;  // Auto: below this the CPU path is used
    size_t maxSlabVoxels = (size_t)1 << 25; // CPU slab buffer size (voxels incl. halo)
};

struct CtNoiseInfo {
    double noiseSdHu = NAN;    // sd of (I - G(1 mm) * I) in homogeneous soft tissue
    double softMeanHu = NAN;   // mean HU of those voxels
    size_t samples = 0;
    double tFloorHu = 200.0;   // resulting floor
    bool raised = false;
    double boxMm = 0;          // central box used (ct_bone_field retries with 3 x noiseBoxMm when the
                               // first box has fewer than kNoiseMinSamples soft-tissue samples)
};
constexpr size_t kNoiseMinSamples = 1000;

struct CtBoneReport {
    bool usedGpu = false;
    double seconds = 0;
    double tFloorHu = 200.0;   // floor actually used
    CtNoiseInfo noise;         // filled when noiseAdaptiveFloor is on
    int slabs = 0;
    int haloSlices = 0;
    int rPeakVox[3] = {0, 0, 0}, rBgVox[3] = {0, 0, 0};
    std::string log;
};

// field gets the geometry of hu. Returns false (with err) on invalid input.
bool ct_bone_field(const VolumeF& hu, VolumeF& field, const CtBoneParams& p = CtBoneParams(),
                   CtBoneReport* rep = nullptr, ThreadPool* pool = nullptr, std::string* err = nullptr);

// Only the (smoothed) threshold field T (useful for display and tests).
bool ct_threshold_field(const VolumeF& hu, VolumeF& T, const CtBoneParams& p = CtBoneParams(),
                        CtBoneReport* rep = nullptr, ThreadPool* pool = nullptr, std::string* err = nullptr);

// Port of ctscans iso.noise_raised_floor (lines 296-318) with soft_tissue_mask and
// measure_noise_sd: in the central boxMm sub-box (0 = all), soft tissue = voxels of the
// 1 mm Gaussian-smoothed image in (5, 90) HU whose smoothed range over a 5-sample window
// of the ~0.32 mm subgrid is below 40 HU, eroded twice (6-neighbour) on that subgrid; noise
// sd = population sd of (I - G(1 mm) * I) there; mean = mean of I there. The floor is
// raised to max(floor0, mean + kSd * sd) only when sd > targetHu.
CtNoiseInfo ct_noise_raised_floor(const VolumeF& hu, double floor0 = 200.0, double targetHu = 40.0,
                                  double kSd = 4.0, double boxMm = 40.0, ThreadPool* pool = nullptr);

// ---------------------------------------------------------------- label-free analysis
// Robust noise sd: 1.4826 * MAD of the high-pass (I - G(1 mm) * I) over the same
// homogeneous soft-tissue mask (central boxMm sub-box, 0 = whole volume).
double ct_noise_sd_mad(const VolumeF& hu, size_t* samples = nullptr, double* softMeanHu = nullptr,
                       double boxMm = 60.0, ThreadPool* pool = nullptr);

// HU percentiles (q in [0, 100]) of the finite voxels (optionally where mask != 0), from a
// strided sample of at most maxSamples voxels (exact when the volume is smaller).
std::vector<double> ct_hu_percentiles(const VolumeF& hu, const std::vector<double>& q,
                                      const LabelVolume* mask = nullptr, size_t maxSamples = 8000000);

struct CtAnalysis {
    size_t finiteVoxels = 0;
    double voxelMm3 = 0;
    std::vector<double> pctQ, pctHu;   // HU percentiles
    double noiseSdMad = NAN, softMeanHu = NAN;
    size_t noiseSamples = 0;
    // bone = field > 0 (when a field is given)
    size_t boneVoxels = 0;
    double boneMm3 = 0;
    double fracCorticalLike = 0;   // bone voxels with HU > 700
    double fracCancellousLike = 0; // bone voxels with 150 <= HU <= 700
    double fracBoneBelow150 = 0;   // bone voxels below 150 HU (thin/partial-volume edges)
};
CtAnalysis ct_analysis(const VolumeF& hu, const VolumeF* boneField = nullptr, ThreadPool* pool = nullptr);

// Per-axis voxel half-widths used for a cube of half-width rMm (round-half-even of r / s,
// as Python's round in iso._half_widths).
int ct_halfwidth_vox(double rMm, double spacingMm);

}  // namespace dicom
