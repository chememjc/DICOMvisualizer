// cmd_render.cpp - dicomproc render: MPR / oblique / curved / montage figure images with
// JSON sidecars. See the usage text below.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>

#include "annotate.h"
#include "cli_util.h"
#include "commands.h"
#include "figure.h"
#include "image_io.h"
#include "volume_render.h"
#include "window_presets.h"
#include "minijson.h"
#include "render.h"
#include "tissue.h"
#include "volume.h"

using namespace dicom;
using cliutil::parse_double;
using cliutil::parse_list;
using cliutil::parse_points;
using cliutil::parse_vec3;

namespace {

const char* kUsage =
    "usage: dicomproc render --vol file.nii.gz --out img.png [mode] [options]\n"
    "  modes (pick one):\n"
    "    --plane axial|sagittal|coronal  (--at x,y,z | --slice N)   standard plane through a point\n"
    "    --slice N                       native slice N (index along the stack normal, 0-based);\n                                    with --fov, --at shifts the view in-plane (no resampling in depth)\n"
    "    --oblique --center x,y,z --normal nx,ny,nz [--up ux,uy,uz]\n"
    "    --three-points \"x,y,z;x,y,z;x,y,z\"   plane through 3 points (centre = centroid)\n"
    "    --curved \"x,y,z;x,y,z;...\" [--lateral lx,ly,lz] [--halfwidth mm]   curved planar reformat\n"
    "    --montage [--cols N] [--every K] [--first N] [--last N]   grid of native slices\n"
    "    --batch jobs.json               run a list of jobs (JSON array / {\"defaults\":{},\"jobs\":[]})\n"
    "  slab: --slab mm [--mip | --minip]   (default combine = mean)\n"
    "  geometry: --fov WxH (mm)  --pixel mm  (positions are LPS mm; --at with --fov centres the view)\n"
    "  display: --wl center,width | --auto-wl plo,phi (default 0.5,99.5)  --interp nearest|linear|cubic\n"
    "           --labels labels.nii.gz [--config tissues.json] [--alpha 0.4] [--outline | --fill-outline]\n"
    "           --scale N (resample output, real factor)  --annot (A/P/S/I/R/L letters + 10 mm bar)\n"
    "  --keep-normal  do not flip the normal to the radiological sign (oblique / three-points)\n"
    "  --no-sidecar   do not write the out.png.json sidecar\n"
    "  output / figure options (single-image modes and --volume):\n"
    "    --size WxH          output size in pixels (2-D: resampled view; --volume: render size, default 512x512)\n"
    "    --format png|jpg|tiff  output format (default from the extension); tiff of a gray slice without labels\n"
    "                        or annotations is written as 16-bit (data range mapping in the description tag)\n"
    "    --window-preset NAME   CT window preset (soft_tissue, lung, bone, brain, ...; see dicomproc render --list-window-presets)\n"
    "    --legend [--legend-corner tl|tr|bl|br] [--legend-volumes]  tissue legend (needs --labels)\n"
    "    --scalebar          scale bar (2-D views and the orthographic --volume view)\n"
    "    --orient            orientation letters (2-D) or orientation cube (--volume)\n"
    "    --transparent       transparent background (outside the volume / around the 3-D rendering)\n"
    "    --title TEXT  --font S   title text and annotation font scale\n"
    "  --volume              3-D volume rendering (CPU ray caster) instead of a plane:\n"
    "    [--tf label|ct_bone|ct_soft_tissue|ct_skin|ct_mip|mr_generic|mr_mip] [--view anterior|posterior|left|right|superior|inferior]\n"
    "    [--quality Q]       default TF: label with --labels, else ct_bone with --window-preset, else mr_generic\n"
    "Writes out.png and out.png.json (plane center/u/v, pixel size, window, pixel<->world mapping).\n"
    "World coordinates are DICOM LPS mm: +x patient left, +y posterior, +z superior.\n"
    "Display: axial = left on image right, anterior up; sagittal = anterior left, superior up;\n"
    "coronal = left on image right, superior up.\n";

struct VolCache {
    std::map<std::string, std::shared_ptr<VolumeF>> vols;
    std::map<std::string, std::shared_ptr<LabelVolume>> labs;
    std::map<std::string, std::shared_ptr<TissueConfig>> cfgs;
};

int fail(const std::string& m) {
    std::fprintf(stderr, "error: %s\n", m.c_str());
    return 1;
}

bool parse_fov(const std::string& s, double& w, double& h) {
    std::string t = s;
    for (char& c : t)
        if (c == 'x' || c == 'X') c = ',';
    std::vector<double> d;
    if (!parse_list(t, d) || d.empty() || d.size() > 2) return false;
    w = d[0];
    h = d.size() > 1 ? d[1] : d[0];
    return w > 0 && h > 0;
}

struct Window {
    double center = 0, width = 1;
    bool automatic = false;
    double pLo = 0.5, pHi = 99.5;
};

const uint8_t kYellow[3] = {255, 224, 96};

int font_scale_for(int w, int h) { return std::max(1, (int)std::lround(std::min(w, h) / 200.0)); }

// Draw orientation letters and a scale bar. pixelMmX/Y: mm per pixel of this (final) image.
void annotate(RGBImage& img, const std::string& left, const std::string& right, const std::string& top,
              const std::string& bottom, double mmPerPxX) {
    int s = font_scale_for(img.w, img.h);
    int m = 3 * s;
    int th = text_height(s);
    if (!top.empty()) draw_text(img, (img.w - text_width(top, s)) / 2, m, top, s, kYellow);
    if (!bottom.empty()) draw_text(img, (img.w - text_width(bottom, s)) / 2, img.h - m - th, bottom, s, kYellow);
    if (!left.empty()) draw_text(img, m, (img.h - th) / 2, left, s, kYellow);
    if (!right.empty()) draw_text(img, img.w - m - text_width(right, s), (img.h - th) / 2, right, s, kYellow);
    // scale bar
    static const double cands[] = {10, 20, 50, 100};
    static const double small[] = {5, 2, 1, 0.5};
    double len = 10;
    if (10.0 / mmPerPxX > img.w * 0.3) {
        for (double c : small) { len = c; if (c / mmPerPxX <= img.w * 0.3) break; }
    } else if (10.0 / mmPerPxX < 24) {
        for (double c : cands) { len = c; if (c / mmPerPxX >= 24) break; }
    }
    int px = (int)std::lround(len / mmPerPxX);
    if (px < 4) return;
    int x0 = m + (left.empty() ? 0 : text_width(left, s) + 2 * s), y1 = img.h - m - th - 2 * s;
    if (bottom.empty()) y1 = img.h - m;
    static const uint8_t blk[3] = {0, 0, 0};
    fill_rect(img, x0 - 1, y1 - 2 * s - 1, x0 + px + 1, y1 + 1, blk);
    fill_rect(img, x0, y1 - 2 * s, x0 + px, y1, kYellow);
    char b[32];
    std::snprintf(b, sizeof b, "%g mm", len);
    draw_text(img, x0, y1 - 2 * s - th - 2 * s, b, s, kYellow);
}

std::string plane_json(const Plane& p, int w, int h, double sx, double sy, int finalW, int finalH) {
    // sx, sy: output pixels per base pixel
    double px = p.pixel / sx, py = p.pixel / sy;
    Vec3 origin = p.center - p.u * (finalW * 0.5 * px) - p.v * (finalH * 0.5 * py);
    Vec3 xa = p.u * px, ya = p.v * py;
    std::string s;
    s += "{\"center\": " + mj::vec(p.center) + ", \"u\": " + mj::vec(p.u) + ", \"v\": " + mj::vec(p.v) +
         ", \"normal\": " + mj::vec(plane_normal(p)) + ", \"pixel_mm\": " + mj::num(p.pixel) +
         ", \"width_mm\": " + mj::num(p.width) + ", \"height_mm\": " + mj::num(p.height) +
         ", \"width_px_base\": " + std::to_string(w) + ", \"height_px_base\": " + std::to_string(h) +
         ", \"slab_mm\": " + mj::num(p.slab) + ", \"slab_mode\": " +
         mj::str(p.slabMode == Plane::MEAN ? "mean" : (p.slabMode == Plane::MIP ? "mip" : "minip")) + "}";
    s += ", \"image_size\": [" + std::to_string(finalW) + ", " + std::to_string(finalH) + "]";
    s += ", \"mm_per_pixel\": [" + mj::num(px) + ", " + mj::num(py) + "]";
    s += ", \"pixel_to_world\": {\"formula\": \"world = origin + x*x_axis + y*y_axis (x right, y down, "
         "top-left image corner = (0,0), pixel centres at +0.5)\", \"origin\": " + mj::vec(origin) +
         ", \"x_axis\": " + mj::vec(xa) + ", \"y_axis\": " + mj::vec(ya) + "}";
    double ou = origin.dot(p.u), ov = origin.dot(p.v);
    s += ", \"world_to_pixel\": {\"formula\": \"x = u.P/mm_x + cx ; y = v.P/mm_y + cy (rows of matrix_2x4 "
         "applied to [P,1])\", \"matrix_2x4\": [[" + mj::num(p.u.x / px) + ", " + mj::num(p.u.y / px) + ", " +
         mj::num(p.u.z / px) + ", " + mj::num(-ou / px) + "], [" + mj::num(p.v.x / py) + ", " +
         mj::num(p.v.y / py) + ", " + mj::num(p.v.z / py) + ", " + mj::num(-ov / py) + "]]}";
    return s;
}

struct RenderCtx {
    VolCache* cache;
    const Args* a;
};

std::shared_ptr<VolumeF> get_vol(VolCache& c, const std::string& path, std::string& err) {
    auto it = c.vols.find(path);
    if (it != c.vols.end()) return it->second;
    auto v = std::make_shared<VolumeF>();
    if (!read_volume(path, *v, &err)) return nullptr;
    c.vols[path] = v;
    return v;
}

// ---- figure-quality output (annotate.h / image_io.h)
struct OutOpts {
    bool any = false;
    int w = 0, h = 0;
    std::string format, legendCorner = "tr", title;
    bool legend = false, legendVolumes = false, scalebar = false, orient = false, transparent = false;
    float font = 1.f;
};

bool parse_size(const std::string& s, int& w, int& h) {
    double fw, fh;
    if (!parse_fov(s, fw, fh)) return false;
    w = (int)fw;
    h = (int)fh;
    return w >= 16 && h >= 16 && w <= 16384 && h <= 16384;
}

int parse_out_opts(const Args& a, OutOpts& o) {
    if (a.has("--size")) {
        if (!parse_size(a.get("--size"), o.w, o.h)) return fail("--size WxH (16..16384)");
        o.any = true;
    }
    if (a.has("--format")) {
        o.format = a.get("--format");
        if (o.format != "png" && o.format != "jpg" && o.format != "jpeg" && o.format != "tif" && o.format != "tiff")
            return fail("--format png|jpg|tiff");
        o.any = true;
    }
    o.legend = a.flag("--legend");
    o.legendVolumes = a.flag("--legend-volumes");
    if (a.has("--legend-corner")) {
        bool ok;
        corner_from_name(a.get("--legend-corner"), &ok);
        if (!ok) return fail("--legend-corner tl|tr|bl|br");
        o.legendCorner = a.get("--legend-corner");
    }
    o.scalebar = a.flag("--scalebar");
    o.orient = a.flag("--orient");
    o.transparent = a.flag("--transparent");
    o.title = a.get("--title");
    if (a.has("--font")) {
        double f;
        if (!parse_double(a.get("--font"), f) || f < 0.2 || f > 8) return fail("--font 0.2..8");
        o.font = (float)f;
    }
    o.any = o.any || o.legend || o.scalebar || o.orient || o.transparent || !o.title.empty() || a.has("--font");
    return 0;
}

ImageFileFormat out_format(const std::string& f) {
    if (f == "png") return ImageFileFormat::PNG;
    if (f == "jpg" || f == "jpeg") return ImageFileFormat::JPEG;
    if (f == "tif" || f == "tiff") return ImageFileFormat::TIFF;
    return ImageFileFormat::Auto;
}

bool is_tiff_out(const OutOpts& o, const std::string& path) {
    if (!o.format.empty()) return o.format == "tif" || o.format == "tiff";
    size_t d = path.rfind('.');
    std::string e = d == std::string::npos ? "" : path.substr(d + 1);
    return e == "tif" || e == "tiff";
}

// Legend, title and write; img is RGBA8.
int finish_image(Image& img, const OutOpts& o, const TissueConfig* cfg, const LabelVolume* lab, double mmPerPx,
                 const std::string& desc, const std::string& out, int* legendEntries) {
    if (o.legend) {
        if (!cfg || !lab) return fail("--legend needs --labels");
        std::vector<LegendEntry> e = tissue_legend_entries(*cfg, lab, o.legendVolumes);
        LegendStyle st;
        st.corner = corner_from_name(o.legendCorner);
        st.fontPx = std::max(11.f, std::min(img.w, img.h) / 40.f) * o.font;
        st.title = "Tissues";
        draw_legend(img, e, st);
        if (legendEntries) *legendEntries = (int)e.size();
    }
    if (!o.title.empty()) {
        TextStyle ts;
        ts.sizePx = std::max(12.f, std::min(img.w, img.h) / 24.f) * o.font;
        ts.haloPx = 1.5f;
        if (o.orient)   // the top-centre is taken by the orientation letter
            draw_text(img, ts.sizePx * 0.5, ts.sizePx * 0.4, o.title, ts, Anchor::TopLeft);
        else
            draw_text(img, img.w * 0.5, ts.sizePx * 0.4, o.title, ts, Anchor::TopCenter);
    }
    ImageWriteOptions wo;
    wo.format = out_format(o.format);
    if (mmPerPx > 0) wo.pixelSizeMmX = wo.pixelSizeMmY = mmPerPx;
    wo.description = desc;
    std::string err;
    if (!write_image(out, img, wo, &err)) return fail(err);
    return 0;
}

int do_volume(const Args& a, VolCache& cache, const GlobalOpts& g) {
    (void)g;
    std::string volPath = a.get("--vol"), out = a.get("--out"), err;
    if (out.empty() || (volPath.empty() && !a.has("--labels"))) return fail("--volume needs --out and --vol (and/or --labels)");
    OutOpts o;
    if (int rc = parse_out_opts(a, o)) return rc;
    std::shared_ptr<VolumeF> vol;
    if (!volPath.empty()) {
        vol = get_vol(cache, volPath, err);
        if (!vol) return fail("cannot read volume " + volPath + ": " + err);
    }
    LabelVolume lab;
    TissueConfig cfg;
    bool haveLab = a.has("--labels");
    if (haveLab) {
        if (!read_volume(a.get("--labels"), lab, &err)) return fail("cannot read labels: " + err);
        bool ok = a.has("--config") ? cfg.load(a.get("--config"), &err) : load_default_tissue_config(cfg, &err);
        if (!ok) return fail("cannot load tissue config: " + err);
    }
    FigureCpuInput in;
    in.gray = vol.get();
    in.labels = haveLab ? &lab : nullptr;
    in.cfg = haveLab ? &cfg : nullptr;
    in.tf = a.get("--tf");
    if (in.tf.empty() && !haveLab && a.has("--window-preset")) in.tf = "ct_bone";
    if (a.has("--quality") && (!parse_double(a.get("--quality"), in.quality) || in.quality <= 0)) return fail("bad --quality");
    if (!in.tf.empty() && in.tf.size() > 5 && in.tf.substr(in.tf.size() - 5) == ".json") return fail("--tf FILE.json is not supported with --volume; use a preset name");
    int W = o.w > 0 ? o.w : 512, H = o.h > 0 ? o.h : 512;
    std::string view = a.get("--view", "anterior");
    Image img;
    Vec3 r, u;
    double mm = 0;
    if (!render_3d_cpu(in, view, W, H, o.transparent, img, &r, &u, &err, &mm)) return fail(err);
    if (o.scalebar) annotate_plane_image(img, r, u, mm, false, true, o.font);
    if (o.orient) annotate_3d_image(img, r, u, o.font);
    int le = 0;
    if (int rc = finish_image(img, o, in.cfg, in.labels, mm, "3-D volume rendering (" + view + ")", out, &le)) return rc;
    std::string sc = "{\"tool\": \"dicomproc render\", \"mode\": \"volume\", \"source_volume\": " + mj::str(volPath) +
                     ", \"labels\": " + mj::str(a.get("--labels")) + ", \"view\": " + mj::str(view) + ", \"tf\": " +
                     mj::str(in.tf.empty() ? (haveLab ? "label" : "mr_generic") : in.tf) + ", \"image_size\": [" + std::to_string(W) + ", " +
                     std::to_string(H) + "], \"mm_per_pixel\": " + mj::num(mm) + ", \"legend_entries\": " + std::to_string(le) +
                     ", \"transparent\": " + (o.transparent ? "true" : "false") + ", \"projection\": \"orthographic\"}\n";
    if (!a.flag("--no-sidecar") && !cliutil::write_text(out + ".json", sc)) return fail("cannot write sidecar");
    std::printf("wrote %s (%dx%d, volume rendering)\n", out.c_str(), W, H);
    return 0;
}

int do_render(const Args& a, VolCache& cache, const GlobalOpts& g) {
    if (a.flag("--volume")) return do_volume(a, cache, g);
    std::string volPath = a.get("--vol"), out = a.get("--out");
    if (volPath.empty() || out.empty()) {
        std::fputs(kUsage, stderr);
        return 2;
    }
    std::string err;
    auto vol = get_vol(cache, volPath, err);
    if (!vol) return fail("cannot read volume " + volPath + ": " + err);

    // ---- options
    Interp interp = LINEAR;
    std::string is = a.get("--interp", "linear");
    if (is == "nearest") interp = NEAREST;
    else if (is == "linear") interp = LINEAR;
    else if (is == "cubic") interp = CUBIC;
    else return fail("--interp must be nearest|linear|cubic");
    Window win;
    bool haveWl = a.has("--wl");
    if (a.has("--window-preset")) {
        if (haveWl) return fail("give either --wl or --window-preset");
        const WindowPreset* wp = find_window_preset(ct_window_presets(), a.get("--window-preset"));
        if (!wp) return fail("unknown window preset " + a.get("--window-preset") + " (" + window_preset_names(ct_window_presets()) + ")");
        win.center = wp->center;
        win.width = wp->width;
    }
    if (haveWl) {
        std::vector<double> d;
        if (!parse_list(a.get("--wl"), d) || d.size() != 2 || d[1] <= 0) return fail("--wl center,width");
        win.center = d[0];
        win.width = d[1];
    } else if (!a.has("--window-preset")) {
        win.automatic = true;
        if (a.has("--auto-wl")) {
            std::vector<double> d;
            if (!parse_list(a.get("--auto-wl"), d) || d.size() != 2) return fail("--auto-wl plo,phi");
            win.pLo = d[0];
            win.pHi = d[1];
        }
    }
    double scale = 1;
    if (a.has("--scale") && (!parse_double(a.get("--scale"), scale) || scale <= 0 || scale > 32)) return fail("bad --scale");
    double alpha = 0.4;
    if (a.has("--alpha") && !parse_double(a.get("--alpha"), alpha)) return fail("bad --alpha");
    bool outline = a.flag("--outline"), annot = a.flag("--annot");
    bool fillOutline = a.flag("--fill-outline");
    double pixel = 0;
    if (a.has("--pixel") && (!parse_double(a.get("--pixel"), pixel) || pixel <= 0)) return fail("bad --pixel");
    Vec3 sp = vol->spacing();
    double minSp = std::min(sp.x, std::min(sp.y, sp.z));
    bool haveFov = a.has("--fov");
    double fovW = 0, fovH = 0;
    if (haveFov && !parse_fov(a.get("--fov"), fovW, fovH)) return fail("--fov WxH (mm)");
    double slab = 0;
    if (a.has("--slab") && (!parse_double(a.get("--slab"), slab) || slab < 0)) return fail("bad --slab");
    Plane::SlabMode smode = Plane::MEAN;
    if (a.flag("--mip")) smode = Plane::MIP;
    if (a.flag("--minip")) smode = Plane::MINIP;
    if (smode != Plane::MEAN && slab <= 0) slab = 10;

    // labels
    std::shared_ptr<LabelVolume> lab;
    std::shared_ptr<TissueConfig> cfg;
    std::string labPath = a.get("--labels");
    if (!labPath.empty()) {
        auto it = cache.labs.find(labPath);
        if (it != cache.labs.end()) lab = it->second;
        else {
            lab = std::make_shared<LabelVolume>();
            if (!read_volume(labPath, *lab, &err)) return fail("cannot read labels " + labPath + ": " + err);
            cache.labs[labPath] = lab;
        }
        std::string cp = a.get("--config");
        auto it2 = cache.cfgs.find(cp);
        if (it2 != cache.cfgs.end()) cfg = it2->second;
        else {
            cfg = std::make_shared<TissueConfig>();
            bool ok = cp.empty() ? load_default_tissue_config(*cfg, &err) : cfg->load(cp, &err);
            if (!ok) return fail("cannot load tissue config: " + err);
            cache.cfgs[cp] = cfg;
        }
    }

    // ---- mode
    bool montage = a.flag("--montage");
    bool curved = a.has("--curved");
    bool threePts = a.has("--three-points");
    bool oblique = a.flag("--oblique");
    bool havePlane = a.has("--plane");
    bool haveSlice = a.has("--slice");
    int nmodes = (int)montage + (int)curved + (int)threePts + (int)oblique + (int)(havePlane || haveSlice);
    if (nmodes != 1) return fail("choose exactly one mode: --plane/--slice, --oblique, --three-points, --curved or --montage");
    double sliceD = 0;
    int sliceIdx = 0;
    if (haveSlice) {
        if (!parse_double(a.get("--slice"), sliceD) || sliceD < 0 || sliceD != std::floor(sliceD)) return fail("bad --slice");
        sliceIdx = (int)sliceD;
        if (sliceIdx >= vol->nz) return fail("--slice out of range (0.." + std::to_string(vol->nz - 1) + ")");
    }
    bool keepNormal = a.flag("--keep-normal");
    if (pixel <= 0) pixel = minSp;

    std::string modeName;
    std::string extraJson;  // curved / montage specific blocks
    Plane plane;
    std::vector<float> img;
    int w = 0, h = 0;
    CurvedGeometry cg;
    std::vector<Plane> tilePlanes;
    std::string lettersL, lettersR, lettersT, lettersB;

    auto setLetters = [&](const Vec3& u, const Vec3& v) {
        lettersR = direction_letters(u);
        lettersL = direction_letters(-u);
        lettersB = direction_letters(v);
        lettersT = direction_letters(-v);
    };

    Vec3 volCenter = vol->indexToWorld(Vec3(vol->nx * 0.5 - 0.5, vol->ny * 0.5 - 0.5, vol->nz * 0.5 - 0.5));

    if (montage) {
        modeName = "montage";
        int cols = 5, every = 1, first = 0, last = vol->nz - 1;
        double t;
        if (a.has("--cols")) {
            if (!parse_double(a.get("--cols"), t) || t < 1) return fail("bad --cols");
            cols = (int)t;
        }
        if (a.has("--every")) { if (!parse_double(a.get("--every"), t) || t < 1) return fail("bad --every"); every = (int)t; }
        if (a.has("--first")) { if (!parse_double(a.get("--first"), t)) return fail("bad --first"); first = std::max(0, (int)t); }
        if (a.has("--last")) { if (!parse_double(a.get("--last"), t)) return fail("bad --last"); last = std::min(vol->nz - 1, (int)t); }
        std::vector<int> ks;
        for (int k = first; k <= last; k += every) ks.push_back(k);
        if (ks.empty()) return fail("no slices selected");
        cols = std::min<int>(cols, (int)ks.size());
        int rows = ((int)ks.size() + cols - 1) / cols;
        OutOpts mo;
        if (int rc = parse_out_opts(a, mo)) return rc;
        if (mo.any) return fail("--size/--format/--legend/--scalebar/--orient/--transparent/--title are not supported with --montage");
        if (haveWl == false && !a.has("--window-preset")) {
            std::vector<float> sub;
            size_t stride = std::max<size_t>(1, vol->size() / 2000000);
            for (size_t i = 0; i < vol->size(); i += stride) sub.push_back(vol->data[i]);
            auto_window(sub, win.pLo, win.pHi, win.center, win.width);
        }
        std::vector<RGBImage> tiles;
        std::string tileJson;
        int tw = 0, th = 0;
        Vec3 nrm = plane_normal(plane_native_slice(*vol, 0));
        int axis = 0;
        for (int i = 1; i < 3; i++)
            if (std::fabs(nrm[i]) > std::fabs(nrm[axis])) axis = i;
        const char* axName[3] = {"X", "Y", "Z"};
        for (int k : ks) {
            Plane p = plane_native_slice(*vol, k);
            int tw0, th0;
            std::vector<float> im;
            if (!sample_plane(*vol, p, interp, im, tw0, th0)) return fail("sampling failed");
            RGBImage rgb;
            window_to_rgb(im, tw0, th0, win.center, win.width, rgb);
            if (lab) {
                std::vector<uint8_t> li;
                int lw, lh;
                sample_plane_labels(*lab, p, li, lw, lh);
                overlay_labels(rgb, li, *cfg, (float)alpha, outline);
                if (fillOutline) overlay_labels(rgb, li, *cfg, 0.5f, true);
            }
            int ow = std::max(1, (int)std::lround(tw0 * scale)), oh = std::max(1, (int)std::lround(th0 * scale));
            if (ow != tw0 || oh != th0) rgb = rescale_rgb(rgb, ow, oh, interp == NEAREST);
            double mmx = p.pixel * tw0 / ow;
            setLetters(p.u, p.v);
            if (annot) annotate(rgb, lettersL, lettersR, lettersT, lettersB, mmx);
            char b[64];
            Vec3 c = p.center;
            std::snprintf(b, sizeof b, "%d  %s=%.1f", k, axName[axis], c[axis]);
            int fs = font_scale_for(rgb.w, rgb.h);
            draw_text(rgb, 3 * fs, 3 * fs, b, fs, kYellow);
            tw = rgb.w;
            th = rgb.h;
            tiles.push_back(std::move(rgb));
            tilePlanes.push_back(p);
        }
        int gap = 2;
        RGBImage sheet;
        sheet.w = cols * tw + (cols - 1) * gap;
        sheet.h = rows * th + (rows - 1) * gap;
        sheet.rgb.assign((size_t)sheet.w * sheet.h * 3, 24);
        for (size_t i = 0; i < tiles.size(); i++) {
            int cx = (int)(i % cols), cy = (int)(i / cols);
            int x0 = cx * (tw + gap), y0 = cy * (th + gap);
            blit(sheet, tiles[i], x0, y0);
            int pw, ph;
            plane_dims(tilePlanes[i], pw, ph);
            if (i) tileJson += ", ";
            tileJson += "{\"slice\": " + std::to_string(ks[i]) + ", \"x0\": " + std::to_string(x0) + ", \"y0\": " +
                        std::to_string(y0) + ", \"width\": " + std::to_string(tw) + ", \"height\": " +
                        std::to_string(th) + ", \"plane\": " +
                        plane_json(tilePlanes[i], pw, ph, (double)tw / pw, (double)th / ph, tw, th) + "}";
        }
        extraJson = ", \"montage\": {\"cols\": " + std::to_string(cols) + ", \"rows\": " + std::to_string(rows) +
                    ", \"gap_px\": 2, \"every\": " + std::to_string(every) +
                    ", \"note\": \"tile pixel (x,y) of tile t = sheet pixel (x0+x, y0+y); slice index is 0-based native\", \"tiles\": [" +
                    tileJson + "]}";
        std::string perr;
        if (!write_png(out, sheet, &perr)) return fail(perr);
        std::string sc = "{\"tool\": \"dicomproc render\", \"mode\": \"montage\", \"source_volume\": " + mj::str(volPath) +
                         ", \"image_file\": " + mj::str(cliutil::basename_of(out)) + ", \"image_size\": [" +
                         std::to_string(sheet.w) + ", " + std::to_string(sheet.h) + "]" +
                         ", \"window\": {\"center\": " + mj::num(win.center) + ", \"width\": " + mj::num(win.width) +
                         ", \"auto\": " + (win.automatic ? "true" : "false") + "}, \"interpolation\": " + mj::str(is) +
                         ", \"scale\": " + mj::num(scale) + ", \"annot\": " + (annot ? "true" : "false") +
                         ", \"labels\": " + mj::str(labPath) + ", \"coordinate_system\": \"LPS mm (+x left, +y posterior, +z superior)\"" +
                         extraJson + "}\n";
        if (!a.flag("--no-sidecar") && !cliutil::write_text(out + ".json", sc)) return fail("cannot write sidecar");
        std::printf("wrote %s (%dx%d, %zu slices)\n", out.c_str(), sheet.w, sheet.h, ks.size());
        return 0;
    }

    // ---------------- single image modes
    Vec3 at = volCenter;
    bool haveAt = false;
    if (a.has("--at")) {
        if (!parse_vec3(a.get("--at"), at)) return fail("--at x,y,z");
        haveAt = true;
    }
    if (a.has("--center")) {
        if (!parse_vec3(a.get("--center"), at)) return fail("--center x,y,z");
        haveAt = true;
    }
    int finalW = 0, finalH = 0;
    double sx = 1, sy = 1;
    if (curved) {
        modeName = "curved";
        std::vector<Vec3> path;
        if (!parse_points(a.get("--curved"), path) || path.size() < 2) return fail("--curved \"x,y,z;x,y,z;...\" (>= 2 points)");
        Vec3 lat(1, 0, 0);
        if (a.has("--lateral") && !parse_vec3(a.get("--lateral"), lat)) return fail("--lateral x,y,z");
        double hw = 30;
        if (a.has("--halfwidth") && (!parse_double(a.get("--halfwidth"), hw) || hw <= 0)) return fail("bad --halfwidth");
        if (!curved_geometry(path, lat, hw, pixel, cg)) return fail("cannot build curved geometry (path too short or lateral parallel to path)");
        if (!sample_curved_geom(*vol, cg, interp, img)) return fail("curved sampling failed");
        w = cg.w;
        h = cg.h;
        Vec3 tm, lm;
        for (int c = 0; c < cg.w; c++) { tm = tm + cg.tangent[c]; lm = lm + cg.lateral[c]; }
        setLetters(tm, lm);
        plane.pixel = pixel;
        plane.center = cg.center[cg.w / 2];
        plane.u = cg.tangent[cg.w / 2];
        plane.v = cg.lateral[cg.w / 2];
        plane.width = w * pixel;
        plane.height = h * pixel;
    } else {
        if (threePts) {
            modeName = "three_points";
            std::vector<Vec3> pts;
            if (!parse_points(a.get("--three-points"), pts) || pts.size() != 3) return fail("--three-points \"p;p;p\"");
            if ((pts[1] - pts[0]).cross(pts[2] - pts[0]).norm() < 1e-9) return fail("the three points are collinear");
            plane = plane_three_points(pts[0], pts[1], pts[2], 100, 100, pixel);
            if (keepNormal) plane = plane_oblique((pts[0] + pts[1] + pts[2]) / 3.0, (pts[1] - pts[0]).cross(pts[2] - pts[0]), Vec3(), 100, 100, pixel);
            if (haveAt) plane.center = at;
        } else if (oblique) {
            modeName = "oblique";
            Vec3 n, up;
            if (!a.has("--normal") || !parse_vec3(a.get("--normal"), n) || n.norm() < 1e-9) return fail("--oblique needs --normal nx,ny,nz");
            if (a.has("--up") && !parse_vec3(a.get("--up"), up)) return fail("--up ux,uy,uz");
            plane = keepNormal ? plane_oblique(at, n, up, 100, 100, pixel) : plane_oblique_radiological(at, n, up, 100, 100, pixel);
        } else {
            std::string pn = a.get("--plane");
            if (haveSlice && !(pn.empty() && a.has("--at"))) {
                at = vol->indexToWorld(Vec3(vol->nx * 0.5 - 0.5, vol->ny * 0.5 - 0.5, sliceIdx));
                haveAt = true;
            }
            if (pn.empty()) {
                modeName = "native_slice";
                plane = plane_native_slice(*vol, sliceIdx);
                if (pixel != minSp) plane.pixel = pixel;
            } else {
                modeName = "plane_" + pn;
                if (pn == "axial") plane = plane_axial(at, 100, 100, pixel);
                else if (pn == "sagittal") plane = plane_sagittal(at, 100, 100, pixel);
                else if (pn == "coronal") plane = plane_coronal(at, 100, 100, pixel);
                else return fail("--plane must be axial|sagittal|coronal");
            }
        }
        plane.slab = slab;
        plane.slabMode = smode;
        if (haveFov) {
            plane.width = fovW;
            plane.height = fovH;
            if (modeName != "native_slice") plane.center = at;  // keep requested centre
            else if (a.has("--at")) {  // native slice: shift the view in-plane only
                Vec3 d = at - plane.center;
                plane.center = plane.center + plane.u * d.dot(plane.u) + plane.v * d.dot(plane.v);
            }
        } else if (modeName != "native_slice") {
            fit_plane_to_volume(*vol, plane);
            if (haveAt && (modeName == "oblique" || modeName == "three_points")) {
                // fit shifts the in-plane centre; the through-plane position stays at `at`
            }
        }
        if (!sample_plane(*vol, plane, interp, img, w, h)) return fail("plane sampling failed (empty or too large)");
        setLetters(plane.u, plane.v);
    }

    if (haveWl == false && !a.has("--window-preset")) auto_window(img, win.pLo, win.pHi, win.center, win.width);
    OutOpts oo;
    if (int rc = parse_out_opts(a, oo)) return rc;
    RGBImage rgb;
    window_to_rgb(img, w, h, win.center, win.width, rgb);
    if (lab) {
        std::vector<uint8_t> li;
        bool ok;
        if (curved) ok = sample_curved_labels(*lab, cg, li);
        else {
            int lw, lh;
            ok = sample_plane_labels(*lab, plane, li, lw, lh);
        }
        if (ok) {
            overlay_labels(rgb, li, *cfg, (float)alpha, outline);
            if (fillOutline) overlay_labels(rgb, li, *cfg, 0.5f, true);
        }
    }
    finalW = std::max(1, (int)std::lround(w * scale));
    finalH = std::max(1, (int)std::lround(h * scale));
    if (oo.w > 0) { finalW = oo.w; finalH = oo.h; }
    sx = (double)finalW / w;
    sy = (double)finalH / h;
    {
        size_t d = out.rfind('.');
        std::string e = d == std::string::npos ? "" : out.substr(d + 1);
        for (auto& c : e) c = (char)std::tolower((unsigned char)c);
        if (e != "png") oo.any = true;   // jpg / tiff need the image writer
    }
    bool gray16 = oo.any && is_tiff_out(oo, out) && !lab && !annot && !oo.legend && !oo.scalebar && !oo.orient && oo.title.empty();
    if (gray16) {
        // 16-bit gray: data range of the sampled image -> 0..65535 (mapping in the description tag)
        double lo = 1e300, hi = -1e300;
        for (float x : img)
            if (std::isfinite(x)) { lo = std::min(lo, (double)x); hi = std::max(hi, (double)x); }
        if (!(hi > lo)) { lo = 0; hi = 1; }
        Image g16(w, h, PixelFormat::Gray16);
        for (size_t i = 0; i < img.size(); i++)
            g16.data16[i] = std::isfinite(img[i]) ? (uint16_t)std::lround((img[i] - lo) / (hi - lo) * 65535.0) : 0;
        if (finalW != w || finalH != h) {
            Image r(finalW, finalH, PixelFormat::Gray16);
            for (int y = 0; y < finalH; y++)
                for (int x = 0; x < finalW; x++)
                    r.data16[(size_t)y * finalW + x] = g16.data16[(size_t)std::min(h - 1, (int)(y / sy)) * w + std::min(w - 1, (int)(x / sx))];
            g16 = r;
        }
        ImageWriteOptions wo;
        wo.format = ImageFileFormat::TIFF;
        wo.pixelSizeMmX = plane.pixel / sx;
        wo.pixelSizeMmY = plane.pixel / sy;
        wo.description = "16-bit gray: value = " + mj::num(lo) + " + pixel / 65535 * " + mj::num(hi - lo);
        std::string perr;
        if (!write_image(out, g16, wo, &perr)) return fail(perr);
    } else if (oo.any) {
        if (finalW != w || finalH != h) rgb = rescale_rgb(rgb, finalW, finalH, interp == NEAREST);
        Image im(finalW, finalH, PixelFormat::RGBA8);
        for (size_t i = 0; i < (size_t)finalW * finalH; i++) {
            for (int k = 0; k < 3; k++) im.data8[i * 4 + k] = rgb.rgb[i * 3 + k];
            im.data8[i * 4 + 3] = 255;
        }
        if (oo.transparent)   // outside the volume: transparent
            for (int y = 0; y < finalH; y++)
                for (int x = 0; x < finalW; x++) {
                    float v = img[(size_t)std::min(h - 1, (int)(y / sy)) * w + std::min(w - 1, (int)(x / sx))];
                    if (!std::isfinite(v)) im.data8[((size_t)y * finalW + x) * 4 + 3] = 0;
                }
        if (annot) {   // legacy letters / bar drawn on an RGB copy
            RGBImage tmp = rgb;
            annotate(tmp, lettersL, lettersR, lettersT, lettersB, plane.pixel / sx);
            for (size_t i = 0; i < (size_t)finalW * finalH; i++)
                for (int k = 0; k < 3; k++) im.data8[i * 4 + k] = tmp.rgb[i * 3 + k];
        }
        if (oo.orient || oo.scalebar) annotate_plane_image(im, plane.u, plane.v * -1.0, plane.pixel / sx, oo.orient, oo.scalebar, oo.font);
        if (int rc = finish_image(im, oo, cfg.get(), lab.get(), plane.pixel / sx, "plane image " + modeName, out, nullptr)) return rc;
    } else {
        if (finalW != w || finalH != h) rgb = rescale_rgb(rgb, finalW, finalH, interp == NEAREST);
        if (annot) annotate(rgb, lettersL, lettersR, lettersT, lettersB, plane.pixel / sx);
        std::string perr;
        if (!write_png(out, rgb, &perr)) return fail(perr);
    }

    std::string sc = "{\"tool\": \"dicomproc render\", \"mode\": " + mj::str(modeName) + ", \"source_volume\": " + mj::str(volPath) +
                     ", \"image_file\": " + mj::str(cliutil::basename_of(out)) +
                     ", \"coordinate_system\": \"LPS mm (+x patient left, +y posterior, +z superior); image x right, y down\"" +
                     ", \"plane\": " + plane_json(plane, w, h, sx, sy, finalW, finalH) +
                     ", \"window\": {\"center\": " + mj::num(win.center) + ", \"width\": " + mj::num(win.width) +
                     ", \"auto\": " + (win.automatic ? "true" : "false") + ", \"percentiles\": [" + mj::num(win.pLo) + ", " +
                     mj::num(win.pHi) + "]}, \"interpolation\": " + mj::str(is) + ", \"scale\": " + mj::num(scale) +
                     ", \"annot\": " + (annot ? "true" : "false") + ", \"labels\": " + mj::str(labPath) +
                     ", \"orientation_letters\": {\"left\": " + mj::str(lettersL) + ", \"right\": " + mj::str(lettersR) +
                     ", \"top\": " + mj::str(lettersT) + ", \"bottom\": " + mj::str(lettersB) + "}";
    if (curved) {
        sc += ", \"curved\": {\"description\": \"column c (base resolution) has world centre center[c], unit tangent[c] and "
              "lateral[c]; pixel (x,y) of the output maps to base column c=x/scale_x-0.5 and world = center[c] + "
              "lateral[c]*(y/scale_y - h/2)*pixel_mm; world->pixel: pick the column with minimal |(P-center[c]).tangent[c]|, "
              "x=(c+0.5)*scale_x, y=((P-center[c]).lateral[c]/pixel_mm + h/2)*scale_y\", \"pixel_mm\": " + mj::num(cg.pixel) +
              ", \"base_width\": " + std::to_string(cg.w) + ", \"base_height\": " + std::to_string(cg.h) +
              ", \"scale_x\": " + mj::num(sx) + ", \"scale_y\": " + mj::num(sy) + ", \"length_mm\": " + mj::num(cg.length) +
              ", \"center\": " + mj::vecs(cg.center) + ", \"tangent\": " + mj::vecs(cg.tangent) +
              ", \"lateral\": " + mj::vecs(cg.lateral) + "}";
    }
    sc += "}\n";
    if (!a.flag("--no-sidecar") && !cliutil::write_text(out + ".json", sc)) return fail("cannot write sidecar " + out + ".json");
    if (g.verbose) std::fprintf(stderr, "window %.4g/%.4g\n", win.center, win.width);
    std::printf("wrote %s (%dx%d)\n", out.c_str(), finalW, finalH);
    return 0;
}

// ---- batch
bool jobToArgs(const mj::Value& job, const mj::Value* defaults, std::vector<std::string>& args, std::string& err) {
    std::map<std::string, const mj::Value*> kv;
    std::vector<std::string> order;
    auto add = [&](const mj::Value& o) {
        for (auto& p : o.o) {
            if (!kv.count(p.first)) order.push_back(p.first);
            kv[p.first] = &p.second;
        }
    };
    if (defaults && defaults->isObj()) add(*defaults);
    if (!job.isObj()) { err = "job is not an object"; return false; }
    add(job);
    for (auto& k : order) {
        const mj::Value& v = *kv[k];
        std::string key = k;
        for (char& c : key)
            if (c == '_') c = '-';
        std::string opt = "--" + key;
        if (v.isBool()) { if (v.b) args.push_back(opt); continue; }
        if (v.isNull()) continue;
        std::string val;
        if (v.isNum()) val = mj::num(v.n);
        else if (v.isStr()) val = v.s;
        else if (v.isArr()) {
            bool nested = !v.a.empty() && v.a[0].isArr();
            for (size_t i = 0; i < v.a.size(); i++) {
                if (i) val += nested ? ";" : ",";
                if (nested) {
                    for (size_t j = 0; j < v.a[i].a.size(); j++) val += (j ? "," : "") + mj::num(v.a[i].a[j].n);
                } else {
                    val += mj::num(v.a[i].n);
                }
            }
        } else { err = "unsupported value for key " + k; return false; }
        args.push_back(opt);
        args.push_back(val);
    }
    return true;
}

const std::set<std::string> kValued = {"--vol", "--out", "--plane", "--at", "--slice", "--center", "--normal", "--up",
                                       "--three-points", "--curved", "--lateral", "--halfwidth", "--cols", "--every",
                                       "--first", "--last", "--slab", "--fov", "--pixel", "--wl", "--auto-wl", "--interp",
                                       "--labels", "--config", "--alpha", "--scale", "--batch", "--size", "--format",
                                       "--window-preset", "--legend-corner", "--title", "--font", "--tf", "--view", "--quality"};
const std::set<std::string> kFlags = {"--oblique", "--montage", "--mip", "--minip", "--outline", "--fill-outline", "--annot",
                                      "--keep-normal", "--no-sidecar", "--volume", "--legend", "--legend-volumes", "--scalebar",
                                      "--orient", "--transparent", "--list-window-presets"};

int run_render(const std::vector<std::string>& args, const GlobalOpts& g) {
    Args a(args, kValued);
    std::set<std::string> known = kValued;
    known.insert(kFlags.begin(), kFlags.end());
    auto unk = a.unknown(known);
    if (!unk.empty()) {
        std::fprintf(stderr, "error: unknown option %s\n", unk[0].c_str());
        std::fputs(kUsage, stderr);
        return 2;
    }
    if (a.flag("--list-window-presets")) {
        for (auto& p : ct_window_presets())
            std::printf("%-14s %-22s center %6g  width %6g  [%s%s%s]\n", p.name.c_str(), p.label.c_str(), p.center, p.width, p.refs.c_str(),
                        p.refs.empty() ? "" : ", ", p.support.c_str());
        return 0;
    }
    VolCache cache;
    if (a.has("--batch")) {
        std::string text, err;
        if (!cliutil::read_text(a.get("--batch"), text)) return fail("cannot read " + a.get("--batch"));
        mj::Value root;
        if (!mj::parse(text, root, &err)) return fail(err);
        const mj::Value* jobs = &root;
        const mj::Value* defaults = nullptr;
        if (root.isObj()) {
            jobs = root.get("jobs");
            defaults = root.get("defaults");
            if (!jobs || !jobs->isArr()) return fail("batch object needs a \"jobs\" array");
        }
        if (!jobs->isArr()) return fail("batch file must be a JSON array of jobs");
        int bad = 0, n = 0;
        for (auto& job : jobs->a) {
            std::vector<std::string> ja;
            if (!jobToArgs(job, defaults, ja, err)) { std::fprintf(stderr, "job %d: %s\n", n, err.c_str()); bad++; n++; continue; }
            Args ja2(ja, kValued);
            auto u2 = ja2.unknown(known);
            if (!u2.empty()) { std::fprintf(stderr, "job %d: unknown key %s\n", n, u2[0].c_str()); bad++; n++; continue; }
            if (do_render(ja2, cache, g) != 0) { std::fprintf(stderr, "job %d failed\n", n); bad++; }
            n++;
        }
        std::printf("batch: %d jobs, %d failed\n", n, bad);
        return bad ? 1 : 0;
    }
    return do_render(a, cache, g);
}

CommandRegistrar reg_render({"render", "render MPR / oblique / curved / montage figure images (PNG + JSON sidecar)", kUsage, run_render});

}  // namespace
