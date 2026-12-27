// volume.h - 3D volume container with voxel->LPS-world affine, NIfTI / NRRD I/O.
//
// Conventions: voxel index (i,j,k) with i fastest (x), world coordinates are DICOM
// patient coordinates LPS (mm). ijk2lps maps [i,j,k,1] to [x,y,z,1]. NIfTI is RAS, so
// files are written with the first two rows of the affine negated (and the reverse
// on reading).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "vec.h"

namespace dicom {

template <class T>
struct Volume {
    int nx = 0, ny = 0, nz = 0;
    std::vector<T> data;
    Mat4 ijk2lps;

    Volume() {}
    Volume(int nx_, int ny_, int nz_, T v = T()) { resize(nx_, ny_, nz_, v); }
    void resize(int nx_, int ny_, int nz_, T v = T()) {
        nx = nx_;
        ny = ny_;
        nz = nz_;
        data.assign((size_t)nx * ny * nz, v);
    }
    size_t size() const { return data.size(); }
    bool empty() const { return data.empty(); }
    size_t index(int i, int j, int k) const { return ((size_t)k * ny + j) * nx + i; }
    T& at(int i, int j, int k) { return data[index(i, j, k)]; }
    const T& at(int i, int j, int k) const { return data[index(i, j, k)]; }
    bool inside(int i, int j, int k) const { return i >= 0 && j >= 0 && k >= 0 && i < nx && j < ny && k < nz; }

    // Voxel size in mm (column norms of the affine).
    Vec3 spacing() const {
        return Vec3(ijk2lps.col(0).norm(), ijk2lps.col(1).norm(), ijk2lps.col(2).norm());
    }
    Vec3 indexToWorld(const Vec3& ijk) const { return ijk2lps.apply(ijk); }
    Mat4 lps2ijk() const { return ijk2lps.inverse(); }
    // For repeated use prefer caching lps2ijk().
    Vec3 worldToIndex(const Vec3& lps) const { return ijk2lps.inverse().apply(lps); }
    // Trilinear sample at continuous index (outside -> 0).
    double sampleLinear(const Vec3& ijk) const {
        double fx = std::floor(ijk.x), fy = std::floor(ijk.y), fz = std::floor(ijk.z);
        int x0 = (int)fx, y0 = (int)fy, z0 = (int)fz;
        double tx = ijk.x - fx, ty = ijk.y - fy, tz = ijk.z - fz;
        double s = 0;
        for (int dz = 0; dz < 2; dz++)
            for (int dy = 0; dy < 2; dy++)
                for (int dx = 0; dx < 2; dx++) {
                    int x = x0 + dx, y = y0 + dy, z = z0 + dz;
                    if (!inside(x, y, z)) continue;
                    double wgt = (dx ? tx : 1 - tx) * (dy ? ty : 1 - ty) * (dz ? tz : 1 - tz);
                    s += wgt * (double)at(x, y, z);
                }
        return s;
    }
};

typedef Volume<float> VolumeF;
typedef Volume<uint8_t> LabelVolume;

// Same geometry as ref, all zero labels.
template <class T>
LabelVolume make_label_like(const Volume<T>& ref) {
    LabelVolume l(ref.nx, ref.ny, ref.nz, 0);
    l.ijk2lps = ref.ijk2lps;
    return l;
}
// Voxel counts per label value 0..255.
std::vector<size_t> label_histogram(const LabelVolume& l);
// Volume in mm^3 of voxels with the given label.
double label_volume_mm3(const LabelVolume& l, int label);

// ---- NIfTI-1 (single file). .nii or .nii.gz (decided by extension on write; gz
// detected by content on read). Both qform and sform are written. T in {float,
// int16_t, uint8_t, uint16_t, int32_t}; on read any stored datatype is converted
// (scl_slope/scl_inter applied).
template <class T>
bool write_nifti(const std::string& path, const Volume<T>& v, std::string* err = nullptr);
template <class T>
bool read_nifti(const std::string& path, Volume<T>& v, std::string* err = nullptr);

// ---- NRRD (NRRD0004), space: left-posterior-superior. gzip encoding or raw.
template <class T>
bool write_nrrd(const std::string& path, const Volume<T>& v, std::string* err = nullptr,
                bool gzip = true);
template <class T>
bool read_nrrd(const std::string& path, Volume<T>& v, std::string* err = nullptr);

// Format chosen by extension: .nii, .nii.gz, .nrrd (gzip encoded), .nhdr/.nrrd read only.
template <class T>
bool write_volume(const std::string& path, const Volume<T>& v, std::string* err = nullptr);
template <class T>
bool read_volume(const std::string& path, Volume<T>& v, std::string* err = nullptr);

// NIfTI sform helpers (exposed for tests): LPS affine <-> RAS affine.
Mat4 lps_to_ras(const Mat4& m);
inline Mat4 ras_to_lps(const Mat4& m) { return lps_to_ras(m); }  // the flip is an involution

}  // namespace dicom
