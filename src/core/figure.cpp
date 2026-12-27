// figure.cpp - figure layouts and CPU figure rendering (see figure.h).
#include "figure.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <sstream>

namespace dicom {

static std::string lc(const std::string& s) {
    std::string r = s;
    for (char& c : r) c = (char)std::tolower((unsigned char)c);
    return r;
}

static std::vector<std::string> split_list(const std::string& s, char sep) {
    std::vector<std::string> r;
    std::string cur;
    for (char c : s) {
        if (c == sep) {
            r.push_back(cur);
            cur.clear();
        } else cur += c;
    }
    r.push_back(cur);
    return r;
}

bool figure_panel_type_ok(const std::string& t) {
    return t == "3d" || t == "axial" || t == "coronal" || t == "sagittal" || t == "oblique";
}

static bool vec3_of(const Json& j, Vec3& v) {
    if (!j.isArray() || j.size() != 3) return false;
    for (size_t i = 0; i < 3; i++) {
        if (!j.at(i).isNumber()) return false;
        v[(int)i] = j.at(i).asNumber();
    }
    return true;
}

static Json vec3_json(const Vec3& v) {
    Json a = Json::array();
    a.push(v.x);
    a.push(v.y);
    a.push(v.z);
    return a;
}

bool figure_spec_from_json(const Json& j, FigureSpec& s, std::string* err) {
    auto fail = [&](const std::string& m) {
        if (err) *err = m;
        return false;
    };
    if (!j.isObject()) return fail("figure layout must be a JSON object");
    s = FigureSpec();
    s.rows = j.get("rows").asInt(0);
    s.cols = j.get("cols").asInt(0);
    if (s.rows < 0 || s.cols < 0 || s.rows > 16 || s.cols > 16) return fail("rows / cols must be 0..16");
    if (j.has("panel_size")) {
        const Json& p = j.get("panel_size");
        if (!p.isArray() || p.size() != 2) return fail("panel_size must be [w, h]");
        s.panelW = p.at(0).asInt(0);
        s.panelH = p.at(1).asInt(0);
        if (s.panelW < 16 || s.panelH < 16 || s.panelW > 8192 || s.panelH > 8192) return fail("panel_size out of range (16..8192)");
    }
    s.gap = j.get("gap").asInt(s.gap);
    s.margin = j.get("margin").asInt(s.margin);
    if (j.has("background")) {
        const Json& b = j.get("background");
        if (!b.isArray() || (b.size() != 3 && b.size() != 4)) return fail("background must be [r, g, b] or [r, g, b, a]");
        for (size_t i = 0; i < b.size(); i++) s.background[i] = (uint8_t)std::max(0, std::min(255, b.at(i).asInt(0)));
        if (b.size() == 3) s.background[3] = 255;
    }
    s.title = j.get("title").asString("");
    s.legend = lc(j.get("legend").asString("right"));
    bool ok = true;
    legend_placement_from_name(s.legend, &ok);
    if (!ok) return fail("legend must be right, bottom, overlay or none");
    s.legendVolumes = j.get("legend_volumes").asBool(true);
    s.fontScale = (float)j.get("font_scale").asNumber(1.0);
    if (!(s.fontScale > 0.1f && s.fontScale < 10.f)) return fail("font_scale must be 0.1..10");
    s.orient = j.get("orient").asBool(true);
    s.scalebar = j.get("scalebar").asBool(true);
    const Json& ps = j.get("panels");
    if (!ps.isArray() || ps.size() == 0) return fail("figure layout needs a non-empty \"panels\" array");
    for (size_t i = 0; i < ps.size(); i++) {
        const Json& p = ps.at(i);
        FigurePanelSpec q;
        if (p.isString()) q.type = lc(p.asString());
        else if (p.isObject()) {
            q.type = lc(p.get("type").asString(""));
            q.title = p.get("title").asString("");
            if (p.has("center")) {
                if (!vec3_of(p.get("center"), q.center)) return fail("panel center must be [x, y, z]");
                q.hasCenter = true;
            }
            if (p.has("normal") && !vec3_of(p.get("normal"), q.normal)) return fail("panel normal must be [x, y, z]");
            if (p.has("up") && !vec3_of(p.get("up"), q.up)) return fail("panel up must be [x, y, z]");
            q.view = lc(p.get("view").asString(""));
            q.fovMm = p.get("fov").asNumber(0);
        } else return fail("panel entries must be objects or type names");
        if (!figure_panel_type_ok(q.type)) return fail("unknown panel type '" + q.type + "' (3d, axial, coronal, sagittal, oblique)");
        if (q.type == "oblique" && q.normal.norm() < 1e-9) return fail("oblique panel needs a non-zero normal");
        Vec3 r, u, d;
        if (q.type == "3d" && !q.view.empty() && q.view != "current" && !figure_view_axes(q.view, r, u, d))
            return fail("unknown 3d view '" + q.view + "'");
        s.panels.push_back(q);
    }
    if (s.rows > 0 && s.cols > 0 && (size_t)(s.rows * s.cols) < s.panels.size()) return fail("rows x cols is smaller than the number of panels");
    return true;
}

Json figure_spec_to_json(const FigureSpec& s) {
    Json j = Json::object();
    j.set("rows", s.rows);
    j.set("cols", s.cols);
    Json ps = Json::array();
    ps.push(s.panelW);
    ps.push(s.panelH);
    j.set("panel_size", ps);
    j.set("gap", s.gap);
    j.set("margin", s.margin);
    Json bg = Json::array();
    for (int i = 0; i < 4; i++) bg.push((int)s.background[i]);
    j.set("background", bg);
    j.set("title", s.title);
    j.set("legend", s.legend);
    j.set("legend_volumes", s.legendVolumes);
    j.set("font_scale", (double)s.fontScale);
    j.set("orient", s.orient);
    j.set("scalebar", s.scalebar);
    Json arr = Json::array();
    for (auto& p : s.panels) {
        Json o = Json::object();
        o.set("type", p.type);
        if (!p.title.empty()) o.set("title", p.title);
        if (p.hasCenter) o.set("center", vec3_json(p.center));
        if (p.type == "oblique") {
            o.set("normal", vec3_json(p.normal));
            if (p.up.norm() > 0) o.set("up", vec3_json(p.up));
        }
        if (!p.view.empty()) o.set("view", p.view);
        if (p.fovMm > 0) o.set("fov", p.fovMm);
        arr.push(o);
    }
    j.set("panels", arr);
    return j;
}

bool load_figure_spec(const std::string& path, FigureSpec& s, std::string* err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        if (err) *err = "cannot read " + path;
        return false;
    }
    std::stringstream ss;
    ss << f.rdbuf();
    Json j;
    if (!Json::parse(ss.str(), j, err)) return false;
    return figure_spec_from_json(j, s, err);
}

