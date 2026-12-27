// prefs.cpp - preferences, persistence, key binding tables, contrasting palette.

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

#include "platform.h"
#include "app.h"

namespace mv {

// ------------------------------------------------------------------ small helpers
std::string fmt(const char* f, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    return std::string(buf);
}
std::string lower(const std::string& s) {
    std::string r = s;
    for (auto& c : r) c = (char)std::tolower((unsigned char)c);
    return r;
}
bool parse_double(const std::string& s, double& v) {
    std::string t = lower(s);
    if (t == "inf" || t == "+inf" || t == "infinity") { v = 1e30; return true; }
    if (t == "-inf") { v = -1e30; return true; }
    char* e = nullptr;
    v = std::strtod(s.c_str(), &e);
    return e != s.c_str() && *e == 0;
}
bool parse_bool(const std::string& s, bool cur, bool* ok) {
    std::string t = lower(s);
    if (ok) *ok = true;
    if (t == "1" || t == "on" || t == "true" || t == "yes") return true;
    if (t == "0" || t == "off" || t == "false" || t == "no") return false;
    if (t == "toggle" || t.empty()) return !cur;
    if (ok) *ok = false;
    return cur;
}

// ------------------------------------------------------------------ key actions
const std::vector<KeyAction>& key_actions() {
    static const std::vector<KeyAction> t = {
        {"plane_rot_u_plus", "Rotate plane about U (+)", "plane.rotate u +@rot", "KP_8", true},
        {"plane_rot_u_minus", "Rotate plane about U (-)", "plane.rotate u -@rot", "KP_2", true},
        {"plane_rot_v_plus", "Rotate plane about V (+)", "plane.rotate v +@rot", "KP_4", true},
        {"plane_rot_v_minus", "Rotate plane about V (-)", "plane.rotate v -@rot", "KP_6", true},
        {"plane_rot_n_plus", "Roll plane about normal (+)", "plane.rotate n +@rot", "KP_7", true},
        {"plane_rot_n_minus", "Roll plane about normal (-)", "plane.rotate n -@rot", "KP_9", true},
        {"plane_n_plus", "Translate along normal (+)", "plane.translate n +@trans", "KP_Add", true},
        {"plane_n_minus", "Translate along normal (-)", "plane.translate n -@trans", "KP_Subtract", true},
        {"plane_v_plus", "Translate in-plane along V (+)", "plane.translate v +@trans", "Up", true},
        {"plane_v_minus", "Translate in-plane along V (-)", "plane.translate v -@trans", "Down", true},
        {"plane_u_plus", "Translate in-plane along U (+)", "plane.translate u +@trans", "Right", true},
        {"plane_u_minus", "Translate in-plane along U (-)", "plane.translate u -@trans", "Left", true},
        {"plane_reset", "Reset plane to base, centered", "plane.reset", "KP_5", false},
        {"plane_base", "Cycle base orientation", "plane.base next", "KP_0", false},
        {"clip_flip", "Flip kept side", "clip.flip", "KP_Decimal", false},
        {"clip_mode", "Cycle clip mode", "clip.mode next", "KP_Enter", false},
        {"step_dec", "Decrease step sizes", "plane.stepscale 0.8", "KP_Divide", false},
        {"step_inc", "Increase step sizes", "plane.stepscale 1.25", "KP_Multiply", false},
        {"slice_mode", "Cycle slice display mode", "slice.mode next", "G", false},
        {"ui_legend", "Toggle legend", "ui.legend", "L", false},
        {"ui_help", "Toggle help overlay", "ui.help", "H,F1", false},
        {"ui_tissues", "Toggle tissue panel", "ui.tissues", "T", false},
        {"ui_prefs", "Toggle preferences", "ui.prefs", "P", false},
        {"ui_bbox", "Toggle bounding box", "ui.bbox", "B", false},
        {"ui_inset", "Toggle 2D inset", "ui.inset", "I", false},
        {"ui_meshes", "Toggle meshes", "ui.meshes", "M", false},
        {"ui_console", "Toggle command console", "ui.console", "GRAVE", false},
        {"screenshot", "Save screenshot", "screenshot", "F12,S", false},
        {"view_anterior", "View anterior", "camera.view anterior", "1", false},
        {"view_posterior", "View posterior", "camera.view posterior", "2", false},
        {"view_left", "View left", "camera.view left", "3", false},
        {"view_right", "View right", "camera.view right", "4", false},
        {"view_superior", "View superior", "camera.view superior", "5", false},
        {"view_inferior", "View inferior", "camera.view inferior", "6", false},
        {"camera_reset", "Reset camera", "camera.reset", "R", false},
        {"camera_ortho", "Toggle orthographic", "camera.ortho", "O", false},
        {"ui_close", "Close dialogs", "ui.close", "Escape", false},
        {"file_open", "Open...", "ui.open", "Ctrl+O", false},
        {"file_save", "Save project", "project.save", "Ctrl+S", false},
        {"app_quit", "Quit", "quit", "Ctrl+Q", false},
        {"state_dump", "Dump state JSON", "state.dump", "Ctrl+Shift+D", false},
        {"view_display", "Cycle display mode (mesh / volume / hybrid)", "view.display next", "V", false},
        {"window_preset_next", "Next CT window preset", "window.preset next", "W", false},
        {"bone_outline", "Toggle bone outline", "bone.outline", "Shift+B", false},
        {"bone_edge", "Toggle edge-enhanced gray", "bone.edge", "Shift+E", false},
        {"isolate_pick", "Toggle isolation pick mode", "isolate.mode", "Shift+I", false},
        {"paint_undo", "Undo label edit", "paint.undo", "Ctrl+Z", false},
        {"paint_redo", "Redo label edit", "paint.redo", "Ctrl+Y", false},
        {"export_model", "Export 3D model...", "ui.export_model", "Ctrl+E", false},
        {"export_view", "Export view...", "ui.export_view", "Ctrl+Shift+E", false},
    };
    return t;
}

static const std::vector<std::pair<int, std::string>>& key_names() {
    static std::vector<std::pair<int, std::string>> t;
    if (!t.empty()) return t;
    for (int c = 'A'; c <= 'Z'; c++) t.push_back({c, std::string(1, (char)c)});
    for (int c = '0'; c <= '9'; c++) t.push_back({c, std::string(1, (char)c)});
    for (int i = 0; i <= 9; i++) t.push_back({GLFW_KEY_KP_0 + i, "KP_" + std::to_string(i)});
    for (int i = 1; i <= 12; i++) t.push_back({GLFW_KEY_F1 + i - 1, "F" + std::to_string(i)});
    const std::pair<int, const char*> extra[] = {
        {GLFW_KEY_KP_ADD, "KP_Add"}, {GLFW_KEY_KP_SUBTRACT, "KP_Subtract"},
        {GLFW_KEY_KP_MULTIPLY, "KP_Multiply"}, {GLFW_KEY_KP_DIVIDE, "KP_Divide"},
        {GLFW_KEY_KP_DECIMAL, "KP_Decimal"}, {GLFW_KEY_KP_ENTER, "KP_Enter"},
        {GLFW_KEY_UP, "Up"}, {GLFW_KEY_DOWN, "Down"}, {GLFW_KEY_LEFT, "Left"}, {GLFW_KEY_RIGHT, "Right"},
        {GLFW_KEY_ESCAPE, "Escape"}, {GLFW_KEY_ENTER, "Return"}, {GLFW_KEY_TAB, "Tab"},
        {GLFW_KEY_SPACE, "Space"}, {GLFW_KEY_GRAVE_ACCENT, "GRAVE"}, {GLFW_KEY_BACKSPACE, "BackSpace"},
        {GLFW_KEY_DELETE, "Delete"}, {GLFW_KEY_HOME, "Home"}, {GLFW_KEY_END, "End"},
        {GLFW_KEY_PAGE_UP, "Page_Up"}, {GLFW_KEY_PAGE_DOWN, "Page_Down"}, {GLFW_KEY_INSERT, "Insert"},
        {GLFW_KEY_MINUS, "Minus"}, {GLFW_KEY_EQUAL, "Equal"},
        {GLFW_KEY_PERIOD, "Period"}, {GLFW_KEY_SLASH, "Slash"}, {GLFW_KEY_SEMICOLON, "Semicolon"},
        {GLFW_KEY_LEFT_BRACKET, "BracketLeft"}, {GLFW_KEY_RIGHT_BRACKET, "BracketRight"},
    };
    for (auto& e : extra) t.push_back({e.first, e.second});
    return t;
}
int key_from_name(const std::string& n) {
    std::string l = lower(n);
    if (l == "`" || l == "backquote" || l == "grave_accent") l = "grave";
    if (l == "esc") l = "escape";
    if (l == "enter") l = "return";
    for (auto& e : key_names())
        if (lower(e.second) == l) return e.first;
    return 0;
}
std::string key_name(int key) {
    for (auto& e : key_names())
        if (e.first == key) return e.second;
    return "";
}
std::string format_key_spec(int key, int mods) {
    std::string s;
    if (mods & GLFW_MOD_CONTROL) s += "Ctrl+";
    if (mods & GLFW_MOD_ALT) s += "Alt+";
    if (mods & GLFW_MOD_SHIFT) s += "Shift+";
    return s + key_name(key);
}
std::vector<KeySpec> parse_key_specs(const std::string& str) {
    std::vector<KeySpec> out;
    std::stringstream ss(str);
    std::string item;
    while (std::getline(ss, item, ',')) {
        KeySpec ks;
        size_t p;
        while ((p = item.find('+')) != std::string::npos && p + 1 < item.size()) {
            std::string m = lower(item.substr(0, p));
            if (m == "ctrl" || m == "control") ks.mods |= GLFW_MOD_CONTROL;
            else if (m == "shift") ks.mods |= GLFW_MOD_SHIFT;
            else if (m == "alt") ks.mods |= GLFW_MOD_ALT;
            item = item.substr(p + 1);
        }
        ks.key = key_from_name(item);
        if (ks.key) out.push_back(ks);
    }
    return out;
}


// ------------------------------------------------------------------ Prefs
Prefs::Prefs() { defaults(); }
void Prefs::defaults() {
    static_cast<PrefVals&>(*this) = PrefVals();
    keys.clear();
    for (auto& a : key_actions()) keys[a.id] = a.defKeys;
}

std::vector<PrefEntry> pref_entries(Prefs& p) {
    typedef PrefEntry E;
    std::vector<PrefEntry> v = {
        {E::C3, "background", p.bg, 0, 1, "viewport background color", nullptr},
        {E::F, "light.key", &p.lightKey, 0, 2, "key light intensity", nullptr},
        {E::F, "light.fill", &p.lightFill, 0, 2, "fill light intensity", nullptr},
        {E::F, "light.ambient", &p.ambient, 0, 1, "ambient term", nullptr},
        {E::F, "light.shininess", &p.shininess, 1, 200, "specular exponent", nullptr},
        {E::F, "light.specular", &p.specular, 0, 1, "specular strength", nullptr},
        {E::F, "light.key_x", &p.keyDir[0], -1, 1, "key light direction x (view space)", nullptr},
        {E::F, "light.key_y", &p.keyDir[1], -1, 1, "key light direction y (view space)", nullptr},
        {E::F, "light.key_z", &p.keyDir[2], -1, 1, "key light direction z (view space)", nullptr},
        {E::F, "light.fill_x", &p.fillDir[0], -1, 1, "fill light direction x", nullptr},
        {E::F, "light.fill_y", &p.fillDir[1], -1, 1, "fill light direction y", nullptr},
        {E::F, "light.fill_z", &p.fillDir[2], -1, 1, "fill light direction z", nullptr},
        {E::F, "plane.rot_step", &p.rotStep, 0.05f, 90, "rotation step (deg)", nullptr},
        {E::F, "plane.trans_step", &p.transStep, 0.05f, 100, "translation step (mm)", nullptr},
        {E::F, "plane.fine_factor", &p.fineFactor, 0.01f, 1, "Shift multiplier", nullptr},
        {E::F, "plane.coarse_factor", &p.coarseFactor, 1, 50, "Ctrl multiplier", nullptr},
        {E::F, "mouse.rotate_sens", &p.mouseRotSens, 0.1f, 5, "rotation sensitivity", nullptr},
        {E::F, "mouse.pan_sens", &p.mousePanSens, 0.1f, 5, "pan sensitivity", nullptr},
        {E::F, "mouse.zoom_sens", &p.zoomSens, 0.1f, 5, "zoom sensitivity", nullptr},
        {E::B, "mouse.invert_rotate", &p.invertRotate, 0, 1, "invert rotation", nullptr},
        {E::B, "mouse.invert_pan", &p.invertPan, 0, 1, "invert pan", nullptr},
        {E::B, "mouse.invert_zoom", &p.invertZoom, 0, 1, "invert zoom", nullptr},
        {E::S, "screenshot.dir", &p.screenshotDir, 0, 0, "screenshot directory", nullptr},
        {E::E, "slice.default_mode", &p.defaultSliceMode, 0, 0, "default slice mode", "gray|label|blend"},
        {E::F, "slice.default_center", &p.winCenter, -1e6f, 1e6f, "default window center (0/0 = auto)", nullptr},
        {E::F, "slice.default_width", &p.winWidth, 0, 1e6f, "default window width (0/0 = auto)", nullptr},
        {E::F, "clip.slab_mm", &p.slabMm, 0.1f, 500, "default slab thickness (mm)", nullptr},
        {E::F, "clip.ghost_alpha", &p.ghostAlpha, 0, 1, "ghost opacity of removed side", nullptr},
        {E::F, "slice.blend_alpha", &p.blendAlpha, 0, 1, "label overlay alpha in blend mode", nullptr},
        {E::B, "slice.hidden_dark", &p.hiddenDark, 0, 1, "hidden tissues dark (else transparent) in label slice", nullptr},
        {E::F, "mesh.smooth_sigma", &p.meshSmoothSigma, 0, 5, "pre-smoothing sigma (voxels) for re-meshing", nullptr},
        {E::I, "mesh.smooth_iters", &p.meshSmoothIters, 0, 100, "Taubin smoothing iterations for re-meshing", nullptr},
        {E::F, "mesh.decimate", &p.meshDecimate, 0.02f, 1, "fraction of triangles kept when re-meshing", nullptr},
        {E::I, "mesh.downsample", &p.meshDownsample, 1, 8, "voxel stride for re-meshing", nullptr},
        {E::I, "mesh.max_triangles", &p.meshMaxTris, 0, 100000000, "per-tissue triangle cap for re-meshing and project saves (0 = off)", nullptr},
        {E::B, "export.full_resolution", &p.exportFull, 0, 1, "export.mesh re-extracts full-resolution meshes", nullptr},
        {E::B, "slice.maskbody", &p.maskBody, 0, 1, "gray/blend cap only inside the body mask (labels != 0)", nullptr},
        {E::I, "view.max_display_tris", &p.maxDisplayTris, 1000, 100000000, "display decimation threshold", nullptr},
        {E::I, "tissue.auto_apply_ms", &p.autoApplyMs, 50, 10000, "auto-apply debounce (ms)", nullptr},
        {E::F, "camera.fov", &p.fovDeg, 10, 90, "perspective field of view (deg)", nullptr},
        {E::F, "inset.extent_mm", &p.insetMm, 0, 2000, "2D inset extent (0 = fit model)", nullptr},
        {E::B, "ui.legend_default", &p.showLegend, 0, 1, "show legend", nullptr},
        {E::B, "ui.hud_default", &p.showHud, 0, 1, "show HUD", nullptr},
        {E::B, "ui.axes_default", &p.showAxes, 0, 1, "show orientation axes", nullptr},
        {E::B, "bone.outline", &p.boneOutline, 0, 1, "outline of the bone classes on slices", nullptr},
        {E::C3, "bone.outline_color", p.boneOutlineColor, 0, 1, "bone outline color", nullptr},
        {E::F, "bone.outline_width", &p.boneOutlineWidth, 0.5f, 10, "bone outline width (screen pixels)", nullptr},
        {E::S, "bone.outline_classes", &p.boneOutlineClasses, 0, 0, "bone class name patterns (comma list; empty = marrow,cortex,cortical,cancellous,bone,posterior_elements)", nullptr},
        {E::B, "bone.edge", &p.boneEdge, 0, 1, "edge-enhanced gray display (unsharp mask)", nullptr},
        {E::F, "bone.edge_strength", &p.boneEdgeStrength, 0, 2, "edge enhancement strength", nullptr},
        {E::B, "bone.classes", &p.boneClasses, 0, 1, "bone (marrow / cortex) classes enabled in the classification", nullptr},
        {E::B, "bone.field", &p.boneField, 0, 1, "show the smooth bone field surface", nullptr},
        {E::F, "volume.quality", &p.volQuality, 0.1f, 8, "volume rendering quality (step = 0.5/Q voxels)", nullptr},
        {E::F, "volume.opacity", &p.volOpacity, 0, 4, "volume rendering opacity scale", nullptr},
    };
    return v;
}

bool pref_set(Prefs& p, const std::string& name, const std::vector<std::string>& vals, std::string* err) {
    if (name.compare(0, 4, "key.") == 0) {
        std::string id = name.substr(4);
        bool known = false;
        for (auto& a : key_actions()) if (id == a.id) known = true;
        if (!known) { if (err) *err = "unknown key action " + id; return false; }
        std::string spec;
        for (size_t i = 0; i < vals.size(); i++) spec += (i ? "," : "") + vals[i];
        if (parse_key_specs(spec).empty()) { if (err) *err = "bad key spec " + spec; return false; }
        p.keys[id] = spec;
        return true;
    }
    for (auto& e : pref_entries(p)) {
        if (name != e.name) continue;
        if (vals.empty()) { if (err) *err = "missing value"; return false; }
        double d = 0;
        switch (e.kind) {
            case PrefEntry::F:
                if (!parse_double(vals[0], d)) { if (err) *err = "bad number"; return false; }
                *(float*)e.p = (float)std::min<double>(std::max<double>(d, e.lo), e.hi);
                return true;
            case PrefEntry::I:
                if (!parse_double(vals[0], d)) { if (err) *err = "bad number"; return false; }
                *(int*)e.p = (int)std::min<double>(std::max<double>(std::lround(d), e.lo), e.hi);
                return true;
            case PrefEntry::B: {
                bool ok;
                bool b = parse_bool(vals[0], *(bool*)e.p, &ok);
                if (!ok) { if (err) *err = "bad boolean"; return false; }
                *(bool*)e.p = b;
                return true;
            }
            case PrefEntry::C3: {
                if (vals.size() < 3) { if (err) *err = "need r g b"; return false; }
                double c[3];
                for (int i = 0; i < 3; i++) if (!parse_double(vals[(size_t)i], c[i])) { if (err) *err = "bad number"; return false; }
                bool big = c[0] > 1.0001 || c[1] > 1.0001 || c[2] > 1.0001;
                for (int i = 0; i < 3; i++) ((float*)e.p)[i] = (float)std::min(1.0, std::max(0.0, big ? c[i] / 255.0 : c[i]));
                return true;
            }
            case PrefEntry::S:
                *(std::string*)e.p = vals[0];
                return true;
            case PrefEntry::E: {
                std::string o = std::string("|") + e.opts + "|";
                if (o.find("|" + lower(vals[0]) + "|") == std::string::npos) { if (err) *err = std::string("expected one of ") + e.opts; return false; }
                *(std::string*)e.p = lower(vals[0]);
                return true;
            }
        }
    }
    if (err) *err = "unknown preference " + name;
    return false;
}

std::string pref_get(Prefs& p, const std::string& name, bool* found) {
    if (found) *found = true;
    if (name.compare(0, 4, "key.") == 0) {
        auto it = p.keys.find(name.substr(4));
        if (it != p.keys.end()) return it->second;
    }
    for (auto& e : pref_entries(p)) {
        if (name != e.name) continue;
        switch (e.kind) {
            case PrefEntry::F: return fmt("%g", *(float*)e.p);
            case PrefEntry::I: return fmt("%d", *(int*)e.p);
            case PrefEntry::B: return *(bool*)e.p ? "1" : "0";
            case PrefEntry::C3: return fmt("%g %g %g", ((float*)e.p)[0], ((float*)e.p)[1], ((float*)e.p)[2]);
            default: return *(std::string*)e.p;
        }
    }
    if (found) *found = false;
    return "";
}

JV prefs_to_json(Prefs& p) {
    JV j = JV::obj();
    for (auto& e : pref_entries(p)) {
        switch (e.kind) {
            case PrefEntry::F: j.set(e.name, JV::num(*(float*)e.p)); break;
            case PrefEntry::I: j.set(e.name, JV::num(*(int*)e.p)); break;
            case PrefEntry::B: j.set(e.name, JV::boolean(*(bool*)e.p)); break;
            case PrefEntry::C3: j.set(e.name, JV::vec3(((float*)e.p)[0], ((float*)e.p)[1], ((float*)e.p)[2])); break;
            default: j.set(e.name, JV::str(*(std::string*)e.p));
        }
    }
    JV k = JV::obj();
    for (auto& kv : p.keys) k.set(kv.first, JV::str(kv.second));
    j.set("keys", k);
    JV tc = JV::obj();
    for (auto& kv : p.tissueColors) tc.set(kv.first, JV::vec3(kv.second[0], kv.second[1], kv.second[2]));
    j.set("tissue_colors", tc);
    return j;
}

void prefs_from_json(Prefs& p, const JV& j) {
    if (j.t != JV::Obj) return;
    for (auto& e : pref_entries(p)) {
        const JV* v = j.get(e.name);
        if (!v) continue;
        std::vector<std::string> vals;
        if (v->t == JV::Num) vals.push_back(fmt("%.9g", v->n));
        else if (v->t == JV::Bool) vals.push_back(v->b ? "1" : "0");
        else if (v->t == JV::Str) vals.push_back(v->s);
        else if (v->t == JV::Arr) for (auto& x : v->a) vals.push_back(fmt("%.9g", x.numOr(0)));
        std::string err;
        pref_set(p, e.name, vals, &err);
    }
    if (const JV* k = j.get("keys"))
        for (auto& kv : k->o) {
            bool known = false;
            for (auto& a : key_actions()) if (kv.first == a.id) known = true;
            if (known && kv.second.t == JV::Str && !parse_key_specs(kv.second.s).empty()) p.keys[kv.first] = kv.second.s;
        }
    if (const JV* tc = j.get("tissue_colors"))
        for (auto& kv : tc->o)
            if (kv.second.t == JV::Arr && kv.second.a.size() == 3)
                p.tissueColors[kv.first] = {(int)kv.second.a[0].numOr(0), (int)kv.second.a[1].numOr(0), (int)kv.second.a[2].numOr(0)};
}

std::string prefs_default_path() {
    if (const char* e = std::getenv("DICOMVIEW_PREFS")) return e;
    return dicom::plat::config_dir() + "/dicomview/prefs.json";
}

static void mkdirs(const std::string& path) {
    dicom::plat::make_parent_dirs(path);
}

bool prefs_save(Prefs& p, const std::string& path, std::string* err) {
    mkdirs(path);
    std::string out;
    json_dump(prefs_to_json(p), out);
    std::ofstream f(path, std::ios::binary);
    if (!f) { if (err) *err = "cannot write " + path; return false; }
    f << out << "\n";
    return true;
}

bool prefs_load(Prefs& p, const std::string& path, std::string* err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { if (err) *err = "cannot read " + path; return false; }
    std::stringstream ss;
    ss << f.rdbuf();
    JV j;
    std::string e2;
    if (!json_parse(ss.str(), j, &e2)) { if (err) *err = path + ": " + e2; return false; }
    prefs_from_json(p, j);
    return true;
}

// ------------------------------------------------------------------ contrasting palette
static void rgb2lab(const double rgb[3], double lab[3]) {
    double c[3];
    for (int i = 0; i < 3; i++) c[i] = rgb[i] <= 0.04045 ? rgb[i] / 12.92 : std::pow((rgb[i] + 0.055) / 1.055, 2.4);
    double X = (0.4124 * c[0] + 0.3576 * c[1] + 0.1805 * c[2]) / 0.95047;
    double Y = (0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]);
    double Z = (0.0193 * c[0] + 0.1192 * c[1] + 0.9505 * c[2]) / 1.08883;
    auto f = [](double t) { return t > 0.008856 ? std::cbrt(t) : 7.787 * t + 16.0 / 116.0; };
    lab[0] = 116 * f(Y) - 16;
    lab[1] = 500 * (f(X) - f(Y));
    lab[2] = 200 * (f(Y) - f(Z));
}

