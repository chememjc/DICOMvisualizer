// mr_bone.h - MRI bone detection: marrow, cortex, smooth bone field and outline
// (docs/mri_bone.md).
//
// Inputs are normalized channel volumes on ONE grid (reference tissue, normally muscle,
// = 1.0), each optional: T1w, T2w, a fat-suppressed fluid-sensitive sequence (STIR, T2 FS,
// PD FS) and PD, plus the body mask (1 = body). NaN voxels (outside a stack's coverage)
// leave that channel unconstrained there.
//
// Algorithm
//  1. Fat-like signal: T1 >= t1FatLo; if FS is present also FS <= fsFatHi; without FS but
//     with T2 (or PD) also T2 >= t2FatLo (PD >= pdFatLo). Without T1: T2 (or PD) high AND
//     FS low (fluid is bright on FS, fat is dark). Restricted to the body.
//     Low signal (cortex, also ligaments/tendons and air): every available channel <= its
//     low threshold (lowHi on T1/T2/PD, fsLowHi on FS), inside the body.
//  2. Marrow versus other fat. depth = Euclidean distance (mm) to the nearest non-body
//     voxel. The outer fat layer = fat voxels with depth <= subcutDepthMm that are
//     connected, within that band, to fat touching the skin (depth <= skinTouchMm). The
//     remaining fat is the candidate fat. Two enclosure criteria (rimMethod):
//     Rays (default): from every candidate voxel 26 rays walk through fat (at most
//       maxRayMm). A ray is rimmed when within rimReachVox voxels after leaving the fat it
//       meets a dark voxel (any channel <= rimDarkHi) and that dark run ends within
//       cortexMaxMm in body tissue (a thin shell, not air or a large dark organ). Rays that
//       leave the grid or stay in fat are not counted, rays that leave the body count as
//       not rimmed. The per-voxel fraction is averaged over the candidate fat (normalized
//       Gaussian, enclosureSigmaMm) and voxels >= enclosureFrac are kept.
//     Component: per fat component, the boundary shell (non-component 6-neighbours) is
//       "rimmed" where an all-channel low-signal voxel lies within rimReachVox - 1 voxels;
//       components need rim fraction >= rimFrac.
//     The kept voxels form components (6-connected; optional erosion split, splitMm). A
//     component is marrow when its volume >= minMarrowMm3, its shell touches the outer fat
//     layer on <= subcutContactFrac, and (when a subcutaneous-fat reference exists) its
//     median T1 <= marrowT1MaxRel x the subcutaneous-fat T1 and its median FS >=
//     marrowFsMinRel x the subcutaneous-fat FS (marrow is not pure adipose tissue).
//     The marrow then grows geodesically by marrowGrowMm through fat-like / red-marrow-like
//     voxels (not outer fat, not low signal) to restore the less enclosed periphery.
//     Marrow components touching the coverage boundary (grid border, channel without data)
//     are dropped unless large (edgeKeepMm3). The marrow envelope: per marrow component the
//     holes per slice in all three orientations and in 3-D are filled (fillSlices), then gaps
//     <= envelopeCloseMm are closed and the result is hole-filled in 3-D; inside it
//     red-marrow-like voxels (T1 >= redT1Lo, typically 0.9..1.6, FS <= redFsHi, not low; this
//     also takes red/fat partial-volume mixtures) and fat-like voxels are added to the marrow.
//  3. Cortex = the dark rim outside the marrow envelope: voxels within cortexMaxMm of it whose
//     signal is below a study-adaptive threshold on every channel (rimAdaptive: between the
//     darkest rimDarkPct percent of the body and the reference tissue), connected to the
//     envelope, cleaned by a 2x2x2 opening (the layer touching the envelope is kept) and
//     removal of components below cortexMinMm3; plus a minimum shell of minShellVox voxels
//     around the envelope so the outer bone surface is closed.
//  4. Bone envelope = 3-D hole fill of the closing (boneCloseMm) of marrow + cortex. Bone
//     field = Gaussian (sigmaMm per axis in mm) of the envelope indicator; its 0.5 level
//     is a smooth outer bone surface for marching cubes.
//  5. Outline = envelope voxels with at least one 6-neighbour outside the envelope (the
//     1-voxel boundary in every slice orientation), for slice overlays.
//
// Degradation: T1 only -> fat = T1 high (no fluid/fat ambiguity for T1, but bright
// contrast/blood products are fat-like), cortex = T1 low; T2 + FS only -> fat = T2 high and
// FS low, no red-marrow step (needs T1); T2 only -> fluid and fat are both bright, so
// detection is refused unless allowT2Only (results unreliable). See docs/mri_bone.md.
#pragma once
#include <string>
#include <vector>

#include "volume.h"

