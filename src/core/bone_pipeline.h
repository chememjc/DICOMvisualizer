// bone_pipeline.h - bone processing inside the project pipeline (docs/ct_method.md,
// docs/mri_bone.md, docs/config_schema.md "ct_bone" / "mr_bone" blocks).
//
// CT: the local half-maximum bone field (ct_bone.h) of the HU channel is stored as the BONE
// channel ("HU above the local threshold", > 0 inside bone). Bone classes constrain BONE >= 0, so
// their label boundary is the half-maximum surface, and mesh the zero level of BONE
// (class key mesh_field).
//
// MR: mr_bone_detect (mr_bone.h) runs after normalization. Its result is kept in
// MultiChannel::bone (codes below) and, as a smooth envelope field, field_BONE (surface at 0.5).
// The toggles of the preset's "mr_bone" block (and --mr-bone-classes / --mr-bone-field) decide
// whether the masks override the marrow / cortex classes (apply_mr_bone_classes, called at the
// end of classify()) and whether the field is written and used for the bone meshes.
#pragma once
#include <string>
#include <vector>

#include "ct_bone.h"
#include "mr_bone.h"
#include "segment.h"
#include "tissue.h"

namespace dicom {

// ---------------------------------------------------------------- CT
struct CtBoneSettings {
    std::string method = "local_halfmax";   // local_halfmax | global | off
    std::string channel = "BONE";           // config channel receiving the field
    std::string source = "HU";              // input channel (HU)
    CtBoneParams params;                    // noiseAdaptiveFloor defaults to true here
};
// Settings from cfg.ctBoneJson (defaults when absent). False with err for invalid values.
bool ct_bone_settings(const TissueConfig& cfg, CtBoneSettings& s, std::string* err = nullptr);
// Writes s back into cfg.ctBoneJson (keeps unknown keys such as notes and refs).
void store_ct_bone_settings(TissueConfig& cfg, const CtBoneSettings& s);

// Command-line overrides (NaN / empty / -1 = not given).
struct CtBoneOverrides {
    std::string method;       // --ct-bone
    double levelHu = NAN;     // --ct-bone-level (global method level)
    double floorHu = NAN;     // --ct-bone-floor
    double ceilHu = NAN;      // --ct-bone-ceil
    int noiseFloor = -1;      // --ct-bone-noise-floor on|off
    double rPeakMm = NAN, rBgMm = NAN, sigmaTMm = NAN;  // --ct-bone-params rpeak,rbg,sigma_t
    bool any() const;
};
bool apply_ct_bone_overrides(const CtBoneOverrides& o, CtBoneSettings& s, std::string* err = nullptr);

struct CtBoneRun {
    bool ran = false;
    std::string method;
    CtBoneParams params;
    CtBoneReport report;
    double seconds = 0;
    double boneMm3 = 0;      // field > 0 inside the body
};
// Computes the BONE channel of a CT MultiChannel (normalized HU required; mc.body used for the
// bone volume). The slot of s.channel gets ch = norm = field (NaN where HU is NaN), has = true.
// With method off the slot is cleared (has = false). Returns false on errors.
bool compute_ct_bone_channel(MultiChannel& mc, const TissueConfig& cfg, CtBoneRun& run, std::string* log,
                             std::string* err, ThreadPool* pool = nullptr);

// ---------------------------------------------------------------- MR
// Codes of MultiChannel::bone.
enum MrBoneCode : uint8_t { kBoneNone = 0, kBoneMarrow = 1, kBoneMarrowSpace = 2, kBoneCortex = 3 };

struct MrBoneSettings {
    bool classes = false;          // (a) marrow / cortex masks override the marrow and cortex classes
    bool field = false;            // (c) write field_BONE and mesh mesh_field classes from it
    bool refine = true;            // marrow-class voxels away from the detected bone are re-classified
    double refineMm = 5.0;         // ... when farther than this from the bone envelope (0 = all outside it)
    double refineMinRatio = 0.5;   // ... and only when the detected marrow space >= this x the range-based marrow class
    double minMarrowCm3 = 20.0;    // detections with a smaller marrow space are not used (classes, field, hints)
    // Spine presets (spine anatomy masks with a canal): bone components (26-connected envelope)
    // with less than this fraction of their voxels in the vertebral bodies, the spinal column band
    // or the posterior arch are dropped (enclosed paraspinal / retroperitoneal fat). 0 = off.
    double spineOverlap = 0.25;
    std::string marrowClass;       // class receiving the marrow space (default: first class named *marrow*)
    std::string cortexClass;       // class receiving the cortex (default: cortical_bone / cortex)
    std::vector<std::string> keepClasses;   // classes never overwritten by the masks
    double adjacentMm = 3.0;       // spatial hint adjacent_to_bone: within this distance of the bone envelope
    std::string fieldName = "BONE";
    double fieldIso = 0.5;
    // Detection grid: the parameters are calibrated at about 1 mm; a finer project grid is
    // detected on a coarser grid (integer factor per axis, voxel >= gridMm) and the masks and the
    // field are interpolated back (linear, threshold 0.5). 0 = always the project grid.
    double gridMm = 1.0;
    // channel names used as T1 / T2 / fat-suppressed / PD inputs ("" = by name: T1, T2,
    // STIR|T2FS|PDFS, PD)
    std::string chT1, chT2, chFS, chPD;
    MrBoneParams params;
};
bool mr_bone_settings(const TissueConfig& cfg, MrBoneSettings& s, std::string* err = nullptr);
void store_mr_bone_settings(TissueConfig& cfg, const MrBoneSettings& s);
// Sets one MrBoneParams field by its name (e.g. "cortexMaxMm", "fillSlices"). False if unknown.
bool set_mr_bone_param(MrBoneParams& p, const std::string& name, double value);
// Names of all settable MrBoneParams fields (help texts, tests).
std::vector<std::string> mr_bone_param_names();
// (name, value) of every settable MrBoneParams field (booleans as 0/1).
std::vector<std::pair<std::string, double>> mr_bone_param_values(const MrBoneParams& p);

struct MrBoneOverrides {
    int classes = -1, field = -1;                          // --mr-bone-classes / --mr-bone-field on|off
    std::vector<std::pair<std::string, double>> params;    // --mr-bone-param NAME=VALUE
    bool any() const { return classes >= 0 || field >= 0 || !params.empty(); }
};
bool apply_mr_bone_overrides(const MrBoneOverrides& o, MrBoneSettings& s, std::string* err = nullptr);

// True for the MRI bone spatial hints (inside_bone, outside_bone, inside_marrow, inside_bone_cortex,
// adjacent_to_bone).
bool is_bone_hint(const std::string& hint);
// True when the detection has to run: classes or field on, or an enabled class uses a bone
// spatial hint; classes with assigned_by do not count (they are only assigned by the classes
// toggle).
bool mr_bone_needed(const TissueConfig& cfg, const MrBoneSettings& s);

struct MrBoneRun {
    bool ran = false;
    MrBoneResult res;          // masks are released after mc.bone is filled
    double marrowSpaceMm3 = 0, cortexMm3 = 0, envelopeMm3 = 0;
    int spineKept = 0, spineDropped = 0;   // components kept / dropped by the spine filter
    double spineDroppedMm3 = 0;
    std::string skipped;       // reason when not run or not used (too small)
};
// Runs mr_bone_detect on the normalized channels of mc (MR) and fills mc.bone (codes above;
// marrow space = hole-filled marrow envelope, cortex = bone envelope minus marrow space). When
// field != null it receives the smooth bone envelope field (0..1, surface at 0.5).
bool run_mr_bone(MultiChannel& mc, const TissueConfig& cfg, const MrBoneSettings& s, MrBoneRun& run, VolumeF* field,
                 std::string* log, std::string* err, ThreadPool* pool = nullptr);

// (a) Override / refinement of the labels by mc.bone (called by classify() after the
// post-filters when the config's mr_bone classes toggle is on). Priority rule:
//   1. voxels whose current class is in keepClasses (and the background outside the body) are
//      never changed;
//   2. marrow space (codes 1, 2) -> the marrow class;
//   3. cortex (code 3) -> the cortex class (marrow wins over cortex: the codes are disjoint);
//   4. refine: voxels of the marrow class farther than refine_mm from the bone envelope and voxels
//      of the cortex class outside the cortex are re-classified without those classes (next
//      matching class by priority, else unlabelled). Marrow-class voxels near the envelope stay
//      (vertebral marrow that the detection only covered in part).
// Returns the number of changed voxels.
size_t apply_mr_bone_classes(const MultiChannel& mc, const TissueConfig& cfg, LabelVolume& labels,
                             const std::vector<uint16_t>* hintBits, std::string* log);

// ---------------------------------------------------------------- mesh fields
// Mesh fields available to extract_all_meshes for classes with mesh_field: project field volumes
// first (MR field_BONE, iso 0.5), then channels by name (CT BONE, iso 0).
struct MeshField;
void mesh_fields_for(const MultiChannel& mc, const std::vector<std::pair<std::string, const VolumeF*>>& fieldVolumes,
                     std::vector<MeshField>& out);

}  // namespace dicom
