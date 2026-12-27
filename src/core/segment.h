// segment.h - multi-channel preprocessing and tissue classification.
// All channels are resampled onto ONE reference grid (the stack of the first config channel,
// e.g. the 3D T2 CUBE of a lumbar study, or the chosen CT stack) before classification.
#pragma once
#include <memory>
#include <string>
#include <vector>
#include "tissue.h"
#include "volume.h"

namespace dicom {

class ThreadPool;

struct SpatialMasks;  // cached anatomical hint masks (spatial.h), computed lazily

// A set of co-registered channels on a common grid. Missing channels have has[c]=false.
// Slot c corresponds to channel name[c] (taken from the tissue config channel list when the
// channels are assembled, or from project.json when a project is loaded). Tissue class ranges
// are matched to slots by channel name (see class_slot_map).
struct MultiChannel {
    VolumeF ch[kNumChannels];       // raw (resampled) intensities (HU for CT)
    VolumeF norm[kNumChannels];     // normalized intensities (reference tissue = 1.0 for MR, HU for CT)
    bool has[kNumChannels] = {false, false, false, false};
    std::string source[kNumChannels]; // description of the source stack per channel
    std::string name[kNumChannels];   // channel names, e.g. "T2" (empty = unnamed slot)
    std::string units[kNumChannels];  // units of norm[c], e.g. "x muscle", "HU"
    std::string modality = "MR";      // "MR" | "CT"
    // Additions: body mask (1 = body) filled by normalize_channels / compute_body_mask, and
    // the cached spatial hint masks used by classify() (recomputed when stale).
    bool contrastUnknown = false;   // single fallback channel of unknown contrast (see assemble_channels)
    LabelVolume body;
    // MRI bone detection result (bone_pipeline.h codes: 1 marrow, 2 marrow space, 3 cortex; empty
    // when not run). boneVersion changes whenever bone is replaced (spatial hint cache key).
    LabelVolume bone;
    unsigned boneVersion = 0;
    mutable std::shared_ptr<SpatialMasks> spatial;
    // Voxels of ch[c] that are NaN (outside the stack coverage) are "missing"; the
    // classifier treats a missing channel value as unconstrained.
    // grid = ch[ref].nx/ny/nz + ijk2lps of the reference channel

