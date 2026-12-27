// export.cpp - 3D model export (export.model, File > Export 3D model), view / image export
// (export.view, File > Export view: current view or high resolution, tiled offscreen
// rendering, annotations from annotate.h) and multi-panel figures (export.figure).

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>

#include "platform.h"
#include "app.h"
#include "figure.h"
#include "image_io.h"
#include "model_export.h"
#include "project_tools.h"

namespace mv {

#define ERR(...) return CmdResult{false, fmt(__VA_ARGS__)}
#define OKMSG(...) return CmdResult{true, fmt(__VA_ARGS__)}
typedef const std::vector<std::string>& Args;

static void mkdirs_for(const std::string& path) { dicom::plat::make_parent_dirs(path); }

// key=value options after the positional FILE; returns false on a token without '='.
static bool kv_args(Args v, size_t from, std::vector<std::pair<std::string, std::string>>& kv, std::string* bad) {
    for (size_t i = from; i < v.size(); i++) {
        size_t e = v[i].find('=');
        if (e == std::string::npos || e == 0) {
            if (bad) *bad = v[i];
            return false;
        }
        kv.push_back({lower(v[i].substr(0, e)), v[i].substr(e + 1)});
    }
    return true;
}

static bool truthy(const std::string& s) {
    std::string l = lower(s);
    return l == "1" || l == "true" || l == "on" || l == "yes";
}

// ------------------------------------------------------------------ model export
static CmdResult c_export_model(App& a, Args v) {
    if (v.empty())
        ERR("usage: export.model FILE [format=glb|gltf|obj|stl|ply|3mf] [tissues=a,b] [visible=1] [isolated=1] [units=mm|m] "
            "[frame=ras|lps] [orient=scanner|facing] [full=1] [smooth=N] [decimate=F] [roi=1] [merge=1]");
    if (!a.hasProject && a.prj.meshes.empty()) ERR("nothing loaded");
    if (job_busy(a)) ERR("a job is running");
    std::vector<std::pair<std::string, std::string>> kv;
    std::string bad;
    if (!kv_args(v, 1, kv, &bad)) ERR("expected key=value, got '%s'", bad.c_str());
    std::string path = v[0];
    dicom::ModelExportOptions opt;
    bool fmtOk = true;
    opt.format = dicom::model_format_from_path(path, &fmtOk);
    dicom::ExportSelection sel;
    bool isolated = false, visibleOnly = true, facing = false;
    std::vector<std::string> tissues;
    for (auto& p : kv) {
        const std::string& k = p.first;
        const std::string& val = p.second;
        if (k == "format") {
            if (!dicom::parse_model_format(lower(val), opt.format)) ERR("unknown format %s (glb gltf obj stl ply 3mf)", val.c_str());
            fmtOk = true;
        } else if (k == "tissues") {
            std::string cur;
            for (char c : val + ",") {
                if (c == ',') { if (!cur.empty()) tissues.push_back(cur); cur.clear(); }
                else cur += c;
            }
        } else if (k == "units") {
            if (lower(val) == "mm") opt.units = dicom::ModelUnits::Millimeter;
            else if (lower(val) == "m") opt.units = dicom::ModelUnits::Meter;
            else ERR("units must be mm or m");
        } else if (k == "frame") {
            if (lower(val) == "ras") opt.frame = dicom::ModelFrame::RAS;
            else if (lower(val) == "lps") opt.frame = dicom::ModelFrame::LPS;
            else ERR("frame must be ras or lps");
        } else if (k == "orient") {
            if (lower(val) == "scanner" || lower(val) == "ras") facing = false;
            else if (lower(val) == "facing" || lower(val) == "facing+z" || lower(val) == "+z") facing = true;
            else ERR("orient must be scanner or facing");
        } else if (k == "full") sel.full = truthy(val);
        else if (k == "smooth") {
            double d;
            if (!parse_double(val, d) || d < 0 || d > 500) ERR("bad smooth %s", val.c_str());
            opt.smoothIterations = (int)d;
        } else if (k == "decimate") {
            double d;
            if (!parse_double(val, d) || d <= 0 || d > 1) ERR("decimate must be in (0, 1]");
            opt.decimateFraction = (float)d;
        } else if (k == "roi") sel.roi = truthy(val);
        else if (k == "isolated") isolated = truthy(val);
        else if (k == "visible") visibleOnly = truthy(val);
        else if (k == "merge") opt.mergeStl = truthy(val);
        else ERR("unknown option %s", k.c_str());
    }
    if (!fmtOk) ERR("cannot tell the format from %s (use format=...)", path.c_str());
    if (sel.roi && !a.roi.active) ERR("roi=1 but no ROI box is set (roi.set / roi.from_clip)");
    sel.roiLo = a.roi.lo;
    sel.roiHi = a.roi.hi;
    if (isolated) {
        if (!a.iso.active) ERR("isolated=1 but nothing is isolated");
        sel.ids.push_back(a.iso.id);
    }
    for (auto& t : tissues) {
        const dicom::TissueClass* c = tissue_find(a, t);
        if (!c) ERR("unknown tissue %s", t.c_str());
        sel.ids.push_back(c->id);
    }
    if (sel.ids.empty() && !visibleOnly)
        for (auto& c : a.prj.cfg.classes)
            if (c.id > 0) sel.ids.push_back(c.id);
    if (sel.ids.empty() && visibleOnly) {
        for (auto& c : a.prj.cfg.classes)
            if (c.id > 0 && c.visible && c.opacity > 0.001f) sel.ids.push_back(c.id);
        if (sel.ids.empty()) ERR("no visible tissues");
    }
    sel.mesh.preSmoothSigma = a.prefs.meshSmoothSigma;
    sel.mesh.smoothIterations = a.prefs.meshSmoothIters;
    sel.mesh.useGpu = !a.noGpu;
    opt.path = path;
    opt.inputDescription = std::string(a.hasProject ? "project, modality " + a.prj.mc.modality + ", preset " + a.prj.cfg.presetName : "meshes") +
                           (facing ? ", glTF orientation facing +Z" : ", scanner orientation");
    // job input: copies (the main thread keeps editing)
    auto prj = std::make_shared<dicom::Project>();
    prj->cfg = a.prj.cfg;
    prj->labels = a.prj.labels;
    prj->dir = a.prj.dir;
    std::set<int> want(sel.ids.begin(), sel.ids.end());
    for (auto& m : a.prj.meshes)
        if (want.count(m.label)) prj->meshes.push_back(m);
    std::vector<dicom::Mesh> extra;
    if (a.field.active)
        for (auto& m : a.prj.meshes)
            if (m.label == a.field.id) extra.push_back(m);
    bool glTF = opt.format == dicom::ModelFormat::GLB || opt.format == dicom::ModelFormat::GLTF;
    struct Res { std::string report; dicom::ModelExportResult result; };
    auto res = std::make_shared<Res>();
    mkdirs_for(path);
    a.lastExport = ExportReport();
    a.lastExport.kind = "model";
    a.lastExport.path = path;
    bool ok = start_job(a, "export 3D model", [prj, sel, extra, opt, facing, glTF, res](Job& j) {
        std::vector<dicom::ExportItem> items;
        std::string e;
        j.say(sel.full ? "re-extracting full-resolution meshes" : "collecting meshes");
        if (!dicom::build_export_items(*prj, sel, extra, items, &e)) { j.failed = true; j.err = e; return; }
        if (facing && glTF) dicom::orient_items_facing_plus_z(items);
        j.say("writing");
        if (!dicom::export_models(items, opt, &res->report, &e, &res->result)) { j.failed = true; j.err = e; }
    }, [&a, res, path]() {
        a.lastExport.ok = true;
        a.lastExport.text = res->report;
        a.lastExport.files = res->result.files;
        a.lastExport.items = res->result.items;
        log(a, "exported 3D model " + path + "\n" + res->report);
    });
    if (!ok) ERR("busy");
    a.blockJobs = a.headless;
    OKMSG("exporting %s (%s, %zu tissue(s))", path.c_str(), dicom::model_format_name(opt.format), sel.ids.size());
}

// ------------------------------------------------------------------ view export helpers
static bool write_out(const std::string& path, const dicom::Image& img, const std::string& fmtName, double mmPerPx,
                      const std::string& desc, std::string* err) {
    dicom::ImageWriteOptions o;
    std::string f = lower(fmtName);
    if (f == "png") o.format = dicom::ImageFileFormat::PNG;
    else if (f == "jpg" || f == "jpeg") o.format = dicom::ImageFileFormat::JPEG;
    else if (f == "tif" || f == "tiff") o.format = dicom::ImageFileFormat::TIFF;
    else o.format = dicom::ImageFileFormat::Auto;
    if (mmPerPx > 0) o.pixelSizeMmX = o.pixelSizeMmY = mmPerPx;
    o.description = desc;
    for (int k = 0; k < 3; k++) o.flatten[k] = 0;
    mkdirs_for(path);
    return dicom::write_image(path, img, o, err);
}

struct ViewOpts {
    int w = 0, h = 0;
    std::string legend;                 // "" off, else corner
    bool scalebar = false, orient = false, cube = false, transparent = false, volumes = false;
    std::string title, view = "3d", format;
    float font = 1.f;
    int bits = 0;                       // 0 auto, 8, 16
};

static bool parse_view_opts(App& a, const std::vector<std::pair<std::string, std::string>>& kv, ViewOpts& o, std::string* err) {
    for (auto& p : kv) {
        const std::string& k = p.first;
        const std::string& v = p.second;
        double d;
        if (k == "w" || k == "h") {
            if (!parse_double(v, d) || d < 16 || d > 16384) { *err = "size must be 16..16384"; return false; }
            (k == "w" ? o.w : o.h) = (int)d;
        } else if (k == "legend") {
            if (!truthy(v) && lower(v) != "tl" && lower(v) != "tr" && lower(v) != "bl" && lower(v) != "br") {
                if (lower(v) == "0" || lower(v) == "off" || lower(v) == "false") { o.legend.clear(); continue; }
                *err = "legend must be 0|1|tl|tr|bl|br";
                return false;
            }
            o.legend = truthy(v) ? "tr" : lower(v);
        } else if (k == "scalebar") o.scalebar = truthy(v);
        else if (k == "orient") o.orient = truthy(v);
        else if (k == "cube") o.cube = truthy(v);
        else if (k == "transparent") o.transparent = truthy(v);
        else if (k == "volumes") o.volumes = truthy(v);
        else if (k == "title") o.title = v;
        else if (k == "view") {
            o.view = lower(v);
            if (o.view != "3d" && o.view != "plane") { *err = "view must be 3d or plane"; return false; }
        } else if (k == "format") {
            o.format = lower(v);
            if (o.format != "png" && o.format != "jpg" && o.format != "jpeg" && o.format != "tif" && o.format != "tiff") {
                *err = "format must be png, jpg or tiff";
                return false;
            }
        } else if (k == "font") {
            if (!parse_double(v, d) || d < 0.2 || d > 8) { *err = "font scale must be 0.2..8"; return false; }
            o.font = (float)d;
        } else if (k == "bits") {
            if (v != "8" && v != "16") { *err = "bits must be 8 or 16"; return false; }
            o.bits = std::atoi(v.c_str());
        } else {
            *err = "unknown option " + k;
            return false;
        }
    }
    if (o.w <= 0) o.w = std::max(16, a.viewW);
    if (o.h <= 0) o.h = std::max(16, a.viewH);
    if ((double)o.w * o.h > 16384.0 * 8192.0) { *err = "image too large (at most 16384 x 8192 pixels)"; return false; }
    return true;
}

static std::vector<dicom::LegendEntry> legend_now(App& a, bool volumes) {
    std::vector<int> ids;
    for (auto* c : legend_classes(a)) ids.push_back(c->id);
    return dicom::tissue_legend_entries(a.prj.cfg, a.hasLabels ? &a.prj.labels : nullptr, volumes, &ids);
}

static void draw_title(dicom::Image& img, const std::string& t, float font) {
    if (t.empty()) return;
    dicom::TextStyle st;
    st.sizePx = std::max(12.f, std::min(img.w, img.h) / 24.f) * font;
    st.haloPx = 1.5f;
    dicom::draw_text(img, img.w * 0.5, st.sizePx * 0.4, t, st, dicom::Anchor::TopCenter);
}

// 16-bit gray image of the current plane (data range mapping, no annotations).
static bool plane_gray16(App& a, int W, int H, double heightMm, dicom::Image& out, std::string& desc) {
    GrayEntry* g = cur_gray(a);
    if (!g || !g->vol) return false;
    ensure_gray_stats(*g);
    double lo = std::min(0.0, (double)g->vmin), hi = std::max((double)g->vmax, lo + 1e-6);
    out.allocate(W, H, dicom::PixelFormat::Gray16);
    dicom::Mat4 gi = g->vol->lps2ijk();
    double px = heightMm / H;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            Vec3 p = a.pl.c + a.pl.u * ((x + 0.5 - 0.5 * W) * px) + a.pl.v * ((0.5 * H - y - 0.5) * px);
            Vec3 q = gi.apply(p);
            double v = lo;
            if (q.x >= -0.5 && q.y >= -0.5 && q.z >= -0.5 && q.x <= g->vol->nx - 0.5 && q.y <= g->vol->ny - 0.5 && q.z <= g->vol->nz - 0.5) {
                double s = g->vol->sampleLinear(q);
                if (s == s) v = s;
            }
            out.data16[(size_t)y * W + x] = (uint16_t)std::lround(std::max(0.0, std::min(1.0, (v - lo) / (hi - lo))) * 65535.0);
        }
    desc = fmt("16-bit gray plane image of %s: value = %g + pixel / 65535 * %g %s; window %g / %g", g->name.c_str(), lo, hi - lo,
               g->units.c_str(), g->wc, g->ww);
    return true;
}