bool save_figure_spec(const std::string& path, const FigureSpec& s, std::string* err) {
    std::ofstream f(path, std::ios::binary);
    if (!f) {
        if (err) *err = "cannot write " + path;
        return false;
    }
    f << figure_spec_to_json(s).dump(2) << "\n";
    return (bool)f;
}

bool figure_spec_from_kv(const std::vector<std::pair<std::string, std::string>>& kv, FigureSpec& s, std::string* err) {
    auto fail = [&](const std::string& m) {
        if (err) *err = m;
        return false;
    };
    std::vector<std::string> titles;
    bool havePanels = !s.panels.empty();
    for (auto& p : kv) {
        const std::string& k = p.first;
        const std::string& v = p.second;
        char* e = nullptr;
        if (k == "rows" || k == "cols" || k == "gap" || k == "margin") {
            long x = std::strtol(v.c_str(), &e, 10);
            if (!e || *e || x < 0 || x > 512) return fail("bad " + k + " value '" + v + "'");
            if (k == "rows") s.rows = (int)x;
            else if (k == "cols") s.cols = (int)x;
            else if (k == "gap") s.gap = (int)x;
            else s.margin = (int)x;
        } else if (k == "panels") {
            s.panels.clear();
            for (auto& t : split_list(v, ',')) {
                FigurePanelSpec q;
                q.type = lc(t);
                if (!figure_panel_type_ok(q.type)) return fail("unknown panel type '" + t + "'");
                s.panels.push_back(q);
            }
            havePanels = true;
        } else if (k == "titles") {
            titles = split_list(v, ',');
        } else if (k == "size") {
            std::string t = v;
            for (char& c : t)
                if (c == 'x' || c == 'X') c = ',';
            auto d = split_list(t, ',');
            if (d.size() != 2) return fail("size must be WxH");
            s.panelW = std::atoi(d[0].c_str());
            s.panelH = std::atoi(d[1].c_str());
            if (s.panelW < 16 || s.panelH < 16 || s.panelW > 8192 || s.panelH > 8192) return fail("panel size out of range");
        } else if (k == "title") {
            s.title = v;
        } else if (k == "legend") {
            bool ok;
            legend_placement_from_name(lc(v), &ok);
            if (!ok) return fail("legend must be right, bottom, overlay or none");
            s.legend = lc(v);
        } else if (k == "volumes") {
            s.legendVolumes = v == "1" || lc(v) == "true" || lc(v) == "on";
        } else if (k == "transparent") {
            if (v == "1" || lc(v) == "true" || lc(v) == "on") s.background[3] = 0;
        } else if (k == "orient") {
            s.orient = v == "1" || lc(v) == "true" || lc(v) == "on";
        } else if (k == "scalebar") {
            s.scalebar = v == "1" || lc(v) == "true" || lc(v) == "on";
        } else if (k == "font") {
            s.fontScale = (float)std::strtod(v.c_str(), &e);
            if (!e || *e || !(s.fontScale > 0.1f && s.fontScale < 10.f)) return fail("bad font scale");
        } else {
            return fail("unknown figure option '" + k + "'");
        }
    }
    if (!havePanels) return fail("no panels given (panels=3d,axial,...)");
    for (size_t i = 0; i < titles.size() && i < s.panels.size(); i++) s.panels[i].title = titles[i];
    if (s.rows > 0 && s.cols > 0 && (size_t)(s.rows * s.cols) < s.panels.size()) return fail("rows x cols is smaller than the number of panels");
    return true;
}