    // Slot of a channel name (case-insensitive), -1 if absent.
    int index(const std::string& channelName) const;
    // Display name of slot c ("ch<c>" when unnamed).
    std::string label(int c) const;
    bool isCT() const { return modality == "CT"; }
    int count() const;   // number of slots with data
};

// For each config channel slot k, the MultiChannel slot holding that channel (-1 = not present).
// Uses names when the MultiChannel has any; otherwise the identity mapping (unnamed data).
void class_slot_map(const TissueConfig& cfg, const MultiChannel& mc, int map[kNumChannels]);
// A class with its ranges re-indexed to MultiChannel slots (ranges on absent channels dropped).
TissueClass class_in_mc_slots(const TissueClass& c, const TissueConfig& cfg, const MultiChannel& mc);
// Copy the channel names/units/modality of cfg into mc (slot c = cfg.channels[c]).
void apply_channel_names(const TissueConfig& cfg, MultiChannel& mc);

struct PreprocessOptions {
    bool biasCorrect = true;        // N4-style multiplicative bias field correction
    bool denoise = true;            // edge-preserving denoise (NLM or anisotropic diffusion), MR
    bool ctDenoise = false;         // denoise CT channels too (bias correction never runs on CT)
    float denoiseStrength = 1.0f;   // 0 = off, 1 = default
    int  refChannel = 0;            // grid reference channel slot (0 = first config channel)
    bool useGpu = true;             // use CUDA when available and faster (auto fallback)
    size_t maxVoxels = 0;           // reference grid cap: block-average stacks larger than this (0 = off;
                                    // build tools default to suggest_max_voxels(), from available RAM)
};

struct NormalizationReport {
    std::string method;                          // "muscle_ratio" | "reference_tissue" | "ct_hu"
    std::string reference;                       // "muscle" | "white_matter" | "percentile" | "identity"
    std::string refChannel;                      // channel the reference tissue was found on
    bool fallback = false;                       // the configured reference was not found (percentile used)
    float noiseFloor[kNumChannels] = {0, 0, 0, 0};
    float refRaw[kNumChannels] = {0, 0, 0, 0};   // raw-intensity reference value per channel (divisor)
    float csfP99OverMuscleT2 = 0;                // QC (spine/muscle presets with a T2 channel)
    float fatOverMuscleT1 = 0;                   // QC (muscle reference: fat mode / muscle on the ref channel)
    bool qcPass = true;
    bool qcApplicable = true;                    // false for single-channel / unknown-contrast data and CT
    std::vector<std::string> qcWarnings;         // one line per QC flag / fallback
    std::string log;                             // human-readable steps and QC messages
};

// Pick channels from scanned stacks and resample them onto the reference grid (trilinear,
// world space via the DICOM affines). Channel slot c is filled from the stacks whose role
// (modality.h: stack_role) is in channels[c].accept, earlier roles preferred, then the
// resolution/3D/overlap preferences. Channels that are absent stay has=false. stackIds may
// force the choice (-1 = auto) per slot. For CT channels (accept "CT") the best CT stack is
// used (choose_ct_stack). mc names/units/modality are set from cfg.
struct Stack;
bool assemble_channels(const std::vector<Stack>& stacks, const TissueConfig& cfg, MultiChannel& mc,
                       const int stackIds[kNumChannels], const PreprocessOptions& opt,
                       std::string* log, std::string* err, ThreadPool* pool = nullptr);

// Resample src into the grid (nx,ny,nz,dstIjk2Lps) in world space: trilinear in-plane and
// linear between slices; voxels outside the source coverage (beyond half a voxel) are NaN.
bool resample_volume(const VolumeF& src, const Mat4& dstIjk2Lps, int nx, int ny, int nz, VolumeF& out,
                     bool useGpu, ThreadPool* pool = nullptr);

// Single-volume steps used by preprocess_channels (exposed for tests and bench).
// Robust noise sd estimate (MAD of the 6-neighbour residual), NaN-aware.
float estimate_noise_sigma(const VolumeF& v);
// Edge-preserving denoise in place. gpu: non-local means (3D patch) on CUDA; CPU: 3D
// Perona-Malik anisotropic diffusion. Returns true if the GPU path ran.
bool denoise_volume(VolumeF& v, float sigma, float strength, bool useGpu, ThreadPool* pool = nullptr);
// Simplified N4: log-domain iterative histogram sharpening, multi-resolution smooth field
// on a downsampled grid. Divides v by the estimated field. Returns estimated field range
// (max/min of exp(field) inside the mask) via *fieldRatio.
bool bias_correct_volume(VolumeF& v, std::string* log, float* fieldRatio = nullptr,
                         ThreadPool* pool = nullptr);

// Bias correction + denoise in place on mc.ch[*].
bool preprocess_channels(MultiChannel& mc, const PreprocessOptions& opt,
                         std::string* log, std::string* err, ThreadPool* pool = nullptr);

// Fill mc.norm[*] using cfg normalization settings (dispatch on cfg normalization "method":
// muscle_ratio | reference_tissue (reference muscle | white_matter | percentile) | ct_hu).
// See docs/config_schema.md.
bool normalize_channels(MultiChannel& mc, const TissueConfig& cfg, NormalizationReport& rep,
                        std::string* err, ThreadPool* pool = nullptr);

struct SegmentTiming {
    double spatialSec = 0, boxSec = 0, morphSec = 0, componentSec = 0, totalSec = 0;
    double gpuKernelMs = 0;   // pure device kernel time (no transfers) when the GPU was used
    bool usedGpu = false;
    long long missingVoxels[kNumChannels] = {0, 0, 0, 0};  // NaN (no coverage) voxels per channel
};

// Post-classification options. The fields marked "preset" are -1 by default, meaning "take the
// preset's value" (TissueConfig::segment, JSON "segment"), or the built-in default when the
// preset does not set it. Any value >= 0 set by the caller (command-line flag, test) wins.
// classify() resolves them with resolve_segment_options().
struct SegmentOptions {
    SegmentTiming* timing = nullptr;  // optional out: stage timings
    bool useGpu = true;
    bool applySpatialHints = true;  // canal / disc / vertebral body masks from cfg 'spatial'
    bool applyConnectivity = true;  // class "connectivity" rules (e.g. CT lung, cancellous bone)
    int  morphOpenRadius = -1;      // preset; built-in 1. Voxels; 0 = off
    int  minComponentVoxels = 0;    // extra floor in voxels for the component size (see below)
    // preset; built-in 2. A class only matches a voxel if at least min(this, #constrained
    // channels, #channels in the study) of its constrained channels have data there. 1 = missing
    // channels are simply unconstrained; 2 avoids T2-only guesses (fat vs fluid are
    // indistinguishable on T2 alone) outside the T1/STIR slab.
    int  minPresentChannels = -1;
    // Speckle removal. Components smaller than max(minComponentVoxels, minComponentMm3 / voxel
    // volume, componentFrac * class volume / voxel volume) are absorbed by their neighbours.
    double minComponentMm3 = -1;    // preset; built-in 150
    double componentFrac = -1;      // preset; built-in 0.002 (larger classes get larger minima)
    int  majorityRadius = -1;       // preset; built-in 1. 3-D majority (mode) filter, 0 = off
};

// Built-in values used when neither the caller nor the preset sets a field.
constexpr int kDefaultMorphOpenRadius = 1;
constexpr int kDefaultMajorityRadius = 1;
constexpr int kDefaultMinPresentChannels = 2;
constexpr double kDefaultMinComponentMm3 = 150.0;
constexpr double kDefaultComponentFrac = 0.002;

// Effective options: caller values >= 0 win, then cfg.segment, then the built-in defaults.
// *source (optional) receives one "name=value (cli|preset|default)" item per field.
SegmentOptions resolve_segment_options(const SegmentOptions& opt, const TissueConfig& cfg,
                                       std::string* source = nullptr);

// Range (box) classifier with priority resolution, then morphology/components.
// Fast enough to be re-run interactively from the viewer (target < 300 ms on GPU for the
// 512x512x210 study).
bool classify(const MultiChannel& mc, const TissueConfig& cfg, LabelVolume& labels,
              const SegmentOptions& opt, std::string* log, std::string* err,
              ThreadPool* pool = nullptr);

// Body mask, result body.data == 1 inside the body. Works on raw (un-normalized) channels.
// MR: Otsu on a smoothed multi-channel intensity (signed data allowed), closing, holes filled,
// largest component. CT (mc.isCT()): HU > ctThresholdHu on the first channel, 3-D closing,
// hole fill, largest component.
bool compute_body_mask(const MultiChannel& mc, LabelVolume& body, std::string* log = nullptr,
                       ThreadPool* pool = nullptr, float ctThresholdHu = -400.f);
// CT body threshold from a config ("normalization": {"body_threshold_hu": -400}).
float ct_body_threshold(const TissueConfig& cfg);

// Drop the GPU-resident copy of the normalized channels kept by classify() for fast re-runs.
void classify_release_gpu_cache();

// Per-class statistics (voxel count, volume mm3, mean/sd of each normalized channel).
struct ClassStats {
    int id = 0;
    long long voxels = 0;
    double volumeMm3 = 0;
    double mean[kNumChannels] = {0, 0, 0, 0};   // per MultiChannel slot
    double sd[kNumChannels] = {0, 0, 0, 0};
};
std::vector<ClassStats> class_statistics(const MultiChannel& mc, const LabelVolume& labels);

// Apply the "connectivity" rules of cfg to labels (classify() calls this between the range
// classification and the morphology; exposed for tests). hint: spatial hint bits (may be null).
// Returns the number of relabelled voxels; log lines per rule.
size_t apply_connectivity_rules(const MultiChannel& mc, const TissueConfig& cfg, LabelVolume& labels,
                                const uint16_t* hint, bool useHints, bool canalOk, int minPresent,
                                std::string* log, ThreadPool* pool = nullptr);

// Histogram of one normalized channel (optionally restricted to label 'onlyLabel', -1 = all)
std::vector<double> channel_histogram(const MultiChannel& mc, int ch, float lo, float hi,
                                      int bins, const LabelVolume* labels = nullptr,
                                      int onlyLabel = -1);

}  // namespace dicom