namespace dicom {

class ThreadPool;

struct MrBoneInputs {
    const VolumeF* t1 = nullptr;
    const VolumeF* t2 = nullptr;
    const VolumeF* fs = nullptr;   // STIR / T2 FS / PD FS
    const VolumeF* pd = nullptr;
    const LabelVolume* body = nullptr;  // null: whole grid is body (no subcutaneous test)
};

// How a fat component is recognised as marrow (docs/mri_bone.md):
//   Component: fraction of the component's boundary shell with an all-channel low-signal
//     voxel within rimReachVox (>= rimFrac) -- exact on resolved cortex (phantoms);
//   Rays (default): per-voxel directional enclosure by a thin dark shell; robust when the
//     cortex is only partly resolved and fat regions merge through partial volume.
enum class MrRimMethod { Component, Rays };

struct MrBoneParams {
    // fat-like
    double t1FatLo = 1.6, fsFatHi = 0.8, t2FatLo = 1.5, pdFatLo = 1.5;
    // Adaptive FS fat threshold: max(fsFatHi, fsAdaptK x median FS of the bright (fat)
    // voxels within subcutDepthMm of the skin), capped at fsFatCap (fluid stays above).
    bool fsAdaptive = true;
    double fsAdaptK = 2.0, fsFatCap = 2.5;
    // low signal
    double lowHi = 0.5, fsLowHi = 0.5;
    // subcutaneous fat
    double subcutDepthMm = 15.0, skinTouchMm = 3.0, subcutContactFrac = 0.05;
    // marrow components
    MrRimMethod rimMethod = MrRimMethod::Rays;
    int rimReachVox = 3;
    double rimFrac = 0.6;           // Component method
    double rimDarkHi = 0.6;         // Rays: dark = any channel <= this (and not fat)
    double maxRayMm = 40.0;         // Rays: maximum walk through fat
    double enclosureFrac = 0.38;    // Rays: smoothed enclosure needed for marrow candidates
    double enclosureSigmaMm = 2.0;  // Rays: Gaussian averaging of the per-voxel enclosure
    // Marrow is not pure adipose tissue (hematopoietic cells, water, trabeculae): its median
    // T1 is below, and its median FS signal not far below, that of the subcutaneous fat of the
    // same study. Component tests (skipped when there is no skin reference or channel):
    //   median T1 <= marrowT1MaxRel x subcutaneous-fat T1, median FS >= marrowFsMinRel x
    //   subcutaneous-fat FS.
    double marrowT1MaxRel = 0.9, marrowFsMinRel = 0.8;
    double minMarrowMm3 = 100.0;
    double splitMm = 0.0;           // > 0: erosion split of the fat components (mm)
    double marrowGrowMm = 3.0;      // geodesic growth of the marrow through fat/red voxels
    double envelopeCloseMm = 2.0;   // closing of small gaps (<= this, mm) of the marrow envelope
    // Marrow fill: per marrow component (26-connected), holes per slice in all three orientations
    // and in 3-D are filled before the gap closing (vertebral bodies whose marrow is patchy on
    // real data; cavities open to one side in 3-D are often closed in one slice orientation).
    bool fillSlices = true;
    // Field-of-view edge: marrow components touching the coverage boundary (grid border or a
    // voxel where a used channel has no data) are dropped unless their volume is >= edgeKeepMm3
    // (0 = keep all). Removes small enclosed-fat false positives cut by the field of view.
    double edgeKeepMm3 = 2000.0;
    double redT1Lo = 0.9, redFsHi = 2.0;  // red marrow: T1 >= redT1Lo (0.9..1.6 typical), FS <= redFsHi
    // cortex: the dark rim outside the marrow envelope. A voxel is dark when every available
    // channel is <= its threshold; with rimAdaptive the threshold of each channel is study-adaptive,
    // max(lowHi, P + rimAdaptFrac x (1 - P)) with P = the rimDarkPct percentile of the body voxels
    // of that channel (between the darkest voxels and the reference tissue = 1.0).
    bool rimAdaptive = true;
    double rimAdaptFrac = 0.5, rimDarkPct = 5.0;
    // Minimum cortex shell: voxels outside the marrow envelope within minShellVox voxels
    // (6-neighbour steps) of it are cortex, so the outer bone surface is closed (0 = off).
    int minShellVox = 1;
    double cortexMaxMm = 4.0;
    double cortexMinMm3 = 5.0;
    bool cortexOpen = true;
    // bone envelope / field
    double boneCloseMm = 1.0;
    double sigmaMm = 0.8;
    bool allowT2Only = false;
};

struct MrBoneComponent {
    long long voxels = 0;
    double mm3 = 0, rimFrac = 0, enclosure = 0, contactFrac = 0, minDepthMm = 0;
    double t1Rel = 0, fsRel = 0;  // component median / subcutaneous-fat median (0: not tested)
    bool marrow = false;
};

struct MrBoneResult {
    LabelVolume marrow, cortex, envelope, outline;  // 0/1 masks on the input grid
    LabelVolume marrowEnvelope;                      // hole-filled, gap-closed marrow (0/1)
    VolumeF field;                                   // ~0..1, surface at 0.5
    std::string mode;                                // which channel combination was used
    double marrowMm3 = 0, cortexMm3 = 0, envelopeMm3 = 0;
    long long fatVoxels = 0, lowVoxels = 0, outerFatVoxels = 0;
    int candidates = 0, marrowComponents = 0;
    std::vector<MrBoneComponent> components;  // candidates >= minMarrowMm3, largest first
    double fsFatHiUsed = 0;                          // FS fat threshold after adaptation
    double refT1 = 0, refFS = 0;                     // subcutaneous-fat medians (NaN: none)
    double rimThr[4] = {0, 0, 0, 0};                 // cortex dark thresholds (T1, T2, FS, PD; 0 = absent)
    int edgeDropped = 0;                             // marrow components dropped at the field-of-view edge
    double edgeDroppedMm3 = 0;
    double fillAddedMm3 = 0, shellMm3 = 0;           // marrow fill and minimum-shell cortex volumes
    double seconds = 0;
    std::string log;
};

bool mr_bone_detect(const MrBoneInputs& in, const MrBoneParams& p, MrBoneResult& out, std::string* err = nullptr,
                    ThreadPool* pool = nullptr);

}  // namespace dicom