void figure_grid(const FigureSpec& s, int& rows, int& cols) {
    int n = std::max<int>(1, (int)s.panels.size());
    rows = s.rows;
    cols = s.cols;
    if (rows <= 0 && cols <= 0) {
        cols = (int)std::ceil(std::sqrt((double)n));
        rows = (n + cols - 1) / cols;
    } else if (rows <= 0) rows = (n + cols - 1) / cols;
    else if (cols <= 0) cols = (n + rows - 1) / rows;
}

std::vector<LegendEntry> tissue_legend_entries(const TissueConfig& cfg, const LabelVolume* labels, bool withVolumes,
                                               const std::vector<int>* onlyIds) {
    std::vector<size_t> hist;
    double vox = 0;
    if (labels && !labels->empty()) {
        hist = label_histogram(*labels);
        Vec3 sp = labels->spacing();
        vox = sp.x * sp.y * sp.z;
    }
    std::vector<LegendEntry> out;
    for (auto& c : cfg.classes) {
        if (c.id <= 0 || !c.visible || c.opacity <= 0.001f) continue;
        if (onlyIds && std::find(onlyIds->begin(), onlyIds->end(), c.id) == onlyIds->end()) continue;
        size_t n = (size_t)c.id < hist.size() ? hist[(size_t)c.id] : 0;
        if (!hist.empty() && n == 0 && !onlyIds) continue;
        LegendEntry e;
        e.label = c.label.empty() ? c.name : c.label;
        for (int k = 0; k < 3; k++) e.color[k] = c.color[k];
        e.color[3] = 255;
        if (withVolumes && !hist.empty()) {
            char b[64];
            std::snprintf(b, sizeof b, "%.1f cm3", n * vox / 1000.0);
            e.value = b;
        }
        out.push_back(e);
    }
    return out;
}