std::vector<std::array<int, 3>> contrasting_palette(int n, const float bg[3]) {
    std::vector<std::array<int, 3>> cand;
    std::vector<std::array<double, 3>> candLab;
    for (int r = 0; r <= 5; r++)
        for (int g = 0; g <= 5; g++)
            for (int b = 0; b <= 5; b++) {
                double rgb[3] = {r / 5.0, g / 5.0, b / 5.0}, lab[3];
                rgb2lab(rgb, lab);
                double mx = std::max(rgb[0], std::max(rgb[1], rgb[2])), mn = std::min(rgb[0], std::min(rgb[1], rgb[2]));
                if (lab[0] < 30 || lab[0] > 92) continue;
                if (mx - mn < 0.25) continue;     // skip grays (gray is used by the MRI itself)
                cand.push_back({r * 51, g * 51, b * 51});
                candLab.push_back({lab[0], lab[1], lab[2]});
            }
    std::vector<std::array<double, 3>> chosen;
    double bgl[3], bgc[3] = {bg[0], bg[1], bg[2]};
    rgb2lab(bgc, bgl);
    chosen.push_back({bgl[0], bgl[1], bgl[2]});
    std::vector<std::array<int, 3>> out;
    std::vector<char> used(cand.size(), 0);
    for (int k = 0; k < n; k++) {
        double best = -1;
        size_t bi = 0;
        for (size_t i = 0; i < cand.size(); i++) {
            if (used[i]) continue;
            double dm = 1e30;
            for (auto& c : chosen) {
                double d = std::sqrt((candLab[i][0] - c[0]) * (candLab[i][0] - c[0]) + (candLab[i][1] - c[1]) * (candLab[i][1] - c[1]) +
                                     (candLab[i][2] - c[2]) * (candLab[i][2] - c[2]));
                dm = std::min(dm, d);
            }
            if (dm > best) { best = dm; bi = i; }
        }
        if (best < 0) { bi = (size_t)k % cand.size(); }
        used[bi] = 1;
        out.push_back(cand[bi]);
        chosen.push_back(candLab[bi]);
    }
    return out;
}

}  // namespace mv
