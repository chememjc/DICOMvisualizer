// mesh.h - surface extraction and 3D model I/O.
// Native format: glTF 2.0 binary (.glb) with one named mesh + material per tissue.
// Exports: PLY (binary; xyz, normal, rgb, uchar label), OBJ+MTL (named objects per
// tissue), STL (binary, one file per tissue). Internal coordinates: LPS millimetres.
// Coordinate conventions on export (documented in docs/cli_reference.md):
//   PLY/OBJ/STL: RAS millimetres: x_ras = -x_lps, y_ras = -y_lps, z_ras = z_lps
//                (+x toward patient Right, +y Anterior, +z Superior; DICOM LPS has
//                +x toward patient Left and +y Posterior).
//   GLB: glTF is +Y up, metres; RAS mm -> glTF (x_ras, z_ras, -y_ras) / 1000, so the
//        patient's superior direction is up in Blender after its Y-up -> Z-up import.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "cpu_affinity.h"
#include "tissue.h"
#include "volume.h"

namespace dicom {

struct Mesh {
    std::string name;               // tissue machine name, e.g. "csf"
    int label = 0;                  // tissue id
    uint8_t rgba[4] = {200, 200, 200, 255};
    std::vector<float> pos;         // xyz triples, LPS mm
    std::vector<float> nrm;         // unit normals, same count as pos
    std::vector<uint32_t> idx;      // triangle indices
    size_t vertexCount() const { return pos.size() / 3; }
    size_t triangleCount() const { return idx.size() / 3; }
};

struct MeshOptions {
    bool useGpu = true;             // CUDA marching cubes when available and faster
    float isoLevel = 0.5f;          // on the (optionally pre-smoothed) binary mask
    float preSmoothSigma = 0.7f;    // voxels; Gaussian on the mask before MC (0 = off)
    int smoothIterations = 10;      // Taubin lambda/mu iterations (0 = off)
    float smoothLambda = 0.5f, smoothMu = -0.53f;
    float decimateRatio = 1.0f;     // fraction of triangles to keep (1 = no decimation)
    int downsample = 1;             // integer voxel stride for previews (1 = full res)
    int minComponentTriangles = 0;  // drop small disconnected pieces
    int maxTriangles = 0;           // >0: additionally decimate meshes above this triangle count
};

// A scalar field that classes with mesh_field (TissueClass::meshField) are meshed from: a project
// field volume (MRI bone envelope field_BONE, surface at 0.5) or a channel (CT BONE half-maximum
// field, surface at 0). Must be on the label grid.
struct MeshField {
    std::string name;                // matched case-insensitively with mesh_field
    const VolumeF* field = nullptr;
    float defaultIso = 0.f;          // used when the class has no mesh_iso
};
struct FieldMeshStats {
    size_t vertices = 0;
    size_t locked = 0;               // vertices on a true field crossing (not moved by smoothing)
    int downsample = 1;
    float iso = 0;
};

// Field mesh of one class: the iso-surface of `field` restricted to the class region. Inside the
// class (label == label) the scalar is +|f - iso|, in the class region dilated by `dilate` voxels
// (26-neighbourhood) outside the class it is -|f - iso| (magnitudes at least a small epsilon),
// elsewhere negative. Where the field agrees with the label (f >= iso inside, f < iso outside)
// the surface is exactly the field's iso-surface; where they disagree (a neighbouring class with
// f >= iso, a filled cavity with f < iso) the surface follows the label boundary. Vertices on true
// field crossings are kept fixed; the others are smoothed (opt.smoothIterations, Taubin).
// Large meshes (> 3 x opt.maxTriangles) are re-extracted on a coarser grid (point sampling).
bool extract_field_mesh(const LabelVolume& labels, int label, const VolumeF& field, float iso, int dilate,
                        Mesh& out, const MeshOptions& opt, FieldMeshStats* stats = nullptr, std::string* err = nullptr);

// One label -> one mesh. Returns false on error; empty mesh if label absent.
bool extract_label_mesh(const LabelVolume& labels, int label, Mesh& out,
                        const MeshOptions& opt, std::string* err = nullptr);

// All classes in cfg (except id 0) -> meshes with names/colors from cfg.
bool extract_all_meshes(const LabelVolume& labels, const TissueConfig& cfg,
                        std::vector<Mesh>& out, const MeshOptions& opt,
                        std::string* log = nullptr, std::string* err = nullptr);
// Same; classes with mesh_field naming one of `fields` (case-insensitive) get a field mesh
// (extract_field_mesh, iso = the class's mesh_iso or the field's default, dilation mesh_dilate);
// classes whose field is not available fall back to the label mesh (logged).
bool extract_all_meshes(const LabelVolume& labels, const TissueConfig& cfg, std::vector<Mesh>& out,
                        const MeshOptions& opt, const std::vector<MeshField>* fields, std::string* log,
                        std::string* err);

// ---- building blocks (exposed for tests / bench)
// Marching cubes on a scalar field (x fastest). Vertices are welded (one per crossing grid
// edge, ordered by (k,j,i,axis)); triangles wind counter-clockwise seen from the side where
// field < iso (outward normals for "inside = field >= iso"). Vertex coordinates are in
// grid index units. CPU and GPU paths yield identical output.
bool marching_cubes_field(const std::vector<float>& field, int nx, int ny, int nz, float iso, bool useGpu,
                          std::vector<float>& verts, std::vector<uint32_t>& idx, bool* usedGpu = nullptr,
                          ThreadPool* pool = nullptr);
// Classic 256x16 triangle table (int8, -1 terminated), generated at start-up.
const int8_t* marching_cubes_table();
void mesh_taubin_smooth(Mesh& m, int iterations, float lambda, float mu, ThreadPool* pool = nullptr);
// Taubin smoothing that keeps the vertices with locked[v] != 0 fixed (locked.size() == vertexCount()).
void mesh_taubin_smooth_locked(Mesh& m, int iterations, float lambda, float mu, const std::vector<uint8_t>& locked,
                               ThreadPool* pool = nullptr);
void mesh_decimate_qem(Mesh& m, float keepRatio);
void mesh_compute_normals(Mesh& m);
// Drop connected components with fewer than minTriangles triangles.
void mesh_remove_small_components(Mesh& m, int minTriangles);
// Edge statistics: every undirected edge used by exactly two triangles with opposite
// direction => closed, consistently oriented 2-manifold.
struct MeshTopology {
    size_t edges = 0, openEdges = 0, nonManifoldEdges = 0, inconsistentEdges = 0;
    bool closedManifold() const { return openEdges == 0 && nonManifoldEdges == 0 && inconsistentEdges == 0; }
};
MeshTopology mesh_topology(const Mesh& m);
double mesh_signed_volume(const Mesh& m);  // in input units^3 (mm^3 for LPS meshes)

bool write_glb(const std::string& path, const std::vector<Mesh>& meshes, std::string* err = nullptr);
bool write_ply(const std::string& path, const std::vector<Mesh>& meshes, bool binary = true,
               std::string* err = nullptr);
bool write_obj(const std::string& path, const std::vector<Mesh>& meshes, std::string* err = nullptr);  // + .mtl
bool write_stl(const std::string& path, const Mesh& mesh, std::string* err = nullptr);
// Reads .glb/.gltf (cgltf), .ply (ours + generic ascii/binary), .obj, .stl into LPS mm.
bool read_mesh_any(const std::string& path, std::vector<Mesh>& out, std::string* err = nullptr);

}  // namespace dicom