bool export_view_image(App& a, const std::string& path, const ViewOpts& o, std::string* err) {
    dicom::Image img;
    int tiles = 0;
    double mmPerPx = 0;
    std::string desc;
    std::string fmtName = o.format;
    if (fmtName.empty()) {
        size_t d = path.rfind('.');
        fmtName = d == std::string::npos ? "png" : lower(path.substr(d + 1));
    }
    bool tiff = fmtName == "tif" || fmtName == "tiff";
    bool annotated = !o.legend.empty() || o.scalebar || o.orient || o.cube || !o.title.empty();
    if (o.view == "plane") {
        // textures are normally uploaded by the first rendered frame; a script may export first
        gfx_update_textures(a);
        if (!gray_available(a) && !a.labTex.id) { if (err) *err = "no volume loaded"; return false; }
        double H = inset_extent(a) * std::max(1.0, (double)o.h / o.w);
        mmPerPx = H / o.h;
        bool gray16 = tiff && a.pl.slice == SL_GRAY && !annotated && o.bits != 8;
        if (o.bits == 16 && !(tiff && a.pl.slice == SL_GRAY && !annotated)) {
            if (err) *err = "bits=16 needs format tiff, slice mode gray and no annotations";
            return false;
        }
        if (gray16) {
            if (!plane_gray16(a, o.w, o.h, H, img, desc)) { if (err) *err = "no gray volume"; return false; }
        } else {
            if (!gfx_render_plane(a, o.w, o.h, a.pl.c, a.pl.u, a.pl.v, H, o.transparent, img, &tiles, err)) return false;
            if (o.orient || o.scalebar) dicom::annotate_plane_image(img, a.pl.u, a.pl.v, mmPerPx, o.orient, o.scalebar, o.font);
            desc = fmt("plane image, %s, %.4g mm/pixel", slice_name(a.pl.slice), mmPerPx);
        }
    } else {
        if (o.scalebar && !a.cam.ortho) {
            if (err) *err = "a scale bar needs an orthographic view (camera.ortho 1) or view=plane";
            return false;
        }
        if (!gfx_render_offscreen(a, o.w, o.h, o.transparent, img, &tiles, err)) return false;
        double t = std::tan(a.prefs.fovDeg * 3.14159265358979323846 / 360.0);
        if (a.cam.ortho) mmPerPx = 2.0 * a.cam.dist * t / o.h;
        if (o.scalebar) dicom::annotate_plane_image(img, a.cam.right, a.cam.up, mmPerPx, false, true, o.font);
        if (o.cube || o.orient) dicom::annotate_3d_image(img, a.cam.right, a.cam.up, o.font);
        desc = fmt("3D view %s, display %s%s", a.cam.viewName.c_str(), display_name(a.vol.display), a.cam.ortho ? ", orthographic" : ", perspective");
    }
    if (!o.legend.empty() && img.format == dicom::PixelFormat::RGBA8) {
        std::vector<dicom::LegendEntry> e = legend_now(a, o.volumes);
        if (!e.empty()) {
            dicom::LegendStyle st;
            st.corner = dicom::corner_from_name(o.legend);
            st.fontPx = std::max(11.f, std::min(img.w, img.h) / 40.f) * o.font;
            st.title = "Tissues";
            dicom::draw_legend(img, e, st);
        }
        a.lastExport.legendEntries = (int)e.size();
    }
    if (img.format == dicom::PixelFormat::RGBA8) draw_title(img, o.title, o.font);
    if (!write_out(path, img, fmtName, mmPerPx, desc, err)) return false;
    a.lastExport.width = img.w;
    a.lastExport.height = img.h;
    a.lastExport.tiles = tiles;
    a.lastExport.bits = img.is16() ? 16 : 8;
    return true;
}

