// figure.h - figure layouts and CPU figure rendering shared by the viewer
// (File > Export view, export.figure) and the CLI (dicomproc figure, dicomproc render
// annotations).
//
// Layout JSON (saved by the viewer's figure builder, read by both):
//   {
//     "rows": 2, "cols": 2,                 0 = automatic near-square grid
//     "panel_size": [512, 512],             pixels per panel (before the figure compositor)
//     "gap": 8, "margin": 8,
//     "background": [0, 0, 0, 255],         alpha 0 = transparent figure
//     "title": "Lumbar spine",
//     "legend": "right",                    right | bottom | overlay | none
//     "legend_volumes": true,               volume (cm3) column in the legend
//     "font_scale": 1.0,
//     "orient": true, "scalebar": true,     annotations of the 2-D panels (3-D: orientation cube)
//     "panels": [
//       {"type": "3d", "title": "3D", "view": "anterior"},
//       {"type": "axial", "title": "Axial", "center": [x, y, z]},
//       {"type": "oblique", "center": [x, y, z], "normal": [nx, ny, nz], "up": [ux, uy, uz]}
//     ]
//   }
// Panel types: 3d, axial, coronal, sagittal, oblique. "center" (LPS mm) is optional (volume
// centre / the viewer's current plane centre); "fov" (mm) the panel height, default: fit.
// "view" (3d): anterior posterior left right superior inferior, or "current" (viewer).
// Compact form (viewer command / CLI): rows=2 cols=2 panels=3d,axial,coronal,sagittal
// titles=A,B,C,D (comma lists).
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "annotate.h"
#include "image_io.h"
#include "json.h"
#include "project.h"
#include "render.h"
#include "volume_render.h"

namespace dicom {

struct FigurePanelSpec {
    std::string type = "axial";      // 3d | axial | coronal | sagittal | oblique
    std::string title;
    bool hasCenter = false;
    Vec3 center;
    Vec3 normal{0, 0, 1}, up{0, 0, 0};  // oblique (up zero = automatic)
    std::string view;                // 3d: anterior ... | current (viewer) | "" (= anterior / current)
    double fovMm = 0;                // 0 = fit the volume
};

struct FigureSpec {
    int rows = 0, cols = 0;
    int panelW = 512, panelH = 512;
    int gap = 8, margin = 8;
    uint8_t background[4] = {0, 0, 0, 255};
    std::string title;
    std::string legend = "right";    // right | bottom | overlay | none
    bool legendVolumes = true;
    float fontScale = 1.f;
    bool orient = true, scalebar = true;
    std::vector<FigurePanelSpec> panels;
};

bool figure_panel_type_ok(const std::string& t);
bool figure_spec_from_json(const Json& j, FigureSpec& s, std::string* err = nullptr);
Json figure_spec_to_json(const FigureSpec& s);
bool load_figure_spec(const std::string& path, FigureSpec& s, std::string* err = nullptr);
bool save_figure_spec(const std::string& path, const FigureSpec& s, std::string* err = nullptr);
// key=value pairs (rows, cols, panels, titles, size=WxH, gap, margin, title, legend,
// volumes, transparent, orient, scalebar, font). Unknown keys are an error.
bool figure_spec_from_kv(const std::vector<std::pair<std::string, std::string>>& kv, FigureSpec& s,
                         std::string* err = nullptr);
// Grid actually used (rows, cols) for n panels.
void figure_grid(const FigureSpec& s, int& rows, int& cols);

// Legend entries of the visible classes present in labels (all visible classes when labels
// is null); value = volume in cm3 when withVolumes.
std::vector<LegendEntry> tissue_legend_entries(const TissueConfig& cfg, const LabelVolume* labels, bool withVolumes,
                                               const std::vector<int>* onlyIds = nullptr);
LegendPlacement legend_placement_from_name(const std::string& s, bool* ok = nullptr);
Corner corner_from_name(const std::string& s, bool* ok = nullptr);  // tl tr bl br (or top-left ...)

// Orientation letters + scale bar of a 2-D image whose screen right / up are given in LPS.
void annotate_plane_image(Image& img, const Vec3& screenRight, const Vec3& screenUp, double mmPerPixel, bool orient,
                          bool scalebar, float fontScale);
// Orientation cube for a 3-D view (bottom-right).
void annotate_3d_image(Image& img, const Vec3& screenRight, const Vec3& screenUp, float fontScale);

// ---------------------------------------------------------------- CPU rendering
struct FigureCpuInput {
    const VolumeF* gray = nullptr;   // display volume (may be null when labels are given)
    double wc = 0, ww = 0;           // window; ww <= 0: automatic (0.5 / 99.5 percentiles)
    const LabelVolume* labels = nullptr;
    const TissueConfig* cfg = nullptr;
    float labelAlpha = 0.4f;
    std::string tf;                  // 3-D panels: transfer function preset ("" = label if labels, else by modality)
    bool ct = false;
    double quality = 1.0;            // 3-D: step = 0.5 / quality voxels
};
// One 2-D panel: plane through center with screen axes right / up (LPS unit vectors),
// heightMm tall, w x h pixels. Pixels outside the volume are transparent when transparent.
bool render_plane_cpu(const FigureCpuInput& in, const Vec3& center, const Vec3& right, const Vec3& up, double heightMm,
                      int w, int h, bool transparent, Image& out, std::string* err = nullptr);
// One 3-D panel (CPU ray caster, orthographic, fitted) seen from a named view.
bool render_3d_cpu(const FigureCpuInput& in, const std::string& view, int w, int h, bool transparent, Image& out,
                   Vec3* screenRight = nullptr, Vec3* screenUp = nullptr, std::string* err = nullptr,
                   double* mmPerPixel = nullptr);
// Screen axes of the standard 2-D panel types (viewer conventions, radiological).
bool figure_plane_axes(const std::string& type, const Vec3& normal, const Vec3& upHint, Vec3& right, Vec3& up);
// Screen axes and view direction of a named 3-D view.
bool figure_view_axes(const std::string& view, Vec3& right, Vec3& up, Vec3& viewDir);
// Whole figure on the CPU; info (optional) receives per-panel geometry.
bool render_figure_cpu(const FigureCpuInput& in, const FigureSpec& s, Image& out, Json* info = nullptr,
                       std::string* err = nullptr);
// Compose rendered panels (already annotated) with titles, the shared legend and the
// figure title according to s.
bool compose_figure_panels(const FigureSpec& s, std::vector<FigurePanel>& panels, const std::vector<LegendEntry>& legend,
                           Image& out, std::string* err = nullptr);

}  // namespace dicom
