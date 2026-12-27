// vol_morph.h - array-level volume building blocks shared by the CT bone field (ct_bone),
// MRI bone detection (mr_bone) and the isolation tools (isolate):
//   * separable 1-D Gaussian (NaN-aware normalized convolution, double accumulation) and
//     van Herk / Gil-Werman running max/min (O(1) per voxel, independent of the radius);
//   * exact anisotropic Euclidean distance transform (Felzenszwalb-Huttenlocher);
//   * run-based connected-component labelling (6/18/26), scanline flood fill;
//   * hole filling (3-D and per-slice 2-D), dilation/erosion by a radius in mm,
//     2x2x2 box opening, competitive geodesic reconstruction (Dial's bucket queue).
//
// All arrays are x-fastest (index = (k*ny + j)*nx + i), like Volume<T>. Every function is
// deterministic: the result does not depend on the number of threads.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace dicom {

class ThreadPool;

namespace vm {

struct Dims {
    int nx = 0, ny = 0, nz = 0;
    Dims() {}
    Dims(int x, int y, int z) : nx(x), ny(y), nz(z) {}
    size_t n() const { return (size_t)nx * ny * nz; }
    size_t idx(int i, int j, int k) const { return ((size_t)k * ny + j) * nx + i; }
    int dim(int a) const { return a == 0 ? nx : (a == 1 ? ny : nz); }
};

// ---------------------------------------------------------------- 1-D filters
enum class Boundary { Nearest, Reflect };  // scipy.ndimage modes "nearest" and "reflect"

// Gaussian taps as scipy.ndimage.gaussian_filter1d (truncate 4): radius int(4 sigma + 0.5),
// weights exp(-x^2 / 2 sigma^2) normalized to sum 1. sigma <= 0 -> {1}.
std::vector<double> gauss_kernel(double sigmaVox, double truncate = 4.0);

// Correlate along one axis (0 = x, 1 = y, 2 = z) with the (odd-length, symmetric) taps w.
// NaN-aware: out = sum(w v) / sum(w) over the finite samples of the window (double
// accumulation, taps visited from -R to +R); NaN when no sample is finite. src != dst.
void gauss_axis(const float* src, float* dst, const Dims& d, int axis, const std::vector<double>& w,
                Boundary b, ThreadPool* pool);
// Separable Gaussian with sigma in voxels per axis (x, y, z); in place (uses a temp buffer).
void gauss_separable(std::vector<float>& a, const Dims& d, const double sigmaVox[3], Boundary b,
                     ThreadPool* pool);

// Running max (isMax) or min over the window [x - r, x + r] along one axis, clipped to the
// array (equivalent to scipy maximum_filter1d(size = 2r+1, mode = "nearest")). van Herk /
// Gil-Werman: 3 comparisons per sample independent of r. NaN samples are ignored; NaN out
// when the whole window is NaN. src != dst.
void minmax_axis(const float* src, float* dst, const Dims& d, int axis, int r, bool isMax, ThreadPool* pool);

// ---------------------------------------------------------------- distance transform
// Squared Euclidean distance (mm^2) from every voxel to the nearest voxel with feature != 0
// (voxels outside the volume are not features). sp = voxel size (mm) per axis. Voxels with
// no feature anywhere get kEdtInf.
constexpr float kEdtInf = 1e30f;
void edt_sq(const uint8_t* feature, const Dims& d, const double sp[3], std::vector<float>& out,
            ThreadPool* pool);

// ---------------------------------------------------------------- components
// Connected components of mask != 0. conn = 6, 18 or 26. labels: 0 background, 1..n.
// Components are numbered in raster order of their first voxel. sizes (optional) gets the
// voxel count per label (sizes[0] = 0). Returns n.
int label_components(const uint8_t* mask, const Dims& d, int conn, std::vector<int32_t>& labels,
                     std::vector<int64_t>* sizes, ThreadPool* pool);

// Scanline flood fill through voxels with mask != 0 that are not yet marked in out, starting
// from the given seed voxels (ignored when not in the mask). Marks reached voxels with
// out = mark. Returns the number of voxels newly marked. bbox (optional, 6 ints
// i0,j0,k0,i1,j1,k1 inclusive) receives the bounding box of the newly marked voxels.
size_t flood_fill(const uint8_t* mask, const Dims& d, int conn, const std::vector<size_t>& seeds,
                  uint8_t* out, uint8_t mark = 1, int* bbox = nullptr);

// Fill cavities: voxels with m == 0 that are not 6-connected (through m == 0) to the volume
// border are set to 1. Returns the number of voxels filled.
size_t fill_holes_3d(uint8_t* m, const Dims& d, ThreadPool* pool);
// Same per slice orthogonal to `axis` (2-D, 4-connected background). Returns voxels filled.
size_t fill_holes_2d(uint8_t* m, const Dims& d, int axis, ThreadPool* pool);

// Ball (ellipsoid in voxels) dilation / erosion with radius r mm via the EDT.
// dilate: out = 1 where the distance to the nearest in-voxel is <= r.
// erode: out = 1 where in != 0 and every voxel within r is in (volume border is not
// background, so structures cut by the field of view are not eroded from the cut).
void dilate_mm(const uint8_t* in, const Dims& d, const double sp[3], double r, std::vector<uint8_t>& out,
               ThreadPool* pool);
void erode_mm(const uint8_t* in, const Dims& d, const double sp[3], double r, std::vector<uint8_t>& out,
              ThreadPool* pool);
// Morphological opening with a 2x2x2 cube: removes parts thinner than 2 voxels.
void open_box2(std::vector<uint8_t>& m, const Dims& d, ThreadPool* pool);

// Competitive geodesic reconstruction: every voxel with mask != 0 that is connected (conn)
// to a seed voxel (seedLabel != 0, must lie in the mask) gets the label of the seed whose
// geodesic distance (path length in mm through the mask, steps between conn-neighbours
// weighted by their Euclidean length) is smallest; ties go to the smaller label. Voxels not
// reachable keep 0. labels is resized to d.n(). Dial's bucket queue, O(n).
void competitive_reconstruct(const uint8_t* mask, const Dims& d, const double sp[3], int conn,
                             const std::vector<int32_t>& seedLabel, std::vector<int32_t>& labels);

// Neighbour offsets for conn = 6/18/26 (dx,dy,dz triples); returns the count.
int neighbour_offsets(int conn, int off[26][3]);

}  // namespace vm
}  // namespace dicom
