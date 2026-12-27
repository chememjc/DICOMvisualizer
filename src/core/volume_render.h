// volume_render.h - multithreaded CPU volume ray caster and the transfer-function (TF)
// definitions shared with the viewer's GLSL ray marcher (which mirrors the equations
// below; see docs/image_export.md, "Volume rendering").
//
// Modes
//   Intensity  1-D TF on the scalar volume: colour = ramp(window), opacity = linear ramp
//              between opacityLo and opacityHi (0 below, opacityMax above).
//   Label      classified rendering of a LabelVolume: every voxel is pre-classified with
//              its label's RGBA (invisible labels -> 0), opacity-weighted colours and
//              opacities are interpolated trilinearly (smooth surfaces without staircase).
//   MIP        maximum intensity projection of the scalar volume through the window ramp.
// Opacity correction: TF opacities are per opacityUnitMm of path length; a sample that
// represents a segment of length s gets alpha = 1 - (1 - a)^(s / opacityUnitMm).
// Compositing: front to back, premultiplied: C += (1 - A) a c, A += (1 - A) a.
// Shading (optional): Blinn-Phong head light, two-sided, normal = -gradient (scalar volume
// or the interpolated label opacity), applied where the gradient is non-zero.
// Geometry: the volume occupies voxel cells [-0.5, n - 0.5] in index space, sampled with
// clamp-to-edge trilinear interpolation. The step is given in voxels (index-space length).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "image_io.h"
#include "json.h"
#include "vec.h"
#include "volume.h"

namespace dicom {

enum class VRMode { Intensity, Label, MIP };
enum class VRGradient { Scalar, LabelOpacity };

const char* vr_mode_name(VRMode m);  // "intensity", "label", "mip"

struct ColorStop {
    float pos = 0;                    // 0..1 across the window
    uint8_t rgb[3] = {0, 0, 0};
};

struct IntensityTF {
    double windowCenter = 400, windowWidth = 1500;  // colour ramp over [c - w/2, c + w/2]
    std::vector<ColorStop> colors;                   // empty: gray ramp black -> white
    double opacityLo = 200, opacityHi = 1000;        // linear opacity ramp
    float opacityMax = 0.8f;                         // opacity per opacityUnitMm above hi
    // true: windowCenter, windowWidth, opacityLo and opacityHi are fractions of the robust
    // data range [p1, p99] of the scalar volume (resolved by tf_resolve_relative).
    bool relative = false;
};

struct LabelTF {
    int label = 0;
    uint8_t rgba[4] = {255, 255, 255, 255};  // alpha = opacity per opacityUnitMm
    bool visible = true;
};

struct TransferFunction {
    std::string name;
    VRMode mode = VRMode::Intensity;
    IntensityTF intensity;
    std::vector<LabelTF> labels;              // labels not listed are transparent
    float labelOpacityScale = 1.0f;           // global factor on label opacities
    float opacityUnitMm = 1.0f;
    bool shading = true;
    float ambient = 0.35f, diffuse = 0.65f, specular = 0.25f, shininess = 24.0f;
    VRGradient gradient = VRGradient::Scalar;

    // Intensity TF at value v: rgb in 0..1, rgba[3] = opacity per unit length (unscaled).
    void evalIntensity(double v, float rgba[4]) const;
    // Window ramp only (used by MIP): rgb 0..1.
    void evalColor(double v, float rgb[3]) const;
};

Json tf_to_json(const TransferFunction& tf);
bool tf_from_json(const Json& j, TransferFunction& tf, std::string* err = nullptr);
std::vector<std::string> tf_preset_names();     // ct_bone, ct_soft_tissue, ct_skin, ct_mip, mr_generic, mr_mip, label
bool tf_preset(const std::string& name, TransferFunction& tf);
// Robust percentiles p1 / p99 of a scalar volume (subsampled histogram).
void volume_robust_range(const VolumeF& v, double& p1, double& p99);
// Returns a copy with relative intensity values converted to data units.
TransferFunction tf_resolve_relative(const TransferFunction& tf, const VolumeF& v);
// Lookup tables for a GPU implementation: n RGBA entries (floats 0..1) sampling the
// intensity TF uniformly over [lo, hi] (entry i at lo + i (hi - lo) / (n - 1)), and the
// 256-entry label table (alpha already multiplied by labelOpacityScale, 0 if hidden).
void tf_intensity_lut(const TransferFunction& tf, double lo, double hi, int n, std::vector<float>& rgba);
void tf_label_lut(const TransferFunction& tf, std::vector<float>& rgba256);

struct VRCamera {
    bool perspective = false;
    Vec3 eye{0, -600, 0}, target{0, 0, 0}, up{0, 0, 1};  // LPS mm
    double fovYDeg = 30;                                   // perspective vertical field of view
    double orthoHeightMm = 300;                            // orthographic view height
};
// Camera frame: forward = normalize(target - eye), right = forward x up, up' = right x forward.
void vr_camera_basis(const VRCamera& c, Vec3& right, Vec3& up, Vec3& forward);
// Camera looking along viewDir (LPS) at the volume centre, sized so the whole volume fits.
VRCamera vr_camera_fit(const Mat4& ijk2lps, int nx, int ny, int nz, const Vec3& viewDir, const Vec3& up,
                       bool perspective, double aspect = 1.0, double margin = 1.05);

struct VRClipPlane {
    Vec3 point, normal;  // keeps points with (p - point) . normal >= 0
};
struct VROptions {
    int width = 512, height = 512;
    double stepVoxels = 0.5;
    bool earlyTermination = true;
    float terminationAlpha = 0.995f;
    bool jitter = true;                 // per-pixel start offset (deterministic hash)
    uint32_t jitterSeed = 1;
    uint8_t background[4] = {0, 0, 0, 0};  // alpha 0: transparent
    int threads = 0;                    // 0: all hardware threads
    int tileSize = 32;
    bool clipBox = false;
    Vec3 clipMin, clipMax;              // axis-aligned box in LPS mm
    std::vector<VRClipPlane> clipPlanes;  // at most 2 are used
};
struct VRStats {
    double seconds = 0;
    uint64_t samples = 0;
    int threads = 0;
};

// scalar: required for Intensity / MIP and for Label mode with VRGradient::Scalar shading;
// labels: required for Label mode (must have the scalar's dimensions when both are given).
// Output: RGBA8 (straight alpha), opt.width x opt.height.
bool render_volume(const VolumeF* scalar, const LabelVolume* labels, const TransferFunction& tf,
                   const VRCamera& cam, const VROptions& opt, Image& out, std::string* err = nullptr,
                   VRStats* stats = nullptr);

}  // namespace dicom