static CmdResult c_export_view(App& a, Args v) {
    if (v.empty())
        ERR("usage: export.view FILE [w=W h=H] [view=3d|plane] [legend=0|1|tl|tr|bl|br] [scalebar=1] [orient=1] [cube=1] "
            "[transparent=1] [title=TEXT] [volumes=1] [font=S] [format=png|jpg|tiff] [bits=8|16]");
    std::vector<std::pair<std::string, std::string>> kv;
    std::string bad, e;
    if (!kv_args(v, 1, kv, &bad)) ERR("expected key=value, got '%s'", bad.c_str());
    ViewOpts o;
    if (!parse_view_opts(a, kv, o, &e)) ERR("%s", e.c_str());
    a.lastExport = ExportReport();
    a.lastExport.kind = "view";
    a.lastExport.path = v[0];
    if (!export_view_image(a, v[0], o, &e)) ERR("%s", e.c_str());
    a.lastExport.ok = true;
    a.lastExport.files = {v[0]};
    OKMSG("exported %s (%dx%d, %d tile(s))", v[0].c_str(), a.lastExport.width, a.lastExport.height, a.lastExport.tiles);
}

// ------------------------------------------------------------------ figures
static bool render_figure_gl(App& a, const dicom::FigureSpec& s, dicom::Image& out, std::string* err, int* panelsDone) {
    bool transparent = s.background[3] == 0;
    std::vector<dicom::FigurePanel> panels;
    Camera savedCam = a.cam;
    for (auto& p : s.panels) {
        dicom::FigurePanel fp;
        fp.title = p.title;
        int tiles = 0;
        if (p.type == "3d") {
            if (!p.view.empty() && p.view != "current") {
                cam_view(a, p.view);
                cam_fit(a);
            }
            bool ok = gfx_render_offscreen(a, s.panelW, s.panelH, transparent, fp.image, &tiles, err);
            if (ok && s.orient) dicom::annotate_3d_image(fp.image, a.cam.right, a.cam.up, s.fontScale);
            a.cam = savedCam;
            if (!ok) return false;
        } else {
            Vec3 r, u;
            if (p.type == "oblique" && p.normal.norm() < 1e-9) { r = a.pl.u; u = a.pl.v; }
            else if (!dicom::figure_plane_axes(p.type, p.normal, p.up, r, u)) {
                if (err) *err = "bad panel orientation";
                return false;
            }
            Vec3 c = p.hasCenter ? p.center : a.pl.c;
            double H = p.fovMm > 0 ? p.fovMm : inset_extent(a);
            if (!gfx_render_plane(a, s.panelW, s.panelH, c, r, u, H, transparent, fp.image, &tiles, err)) return false;
            dicom::annotate_plane_image(fp.image, r, u, H / s.panelH, s.orient, s.scalebar, s.fontScale);
        }
        panels.push_back(std::move(fp));
        if (panelsDone) (*panelsDone)++;
    }
    std::vector<dicom::LegendEntry> legend;
    if (s.legend != "none" && a.hasLabels) legend = legend_now(a, s.legendVolumes);
    a.lastExport.legendEntries = (int)legend.size();
    return dicom::compose_figure_panels(s, panels, legend, out, err);
}