LegendPlacement legend_placement_from_name(const std::string& s, bool* ok) {
    if (ok) *ok = true;
    if (s == "right") return LegendPlacement::Right;
    if (s == "bottom") return LegendPlacement::Bottom;
    if (s == "overlay") return LegendPlacement::Overlay;
    if (s == "none" || s == "off" || s == "0") return LegendPlacement::None;
    if (ok) *ok = false;
    return LegendPlacement::Right;
}

Corner corner_from_name(const std::string& s0, bool* ok) {
    std::string s = lc(s0);
    if (ok) *ok = true;
    if (s == "tl" || s == "top-left" || s == "topleft") return Corner::TopLeft;
    if (s == "tr" || s == "top-right" || s == "topright" || s == "1" || s.empty()) return Corner::TopRight;
    if (s == "bl" || s == "bottom-left" || s == "bottomleft") return Corner::BottomLeft;
    if (s == "br" || s == "bottom-right" || s == "bottomright") return Corner::BottomRight;
    if (ok) *ok = false;
    return Corner::TopRight;
}

void annotate_plane_image(Image& img, const Vec3& right, const Vec3& up, double mmPerPixel, bool orient, bool scalebar,
                          float fontScale) {
    float base = std::max(10.f, std::min(img.w, img.h) / 28.f) * fontScale;
    if (orient) {
        OrientationLabelStyle st;
        st.fontPx = base * 1.15f;
        draw_orientation_labels(img, right, up, st);
    }
    if (scalebar && mmPerPixel > 0) {
        ScaleBarStyle sb;
        sb.fontPx = base;
        sb.margin = (int)std::lround(base * 1.5f);
        draw_scale_bar(img, mmPerPixel, sb);
    }
}

void annotate_3d_image(Image& img, const Vec3& right, const Vec3& up, float fontScale) {
    OrientationCubeStyle st;
    st.sizePx = std::max(40, (int)std::lround(std::min(img.w, img.h) * 0.16f * fontScale));
    draw_orientation_cube(img, view_rotation(right, up), st);
}

// ---------------------------------------------------------------- CPU rendering
static void volume_window(const VolumeF& v, double& c, double& w) {
    std::vector<float> s;
    size_t stride = std::max<size_t>(1, v.size() / 2000000);
    for (size_t i = 0; i < v.size(); i += stride) s.push_back(v.data[i]);
    auto_window(s, 0.5, 99.5, c, w);
}

bool figure_plane_axes(const std::string& type, const Vec3& normal, const Vec3& upHint, Vec3& right, Vec3& up) {
    if (type == "axial") { right = Vec3(1, 0, 0); up = Vec3(0, -1, 0); return true; }
    if (type == "coronal") { right = Vec3(1, 0, 0); up = Vec3(0, 0, 1); return true; }
    if (type == "sagittal") { right = Vec3(0, 1, 0); up = Vec3(0, 0, 1); return true; }
    if (type == "oblique") {
        if (normal.norm() < 1e-9) return false;
        Plane p = plane_oblique_radiological(Vec3(), normal, upHint, 10, 10, 1);
        right = p.u.normalized();
        up = (p.v * -1.0).normalized();
        return true;
    }
    return false;
}

