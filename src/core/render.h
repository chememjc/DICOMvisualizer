// render.h - CPU multiplanar reformatting (MPR) and figure image generation.
// Used by `dicomproc render` to produce reproducible report figures. Every image written
// gets a JSON sidecar with the exact plane geometry, window/level and source volume.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "tissue.h"
#include "vec.h"
#include "volume.h"

namespace dicom {

// An oriented sampling plane in LPS world mm.
struct Plane {
    Vec3 center;        // world point at image centre
    Vec3 u, v;          // in-plane unit axes (u = image +x / columns, v = image +y / rows down)
    double width = 200, height = 200;  // mm
    double pixel = 0.5; // mm per output pixel
    double slab = 0;    // slab thickness mm (0 = single plane); combined by slabMode
    enum SlabMode { MEAN, MIP, MINIP } slabMode = MEAN;
};

// Convenience constructors: standard planes through a world point (radiological display
// conventions: axial viewed from feet, patient left on image right; sagittal anterior on
// image left; coronal patient left on image right).
Plane plane_axial(const Vec3& c, double w, double h, double pixel);
Plane plane_sagittal(const Vec3& c, double w, double h, double pixel);
Plane plane_coronal(const Vec3& c, double w, double h, double pixel);
// Oblique plane from a normal and an approximate "up" vector.
Plane plane_oblique(const Vec3& c, const Vec3& normal, const Vec3& upHint, double w, double h,
                    double pixel);

enum Interp { NEAREST, LINEAR, CUBIC };

// Sample a scalar volume on a plane -> float image (row-major, h rows x w cols). NaN outside.
bool sample_plane(const VolumeF& vol, const Plane& p, Interp interp, std::vector<float>& img,
                  int& w, int& h);
bool sample_plane_labels(const LabelVolume& lab, const Plane& p, std::vector<uint8_t>& img,
                         int& w, int& h);

// Curved planar reformat along a polyline (e.g. the canal centreline) in world mm.
bool sample_curved(const VolumeF& vol, const std::vector<Vec3>& path, const Vec3& lateral,
                   double halfWidthMm, double pixel, Interp interp, std::vector<float>& img,
                   int& w, int& h);

struct RGBImage {
    int w = 0, h = 0;
    std::vector<uint8_t> rgb;  // w*h*3
};

// Window/level to 8-bit gray; NaN -> black.
void window_to_rgb(const std::vector<float>& img, int w, int h, double center, double width,
                   RGBImage& out);
// Auto window from percentiles of finite values.
void auto_window(const std::vector<float>& img, double pLo, double pHi, double& center,
                 double& width);
// Alpha-blend label colors from cfg onto an RGB image (opacity scaled by alpha).
void overlay_labels(RGBImage& img, const std::vector<uint8_t>& lab, const TissueConfig& cfg,
                    float alpha, bool outlinesOnly);

bool write_png(const std::string& path, const RGBImage& img, std::string* err = nullptr);
bool write_png_gray16(const std::string& path, const std::vector<uint16_t>& px, int w, int h,
                      std::string* err = nullptr);


// ---------------------------------------------------------------------------------------
// Additions (not part of the original contract)
//
// Display conventions (LPS world, +x patient left, +y posterior, +z superior):
//   axial    u=(1,0,0)  v=(0,1,0)   patient left on image right, anterior up
//   sagittal u=(0,1,0)  v=(0,0,-1)  anterior on image left, superior up
//   coronal  u=(1,0,0)  v=(0,0,-1)  patient left on image right, superior up
// Continuous image coordinates (x right, y down) have the top-left image corner at
// (0,0); pixel (c,r) has its centre at (c+0.5, r+0.5). World position of image point
// (x,y): center + u*(x - w/2)*pixel + v*(y - h/2)*pixel.
// ---------------------------------------------------------------------------------------
Vec3 plane_normal(const Plane& p);  // u x v (unit)
Vec3 plane_pixel_to_world(const Plane& p, int w, int h, double x, double y);
void plane_world_to_pixel(const Plane& p, int w, int h, const Vec3& world, double& x, double& y);
// Number of pixels of a plane (round(width/pixel), at least 1).
void plane_dims(const Plane& p, int& w, int& h);
// Oblique plane whose normal sign is canonicalised for radiological display (dominant
// axis: x -> -x, y -> +y, z -> +z), up hint optional (zero vector = automatic).
Plane plane_oblique_radiological(const Vec3& c, const Vec3& normal, const Vec3& upHint, double w,
                                 double h, double pixel);
// Plane through three points (centre = centroid), radiological sign convention.
Plane plane_three_points(const Vec3& a, const Vec3& b, const Vec3& c, double w, double h,
                         double pixel);
// Native plane of slice k of a stack: u = column direction (i), v = row direction (j),
// size nx*sx by ny*sy, pixel = in-plane spacing (min of both).
Plane plane_native_slice(const VolumeF& vol, int k);
// Enlarge/shift a plane (width,height,center in-plane) so it covers the whole volume.
void fit_plane_to_volume(const Volume<float>& vol, Plane& p);
// Anatomical letter(s) of the direction d (LPS): "L","R","A","P","S","I", combined for
// oblique directions (e.g. "AS") when the second component exceeds 0.35.
std::string direction_letters(const Vec3& d);

// Curved reformat with full geometry: per column the world centre, unit tangent and unit
// lateral (image +y direction). Image column c is at arclength L/2+(c+0.5-w/2)*pixel.
struct CurvedGeometry {
    int w = 0, h = 0;
    double pixel = 0, length = 0, halfWidth = 0;
    std::vector<Vec3> center, tangent, lateral;  // size w
};
bool curved_geometry(const std::vector<Vec3>& path, const Vec3& lateral, double halfWidthMm,
                     double pixel, CurvedGeometry& g);
bool sample_curved_geom(const VolumeF& vol, const CurvedGeometry& g, Interp interp,
                        std::vector<float>& img);
bool sample_curved_labels(const LabelVolume& lab, const CurvedGeometry& g,
                          std::vector<uint8_t>& img);

// Drawing helpers on RGB images (5x7 embedded bitmap font, ASCII 32..126; lowercase is
// drawn as uppercase).
int text_width(const std::string& s, int scale);   // pixels
int text_height(int scale);                         // pixels
void draw_text(RGBImage& img, int x, int y, const std::string& s, int scale,
               const uint8_t color[3], bool outline = true);
void fill_rect(RGBImage& img, int x0, int y0, int x1, int y1, const uint8_t color[3],
               float alpha = 1.0f);
void blit(RGBImage& dst, const RGBImage& src, int x0, int y0);
// Resample by a real factor (bilinear up, area average down; nearest if nearest=true).
RGBImage rescale_rgb(const RGBImage& in, int outW, int outH, bool nearest);
// Float image -> upsample helper not needed; see rescale_rgb.

// Read PNG header (size and bit depth) without decoding; false if not a PNG.
bool read_png_header(const std::string& path, int& w, int& h, int& bitDepth, int& colorType);

}  // namespace dicom
