// isolate.h - isolation tools on label volumes (docs/isolation.md):
//   (1) connected component from a seed voxel (6/18/26-connectivity) restricted to a set of
//       classes, with an optional erosion split that cuts thin bridges;
//   (2) ROI crop box (voxel or LPS mm corners, axis-aligned in voxel space) -> mask / crop;
//   (3) island removal per class (components below N mm^3 -> majority neighbour or 0);
//   (4) hole filling per class (3-D and/or per-slice 2-D);
//   (5) LabelEdits: paint/erase brush layer with undo/redo (sparse diffs), save/load
//       (compact binary or NIfTI, each with a JSON sidecar) and merge into a LabelVolume.
// All operations are CPU, linear in the number of voxels touched, deterministic.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "volume.h"

namespace dicom {

class ThreadPool;

// Set of class ids (0..255).
struct ClassSelection {
    std::array<bool, 256> on{};
    ClassSelection() {}
    static ClassSelection all_nonzero() {
        ClassSelection s;
        for (int i = 1; i < 256; i++) s.on[i] = true;
        return s;
    }
    static ClassSelection of(std::initializer_list<int> ids) {
        ClassSelection s;
        for (int i : ids)
            if (i >= 0 && i < 256) s.on[i] = true;
        return s;
    }
    void add(int id) {
        if (id >= 0 && id < 256) on[id] = true;
    }
    bool operator()(uint8_t v) const { return on[v]; }
    bool empty() const {
        for (bool b : on)
            if (b) return false;
        return true;
    }
};

// ---------------------------------------------------------------- (1) seed component
struct IsolateOptions {
    int connectivity = 26;   // 6, 18 or 26
    double erodeMm = 0.0;    // > 0: erosion split radius (ellipsoid in voxels per spacing)
};

struct IsolateResult {
    bool ok = false;
    std::string message;
    size_t voxels = 0;           // voxels in the output mask
    double volumeMm3 = 0;
    size_t plainVoxels = 0;      // component of the seed without split
    bool splitApplied = false;   // erosion split was used and changed the result
    int erodedComponents = 0;    // eroded components found inside the plain component
    bool seedMoved = false;      // seed eroded away; nearest surviving voxel used
    int seedUsed[3] = {0, 0, 0};
    int bbox[6] = {0, 0, 0, -1, -1, -1};  // of the output (i0,j0,k0,i1,j1,k1 inclusive)
    double seconds = 0;
};

// outMask gets the geometry of labels, 1 = isolated structure. Without erosion this is the
// component of the seed in {labels in sel}. With erodeMm > 0: the selection is eroded by
// the ellipsoid of radius erodeMm (mm per axis); the seed's component of the eroded mask is
// taken (if the seed was eroded away, the nearest surviving voxel of the plain component
// within erodeMm is used; if there is none the plain component is returned); then it is
// reconstructed by competitive geodesic growth inside the plain component: every voxel goes
// to the eroded component it is geodesically closest to, so thin bridges (thinner than
// 2 * erodeMm) are cut where the two fronts meet.
bool isolate_component(const LabelVolume& labels, const ClassSelection& sel, const int seed[3],
                       const IsolateOptions& opt, LabelVolume& outMask, IsolateResult* res = nullptr,
                       ThreadPool* pool = nullptr);

// ---------------------------------------------------------------- (2) ROI box
struct VoxelBox {
    int lo[3] = {0, 0, 0};   // inclusive
    int hi[3] = {0, 0, 0};   // exclusive
    bool empty() const { return hi[0] <= lo[0] || hi[1] <= lo[1] || hi[2] <= lo[2]; }
    size_t voxels() const {
        return empty() ? 0 : (size_t)(hi[0] - lo[0]) * (hi[1] - lo[1]) * (hi[2] - lo[2]);
    }
};
// Box from two opposite corners in continuous voxel coordinates: every voxel whose centre
// lies inside [min, max] per axis, clipped to the grid.
VoxelBox roi_box_from_voxels(const Vec3& a, const Vec3& b, int nx, int ny, int nz);
// Box from two opposite LPS corners (mm): the 8 corners of the LPS box are mapped to voxel
// space, their per-axis min/max is taken (axis-aligned in voxel space).
VoxelBox roi_box_from_lps(const Vec3& a, const Vec3& b, const Mat4& ijk2lps, int nx, int ny, int nz);
// Mask (1 inside) with the geometry of ref.
LabelVolume roi_mask(const LabelVolume& ref, const VoxelBox& box);
// Set every voxel outside the box to outsideValue. Returns voxels changed.
size_t roi_apply(LabelVolume& labels, const VoxelBox& box, uint8_t outsideValue = 0);
// Crop to the box; the affine is shifted so world positions are preserved.
template <class T>
Volume<T> roi_crop(const Volume<T>& v, const VoxelBox& box) {
    Volume<T> o;
    if (box.empty()) return o;
    o.resize(box.hi[0] - box.lo[0], box.hi[1] - box.lo[1], box.hi[2] - box.lo[2]);
    o.ijk2lps = v.ijk2lps;
    Vec3 origin = v.ijk2lps.apply(Vec3(box.lo[0], box.lo[1], box.lo[2]));
    o.ijk2lps.m[0][3] = origin.x;
    o.ijk2lps.m[1][3] = origin.y;
    o.ijk2lps.m[2][3] = origin.z;
    for (int k = 0; k < o.nz; k++)
        for (int j = 0; j < o.ny; j++)
            for (int i = 0; i < o.nx; i++) o.at(i, j, k) = v.at(box.lo[0] + i, box.lo[1] + j, box.lo[2] + k);
    return o;
}

// ---------------------------------------------------------------- (3) islands
struct IslandOptions {
    double minMm3 = 10.0;           // components strictly smaller than this are removed
    int connectivity = 6;
    bool reassignToNeighbour = true;  // true: majority label of the face neighbours; false: 0
};
struct IslandReport {
    size_t componentsRemoved = 0, voxelsChanged = 0;
};
IslandReport remove_islands(LabelVolume& labels, const ClassSelection& sel, const IslandOptions& opt = IslandOptions(),
                            ThreadPool* pool = nullptr);

// ---------------------------------------------------------------- (4) holes
struct HoleFillOptions {
    bool fill3d = true;             // cavities not connected to the volume border (6-conn background)
    bool perSlice2d = false;        // also fill per slice (4-conn background in the slice plane)
    int sliceAxis = 2;              // 0/1/2 = slices orthogonal to i/j/k; -1 = all three
    bool overwriteOtherClasses = false;  // false: only background (0) voxels of a hole are filled
};
// Per selected class. Returns the number of voxels relabelled.
size_t fill_holes_per_class(LabelVolume& labels, const ClassSelection& sel,
                            const HoleFillOptions& opt = HoleFillOptions(), ThreadPool* pool = nullptr);

// ---------------------------------------------------------------- (5) edit layer
enum class BrushShape { Sphere, Disc };
enum class BrushMode { Paint, EraseToBackground, EraseToPrevious };

struct Brush {
    Vec3 center;                    // voxel coordinates (continuous)
    double radiusMm = 2.0;
    BrushShape shape = BrushShape::Sphere;
    Vec3 planeNormal = Vec3(0, 0, 1);  // LPS normal of the disc plane (Disc only)
    BrushMode mode = BrushMode::Paint;
    uint8_t label = 1;              // Paint label
    bool restrict = false;          // only voxels whose current label is in restrictTo
    ClassSelection restrictTo;
};

// Sparse overlay of edited voxels on top of a base label volume. "Previous" means the base
// label (the overlay entry is removed). Every apply_brush is one undo step unless it is
// inside begin_stroke()/end_stroke(), which groups dabs into one step.
class LabelEdits {
public:
    LabelEdits() {}
    explicit LabelEdits(const LabelVolume& geometryRef) { reset(geometryRef); }
    void reset(const LabelVolume& geometryRef);  // geometry only; clears edits and history
    void reset(int nx, int ny, int nz, const Mat4& ijk2lps);
    bool compatible(const LabelVolume& v) const { return v.nx == nx_ && v.ny == ny_ && v.nz == nz_; }