bool figure_view_axes(const std::string& view, Vec3& right, Vec3& up, Vec3& viewDir) {
    // viewDir = from the eye toward the patient; right / up = screen axes (LPS)
    std::string v = view.empty() ? "anterior" : view;
    if (v == "anterior") { viewDir = Vec3(0, 1, 0); up = Vec3(0, 0, 1); }
    else if (v == "posterior") { viewDir = Vec3(0, -1, 0); up = Vec3(0, 0, 1); }
    else if (v == "left") { viewDir = Vec3(-1, 0, 0); up = Vec3(0, 0, 1); }
    else if (v == "right") { viewDir = Vec3(1, 0, 0); up = Vec3(0, 0, 1); }
    else if (v == "superior") { viewDir = Vec3(0, 0, -1); up = Vec3(0, -1, 0); }
    else if (v == "inferior") { viewDir = Vec3(0, 0, 1); up = Vec3(0, -1, 0); }
    else return false;
    right = viewDir.cross(up).normalized();
    return true;
}

bool render_plane_cpu(const FigureCpuInput& in, const Vec3& center, const Vec3& right, const Vec3& up, double heightMm,
                      int w, int h, bool transparent, Image& out, std::string* err) {
    if (!in.gray && !in.labels) {
        if (err) *err = "nothing to render (no volume and no labels)";
        return false;
    }
    if (w < 1 || h < 1 || heightMm <= 0) {
        if (err) *err = "bad panel size";
        return false;
    }
    double wc = in.wc, ww = in.ww;
    if (in.gray && ww <= 0) volume_window(*in.gray, wc, ww);
    uint8_t lut[256][4] = {};
    if (in.labels && in.cfg)
        for (auto& c : in.cfg->classes)
            if (c.id > 0 && c.id < 256 && c.visible) {
                for (int k = 0; k < 3; k++) lut[c.id][k] = c.color[k];
                lut[c.id][3] = (uint8_t)std::lround(std::max(0.f, std::min(1.f, c.opacity)) * 255);
            }
    Mat4 gi = in.gray ? in.gray->lps2ijk() : Mat4(), li = in.labels ? in.labels->lps2ijk() : Mat4();
    double px = heightMm / h;
    Vec3 r = right.normalized(), u = up.normalized();
    out.allocate(w, h, PixelFormat::RGBA8);
    float alpha = in.gray ? in.labelAlpha : 1.f;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            Vec3 p = center + r * ((x + 0.5 - 0.5 * w) * px) + u * ((0.5 * h - y - 0.5) * px);
            double g = 0;
            bool inside = false;
            if (in.gray) {
                Vec3 q = gi.apply(p);
                if (q.x >= -0.5 && q.y >= -0.5 && q.z >= -0.5 && q.x <= in.gray->nx - 0.5 && q.y <= in.gray->ny - 0.5 &&
                    q.z <= in.gray->nz - 0.5) {
                    double v = in.gray->sampleLinear(q);
                    if (v == v) {
                        inside = true;
                        g = std::max(0.0, std::min(1.0, (v - (wc - 0.5 * ww)) / std::max(1e-9, ww)));
                    }
                }
            }
            double c[3] = {g, g, g};
            if (in.labels) {
                Vec3 q = li.apply(p);
                int i = (int)std::floor(q.x + 0.5), j = (int)std::floor(q.y + 0.5), k = (int)std::floor(q.z + 0.5);
                if (in.labels->inside(i, j, k)) {
                    inside = true;
                    const uint8_t* L = lut[in.labels->at(i, j, k)];
                    double t = alpha * L[3] / 255.0;
                    for (int m = 0; m < 3; m++) c[m] = c[m] * (1 - t) + L[m] / 255.0 * t;
                }
            }
            uint8_t* o = out.px(x, y);
            if (!inside) {
                o[0] = o[1] = o[2] = 0;
                o[3] = transparent ? 0 : 255;
                continue;
            }
            for (int m = 0; m < 3; m++) o[m] = (uint8_t)std::lround(c[m] * 255);
            o[3] = 255;
        }
    return true;
}

