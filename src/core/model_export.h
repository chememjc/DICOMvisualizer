// model_export.h - 3D model export (GLB, glTF, OBJ+MTL, STL, PLY, 3MF) with per-item names,
// colours and labels, optional smoothing / decimation, a topology report and a provenance
// sidecar; plus readers for verification. See docs/export_formats.md.
//
// Input meshes are in DICOM patient coordinates LPS, millimetres.
// Output frames:
//   glTF / GLB  always metres and +Y up as the glTF 2.0 spec requires:
//               LPS mm -> RAS (-x, -y, z) -> glTF (x_r, z_s, -y_a) / 1000
//               i.e. glTF (-x_lps, z_lps, y_lps) / 1000. +Z (glTF) is patient anterior.
//   OBJ, STL, PLY, 3MF: options.frame (RAS default: +x right, +y anterior, +z superior;
//               or LPS = the DICOM frame) and options.units (mm default, or m).
// Both frame changes are proper rotations, so triangle winding (outward normals,
// counter-clockwise seen from outside) is preserved.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "mesh.h"

namespace dicom {

enum class ModelFormat { GLB, GLTF, OBJ, STL, PLY, ThreeMF };
enum class ModelUnits { Millimeter, Meter };
enum class ModelFrame { RAS, LPS };

const char* model_format_name(ModelFormat f);          // "glb", "gltf", "obj", "stl", "ply", "3mf"
bool parse_model_format(const std::string& s, ModelFormat& f);
ModelFormat model_format_from_path(const std::string& path, bool* ok = nullptr);
const char* model_units_name(ModelUnits u);            // "mm" / "m"
const char* model_frame_name(ModelFrame f);            // "RAS" / "LPS"

struct ExportItem {
    std::string name;                 // object name (any text; sanitized where a format needs it)
    int label = 0;                    // tissue / label id (stored where the format allows)
    uint8_t rgba[4] = {200, 200, 200, 255};
    Mesh mesh;                        // pos (LPS mm) + idx required; nrm optional
};

struct ModelExportOptions {
    ModelFormat format = ModelFormat::GLB;
    std::string path;                 // output file; for per-item files (STL, PLY when !plySingleFile)
                                      // the files are <dir>/<base>_<name>.<ext>
    ModelUnits units = ModelUnits::Millimeter;  // OBJ/STL/PLY/3MF (glTF is always metres)
    ModelFrame frame = ModelFrame::RAS;         // OBJ/STL/PLY/3MF (glTF is fixed, see above)
    std::string sceneName = "dicomviewer";      // glTF scene name, 3MF Title metadata
    bool mergeStl = false;            // one STL with all items instead of one file per item
    bool stlFaceColors = true;        // 15-bit face colours in the STL attribute word
    bool plySingleFile = true;        // one PLY with all items (vertex colours tell them apart)
    bool plyLabel = true;             // "int label" vertex property
    bool normals = true;              // write vertex normals (glTF, OBJ, PLY); computed if missing
    int smoothIterations = 0;         // Taubin lambda/mu iterations (0 = off)
    float smoothLambda = 0.5f, smoothMu = -0.53f;
    float decimateFraction = 1.0f;    // fraction of triangles to keep (QEM; 1 = off)
    bool writeSidecar = true;         // <dir>/<base>.provenance.json
    std::string programVersion;       // empty: built-in version string
    std::string inputDescription;     // optional free text recorded in the sidecar (no PHI!)
};

// Topology / measurement report of one item (after processing, in LPS mm; vertices are
// welded by exact position before the analysis, so unwelded triangle soups are handled).
struct MeshReport {
    std::string name;
    int label = 0;
    size_t vertices = 0, triangles = 0;    // as written
    size_t weldedVertices = 0, edges = 0;
    size_t boundaryEdges = 0;              // used by exactly one triangle
    size_t nonManifoldEdges = 0;           // used by more than two triangles
    size_t inconsistentEdges = 0;          // two triangles with the same edge direction
    size_t degenerateTriangles = 0;        // zero area or repeated vertex
    size_t components = 0;                 // edge-connected triangle components
    long long euler = 0;                   // V - E + F (2 per closed genus-0 component)
    double areaMm2 = 0, volumeMm3 = 0;     // volume: signed divergence sum (positive = outward)
    bool watertight() const { return boundaryEdges == 0 && nonManifoldEdges == 0 && inconsistentEdges == 0; }
};
MeshReport analyze_mesh(const Mesh& m);

struct ModelExportResult {
    std::vector<std::string> files;        // every file written (sidecar last)
    std::vector<MeshReport> items;
    std::string sidecarPath;
    std::string inputHash;                 // 16 hex digits (FNV-1a 64 of names, labels, colours, geometry)
};

// Process (smooth/decimate) and write all non-empty items. report receives a human-readable
// summary (one line per item). Returns false on error (err set); nothing is promised about
// partially written files then.
bool export_models(const std::vector<ExportItem>& items, const ModelExportOptions& opt,
                   std::string* report, std::string* err, ModelExportResult* result = nullptr);

// Version string recorded in files and sidecars.
const char* model_export_version();

// ---------------------------------------------------------------- readers (verification)
struct ImportedItem {
    std::string name;
    int label = -1;                       // -1 if the format did not carry it
    bool hasColor = false;
    uint8_t rgba[4] = {0, 0, 0, 255};
    std::vector<float> pos;               // file coordinates as stored
    std::vector<uint32_t> idx;
    std::vector<uint8_t> faceRgb;         // STL face colours (3 per triangle) when present
};
struct ImportedModel {
    ModelFormat format = ModelFormat::GLB;
    std::string units;                    // "m", "mm" or "" when the file does not say
    std::string frame;                    // "glTF", "RAS", "LPS" or ""
    std::string sceneName;
    std::vector<ImportedItem> items;
    // glTF material details per item (same order as items)
    std::vector<std::string> alphaModes;
    std::vector<bool> doubleSided;
};

// Reads one file written by export_models (or a compatible file from elsewhere). For STL
// and PLY per-item exports read each file separately.
bool read_model_file(const std::string& path, ImportedModel& out, std::string* err = nullptr);
// Convert the file coordinates of all items back to LPS mm using out.units / out.frame
// (glTF frame implies metres). Returns false if units or frame are unknown.
bool imported_to_lps_mm(ImportedModel& m, std::string* err = nullptr);

// ---------------------------------------------------------------- ZIP (used by 3MF)
struct ZipEntryIn {
    std::string name;
    std::vector<uint8_t> data;
};
// Write a ZIP archive (deflate when it helps, stored otherwise; fixed 1980-01-01 time stamp
// so output is deterministic). Sizes are limited to 4 GiB per entry (no ZIP64).
bool zip_write(const std::string& path, const std::vector<ZipEntryIn>& entries, std::string* err = nullptr);
// Read all entries; CRC-32 and sizes are verified.
bool zip_read(const std::string& path, std::vector<ZipEntryIn>& entries, std::string* err = nullptr);

}  // namespace dicom
