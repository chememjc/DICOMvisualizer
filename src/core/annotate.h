// annotate.h - figure annotations drawn onto RGBA8 images: anti-aliased TrueType text
// (embedded Roboto Medium, rasterized with stb_truetype), legend / key box, scale bar,
// patient orientation letters, orientation cube, text labels and a multi-panel figure
// compositor. Shared by the viewer's exporter and the CLI. See docs/image_export.md.
//
// Blending: images hold straight (non-premultiplied) alpha. Every primitive is composited
// with the Porter-Duff "over" operator evaluated in premultiplied space:
//   a_o = a_s + a_d (1 - a_s),  c_o = (c_s a_s + c_d a_d (1 - a_s)) / a_o
// so drawing onto a transparent image yields the correct straight colour and alpha.
// Functions taking an Image convert it to RGBA8 first if it has another format.
//
// Text: UTF-8 input; ASCII and the Latin-1 glyphs of the font (degree sign U+00B0,
// micro, superscripts, ...) are drawn; anything else becomes '?'. Text size is the pixel
// height ascent - descent (the same convention as Dear ImGui).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "image_io.h"
#include "vec.h"

namespace dicom {

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    int x1() const { return x + w; }  // exclusive
    int y1() const { return y + h; }
    bool contains(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

enum class Anchor { TopLeft, TopCenter, TopRight, CenterLeft, Center, CenterRight, BottomLeft, BottomCenter, BottomRight };
enum class Corner { TopLeft, TopRight, BottomLeft, BottomRight, Explicit };

// ---------------------------------------------------------------- primitives
void blend_pixel(Image& img, int x, int y, const uint8_t rgba[4], float coverage = 1.0f);
void fill_rect(Image& img, const Rect& r, const uint8_t rgba[4]);
void stroke_rect(Image& img, const Rect& r, int thickness, const uint8_t rgba[4]);
// Composite src (RGBA8, straight alpha) over dst at (x0, y0) with an extra opacity factor.
void composite_over(Image& dst, const Image& src, int x0, int y0, float opacity = 1.0f);
// Bilinear / area-averaging resize of an RGBA8 image (premultiplied internally).
Image resize_rgba(const Image& src, int w, int h);

// ---------------------------------------------------------------- text
struct TextStyle {
    float sizePx = 16;
    uint8_t color[4] = {255, 255, 255, 255};
    float haloPx = 0;                         // > 0: contrasting outline of this radius
    uint8_t haloColor[4] = {0, 0, 0, 200};
};
struct TextMetrics {
    int width = 0, height = 0;                // layout box (height = lines * lineHeight)
    int ascent = 0, descent = 0, lineHeight = 0, lines = 0;
};
// True if the embedded font could be initialised (always true in a correct build).
bool annotate_font_ok();
TextMetrics measure_text(const std::string& utf8, float sizePx);
// Word wrap to maxWidth pixels (long words are broken). Existing '\n' are kept.
std::vector<std::string> wrap_text(const std::string& utf8, float sizePx, int maxWidth);
// Draw (multi-line) text; (x, y) is the anchor point of the layout box (rounded to whole
// pixels so the same string always rasterizes identically). Returns the layout box.
Rect draw_text(Image& img, double x, double y, const std::string& utf8, const TextStyle& st,
               Anchor anchor = Anchor::TopLeft);

// ---------------------------------------------------------------- legend / key
struct LegendEntry {
    std::string label;
    uint8_t color[4] = {255, 255, 255, 255};
    std::string value;                        // optional right column, e.g. "12.3 cm3"
};
struct LegendStyle {
    std::string title;
    Corner corner = Corner::TopRight;
    int x = 0, y = 0;                         // Corner::Explicit: top-left of the box
    int margin = 12;                          // distance from the image edges
    float fontPx = 16;
    float titlePx = 0;                        // 0: 1.15 * fontPx
    uint8_t textColor[4] = {255, 255, 255, 255};
    uint8_t valueColor[4] = {220, 220, 220, 255};
    uint8_t background[3] = {0, 0, 0};
    float backgroundOpacity = 0.6f;
    bool border = true;
    int borderPx = 1;
    uint8_t borderColor[4] = {200, 200, 200, 255};
    int padding = -1;                         // < 0: 0.5 * fontPx
    int swatchPx = 0;                         // 0: 0.9 * fontPx
    int maxWidth = 0;                         // 0: 45% of the image width (labels wrap)
};
struct LegendLayout {
    Rect box;
    std::vector<Rect> swatches;               // one per entry
    std::vector<std::vector<std::string>> lines;  // wrapped label lines per entry
    std::vector<std::string> titleLines;
    int lineHeight = 0, titleLineHeight = 0, valueColumn = 0;
};
LegendLayout layout_legend(int imgW, int imgH, const std::vector<LegendEntry>& entries, const LegendStyle& st);
LegendLayout draw_legend(Image& img, const std::vector<LegendEntry>& entries, const LegendStyle& st);

// ---------------------------------------------------------------- scale bar
struct ScaleBarStyle {
    Corner corner = Corner::BottomLeft;
    int x = 0, y = 0;                         // Explicit: left end of the bar, y = bar top
    int margin = 16;
    double targetFraction = 0.2;              // preferred bar length as a fraction of the width
    float fontPx = 16;
    int thicknessPx = 0;                      // 0: max(2, fontPx / 4)
    uint8_t color[4] = {255, 255, 255, 255};
    bool halo = true;                         // dark outline for contrast on bright images
    uint8_t haloColor[4] = {0, 0, 0, 180};
    bool ticks = true;                        // end ticks + a middle tick
};
struct ScaleBarInfo {
    double lengthMm = 0;
    int lengthPx = 0;
    std::string label;
    int barX0 = 0, barY0 = 0, barThickness = 0;  // bar covers [barX0, barX0 + lengthPx)
    Rect box;                                 // everything drawn (bar, ticks, label)
};
// Nice length (1, 2 or 5 x 10^n mm) closest (in log scale) to targetFraction * width,
// never longer than maxFraction of the width.
double nice_scale_length_mm(double mmPerPixel, int imageWidth, double targetFraction, double maxFraction = 0.8);
std::string scale_label(double lengthMm);    // "0.5 mm", "5 mm", "2 cm", "10 cm" (cm from 10 mm on)
ScaleBarInfo draw_scale_bar(Image& img, double mmPerPixel, const ScaleBarStyle& st);

// ---------------------------------------------------------------- orientation
// Patient direction letters for an LPS direction: +x L, -x R, +y P, -y A, +z S, -z I.
// The dominant axis gives the first letter; a second letter is appended when the
// second-largest component of the unit vector is at least `secondary` (oblique views).
std::string patient_direction_letters(const Vec3& lpsDir, double secondary = 0.35);
struct OrientationLetters {
    std::string left, right, top, bottom;
};
// Letters at the four image edges for a view whose screen-right and screen-up unit
// vectors are given in LPS (e.g. axial radiological: right = (1,0,0), up = (0,-1,0)
// -> left "R", right "L", top "A", bottom "P").
OrientationLetters orientation_letters(const Vec3& screenRight, const Vec3& screenUp, double secondary = 0.35);
struct OrientationLabelStyle {
    float fontPx = 20;
    uint8_t color[4] = {255, 255, 120, 255};
    float haloPx = 1.5f;
    uint8_t haloColor[4] = {0, 0, 0, 200};
    int margin = 6;
    double secondary = 0.35;
};
// Returns the letters drawn; rects (optional) receive the boxes in order left, right, top, bottom.
OrientationLetters draw_orientation_labels(Image& img, const Vec3& screenRight, const Vec3& screenUp,
                                           const OrientationLabelStyle& st, std::vector<Rect>* rects = nullptr);

// View rotation: rows are screen right, screen up and toward-the-viewer (right x up), in LPS.
struct ViewRotation {
    double m[3][3];
};
ViewRotation view_rotation(const Vec3& screenRight, const Vec3& screenUp);
struct OrientationCubeStyle {
    Corner corner = Corner::BottomRight;
    int x = 0, y = 0;                         // Explicit: top-left of the cube's square
    int margin = 12;
    int sizePx = 96;                          // side of the square the cube is drawn in
    float opacity = 0.95f;
    uint8_t colorLR[3] = {205, 92, 92};
    uint8_t colorAP[3] = {92, 170, 92};
    uint8_t colorSI[3] = {96, 128, 210};
    uint8_t letterColor[4] = {255, 255, 255, 255};
    uint8_t edgeColor[4] = {30, 30, 30, 255};
    float edgePx = 1.0f;
    float ambient = 0.45f;                    // flat shading: ambient + (1-ambient) * n.view
};
// Draws the patient cube for the given view rotation (painter's algorithm, flat shading,
// letters mapped onto the faces). Returns the square used.
Rect draw_orientation_cube(Image& img, const ViewRotation& view, const OrientationCubeStyle& st);
// Which faces of the cube are visible for a view, front-most first ("A", "S", ...).
std::vector<std::string> orientation_cube_visible_faces(const ViewRotation& view);

// ---------------------------------------------------------------- multi-panel figure
struct FigurePanel {
    Image image;                              // any format (converted to RGBA8)
    std::string title;
};
enum class LegendPlacement { None, Right, Bottom, Overlay };
struct FigureLayout {
    int rows = 0, cols = 0;                   // 0: automatic (near-square grid)
    int gapPx = 8, marginPx = 8;
    uint8_t background[4] = {0, 0, 0, 255};  // alpha 0: transparent figure
    int cellW = 0, cellH = 0;                 // 0: largest panel size
    bool fitToCell = true;                    // scale panels (keeping aspect) to fill the cell
    float titlePx = 18;
    uint8_t titleColor[4] = {255, 255, 255, 255};
    std::string figureTitle;
    float figureTitlePx = 0;                  // 0: 1.3 * titlePx
    std::vector<LegendEntry> legend;
    LegendStyle legendStyle;
    LegendPlacement legendPlacement = LegendPlacement::Right;
};
struct FigureResult {
    std::vector<Rect> panelRects;             // where each panel image landed
    std::vector<Rect> titleRects;
    Rect legendBox;
};
bool compose_figure(const std::vector<FigurePanel>& panels, const FigureLayout& layout, Image& out,
                    FigureResult* result = nullptr, std::string* err = nullptr);

}  // namespace dicom