bool render_3d_cpu(const FigureCpuInput& in, const std::string& view, int w, int h, bool transparent, Image& out,
                   Vec3* screenRight, Vec3* screenUp, std::string* err, double* mmPerPixel) {
    Vec3 right, up, dir;
    if (!figure_view_axes(view.empty() || view == "current" ? "anterior" : view, right, up, dir)) {
        if (err) *err = "unknown 3d view '" + view + "'";
        return false;
    }
    TransferFunction tf;
    std::string name = in.tf;
    if (name.empty()) name = in.labels ? "label" : (in.ct ? "ct_bone" : "mr_generic");
    if (!tf_preset(name, tf)) {
        if (err) *err = "unknown transfer function " + name;
        return false;
    }
    const VolumeF* S = in.gray;
    const LabelVolume* L = nullptr;
    if (tf.mode == VRMode::Label) {
        if (!in.labels || !in.cfg) {
            if (err) *err = "label rendering needs labels";
            return false;
        }
        L = in.labels;
        tf.labels.clear();
        for (auto& c : in.cfg->classes) {
            if (c.id <= 0 || c.id > 255) continue;
            LabelTF l;
            l.label = c.id;
            for (int k = 0; k < 3; k++) l.rgba[k] = c.color[k];
            l.rgba[3] = (uint8_t)std::lround(std::max(0.f, std::min(1.f, c.opacity)) * 255);
            l.visible = c.visible;
            tf.labels.push_back(l);
        }
        if (!S || S->nx != L->nx || S->ny != L->ny || S->nz != L->nz) {
            S = nullptr;
            tf.gradient = VRGradient::LabelOpacity;
        }
    } else {
        if (!S) {
            if (err) *err = "intensity rendering needs a volume";
            return false;
        }
        if (tf.intensity.relative) tf = tf_resolve_relative(tf, *S);
    }
    const Mat4& M = L ? L->ijk2lps : S->ijk2lps;
    int nx = L ? L->nx : S->nx, ny = L ? L->ny : S->ny, nz = L ? L->nz : S->nz;
    VRCamera cam = vr_camera_fit(M, nx, ny, nz, dir, up, false, (double)w / h, 1.02);
    {   // tighter orthographic fit: projected box extents instead of the bounding sphere
        Vec3 cr, cu, cf;
        vr_camera_basis(cam, cr, cu, cf);
        double er = 0, eu = 0;
        for (int c = 0; c < 8; c++) {
            Vec3 p = M.apply(Vec3(c & 1 ? nx - 0.5 : -0.5, c & 2 ? ny - 0.5 : -0.5, c & 4 ? nz - 0.5 : -0.5)) - cam.target;
            er = std::max(er, std::fabs(p.dot(cr)));
            eu = std::max(eu, std::fabs(p.dot(cu)));
        }
        double hgt = std::max(2 * eu, 2 * er * h / std::max(1, w)) * 1.04;
        if (hgt > 1e-6) cam.orthoHeightMm = hgt;
    }
    VROptions o;
    o.width = w;
    o.height = h;
    o.stepVoxels = 0.5 / std::max(0.1, in.quality);
    if (!transparent) o.background[3] = 255;
    if (!render_volume(S, L, tf, cam, o, out, err)) return false;
    if (mmPerPixel) *mmPerPixel = cam.orthoHeightMm / h;
    if (screenRight) *screenRight = right;
    if (screenUp) *screenUp = up;
    return true;
}

bool compose_figure_panels(const FigureSpec& s, std::vector<FigurePanel>& panels, const std::vector<LegendEntry>& legend,
                           Image& out, std::string* err) {
    FigureLayout L;
    figure_grid(s, L.rows, L.cols);
    L.gapPx = s.gap;
    L.marginPx = s.margin;
    for (int i = 0; i < 4; i++) L.background[i] = s.background[i];
    L.cellW = s.panelW;
    L.cellH = s.panelH;
    L.titlePx = std::max(10.f, s.panelH / 26.f) * s.fontScale;
    L.figureTitle = s.title;
    L.legend = legend;
    L.legendPlacement = legend.empty() ? LegendPlacement::None : legend_placement_from_name(s.legend);
    L.legendStyle.fontPx = std::max(10.f, s.panelH / 30.f) * s.fontScale;
    L.legendStyle.title = "Tissues";
    return compose_figure(panels, L, out, nullptr, err);
}

