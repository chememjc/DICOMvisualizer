// project_tools.h - project-level helpers shared by the viewer (dicomview) and the CLI
// (dicomproc isolate / export / figure):
//   * the label edit layer file of a project (labels_edit.nii.gz + JSON sidecar, written
//     by LabelEdits::save) and re-applying it on load;
//   * optional bone field volumes field_<name>.nii.gz in the project directory;
//   * bone class selection by name patterns (MRI bone outline / bone field);
//   * bone field meshes (from a field volume, or from the union of bone classes);
//   * the isolation pipeline (seed component, ROI, island removal, hole filling);
//   * 3D export items (display meshes or full-resolution re-extraction, ROI crop) and the
//     glTF "facing +Z" orientation.
// Coordinates are DICOM LPS millimetres throughout.
#pragma once
#include <string>
#include <vector>

#include "isolate.h"
#include "mesh.h"
#include "model_export.h"
#include "project.h"
#include "volume.h"

namespace dicom {

// ---------------------------------------------------------------- edit layer file
// File name of the paint / erase edit layer inside a project directory.
const char* label_edits_file_name();                    // "labels_edit.nii.gz"
std::string label_edits_path(const std::string& projectDir);
// Loads <dir>/labels_edit.nii.gz if present and merges it into prj.labels.
// found = whether the file exists; edits (optional) receives the loaded layer.
bool apply_project_label_edits(Project& prj, bool* found, LabelEdits* edits, std::string* err);

// ---------------------------------------------------------------- bone field files
// <dir>/field_<name>.nii.gz (e.g. field_BONE.nii.gz): a scalar field whose iso level
// (default 0.5) is the bone surface, on any grid with a valid affine.
std::string field_volume_path(const std::string& projectDir, const std::string& name);
// First existing field file (BONE first, then any field_*.nii.gz / .nii); "" if none.
std::string find_field_volume(const std::string& projectDir, std::string* nameOut = nullptr);

// ---------------------------------------------------------------- bone classes
// Default name patterns (substrings, case-insensitive) of bone classes.
const std::vector<std::string>& default_bone_patterns();  // marrow cortex cortical cancellous bone posterior_elements
// Class ids whose name contains one of the comma separated patterns (empty = defaults).
std::vector<int> bone_class_ids(const TissueConfig& cfg, const std::string& patterns = std::string());

// ---------------------------------------------------------------- field meshes
// Marching cubes of a scalar field volume at iso (vertices mapped to LPS mm).
bool field_mesh_from_volume(const VolumeF& field, float iso, bool useGpu, Mesh& out, std::string* err = nullptr);
// Field = Gaussian (sigmaMm per axis) of the indicator of the union of ids; surface at 0.5.
bool field_mesh_from_labels(const LabelVolume& labels, const std::vector<int>& ids, double sigmaMm, bool useGpu,
                            Mesh& out, std::string* err = nullptr);

// ---------------------------------------------------------------- isolation pipeline
struct IsolationRequest {
    Vec3 seedLps;                    // seed point (LPS mm)
    std::vector<int> classes;        // empty: the class at the seed
    int connectivity = 26;
    double splitMm = 0;              // erosion split radius
    bool roi = false;
    Vec3 roiLo, roiHi;               // LPS mm box (any two opposite corners)
    double islandsMm3 = 0;           // > 0: remove islands of the isolated structure below this
    bool fillHoles = false;          // fill cavities of the isolated structure
};
struct IsolationOutput {
    LabelVolume mask;                // 1 = isolated structure (labels' geometry)
    IsolateResult res;
    int seedLabel = 0;
    std::vector<int> classes;        // classes used
    size_t roiVoxels = 0, islandVoxels = 0, holeVoxels = 0;
};
bool run_isolation(const LabelVolume& labels, const IsolationRequest& req, IsolationOutput& out, std::string* err = nullptr);
// Voxel box of an LPS box on the grid of ref.
VoxelBox lps_roi_box(const LabelVolume& ref, const Vec3& lo, const Vec3& hi);

// ---------------------------------------------------------------- export items
struct ExportSelection {
    std::vector<int> ids;            // tissue ids to export (empty: every visible class)
    bool full = false;               // re-extract at full resolution from the labels
    MeshOptions mesh;                // used for re-extraction
    bool roi = false;                // crop (labels outside the box -> 0, re-extracted)
    Vec3 roiLo, roiHi;
};
// Items from prj (meshes or re-extracted from prj.labels), colours from prj.cfg.
// extra: additional meshes (e.g. an isolated structure), included when their label is in
// ids (or always when ids is empty).
bool build_export_items(const Project& prj, const ExportSelection& sel, const std::vector<Mesh>& extra,
                        std::vector<ExportItem>& out, std::string* err = nullptr);
// glTF orientation "facing +Z": rotate LPS by 180 degrees about z ((x,y,z) -> (-x,-y,z)) so
// that after the glTF frame change the patient faces +Z (the default glTF front).
void orient_items_facing_plus_z(std::vector<ExportItem>& items);

}  // namespace dicom