static bool figure_spec_from_args(App& a, Args v, size_t from, dicom::FigureSpec& s, std::string& savePath, std::string* err) {
    std::vector<std::pair<std::string, std::string>> kv, rest;
    std::string bad;
    if (!kv_args(v, from, kv, &bad)) { *err = "expected key=value, got '" + bad + "'"; return false; }
    bool haveLayout = false;
    s = a.figSpec;
    for (auto& p : kv) {
        if (p.first == "layout") {
            if (!dicom::load_figure_spec(p.second, s, err)) return false;
            haveLayout = true;
        } else if (p.first == "save_layout") savePath = p.second;
        else rest.push_back(p);
    }
    if (!rest.empty() || !haveLayout) {
        bool hasPanels = false;
        for (auto& p : rest) hasPanels = hasPanels || p.first == "panels";
        if (!haveLayout && !hasPanels && s.panels.empty()) { *err = "give layout=FILE.json or panels=3d,axial,..."; return false; }
        if (!dicom::figure_spec_from_kv(rest, s, err)) return false;
    }
    return true;
}

static CmdResult c_export_figure(App& a, Args v) {
    if (v.empty())
        ERR("usage: export.figure FILE layout=LAYOUT.json | rows=R cols=C panels=3d,axial,coronal,sagittal [titles=a,b,..] "
            "[size=WxH] [legend=right|bottom|overlay|none] [title=TEXT] [transparent=1] [save_layout=FILE.json]");
    dicom::FigureSpec s;
    std::string savePath, e;
    if (!figure_spec_from_args(a, v, 1, s, savePath, &e)) ERR("%s", e.c_str());
    a.lastExport = ExportReport();
    a.lastExport.kind = "figure";
    a.lastExport.path = v[0];
    dicom::Image img;
    int n = 0;
    if (!render_figure_gl(a, s, img, &e, &n)) ERR("%s", e.c_str());
    size_t d = v[0].rfind('.');
    std::string f = d == std::string::npos ? "png" : lower(v[0].substr(d + 1));
    if (!write_out(v[0], img, f, 0, fmt("figure, %d panel(s)", n), &e)) ERR("%s", e.c_str());
    a.figSpec = s;
    a.lastExport.ok = true;
    a.lastExport.files = {v[0]};
    a.lastExport.width = img.w;
    a.lastExport.height = img.h;
    a.lastExport.panels = n;
    if (!savePath.empty()) {
        mkdirs_for(savePath);
        if (!dicom::save_figure_spec(savePath, s, &e)) ERR("%s", e.c_str());
        a.lastExport.files.push_back(savePath);
    }
    OKMSG("exported figure %s (%dx%d, %d panel(s))", v[0].c_str(), img.w, img.h, n);
}