static double fit_height(const FigureCpuInput& in, const Vec3& right, const Vec3& up, double aspect) {
    const Mat4& M = in.labels ? in.labels->ijk2lps : in.gray->ijk2lps;
    int nx = in.labels ? in.labels->nx : in.gray->nx, ny = in.labels ? in.labels->ny : in.gray->ny,
        nz = in.labels ? in.labels->nz : in.gray->nz;
    double ex = 0, ey = 0;
    Vec3 c = M.apply(Vec3((nx - 1) / 2.0, (ny - 1) / 2.0, (nz - 1) / 2.0));
    for (int k = 0; k < 8; k++) {
        Vec3 p = M.apply(Vec3(k & 1 ? nx - 0.5 : -0.5, k & 2 ? ny - 0.5 : -0.5, k & 4 ? nz - 0.5 : -0.5)) - c;
        ex = std::max(ex, std::fabs(p.dot(right)));
        ey = std::max(ey, std::fabs(p.dot(up)));
    }
    return 2.0 * std::max(ey, ex / std::max(1e-6, aspect)) * 1.02;
}

bool render_figure_cpu(const FigureCpuInput& in, const FigureSpec& s, Image& out, Json* info, std::string* err) {
    if (!in.gray && !in.labels) {
        if (err) *err = "nothing to render";
        return false;
    }
    if (s.panels.empty()) {
        if (err) *err = "no panels";
        return false;
    }
    const Mat4& M = in.labels ? in.labels->ijk2lps : in.gray->ijk2lps;
    int nx = in.labels ? in.labels->nx : in.gray->nx, ny = in.labels ? in.labels->ny : in.gray->ny,
        nz = in.labels ? in.labels->nz : in.gray->nz;
    Vec3 volC = M.apply(Vec3((nx - 1) / 2.0, (ny - 1) / 2.0, (nz - 1) / 2.0));
    bool transparent = s.background[3] == 0;
    std::vector<FigurePanel> panels;
    Json pinfo = Json::array();
    for (auto& p : s.panels) {
        FigurePanel fp;
        fp.title = p.title;
        Json pj = Json::object();
        pj.set("type", p.type);
        if (p.type == "3d") {
            Vec3 r, u;
            if (!render_3d_cpu(in, p.view, s.panelW, s.panelH, transparent, fp.image, &r, &u, err)) return false;
            if (s.orient) annotate_3d_image(fp.image, r, u, s.fontScale);
            pj.set("view", p.view.empty() ? std::string("anterior") : p.view);
        } else {
            Vec3 r, u;
            if (!figure_plane_axes(p.type, p.normal, p.up, r, u)) {
                if (err) *err = "bad panel orientation";
                return false;
            }
            Vec3 c = p.hasCenter ? p.center : volC;
            double aspect = (double)s.panelW / s.panelH;
            double H = p.fovMm > 0 ? p.fovMm : fit_height(in, r, u, aspect);
            if (!render_plane_cpu(in, c, r, u, H, s.panelW, s.panelH, transparent, fp.image, err)) return false;
            annotate_plane_image(fp.image, r, u, H / s.panelH, s.orient, s.scalebar, s.fontScale);
            Json cj = Json::array();
            cj.push(c.x);
            cj.push(c.y);
            cj.push(c.z);
            pj.set("center", cj);
            pj.set("mm_per_pixel", H / s.panelH);
        }
        pinfo.push(pj);
        panels.push_back(std::move(fp));
    }
    std::vector<LegendEntry> legend;
    if (s.legend != "none" && in.labels && in.cfg) legend = tissue_legend_entries(*in.cfg, in.labels, s.legendVolumes);
    if (!compose_figure_panels(s, panels, legend, out, err)) return false;
    if (info) {
        *info = Json::object();
        info->set("panels", pinfo);
        info->set("legend_entries", (int)legend.size());
        info->set("width", out.w);
        info->set("height", out.h);
    }
    return true;
}

}  // namespace dicom
