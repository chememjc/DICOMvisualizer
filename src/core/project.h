// project.h - a processed study on disk (what dicomproc writes and dicomview opens).
//
// Layout of a project directory:
//   project.json            manifest (modality, preset, channel_order/units, source dir, stack
//                           choices, grid, files, timings, QC)
//   ch_<NAME>.nii.gz        resampled raw channels (float32), one per channel name, e.g. ch_T2,
//                           ch_T1, ch_STIR (MR) or ch_HU (CT)
//   norm_<NAME>.nii.gz      normalized channels (float32; HU for CT)
//   labels.nii.gz           uint8 tissue labels on the reference grid
//   labels_lut.txt          ITK-SNAP/3D-Slicer style color table
//   tissues.json            the TissueConfig used
//   ch_BONE / norm_BONE     CT: local half-maximum bone field (HU above the local threshold, > 0 = bone)
//   field_BONE.nii.gz       MR: smooth bone envelope field (surface at 0.5), when mr_bone field is on
//   bone_mask.nii.gz        MR: bone detection codes (1 marrow, 2 marrow space, 3 cortex)
//   model.glb               native 3D model (all tissues)
//   model.ply, model.obj/.mtl, stl/<tissue>.stl, ply/<tissue>.ply   exports
#pragma once
#include <string>
#include <utility>
#include <vector>
#include "bone_pipeline.h"
#include "mesh.h"
#include "series.h"
#include "segment.h"
#include "tissue.h"

namespace dicom {

struct ProjectOptions {
    PreprocessOptions pre;
    SegmentOptions seg;
    MeshOptions mesh;
    // Forced stacks: channel name (case-insensitive) -> stack id (--stack NAME=ID, --t2/--t1/--stir).
    std::vector<std::pair<std::string, int>> stackByName;
    std::string modality = "auto";  // auto | mr | ct
    std::string preset;             // preset id or JSON path; empty = automatic selection
    bool writeMeshes = true;
    bool writeExports = true;       // PLY/OBJ/STL in addition to GLB
    bool compress = true;           // false: write plain .nii instead of .nii.gz (faster)
    std::string tissueConfigPath;   // explicit tissue config file (overrides preset)
    // Bone processing overrides of the preset's "ct_bone" / "mr_bone" blocks (command line).
    CtBoneOverrides ctBone;
    MrBoneOverrides mrBone;
};

// A named scalar field volume stored in the project as field_<name>.nii.gz.
struct ProjectField {
    std::string name;     // e.g. "BONE"
    VolumeF vol;
    float iso = 0.5f;     // surface level
};

struct Project {
    std::string dir;
    TissueConfig cfg;
    MultiChannel mc;
    LabelVolume labels;
    std::vector<Mesh> meshes;
    NormalizationReport norm;
    std::string log;
    // Additions: provenance and timings recorded in project.json.
    std::string sourceDir;
    std::string modality = "MR";                            // study modality used for the build
    std::string modalityReason, presetReason;               // why (build log / project.json)
    std::vector<std::pair<std::string, double>> timings;   // stage name -> seconds
    std::vector<ClassStats> stats;                          // per-class statistics of labels
    SegmentTiming segTiming;                                // last classify() timing
    // Bone processing (project.json "bone"): runs of this build, field volumes, and the raw
    // "bone" section of a loaded project (kept when the project is saved again).
    CtBoneRun ctBone;
    MrBoneRun mrBone;
    std::vector<ProjectField> fields;
    std::string boneJson;
};

// Mesh fields of a project (its field volumes, then its channels) for extract_all_meshes.
std::vector<MeshField> project_mesh_fields(const Project& prj);

// Write exports (GLB always; PLY/OBJ/STL when writeExports) of prj.meshes into prj.dir.
bool write_project_models(Project& prj, bool writeExports, std::string* err);
// ITK-SNAP style label table for cfg.
bool write_label_lut(const std::string& path, const TissueConfig& cfg, std::string* err);

// Resolve the tissue config for a scanned study: explicit config path, else --preset, else the
// automatic preset (select_preset_for_study). modality: "auto" | "mr" | "ct" (case-insensitive).
// Fails when the config modality does not match the study modality.
bool resolve_study_config(const std::vector<Stack>& stacks, const ProjectOptions& opt, TissueConfig& cfg,
                          std::string& modality, std::string* modalityWhy, std::string* presetWhy, std::string* err);
// Stack ids per config slot from opt.stackByName (error for unknown channel names).
bool forced_stack_ids(const TissueConfig& cfg, const ProjectOptions& opt, int ids[kNumChannels], std::string* err);

// Full pipeline: DICOM dir -> project dir (any study).
bool build_project(const std::string& dicomDir, const std::string& outDir,
                   const ProjectOptions& opt, Project& prj, std::string* err);
// Load an existing project dir (channels, labels, config, meshes if present).
bool load_project(const std::string& dir, Project& prj, bool loadMeshes, std::string* err);
// Save labels/config/meshes after interactive edits (viewer "Save project").
bool save_project(Project& prj, const ProjectOptions& opt, std::string* err);

}  // namespace dicom