static CmdResult c_figure_layout(App& a, Args v) {
    if (v.empty()) ERR("usage: figure.layout key=value ... (rows cols panels titles size legend title ...) | load FILE | save FILE");
    std::string e;
    if (lower(v[0]) == "load") {
        if (v.size() < 2) ERR("usage: figure.layout load FILE.json");
        dicom::FigureSpec s;
        if (!dicom::load_figure_spec(v[1], s, &e)) ERR("%s", e.c_str());
        a.figSpec = s;
        OKMSG("layout loaded: %zu panel(s)", s.panels.size());
    }
    if (lower(v[0]) == "save") {
        if (v.size() < 2) ERR("usage: figure.layout save FILE.json");
        mkdirs_for(v[1]);
        if (!dicom::save_figure_spec(v[1], a.figSpec, &e)) ERR("%s", e.c_str());
        OKMSG("layout saved to %s", v[1].c_str());
    }
    std::vector<std::pair<std::string, std::string>> kv;
    std::string bad;
    if (!kv_args(v, 0, kv, &bad)) ERR("expected key=value, got '%s'", bad.c_str());
    dicom::FigureSpec s = a.figSpec;
    if (!dicom::figure_spec_from_kv(kv, s, &e)) ERR("%s", e.c_str());
    a.figSpec = s;
    OKMSG("layout: %zu panel(s)", s.panels.size());
}

