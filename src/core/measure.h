// measure.h - geometric and region-based measurements in world (LPS) mm.
// Every function returns the numeric result plus the geometry needed to draw it.
// No I/O here; the CLI (cmd_measure.cpp) maps JSON landmarks to these functions.
#pragma once
#include <string>
#include <utility>
#include <vector>

#include "render.h"
#include "vec.h"
#include "volume.h"

namespace dicom {

// Drawable primitive in world coordinates.
struct Geom {
    std::string kind;   // "point" | "line" | "polyline" | "polygon" | "circle"
    std::string role;   // e.g. "wall_line", "perpendicular", "contour", "height_ant", "roi"
    std::vector<Vec3> pts;  // point: 1; line: 2; polyline/polygon: n; circle: 1 (centre)
    double radius = 0;      // circle
    Vec3 normal;            // circle/polygon plane normal (informative)
};

struct Measurement {
    std::string name, type, unit;
    bool ok = true;
    std::string error;
    double value = 0;                                   // primary value (unit above)
    std::vector<std::pair<std::string, double>> values;  // secondary numeric results
    std::vector<std::pair<std::string, std::string>> strings;  // secondary text results
    std::string text;                                   // suggested label, e.g. "12.3 mm"
    Vec3 labelAt;                                       // suggested world position of the label
    std::vector<Geom> geom;

    double get(const std::string& key, double def = 0) const;
    void add(const std::string& key, double v) { values.push_back({key, v}); }
    void addStr(const std::string& key, const std::string& v) { strings.push_back({key, v}); }
    static Measurement failure(const std::string& type, const std::string& msg);
};

// ---- landmark based
Measurement measure_distance(const Vec3& p1, const Vec3& p2);
// Angle between two lines (a0-a1) and (b0-b1). value = acute angle between the (undirected)
// lines in [0,90]; "directed_deg" in [0,180] is the angle between the direction vectors.
// If planeNormal is non-zero, "signed_deg" is the signed directed angle about that normal.
Measurement measure_angle(const Vec3& a0, const Vec3& a1, const Vec3& b0, const Vec3& b1,
                          const Vec3& planeNormal = Vec3());
// Perpendicular distance of p from the infinite line a-b (foot point in geometry).
Measurement measure_point_line(const Vec3& p, const Vec3& a, const Vec3& b);
// Listhesis (translation of the upper vertebra relative to the lower one). The posterior
// wall line runs through lower_post_sup and lower_post_inf; translation = signed distance
// of upper_post_inf from that line (positive anterior: towards lower_ant_sup, i.e.
// anterolisthesis); depth = |lower_post_sup - lower_ant_sup|. value = percent slip
// (Meyerding: I <25, II 25-50, III 50-75, IV 75-100, V >100).
Measurement measure_listhesis(const Vec3& upper_post_inf, const Vec3& lower_post_sup,
                              const Vec3& lower_post_inf, const Vec3& lower_ant_sup);
// Disc height index: mean of anterior, middle, posterior heights divided by the AP depth
// of the adjacent vertebral body (depth defaults to the lower endplate depth).
// middle height = distance between the midpoints of the two endplate segments.
Measurement measure_dhi(const Vec3& upper_ant_inf, const Vec3& upper_post_inf,
                        const Vec3& lower_ant_sup, const Vec3& lower_post_sup, double depthMm = 0);
// Area of a (nearly) planar polygon in 3D (Newell vector).
Measurement measure_polygon_area(const std::vector<Vec3>& pts);

// ---- region based
struct CsaOptions {
    double windowMm = 25;        // analysis radius around the seed
    double pixel = 0.25;         // plane sampling (mm)
    bool hasLo = false, hasHi = false;
    double lo = 0, hi = 0;       // explicit intensity range [lo,hi] (open ended if unset)
    bool hasThreshold = false;   // single threshold (use with mode)
    double threshold = 0;
    double fracOfSeed = 0;       // >0: threshold = frac * local mean at the seed (mode above)
    enum Mode { AUTO, ABOVE, BELOW } mode = AUTO;  // AUTO: side containing the seed
    bool fillHoles = true;       // include enclosed dark structures (cauda equina roots)
    double openMm = 0;           // morphological opening radius (cuts thin leaks), 0 = off
    double snapMm = 2.0;         // move the seed to the nearest qualifying pixel within this
    Interp interp = LINEAR;
};
// Cross-sectional area of the connected region around seed in the given plane (the plane
// orientation and through-plane position are used; its in-plane size is ignored).
// value = area mm2. Extra values: pixels, threshold, equivalent_diameter, perimeter,
// extent_u, extent_v, centroid via geometry "centroid" point.
Measurement measure_csa(const VolumeF& vol, const Plane& plane, const Vec3& seed,
                        const CsaOptions& opt);

struct RoiSpec {
    Plane plane;                 // orientation and through-plane position
    bool circle = true;
    Vec3 center;                 // circle centre (projected on the plane)
    double radius = 3;           // mm
    std::vector<Vec3> polygon;   // polygon vertices (projected on the plane)
    double pixel = 0;            // sampling pixel (0 = half the smallest voxel spacing)
    Interp interp = LINEAR;
};
// value = mean. Extra values: sd (sample), median, min, max, n, area_mm2.
Measurement measure_roi(const VolumeF& vol, const RoiSpec& roi);
// Signal intensity ratio of two ROI measurements; stat = "mean" or "median".
Measurement measure_ratio(const Measurement& roi1, const Measurement& roi2,
                          const std::string& stat = "mean");

// ---- profile / peak helpers
// Width of a structure along the line p1-p2 from an intensity profile (linear interpolation,
// step = half the smallest voxel spacing). The profile must start and end outside the structure.
// dark=true: the structure is a minimum (flow void, lumen); false: a maximum.
// Reference level of the surroundings = median of the first and last 20% of the samples;
// extremum level = min/max of the 3-sample smoothed profile; the edges are the 50% crossings
// nearest to the extremum on each side. value = width mm; geometry = caliper line between edges.
Measurement measure_profile_width(const VolumeF& vol, const Vec3& p1, const Vec3& p2, bool dark,
                                  double fraction = 0.5);
// Location of the extremum of the 3x3x3-voxel-smoothed intensity inside a sphere.
// value = intensity at the extremum; geometry point "peak". find_max=false searches the minimum.
// If slabMm > 0 only voxels within +-slabMm/2 of the plane through center with the given
// normal are considered (peak restricted to an oblique plane).
Measurement measure_peak(const VolumeF& vol, const Vec3& center, double radiusMm, bool findMax,
                         const Vec3& normal = Vec3(), double slabMm = 0);

// Radial edge detection around a centre in a plane (normal defaults to +z): for nAngles
// directions the profile from the centre out to radiusMm is analysed; the edge is the first
// crossing of fraction between the core level (median of the first 3 mm) and the surround
// (median of the outer 25%) that stays beyond the level for at least minRunMm (ignores flow
// artefacts inside a lumen). Directions without enough contrast are rejected. The valid edge
// points are fitted with a circle (algebraic least squares). value = fitted diameter (mm);
// geometry: "edge_points" polyline, "fit_circle" circle.
Measurement measure_radial_edges(const VolumeF& vol, const Vec3& center, const Vec3& normal,
                                 double radiusMm, int nAngles, bool dark, double fraction = 0.5,
                                 double minRunMm = 1.5);

// Otsu threshold of finite values (256 bins). Returns false if degenerate.
bool otsu_threshold(const std::vector<float>& v, double& thr);

}  // namespace dicom