    // Returns the number of voxels whose effective label changed.
    size_t apply_brush(const LabelVolume& base, const Brush& b);
    // Make the effective labels equal to target (same geometry) as one undo step (e.g. after
    // island removal or hole filling on merged(base)). Returns the voxels changed.
    size_t apply_volume(const LabelVolume& base, const LabelVolume& target);
    void begin_stroke();
    void end_stroke();

    bool undo();
    bool redo();
    size_t undo_depth() const { return undo_.size(); }
    size_t redo_depth() const { return redo_.size(); }

    int label_at(const LabelVolume& base, size_t idx) const {
        auto it = ov_.find(idx);
        return it != ov_.end() ? it->second : base.data[idx];
    }
    size_t edited_count() const { return ov_.size(); }
    void clear();  // drop edits and history

    void merge_into(LabelVolume& labels) const;          // write the overlay into labels
    LabelVolume merged(const LabelVolume& base) const;   // copy of base with the overlay

    // Save/load. Extension .nii / .nii.gz: uint16 volume, value = label + 1 for edited voxels,
    // 0 = not edited. Anything else: compact binary (gzip, "DVLEDIT1", varint delta indices).
    // Both write a JSON sidecar <path>.json (format, version, dims, counts; no patient data).
    // History (undo/redo) is not saved; load clears it.
    bool save(const std::string& path, std::string* err = nullptr) const;
    bool load(const std::string& path, std::string* err = nullptr);

    int nx() const { return nx_; }
    int ny() const { return ny_; }
    int nz() const { return nz_; }

private:
    struct Change {
        uint64_t idx;
        int16_t before, after;  // -1 = no overlay entry
    };
    void set_state(uint64_t idx, int16_t s);
    int16_t state(uint64_t idx) const {
        auto it = ov_.find(idx);
        return it != ov_.end() ? (int16_t)it->second : (int16_t)-1;
    }
    void record(uint64_t idx, int16_t before, int16_t after);
    void commit_pending();

    int nx_ = 0, ny_ = 0, nz_ = 0;
    Mat4 ijk2lps_;
    std::unordered_map<uint64_t, uint8_t> ov_;
    std::vector<std::vector<Change>> undo_, redo_;
    bool inStroke_ = false;
    std::vector<Change> pending_;
    std::unordered_map<uint64_t, size_t> pendingPos_;
};

}  // namespace dicom