static CmdResult c_export_max_tile(App& a, Args v) {
    if (v.size() != 1) ERR("usage: export.max_tile PX (0 = GPU limit)");
    double d;
    if (!parse_double(v[0], d) || d < 0 || (d > 0 && d < 64) || d > 32768) ERR("max tile: 0 (GPU limit) or 64..32768 px");
    a.exportMaxTile = (int)d;
    OKMSG("export tile limit %s", a.exportMaxTile > 0 ? (std::to_string(a.exportMaxTile) + " px").c_str() : "= GPU limit");
}

static CmdResult c_figure_preview(App& a, Args) {
    dicom::FigureSpec s = a.figSpec;
    if (s.panels.empty()) ERR("the layout has no panels");
    s.panelW = 192;
    s.panelH = 192;
    s.gap = 4;
    s.margin = 4;
    dicom::Image img;
    std::string e;
    int n = 0;
    if (!render_figure_gl(a, s, img, &e, &n)) ERR("%s", e.c_str());
    if (!a.vexp.previewTex) {
        glGenTextures(1, &a.vexp.previewTex);
        glBindTexture(GL_TEXTURE_2D, a.vexp.previewTex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }
    glBindTexture(GL_TEXTURE_2D, a.vexp.previewTex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, img.w, img.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, img.data8.data());
    a.vexp.previewW = img.w;
    a.vexp.previewH = img.h;
    a.vexp.what = 3;   // the Export view dialog shows the figure builder with this preview
    OKMSG("preview %dx%d", img.w, img.h);
}

static CmdResult c_ui_export_model(App& a, Args v) {
    bool nv = v.empty() ? !a.dlg.exportModel : parse_bool(v[0], a.dlg.exportModel);
    a.dlg.exportModel = nv;
    OKMSG("export model dialog %s", nv ? "open" : "closed");
}
static CmdResult c_ui_export_view(App& a, Args v) {
    bool nv = v.empty() ? !a.dlg.exportView : parse_bool(v[0], a.dlg.exportView);
    a.dlg.exportView = nv;
    OKMSG("export view dialog %s", nv ? "open" : "closed");
}
static CmdResult c_ui_isolate(App& a, Args v) {
    bool nv = v.empty() ? !a.dlg.isolate : parse_bool(v[0], a.dlg.isolate);
    a.dlg.isolate = nv;
    OKMSG("isolation tools %s", nv ? "open" : "closed");
}
static CmdResult c_ui_volume(App& a, Args v) {
    bool nv = v.empty() ? !a.dlg.volume : parse_bool(v[0], a.dlg.volume);
    a.dlg.volume = nv;
    OKMSG("display settings %s", nv ? "open" : "closed");
}

const std::vector<CmdDef>& export_commands() {
    static const std::vector<CmdDef> t = {
        {"export.model", "FILE [format=..] [tissues=a,b] [units=mm|m] [frame=ras|lps] [orient=scanner|facing] [full=1] [smooth=N] [decimate=F] [roi=1] [isolated=1] [visible=0|1] [merge=1]",
         "export 3D models (GLB, glTF, OBJ+MTL, STL, PLY, 3MF) with a mesh analysis report", c_export_model},
        {"export.view", "FILE [w=W h=H] [view=3d|plane] [legend=CORNER] [scalebar=1] [orient=1] [cube=1] [transparent=1] [title=T] [volumes=1] [font=S] [format=png|jpg|tiff] [bits=16]",
         "export the 3D view or the plane image (offscreen, tiled above the GPU limits) with annotations", c_export_view},
        {"export.figure", "FILE layout=JSON | rows=R cols=C panels=P,.. [titles=..] [size=WxH] [legend=..] [title=..] [save_layout=FILE]",
         "multi-panel figure (3d, axial, coronal, sagittal, oblique panels) with a shared legend", c_export_figure},
        {"export.max_tile", "PX", "tile size limit of tiled exports (0 = GPU limit; small values test the tiling)", c_export_max_tile},
        {"figure.layout", "key=value ... | load FILE | save FILE", "edit / load / save the figure builder layout", c_figure_layout},
        {"figure.preview", "", "render a thumbnail of the figure layout (shown in the Export view dialog)", c_figure_preview},
        {"ui.export_model", "[0|1]", "File > Export 3D model dialog", c_ui_export_model},
        {"ui.export_view", "[0|1]", "File > Export view dialog", c_ui_export_view},
        {"ui.isolate", "[0|1]", "Tools > Isolate window (pick, ROI, paint, cleanup)", c_ui_isolate},
        {"ui.display", "[0|1]", "View > Display settings window (volume rendering, bone display)", c_ui_volume},
    };
    return t;
}

void export_state_json(App& a, JV& j) {
    JV e = JV::obj();
    e.set("kind", JV::str(a.lastExport.kind));
    e.set("path", JV::str(a.lastExport.path));
    e.set("ok", JV::boolean(a.lastExport.ok));
    JV f = JV::arr();
    for (auto& s : a.lastExport.files) f.push(JV::str(s));
    e.set("files", f);
    e.set("width", JV::num(a.lastExport.width));
    e.set("height", JV::num(a.lastExport.height));
    e.set("tiles", JV::num(a.lastExport.tiles));
    e.set("bits", JV::num(a.lastExport.bits));
    e.set("panels", JV::num(a.lastExport.panels));
    e.set("legend_entries", JV::num(a.lastExport.legendEntries));
    e.set("report", JV::str(a.lastExport.text));
    JV it = JV::arr();
    for (auto& r : a.lastExport.items) {
        JV o = JV::obj();
        o.set("name", JV::str(r.name));
        o.set("label", JV::num(r.label));
        o.set("triangles", JV::num((double)r.triangles));
        o.set("watertight", JV::boolean(r.watertight()));
        o.set("components", JV::num((double)r.components));
        o.set("volume_mm3", JV::num(r.volumeMm3));
        it.push(o);
    }
    e.set("items", it);
    e.set("max_tile", JV::num(std::min(a.maxRenderbuffer, std::min(a.maxViewport[0], a.maxViewport[1]))));
    j.set("export", e);
    JV fl = JV::obj();
    fl.set("layout", JV::str(dicom::figure_spec_to_json(a.figSpec).dump(-1)));
    fl.set("panels", JV::num((double)a.figSpec.panels.size()));
    fl.set("preview", JV::vec3(a.vexp.previewW, a.vexp.previewH, 0));
    j.set("figure", fl);
    JV d = JV::obj();
    d.set("export_model", JV::boolean(a.dlg.exportModel));
    d.set("export_view", JV::boolean(a.dlg.exportView));
    d.set("isolate", JV::boolean(a.dlg.isolate));
    d.set("display", JV::boolean(a.dlg.volume));
    j.set("dialogs", d);
}

}  // namespace mv
