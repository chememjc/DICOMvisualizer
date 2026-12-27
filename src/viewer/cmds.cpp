// cmds.cpp - the command registry (single source of truth for every user action), key dispatch, state dump.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

#include "platform.h"
#include "app.h"
#include "json.h"

namespace mv {

#define ERR(...) return CmdResult{false, fmt(__VA_ARGS__)}
#define OKMSG(...) return CmdResult{true, fmt(__VA_ARGS__)}
typedef const std::vector<std::string>& Args;

static bool need(Args v, size_t n) { return v.size() >= n; }

static bool flag_arg(Args v, size_t i, bool cur, bool& out) {
    if (v.size() <= i) { out = !cur; return true; }
    bool ok;
    out = parse_bool(v[i], cur, &ok);
    return ok;
}

static int axis_of(const std::string& s) {
    std::string l = lower(s);
    if (l == "u") return 0;
    if (l == "v") return 1;
    if (l == "n" || l == "normal") return 2;
    return -1;
}

// ------------------------------------------------------------------ plane / clip
static CmdResult c_plane_rotate(App& a, Args v) {
    double d;
    if (!need(v, 2) || axis_of(v[0]) < 0 || !parse_double(v[1], d)) ERR("usage: plane.rotate u|v|n degrees");
    plane_rotate(a, axis_of(v[0]), d);
    OKMSG("rotated about %s by %g deg", v[0].c_str(), d);
}
static CmdResult c_plane_translate(App& a, Args v) {
    double d;
    if (!need(v, 2) || axis_of(v[0]) < 0 || !parse_double(v[1], d)) ERR("usage: plane.translate u|v|n mm");
    plane_translate(a, axis_of(v[0]), d);
    OKMSG("translated along %s by %g mm", v[0].c_str(), d);
}
static CmdResult c_plane_base(App& a, Args v) {
    if (!need(v, 1)) ERR("usage: plane.base axial|coronal|sagittal|next");
    std::string s = lower(v[0]);
    if (s == "next") a.pl.base = (BaseOri)(((int)a.pl.base + 1) % 3);
    else if (s == "axial") a.pl.base = BASE_AXIAL;
    else if (s == "coronal") a.pl.base = BASE_CORONAL;
    else if (s == "sagittal") a.pl.base = BASE_SAGITTAL;
    else ERR("unknown base orientation %s", v[0].c_str());
    plane_reset(a, false);
    OKMSG("base orientation %s", base_name(a.pl.base));
}
static CmdResult c_plane_reset(App& a, Args) {
    plane_reset(a, true);
    OKMSG("plane reset to %s, centered", base_name(a.pl.base));
}
static CmdResult c_plane_set(App& a, Args v) {
    double d[6];
    if (v.size() < 6) ERR("usage: plane.set cx cy cz nx ny nz");
    for (int i = 0; i < 6; i++) if (!parse_double(v[(size_t)i], d[i])) ERR("bad number %s", v[(size_t)i].c_str());
    Vec3 n(d[3], d[4], d[5]);
    if (n.norm() < 1e-9) ERR("normal must be non-zero");
    n = n.normalized();
    Vec3 u0, v0, n0;
    base_frame(a.pl.base, u0, v0, n0);
    Vec3 hint = v0;
    if (std::fabs(hint.dot(n)) > 0.95) hint = u0;
    Vec3 u = hint.cross(n).normalized();
    Vec3 vv = n.cross(u).normalized();
    a.pl.c = Vec3(d[0], d[1], d[2]);
    a.pl.u = u; a.pl.v = vv; a.pl.n = n;
    OKMSG("plane set");
}
static CmdResult c_plane_center(App& a, Args v) {
    double d[3];
    if (v.size() < 3) ERR("usage: plane.center x y z");
    for (int i = 0; i < 3; i++) if (!parse_double(v[(size_t)i], d[i])) ERR("bad number");
    a.pl.c = Vec3(d[0], d[1], d[2]);
    OKMSG("center set");
}
static CmdResult c_plane_step(App& a, Args v) {
    double d;
    if (v.size() < 2 || !parse_double(v[1], d) || d <= 0) ERR("usage: plane.step rot|trans value");
    if (lower(v[0]) == "rot") a.pl.rotStep = (float)std::min(90.0, d);
    else if (lower(v[0]) == "trans") a.pl.transStep = (float)std::min(200.0, d);
    else ERR("usage: plane.step rot|trans value");
    OKMSG("step rot=%g deg trans=%g mm", a.pl.rotStep, a.pl.transStep);
}
static CmdResult c_plane_stepscale(App& a, Args v) {
    double f;
    if (v.empty() || !parse_double(v[0], f) || f <= 0) ERR("usage: plane.stepscale factor");
    a.pl.rotStep = (float)std::max(0.05, std::min(90.0, a.pl.rotStep * f));
    a.pl.transStep = (float)std::max(0.05, std::min(200.0, a.pl.transStep * f));
    OKMSG("step rot=%g deg trans=%g mm", a.pl.rotStep, a.pl.transStep);
}
static CmdResult c_plane_cap(App& a, Args v) {
    if (v.empty()) ERR("usage: plane.cap auto|on|off");
    std::string s = lower(v[0]);
    if (s == "auto") a.pl.capMode = 1;
    else if (s == "on" || s == "1") a.pl.capMode = 2;
    else if (s == "off" || s == "0") a.pl.capMode = 0;
    else ERR("usage: plane.cap auto|on|off");
    OKMSG("cap %s", s.c_str());
}
static CmdResult c_plane_arcball(App& a, Args v) {
    double d[4];
    if (v.size() < 4) ERR("usage: plane.arcball x0 y0 x1 y1 (normalized -1..1)");
    for (int i = 0; i < 4; i++) if (!parse_double(v[(size_t)i], d[i])) ERR("bad number");
    plane_arcball(a, d[0], d[1], d[2], d[3]);
    return CmdResult{true, ""};
}
static CmdResult c_clip_mode(App& a, Args v) {
    if (v.empty()) ERR("usage: clip.mode off|above|below|slab|ghost|next");
    std::string s = lower(v[0]);
    if (s == "next") a.pl.clip = (ClipMode)(((int)a.pl.clip + 1) % 5);
    else if (s == "off") a.pl.clip = CLIP_OFF;
    else if (s == "above") a.pl.clip = CLIP_ABOVE;
    else if (s == "below") a.pl.clip = CLIP_BELOW;
    else if (s == "slab") a.pl.clip = CLIP_SLAB;
    else if (s == "ghost") a.pl.clip = CLIP_GHOST;
    else ERR("unknown clip mode %s", v[0].c_str());
    OKMSG("clip mode %s", clip_name(a.pl.clip));
}
static CmdResult c_clip_flip(App& a, Args) {
    if (a.pl.clip == CLIP_ABOVE) a.pl.clip = CLIP_BELOW;
    else if (a.pl.clip == CLIP_BELOW) a.pl.clip = CLIP_ABOVE;
    else if (a.pl.clip == CLIP_GHOST) a.pl.ghostKeepAbove = !a.pl.ghostKeepAbove;
    else OKMSG("flip has no effect in mode %s", clip_name(a.pl.clip));
    OKMSG("kept side flipped: mode %s", clip_name(a.pl.clip));
}
static CmdResult c_clip_slab(App& a, Args v) {
    double d;
    if (v.empty() || !parse_double(v[0], d) || d <= 0) ERR("usage: clip.slab mm (> 0)");
    a.pl.slabMm = (float)std::min(d, 2000.0);
    OKMSG("slab thickness %g mm", a.pl.slabMm);
}
static CmdResult c_clip_ghost(App& a, Args v) {
    double d;
    if (v.empty() || !parse_double(v[0], d)) ERR("usage: clip.ghost alpha");
    a.prefs.ghostAlpha = (float)std::max(0.0, std::min(1.0, d));
    OKMSG("ghost alpha %g", a.prefs.ghostAlpha);
}

// ------------------------------------------------------------------ slice display
static CmdResult c_slice_mode(App& a, Args v) {
    if (v.empty()) ERR("usage: slice.mode gray|label|blend|next");
    std::string s = lower(v[0]);
    SliceMode m = a.pl.slice;
    if (s == "next") {
        int n = ((int)m + 1) % 3;
        if (!a.hasLabels && n != SL_GRAY) n = SL_GRAY;
        m = (SliceMode)n;
    } else if (s == "gray") m = SL_GRAY;
    else if (s == "label") m = SL_LABEL;
    else if (s == "blend") m = SL_BLEND;
    else ERR("unknown slice mode %s", v[0].c_str());
    if (!a.hasLabels && m != SL_GRAY) ERR("no label volume loaded: label/blend slice modes are disabled");
    if (a.grays.empty() && m == SL_GRAY && a.hasLabels) ERR("no intensity volume loaded: gray mode unavailable");
    a.pl.slice = m;
    OKMSG("slice mode %s", slice_name(m));
}
static CmdResult c_slice_channel(App& a, Args v) {
    if (v.empty()) ERR("usage: slice.channel NAME (available: see state.dump slice.channels)");
    int i = gray_index(a, v[0]);
    if (i < 0) {
        std::string l;
        for (auto& g : a.grays) l += g.name + " ";
        ERR("unknown channel %s (available: %s)", v[0].c_str(), l.c_str());
    }
    a.grayCur = i;
    a.pl.channel = a.grays[(size_t)i].name;
    OKMSG("gray source %s", a.pl.channel.c_str());
}
static CmdResult c_slice_wl(App& a, Args v) {
    GrayEntry* g = cur_gray(a);
    if (!g) ERR("no intensity volume loaded");
    ensure_gray_stats(*g);
    if (!v.empty() && lower(v[0]) == "auto") {
        g->autoWL = true;
        g->wc = 0.5f * (g->lo + g->hi);
        g->ww = g->hi - g->lo;
        g->preset.clear();
        a.vol.tfKey.clear();
        OKMSG("window auto: center %g width %g", g->wc, g->ww);
    }
    double c, w;
    if (v.size() < 2 || !parse_double(v[0], c) || !parse_double(v[1], w) || w <= 0) ERR("usage: slice.wl center width | auto");
    g->wc = (float)c;
    g->ww = (float)w;
    g->autoWL = false;
    g->preset.clear();
    a.vol.tfKey.clear();
    OKMSG("window center %g width %g%s%s", c, w, g->units.empty() ? "" : " ", g->units.c_str());
}
static CmdResult c_slice_blend(App& a, Args v) {
    double d;
    if (v.empty() || !parse_double(v[0], d)) ERR("usage: slice.blend alpha");
    a.pl.blend = (float)std::max(0.0, std::min(1.0, d));
    OKMSG("blend alpha %g", a.pl.blend);
}
static CmdResult c_slice_maskbody(App& a, Args v) {
    bool nv;
    if (!flag_arg(v, 0, a.prefs.maskBody, nv)) ERR("usage: slice.maskbody 0|1");
    a.prefs.maskBody = nv;
    OKMSG("body mask %d%s", nv ? 1 : 0, a.hasLabels ? "" : " (no labels loaded: no effect)");
}
static CmdResult c_slice_hidden(App& a, Args v) {
    if (v.empty()) ERR("usage: slice.hidden dark|transparent");
    std::string s = lower(v[0]);
    if (s != "dark" && s != "transparent") ERR("usage: slice.hidden dark|transparent");
    a.prefs.hiddenDark = s == "dark";
    OKMSG("hidden tissues %s in label slice", s.c_str());
}

// ------------------------------------------------------------------ tissues
static void touch_tissue(App& a) { a.lutDirty = true; }

static CmdResult c_tissue_show(App& a, Args v) {
    if (v.empty()) ERR("usage: tissue.show NAME|all|none [0|1|toggle]");
    std::string s = lower(v[0]);
    if (s == "all" || s == "none") { tissue_set_visible_all(a, s == "all"); OKMSG("tissues %s", s.c_str()); }
    dicom::TissueClass* c = tissue_find_mut(a, v[0]);
    if (!c) ERR("unknown tissue %s", v[0].c_str());
    bool nv;
    if (!flag_arg(v, 1, c->visible, nv)) ERR("bad boolean %s", v[1].c_str());
    c->visible = nv;
    touch_tissue(a);
    OKMSG("%s visible=%d", c->name.c_str(), nv ? 1 : 0);
}
static CmdResult c_tissue_solo(App& a, Args v) {
    if (v.empty()) ERR("usage: tissue.solo NAME");
    dicom::TissueClass* c = tissue_find_mut(a, v[0]);
    if (!c) ERR("unknown tissue %s", v[0].c_str());
    for (auto& x : a.prj.cfg.classes) x.visible = (&x == c);
    touch_tissue(a);
    OKMSG("solo %s", c->name.c_str());
}
static CmdResult c_tissue_color(App& a, Args v) {
    if (v.size() < 4) ERR("usage: tissue.color NAME r g b (0-255)");
    dicom::TissueClass* c = tissue_find_mut(a, v[0]);
    if (!c) ERR("unknown tissue %s", v[0].c_str());
    double d[3];
    for (int i = 0; i < 3; i++) if (!parse_double(v[(size_t)i + 1], d[i])) ERR("bad number");
    for (int i = 0; i < 3; i++) c->color[i] = (uint8_t)std::max(0.0, std::min(255.0, std::round(d[i])));
    a.prefs.tissueColors[c->name] = {c->color[0], c->color[1], c->color[2]};
    touch_tissue(a);
    OKMSG("%s color %d %d %d", c->name.c_str(), c->color[0], c->color[1], c->color[2]);
}
static CmdResult c_tissue_opacity(App& a, Args v) {
    double d;
    if (v.size() < 2 || !parse_double(v[1], d)) ERR("usage: tissue.opacity NAME alpha");
    if (lower(v[0]) == "all") { for (auto& x : a.prj.cfg.classes) x.opacity = (float)std::max(0.0, std::min(1.0, d)); touch_tissue(a); OKMSG("all opacity %g", d); }
    dicom::TissueClass* c = tissue_find_mut(a, v[0]);
    if (!c) ERR("unknown tissue %s", v[0].c_str());
    c->opacity = (float)std::max(0.0, std::min(1.0, d));
    touch_tissue(a);
    OKMSG("%s opacity %g", c->name.c_str(), c->opacity);
}
// Config channel slot of a channel name (case-insensitive); error text lists the configured names.
static int cfg_channel(App& a, const std::string& name, std::string& err) {
    int k = a.prj.cfg.channelIndex(name);
    if (k >= 0) return k;
    std::string l;
    for (auto& c : a.prj.cfg.channels) l += (l.empty() ? "" : " ") + c.name;
    err = "unknown channel " + name + " (configured channels: " + (l.empty() ? "none" : l) + ")";
    return -1;
}
static CmdResult c_tissue_range(App& a, Args v) {
    if (v.size() < 4) ERR("usage: tissue.range NAME CH lo hi (CH = a configured channel; lo may be -inf, hi may be inf)");
    dicom::TissueClass* c = tissue_find_mut(a, v[0]);
    if (!c) ERR("unknown tissue %s", v[0].c_str());
    std::string e;
    int ch = cfg_channel(a, v[1], e);
    if (ch < 0) ERR("%s", e.c_str());
    double lo, hi;
    if (!parse_double(v[2], lo) || !parse_double(v[3], hi)) ERR("bad number");
    // signed values; +-inf (stored +-1e30) = open end
    lo = std::max(lo, -(double)dicom::kOpenRange);
    hi = std::min(hi, (double)dicom::kOpenRange);
    if (lo > hi) ERR("lo > hi");
    c->lo[ch] = (float)lo;
    c->hi[ch] = (float)hi;
    c->hasRange[ch] = true;
    mark_seg_dirty(a);
    OKMSG("%s %s range [%g, %g]", c->name.c_str(), a.prj.cfg.channelName(ch).c_str(), lo, hi);
}
static CmdResult c_tissue_enable_range(App& a, Args v) {
    if (v.size() < 3) ERR("usage: tissue.enable_range NAME CH 0|1");
    dicom::TissueClass* c = tissue_find_mut(a, v[0]);
    if (!c) ERR("unknown tissue %s", v[0].c_str());
    std::string e;
    int ch = cfg_channel(a, v[1], e);
    if (ch < 0) ERR("%s", e.c_str());
    bool ok, nv = parse_bool(v[2], c->hasRange[ch], &ok);
    if (!ok) ERR("bad boolean");
    if (nv && !c->hasRange[ch]) {
        // enabling a range that was never set: start fully open
        c->lo[ch] = -dicom::kOpenRange;
        c->hi[ch] = dicom::kOpenRange;
    }
    c->hasRange[ch] = nv;
    mark_seg_dirty(a);
    OKMSG("%s %s range enabled=%d", c->name.c_str(), a.prj.cfg.channelName(ch).c_str(), nv ? 1 : 0);
}
static CmdResult c_tissue_priority(App& a, Args v) {
    double d;
    if (v.size() < 2 || !parse_double(v[1], d)) ERR("usage: tissue.priority NAME n");
    dicom::TissueClass* c = tissue_find_mut(a, v[0]);
    if (!c) ERR("unknown tissue %s", v[0].c_str());
    c->priority = (int)d;
    mark_seg_dirty(a);
    OKMSG("%s priority %d", c->name.c_str(), c->priority);
}
static CmdResult c_tissue_apply(App& a, Args v) {
    std::string e;
    bool force = !v.empty() && lower(v[0]) == "force";
    if (!force && !a.segDirty) OKMSG("no pending range/priority changes (use 'tissue.apply force' to re-run anyway)");
    if (!start_remesh(a, force, &e)) {
        if (e == "busy") { a.applyAgain = true; OKMSG("job running; will re-apply when it finishes"); }
        ERR("%s", e.c_str());
    }
    a.blockJobs = a.headless;
    OKMSG("re-classify started");
}
static CmdResult c_tissue_auto(App& a, Args v) {
    bool nv;
    if (!flag_arg(v, 0, a.ui.autoApply, nv)) ERR("bad boolean");
    a.ui.autoApply = nv;
    OKMSG("auto-apply %d", nv ? 1 : 0);
}
static CmdResult c_tissue_reset(App& a, Args v) {
    if (!v.empty()) {
        std::string e;
        if (!tissue_reset_class(a, v[0], &e)) ERR("%s", e.c_str());
        OKMSG("%s reset to the defaults of preset %s", v[0].c_str(), a.prj.cfg.presetName.c_str());
    }
    tissue_defaults(a);
    OKMSG("tissue config reset to defaults");
}
static CmdResult c_tissue_select(App& a, Args v) {
    if (v.empty()) ERR("usage: tissue.select NAME");
    for (size_t i = 0; i < a.prj.cfg.classes.size(); i++)
        if (&a.prj.cfg.classes[i] == tissue_find(a, v[0])) { a.selTissue = (int)i; OKMSG("selected %s", v[0].c_str()); }
    ERR("unknown tissue %s", v[0].c_str());
}
static CmdResult c_tissue_stats(App& a, Args) {
    std::string out;
    for (auto& s : a.stats) {
        const dicom::TissueClass* c = a.prj.cfg.byId(s.id);
        out += fmt("%-14s %10lld voxels %12.1f mm3\n", c ? c->name.c_str() : "?", s.voxels, s.volumeMm3);
    }
    if (out.empty()) out = "no statistics available\n";
    return CmdResult{true, out};
}

// ------------------------------------------------------------------ camera
static CmdResult c_camera_view(App& a, Args v) {
    if (v.empty() || !cam_view_ok(lower(v[0]))) ERR("usage: camera.view anterior|posterior|left|right|superior|inferior");
    cam_view(a, lower(v[0]));
    OKMSG("view %s", v[0].c_str());
}
static CmdResult c_camera_rotate(App& a, Args v) {
    double d;
    std::string w = v.empty() ? "" : lower(v[0]);
    if (v.size() < 2 || (w != "yaw" && w != "pitch" && w != "roll") || !parse_double(v[1], d)) ERR("usage: camera.rotate yaw|pitch|roll degrees");
    cam_rotate(a, w, d);
    OKMSG("camera %s %g", w.c_str(), d);
}
static CmdResult c_camera_zoom(App& a, Args v) {
    double d;
    if (v.empty() || !parse_double(v[0], d) || d <= 0) ERR("usage: camera.zoom factor (>1 zooms in)");
    cam_zoom(a, d);
    OKMSG("distance %g", a.cam.dist);
}
static CmdResult c_camera_reset(App& a, Args) { cam_reset(a); OKMSG("camera reset"); }
static CmdResult c_camera_ortho(App& a, Args v) {
    bool nv;
    if (!flag_arg(v, 0, a.cam.ortho, nv)) ERR("bad boolean");
    a.cam.ortho = nv;
    OKMSG("orthographic=%d", nv ? 1 : 0);
}
static CmdResult c_camera_pan(App& a, Args v) {
    double d[2];
    if (v.size() < 2 || !parse_double(v[0], d[0]) || !parse_double(v[1], d[1])) ERR("usage: camera.pan dx dy (pixels)");
    cam_pan_px(a, d[0], d[1]);
    return CmdResult{true, ""};
}
static CmdResult c_camera_arcball(App& a, Args v) {
    double d[4];
    if (v.size() < 4) ERR("usage: camera.arcball x0 y0 x1 y1 (normalized -1..1, y up)");
    for (int i = 0; i < 4; i++) if (!parse_double(v[(size_t)i], d[i])) ERR("bad number");
    cam_arcball(a, d[0], d[1], d[2], d[3]);
    return CmdResult{true, ""};
}
static CmdResult c_camera_center(App& a, Args v) {
    double d[3];
    if (v.size() < 3) ERR("usage: camera.center x y z (LPS mm)");
    for (int i = 0; i < 3; i++) if (!parse_double(v[(size_t)i], d[i])) ERR("bad number");
    a.cam.target = Vec3(d[0], d[1], d[2]);
    OKMSG("camera target set");
}
static CmdResult c_camera_pick(App& a, Args v) {
    double d[2];
    if (v.size() < 2 || !parse_double(v[0], d[0]) || !parse_double(v[1], d[1])) ERR("usage: camera.pick px py (window pixels, origin top-left)");
    a.pickReq = true;
    a.pickX = (int)d[0];
    a.pickY = (int)d[1];
    a.blockFrames = std::max(a.blockFrames, 1);
    return CmdResult{true, "pick requested"};
}

// ------------------------------------------------------------------ ui
static CmdResult ui_flag(App& a, Args v, bool& f, const char* name) {
    bool nv;
    if (!flag_arg(v, 0, f, nv)) ERR("bad boolean %s", v[0].c_str());
    f = nv;
    OKMSG("%s=%d", name, nv ? 1 : 0);
}
static CmdResult c_ui_legend(App& a, Args v) { return ui_flag(a, v, a.ui.legend, "legend"); }
static CmdResult c_ui_inset(App& a, Args v) { return ui_flag(a, v, a.ui.inset, "inset"); }
static CmdResult c_ui_bbox(App& a, Args v) { return ui_flag(a, v, a.ui.bbox, "bbox"); }
static CmdResult c_ui_help(App& a, Args v) { return ui_flag(a, v, a.ui.help, "help"); }
static CmdResult c_ui_hud(App& a, Args v) { return ui_flag(a, v, a.ui.hud, "hud"); }
static CmdResult c_ui_axes(App& a, Args v) { return ui_flag(a, v, a.ui.axes, "axes"); }
static CmdResult c_ui_meshes(App& a, Args v) { return ui_flag(a, v, a.ui.meshes, "meshes"); }
static CmdResult c_ui_tissues(App& a, Args v) { return ui_flag(a, v, a.ui.tissues, "tissues"); }
static CmdResult c_ui_prefs(App& a, Args v) { return ui_flag(a, v, a.ui.prefs, "prefs"); }
static CmdResult c_ui_prefs_settings(App& a, Args v) { return ui_flag(a, v, a.ui.prefsSettings, "prefs_settings"); }
static CmdResult c_ui_console(App& a, Args v) { return ui_flag(a, v, a.ui.console, "console"); }
static CmdResult c_ui_open(App& a, Args v) {
    bool nv;
    if (!flag_arg(v, 0, a.dlg.open, nv)) ERR("bad boolean");
    a.dlg.open = nv;
    if (nv && a.dlg.browsePath.empty()) a.dlg.browsePath = logical_cwd();
    OKMSG("open dialog=%d", nv ? 1 : 0);
}
static CmdResult c_ui_close(App& a, Args) {
    bool any = a.dlg.open || a.dlg.series || a.dlg.saveAs || a.dlg.exportMesh || a.dlg.exportModel || a.dlg.exportView ||
               a.dlg.isolate || a.dlg.volume || a.ui.help || a.ui.prefs || a.ui.console || !a.rebinding.empty();
    if (!a.rebinding.empty()) { a.rebinding.clear(); OKMSG("rebinding cancelled"); }
    a.dlg.open = a.dlg.series = a.dlg.saveAs = a.dlg.exportMesh = false;
    a.dlg.exportModel = a.dlg.exportView = a.dlg.isolate = a.dlg.volume = false;
    a.ui.help = a.ui.prefs = a.ui.console = false;
    OKMSG(any ? "closed dialogs" : "nothing to close");
}

// ------------------------------------------------------------------ prefs / config
static CmdResult c_prefs_set(App& a, Args v) {
    if (v.size() < 2) ERR("usage: prefs.set KEY VALUE...");
    std::vector<std::string> vals(v.begin() + 1, v.end());
    std::string e;
    if (!pref_set(a.prefs, v[0], vals, &e)) ERR("%s", e.c_str());
    if (v[0] == "clip.slab_mm") a.pl.slabMm = a.prefs.slabMm;
    if (v[0] == "plane.rot_step") a.pl.rotStep = a.prefs.rotStep;
    if (v[0] == "plane.trans_step") a.pl.transStep = a.prefs.transStep;
    if (v[0] == "slice.blend_alpha") a.pl.blend = a.prefs.blendAlpha;
    if (v[0] == "slice.default_mode") sync_slice_defaults(a);
    if (v[0] == "ui.legend_default") a.ui.legend = a.prefs.showLegend;
    if (v[0] == "ui.hud_default") a.ui.hud = a.prefs.showHud;
    if (v[0] == "ui.axes_default") a.ui.axes = a.prefs.showAxes;
    if (v[0] == "slice.default_center" || v[0] == "slice.default_width")
        for (auto& g : a.grays) { g.statsDone = false; g.autoWL = true; }
    for (auto& g : a.grays) if (g.autoWL && a.prefs.winWidth > 0) { ensure_gray_stats(g); g.wc = a.prefs.winCenter; g.ww = a.prefs.winWidth; }
    OKMSG("%s = %s", v[0].c_str(), pref_get(a.prefs, v[0]).c_str());
}
static CmdResult c_prefs_get(App& a, Args v) {
    if (v.empty()) ERR("usage: prefs.get KEY");
    bool f;
    std::string s = pref_get(a.prefs, v[0], &f);
    if (!f) ERR("unknown preference %s", v[0].c_str());
    return CmdResult{true, v[0] + " = " + s};
}
static CmdResult c_prefs_save(App& a, Args v) {
    std::string p = v.empty() ? a.prefsPath : v[0], e;
    if (p.empty()) p = prefs_default_path();
    if (!prefs_save(a.prefs, p, &e)) ERR("%s", e.c_str());
    OKMSG("saved preferences to %s", p.c_str());
}
static CmdResult c_prefs_load(App& a, Args v) {
    std::string p = v.empty() ? a.prefsPath : v[0], e;
    if (p.empty()) p = prefs_default_path();
    if (!prefs_load(a.prefs, p, &e)) ERR("%s", e.c_str());
    apply_pref_colors(a);
    OKMSG("loaded preferences from %s", p.c_str());
}
static CmdResult c_prefs_defaults(App& a, Args) {
    a.prefs.defaults();
    sync_slice_defaults(a);
    a.ui.legend = a.prefs.showLegend; a.ui.hud = a.prefs.showHud; a.ui.axes = a.prefs.showAxes;
    OKMSG("preferences reset to defaults (not yet saved)");
}
static CmdResult c_prefs_palette(App& a, Args) {
    std::vector<dicom::TissueClass*> cls;
    for (auto& c : a.prj.cfg.classes) if (c.id > 0) cls.push_back(&c);
    if (cls.empty()) ERR("no tissues loaded");
    auto pal = contrasting_palette((int)cls.size(), a.prefs.bg);
    for (size_t i = 0; i < cls.size(); i++) {
        for (int k = 0; k < 3; k++) cls[i]->color[k] = (uint8_t)pal[i][(size_t)k];
        a.prefs.tissueColors[cls[i]->name] = {pal[i][0], pal[i][1], pal[i][2]};
    }
    a.lutDirty = true;
    OKMSG("assigned %zu maximally distinct colors", cls.size());
}
static CmdResult c_prefs_bind(App& a, Args v) {
    if (v.size() < 2) ERR("usage: prefs.bind ACTION_ID KEYSPEC (e.g. Ctrl+O, KP_8, H,F1)");
    std::string e;
    std::vector<std::string> vals(v.begin() + 1, v.end());
    if (!pref_set(a.prefs, "key." + v[0], vals, &e)) ERR("%s", e.c_str());
    OKMSG("%s bound to %s", v[0].c_str(), a.prefs.keys[v[0]].c_str());
}
static CmdResult c_prefs_rebind(App& a, Args v) {
    if (v.empty()) ERR("usage: prefs.rebind ACTION (then press the new key; Esc cancels)");
    for (auto& act : key_actions())
        if (v[0] == act.id) { a.rebinding = act.id; OKMSG("press the new key for %s", act.id); }
    ERR("unknown key action %s", v[0].c_str());
}
static CmdResult c_config_load(App& a, Args v) {
    if (v.empty()) ERR("usage: config.load file.json");
    dicom::TissueConfig cfg;
    std::string e;
    if (!cfg.load(v[0], &e)) ERR("%s", e.c_str());
    if (a.hasProject && cfg.modality != a.prj.mc.modality)
        ERR("config %s is for %s data but the project is %s", v[0].c_str(), cfg.modality.c_str(), a.prj.mc.modality.c_str());
    // keep display state (visibility/opacity) for classes present in both
    for (auto& c : cfg.classes) {
        if (const dicom::TissueClass* o = a.prj.cfg.byName(c.name)) { c.visible = o->visible; }
    }
    a.prj.cfg = cfg;
    a.lutDirty = true;
    mark_seg_dirty(a);
    OKMSG("loaded tissue config %s (%zu classes)", v[0].c_str(), cfg.classes.size());
}
static CmdResult c_config_preset(App& a, Args v) {
    if (v.empty()) ERR("usage: config.preset NAME|PATH (see dicomproc presets)");
    dicom::TissueConfig cfg;
    std::string e;
    if (!dicom::load_preset(v[0], cfg, &e)) ERR("%s", e.c_str());
    if (a.hasProject && cfg.modality != a.prj.mc.modality)
        ERR("preset %s is for %s data but the project is %s", cfg.presetName.c_str(), cfg.modality.c_str(), a.prj.mc.modality.c_str());
    for (auto& c : cfg.classes)
        if (const dicom::TissueClass* o = a.prj.cfg.byName(c.name)) c.visible = o->visible;
    a.prj.cfg = cfg;
    apply_pref_colors(a);
    a.lutDirty = true;
    mark_seg_dirty(a);
    OKMSG("loaded preset %s (%zu classes)", cfg.presetName.c_str(), cfg.classes.size());
}
static CmdResult c_config_save(App& a, Args v) {
    if (v.empty()) ERR("usage: config.save file.json");
    std::string e;
    if (!a.prj.cfg.save(v[0], &e)) ERR("%s", e.c_str());
    OKMSG("saved tissue config %s", v[0].c_str());
}

// ------------------------------------------------------------------ project / export / misc
static CmdResult c_file_open(App& a, Args v) {
    if (v.empty()) ERR("usage: file.open PATH");
    std::string e;
    if (!open_path(a, v[0], &e)) ERR("%s", e.c_str());
    a.dlg.open = false;
    a.blockJobs = a.headless;
    OKMSG("opening %s", v[0].c_str());
}
static CmdResult c_series_pick(App& a, Args v) {
    double d;
    if (v.size() < 2 || !parse_double(v[1], d)) ERR("usage: series.pick CH stackId (-1 = auto; CH = a preset channel, e.g. T2 or HU)");
    std::string name;
    if (!known_channel_name(a, v[0], &name)) ERR("unknown channel %s (see dicomproc presets)", v[0].c_str());
    set_pick(a, name, (int)d);
    if ((int)d < 0) OKMSG("%s: automatic stack choice", name.c_str());
    OKMSG("%s uses stack %d", name.c_str(), (int)d);
}
static CmdResult c_project_build(App& a, Args) {
    if (a.sourceKind != "dicom" && !a.scanned) ERR("no DICOM study scanned");
    std::string e;
    if (!start_build(a, &e)) ERR("%s", e.c_str());
    a.blockJobs = a.headless;
    OKMSG("build started");
}
static CmdResult c_project_save(App& a, Args) {
    std::string e;
    if (!project_save(a, &e)) ERR("%s", e.c_str());
    OKMSG("project saved to %s", a.prj.dir.c_str());
}
static CmdResult c_export_mesh(App& a, Args v) {
    if (v.empty()) ERR("usage: export.mesh FILE.glb|ply|obj|stl [tissue ...]");
    std::vector<std::string> names;
    bool full = false;
    for (size_t i = 1; i < v.size(); i++) {
        if (v[i].compare(0, 5, "full=") == 0) full = parse_bool(v[i].substr(5), false);
        else names.push_back(v[i]);
    }
    std::string e;
    if (!export_meshes(a, v[0], names, &e, full)) ERR("%s", e.c_str());
    OKMSG("exported %s", v[0].c_str());
}
static CmdResult c_export_slice(App& a, Args v) {
    if (v.empty()) ERR("usage: export.slice FILE.png");
    std::string e;
    if (!export_slice(a, v[0], &e)) ERR("%s", e.c_str());
    OKMSG("exported %s", v[0].c_str());
}
static CmdResult c_screenshot(App& a, Args v) {
    if (a.shot.active) ERR("a screenshot is already pending");
    a.shot.path = screenshot_path(a, v.empty() ? "" : v[0]);
    a.shot.w = a.shot.h = 0;
    if (v.size() >= 3) {
        double w, h;
        if (!parse_double(v[1], w) || !parse_double(v[2], h) || w < 16 || h < 16 || w > 8192 || h > 8192) ERR("bad size");
        a.shot.w = (int)w;
        a.shot.h = (int)h;
    }
    a.shot.delay = 2;
    a.shot.active = true;
    return CmdResult{true, "screenshot -> " + a.shot.path};
}
static CmdResult c_window_size(App& a, Args v) {
    double w, h;
    if (v.size() != 2 || !parse_double(v[0], w) || !parse_double(v[1], h) || w < 64 || h < 64 || w > 16384 || h > 16384)
        ERR("usage: window.size W H (64..16384; screen coordinates, headless: offscreen pixels)");
    a.reqW = (int)w;
    a.reqH = (int)h;
    a.blockFrames = std::max(a.blockFrames, 3);   // let the resize reach the framebuffer before the next command
    OKMSG("window size %dx%d requested", a.reqW, a.reqH);
}
static CmdResult c_state_dump(App& a, Args v) {
    std::string p;
    if (!v.empty()) p = v[0];
    else if (const char* e = std::getenv("DICOMVIEW_STATE_FILE")) p = e;
    else p = dicom::plat::temp_dir() + "/dicomview_state.json";
    std::string out;
    json_dump(state_json(a), out);
    dicom::plat::make_parent_dirs(p);
    std::string tmp = p + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary);
        if (!f) ERR("cannot write %s", p.c_str());
        f << out << "\n";
    }
    if (!dicom::plat::replace_file(tmp, p)) ERR("cannot write %s", p.c_str());
    OKMSG("state written to %s", p.c_str());
}
static CmdResult c_probe(App& a, Args v) {
    double d[3];
    if (v.size() < 3) ERR("usage: probe x y z (LPS mm)");
    for (int i = 0; i < 3; i++) if (!parse_double(v[(size_t)i], d[i])) ERR("bad number");
    probe_world(a, Vec3(d[0], d[1], d[2]));
    return CmdResult{true, a.probe.text};
}
static CmdResult c_probe_inset(App& a, Args v) {
    double d[2];
    if (v.size() < 2 || !parse_double(v[0], d[0]) || !parse_double(v[1], d[1])) ERR("usage: probe.inset nx ny (0..1, origin top-left of the inset image)");
    probe_world(a, inset_to_world(a, d[0], d[1]));
    return CmdResult{true, a.probe.text};
}
static CmdResult c_wait(App& a, Args v) {
    if (v.empty()) ERR("usage: wait frames N | wait jobs");
    if (lower(v[0]) == "jobs") { a.blockJobs = true; return CmdResult{true, ""}; }
    double n = 1;
    size_t i = lower(v[0]) == "frames" ? 1 : 0;
    if (v.size() <= i || !parse_double(v[i], n) || n < 0) ERR("usage: wait frames N | wait jobs");
    a.blockFrames = (int)n;
    return CmdResult{true, ""};
}
static CmdResult c_echo(App& a, Args v) {
    std::string s;
    for (size_t i = 0; i < v.size(); i++) s += (i ? " " : "") + v[i];
    return CmdResult{true, s};
}
static CmdResult c_quit(App& a, Args) { a.quit = true; return CmdResult{true, "bye"}; }
static CmdResult c_help(App&, Args v) {
    if (!v.empty()) {
        for (auto& c : command_table())
            if (v[0] == c.name) return CmdResult{true, std::string(c.name) + " " + c.args + "\n    " + c.doc};
        return CmdResult{false, "unknown command " + v[0]};
    }
    return CmdResult{true, command_help_text()};
}

static const std::vector<CmdDef>& core_commands() {
    static const std::vector<CmdDef> t = {
        {"plane.rotate", "u|v|n DEG", "rotate the slicing plane about its in-plane U or V axis or its normal", c_plane_rotate},
        {"plane.translate", "u|v|n MM", "translate the plane along U, V (in-plane) or the normal", c_plane_translate},
        {"plane.base", "axial|coronal|sagittal|next", "set/cycle the base orientation and reset the plane orientation (keeps center)", c_plane_base},
        {"plane.reset", "", "reset plane to the base orientation, centered in the volume", c_plane_reset},
        {"plane.set", "CX CY CZ NX NY NZ", "set plane center (LPS mm) and normal", c_plane_set},
        {"plane.center", "X Y Z", "set plane center (LPS mm)", c_plane_center},
        {"plane.step", "rot|trans VALUE", "set rotation (deg) or translation (mm) step", c_plane_step},
        {"plane.stepscale", "FACTOR", "multiply both step sizes (Num/ and Num*)", c_plane_stepscale},
        {"plane.cap", "auto|on|off", "capping cross-section display (auto = when clipping or meshes hidden)", c_plane_cap},
        {"plane.arcball", "X0 Y0 X1 Y1", "trackball-rotate the plane (normalized view coords)", c_plane_arcball},
        {"clip.mode", "off|above|below|slab|ghost|next", "plane clip mode", c_clip_mode},
        {"clip.flip", "", "flip the kept side (above <-> below; ghost: which side is ghosted)", c_clip_flip},
        {"clip.slab", "MM", "slab thickness for SLAB mode", c_clip_slab},
        {"clip.ghost", "ALPHA", "opacity of the removed side in GHOST mode", c_clip_ghost},
        {"slice.mode", "gray|label|blend|next", "cross-section display mode", c_slice_mode},
        {"slice.channel", "NAME", "gray source: a channel name (raw, e.g. T2 or HU), n<NAME> (normalized, e.g. nT2), or volume", c_slice_channel},
        {"slice.wl", "CENTER WIDTH | auto", "window/level of the current gray source", c_slice_wl},
        {"slice.blend", "ALPHA", "label overlay alpha in blend mode", c_slice_blend},
        {"slice.maskbody", "[0|1]", "restrict the gray/blend cap to the body mask (any tissue label != 0)", c_slice_maskbody},
        {"slice.hidden", "dark|transparent", "how hidden tissues appear in label slices", c_slice_hidden},
        {"tissue.show", "NAME|all|none [0|1]", "show/hide a tissue (toggle without value)", c_tissue_show},
        {"tissue.solo", "NAME", "show only this tissue", c_tissue_solo},
        {"tissue.color", "NAME R G B", "set tissue color (0-255)", c_tissue_color},
        {"tissue.opacity", "NAME|all ALPHA", "set tissue opacity 0..1", c_tissue_opacity},
        {"tissue.range", "NAME CH LO HI", "set the signed range of channel CH (a configured channel, e.g. T2 or HU; -inf/inf = open) and enable it", c_tissue_range},
        {"tissue.enable_range", "NAME CH 0|1", "enable/disable a channel range", c_tissue_enable_range},
        {"tissue.priority", "NAME N", "set tissue priority", c_tissue_priority},
        {"tissue.apply", "[force]", "re-run classification and re-mesh affected tissues (background job)", c_tissue_apply},
        {"tissue.auto", "[0|1]", "auto-apply range edits after a debounce", c_tissue_auto},
        {"tissue.reset", "[NAME]", "reset the tissue config (or one class: ranges, priority, enabled) to the defaults of the current preset", c_tissue_reset},
        {"tissue.select", "NAME", "select tissue in the editor", c_tissue_select},
        {"tissue.stats", "", "print voxel counts and volumes", c_tissue_stats},
        {"camera.view", "anterior|posterior|left|right|superior|inferior", "preset view", c_camera_view},
        {"camera.rotate", "yaw|pitch|roll DEG", "rotate the camera about its view axes", c_camera_rotate},
        {"camera.zoom", "FACTOR", "dolly (>1 zooms in)", c_camera_zoom},
        {"camera.reset", "", "reset camera", c_camera_reset},
        {"camera.ortho", "[0|1]", "orthographic/perspective", c_camera_ortho},
        {"camera.pan", "DX DY", "pan by pixels", c_camera_pan},
        {"camera.arcball", "X0 Y0 X1 Y1", "trackball rotation (normalized coords)", c_camera_arcball},
        {"camera.center", "X Y Z", "orbit center (LPS mm)", c_camera_center},
        {"camera.pick", "PX PY", "recenter on the surface under a pixel", c_camera_pick},
        {"ui.legend", "[0|1]", "tissue legend", c_ui_legend},
        {"ui.inset", "[0|1]", "2D plane inset", c_ui_inset},
        {"ui.bbox", "[0|1]", "bounding box", c_ui_bbox},
        {"ui.help", "[0|1]", "help overlay", c_ui_help},
        {"ui.hud", "[0|1]", "plane HUD", c_ui_hud},
        {"ui.axes", "[0|1]", "orientation axes widget", c_ui_axes},
        {"ui.meshes", "[0|1]", "show meshes (off = plane alone / pure MPR)", c_ui_meshes},
        {"ui.tissues", "[0|1]", "tissue panel", c_ui_tissues},
        {"ui.prefs", "[0|1]", "preferences dialog", c_ui_prefs},
        {"ui.prefs_settings", "[0|1]", "keep the Settings section of the preferences dialog expanded", c_ui_prefs_settings},
        {"ui.console", "[0|1]", "command console", c_ui_console},
        {"ui.open", "[0|1]", "open-file dialog", c_ui_open},
        {"ui.close", "", "close dialogs", c_ui_close},
        {"prefs.set", "KEY VALUE...", "set a preference (see prefs.json keys; key.ACTION for bindings)", c_prefs_set},
        {"prefs.get", "KEY", "print a preference", c_prefs_get},
        {"prefs.save", "[FILE]", "save preferences", c_prefs_save},
        {"prefs.load", "[FILE]", "load preferences", c_prefs_load},
        {"prefs.defaults", "", "reset preferences to defaults", c_prefs_defaults},
        {"prefs.palette", "", "assign maximally distinct colors to tissues", c_prefs_palette},
        {"prefs.bind", "ACTION KEYSPEC", "rebind a key action", c_prefs_bind},
        {"prefs.rebind", "ACTION", "start interactive rebinding: the next key press becomes the binding", c_prefs_rebind},
        {"config.load", "FILE", "load tissue config JSON", c_config_load},
        {"config.preset", "NAME|PATH", "load a tissue preset (same modality as the project)", c_config_preset},
        {"config.save", "FILE", "save tissue config JSON", c_config_save},
        {"file.open", "PATH", "open DICOM dir, project dir, volume or mesh", c_file_open},
        {"series.pick", "CH ID", "choose stack id for channel CH (e.g. T2, STIR, HU; -1 = auto) before project.build", c_series_pick},
        {"project.build", "", "build a project from the scanned DICOM study", c_project_build},
        {"project.save", "", "save labels/config/meshes into the project dir", c_project_save},
        {"export.mesh", "FILE [TISSUE...] [full=1]", "export meshes (.glb .ply .obj .stl); full=1 re-extracts full-resolution meshes (slow, large)", c_export_mesh},
        {"export.slice", "FILE.png", "export the 2D plane image", c_export_slice},
        {"screenshot", "[FILE [W H]]", "save a PNG of the view (W H honoured in headless mode)", c_screenshot},
        {"window.size", "W H", "resize the window (screen coordinates; HiDPI framebuffer = W H x scale) or the headless target", c_window_size},
        {"state.dump", "[FILE]", "write full state JSON (default $DICOMVIEW_STATE_FILE)", c_state_dump},
        {"probe", "X Y Z", "readout at a world point", c_probe},
        {"probe.inset", "NX NY", "readout at a point of the 2D inset (0..1)", c_probe_inset},
        {"wait", "frames N | jobs", "pause script execution", c_wait},
        {"echo", "TEXT...", "print text", c_echo},
        {"help", "[COMMAND]", "list commands", c_help},
        {"quit", "", "exit", c_quit},
    };
    return t;
}

const std::vector<CmdDef>& command_table() {
    static std::vector<CmdDef> t;
    if (t.empty()) {
        for (auto* part : {&core_commands(), &volume_commands(), &tools_commands(), &export_commands()})
            t.insert(t.end(), part->begin(), part->end());
    }
    return t;
}

std::string command_help_text() {
    std::string s;
    for (auto& c : command_table()) s += fmt("%-20s %-34s %s\n", c.name, c.args, c.doc);
    return s;
}

// Splits a command line; on Windows backslashes become '/' so that native paths can be typed.
std::vector<std::string> tokenize(const std::string& lineIn) {
    const std::string line = dicom::plat::native_path_to_generic(lineIn);
    std::vector<std::string> out;
    std::string cur;
    bool inq = false, have = false;
    for (size_t i = 0; i < line.size(); i++) {
        char c = line[i];
        if (inq) { if (c == '"') inq = false; else cur += c; continue; }
        if (c == '"') { inq = true; have = true; continue; }
        if (c == '#' && !have && cur.empty()) break;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') { if (have || !cur.empty()) { out.push_back(cur); cur.clear(); have = false; } continue; }
        cur += c;
    }
    if (have || !cur.empty()) out.push_back(cur);
    return out;
}

CmdResult run_command(App& a, const std::string& line, int modsScale) {
    std::vector<std::string> tk = tokenize(line);
    if (tk.empty()) return CmdResult{true, ""};
    double factor = 1.0;
    if (modsScale == 1) factor = a.prefs.fineFactor;
    else if (modsScale == 2) factor = a.prefs.coarseFactor;
    for (auto& t : tk) {
        std::string body = t;
        double sign = 1;
        if (!body.empty() && (body[0] == '+' || body[0] == '-')) { sign = body[0] == '-' ? -1 : 1; body = body.substr(1); }
        if (body == "@rot") t = fmt("%.6g", sign * a.pl.rotStep * factor);
        else if (body == "@trans") t = fmt("%.6g", sign * a.pl.transStep * factor);
    }
    std::string name = tk[0];
    std::vector<std::string> args(tk.begin() + 1, tk.end());
    a.commandsRun++;
    for (auto& c : command_table())
        if (name == c.name) return c.fn(a, args);
    return CmdResult{false, "unknown command '" + name + "' (try 'help')"};
}

void queue_command(App& a, const std::string& line) { a.cmdq.push_back(line); }

void process_queue(App& a) {
    while (!a.cmdq.empty()) {
        if (a.blockFrames > 0 || a.shot.active) break;
        if (a.blockJobs) { if (job_busy(a)) break; a.blockJobs = false; }
        std::string l = a.cmdq.front();
        a.cmdq.pop_front();
        CmdResult r = run_command(a, l);
        if (!r.ok) { a.errors++; log(a, "ERROR: " + l + " -> " + r.msg); }
        else if (!r.msg.empty()) log(a, r.msg);
        if (a.quit) { a.cmdq.clear(); break; }
    }
}

// ------------------------------------------------------------------ keys
void handle_key(App& a, int key, int mods, bool repeat) {
    if (key == GLFW_KEY_D && (mods & 7) == (GLFW_MOD_CONTROL | GLFW_MOD_SHIFT) && !repeat) {   // hidden hotkey, never rebound
        run_command(a, "state.dump");
        return;
    }
    if (!a.rebinding.empty()) {
        if (key == GLFW_KEY_LEFT_SHIFT || key == GLFW_KEY_RIGHT_SHIFT || key == GLFW_KEY_LEFT_CONTROL || key == GLFW_KEY_RIGHT_CONTROL ||
            key == GLFW_KEY_LEFT_ALT || key == GLFW_KEY_RIGHT_ALT || key == GLFW_KEY_LEFT_SUPER || key == GLFW_KEY_RIGHT_SUPER) return;
        if (key == GLFW_KEY_ESCAPE) { a.rebinding.clear(); return; }
        std::string spec = format_key_spec(key, mods & 7);
        if (!key_name(key).empty()) { a.prefs.keys[a.rebinding] = spec; log(a, a.rebinding + " bound to " + spec); }
        a.rebinding.clear();
        return;
    }
    int m = mods & (GLFW_MOD_SHIFT | GLFW_MOD_CONTROL | GLFW_MOD_ALT);
    for (auto& act : key_actions()) {
        auto it = a.prefs.keys.find(act.id);
        if (it == a.prefs.keys.end()) continue;
        for (auto& ks : parse_key_specs(it->second)) {
            if (ks.key != key) continue;
            if (repeat && !act.scalable) return;
            int scale = 0;
            if (act.scalable) {
                if ((m & GLFW_MOD_ALT) != (ks.mods & GLFW_MOD_ALT)) continue;
                bool sh = m & GLFW_MOD_SHIFT, ct = m & GLFW_MOD_CONTROL;
                scale = (sh && !ct) ? 1 : (ct && !sh) ? 2 : 0;
            } else if (m != ks.mods) continue;
            CmdResult r = run_command(a, act.command, scale);
            if (!r.ok) { a.errors++; log(a, "ERROR: " + r.msg); }
            else if (!r.msg.empty()) log(a, r.msg);
            return;
        }
    }
}

// ------------------------------------------------------------------ state JSON
static JV chans_json(const dicom::TissueConfig& cfg, const dicom::TissueClass& c) {
    // keyed by configured channel name; open ends are null
    JV r = JV::obj();
    for (int ch = 0; ch < cfg.numChannels(); ch++) {
        JV e = JV::obj();
        e.set("enabled", JV::boolean(c.hasRange[ch]));
        if (dicom::range_lo_open(c.lo[ch])) e.set("lo", JV::null()); else e.set("lo", JV::num(c.lo[ch]));
        if (dicom::range_hi_open(c.hi[ch])) e.set("hi", JV::null()); else e.set("hi", JV::num(c.hi[ch]));
        r.set(cfg.channels[(size_t)ch].name, e);
    }
    return r;
}

JV state_json(App& a) {
    JV j = JV::obj();
    JV cam = JV::obj();
    cam.set("target", JV::vec3(a.cam.target.x, a.cam.target.y, a.cam.target.z));
    cam.set("distance", JV::num(a.cam.dist));
    cam.set("right", JV::vec3(a.cam.right.x, a.cam.right.y, a.cam.right.z));
    cam.set("up", JV::vec3(a.cam.up.x, a.cam.up.y, a.cam.up.z));
    cam.set("back", JV::vec3(a.cam.back.x, a.cam.back.y, a.cam.back.z));
    cam.set("ortho", JV::boolean(a.cam.ortho));
    cam.set("view", JV::str(a.cam.viewName));
    cam.set("fov", JV::num(a.prefs.fovDeg));
    j.set("camera", cam);

    JV pl = JV::obj();
    double tu, tv, rl;
    plane_angles(a, tu, tv, rl);
    pl.set("center", JV::vec3(a.pl.c.x, a.pl.c.y, a.pl.c.z));
    pl.set("u", JV::vec3(a.pl.u.x, a.pl.u.y, a.pl.u.z));
    pl.set("v", JV::vec3(a.pl.v.x, a.pl.v.y, a.pl.v.z));
    pl.set("normal", JV::vec3(a.pl.n.x, a.pl.n.y, a.pl.n.z));
    pl.set("base", JV::str(base_name(a.pl.base)));
    pl.set("angle_u", JV::num(tu));
    pl.set("angle_v", JV::num(tv));
    pl.set("roll", JV::num(rl));
    pl.set("rot_step", JV::num(a.pl.rotStep));
    pl.set("trans_step", JV::num(a.pl.transStep));
    pl.set("cap", JV::str(a.pl.capMode == 0 ? "off" : a.pl.capMode == 1 ? "auto" : "on"));
    j.set("plane", pl);

    JV cl = JV::obj();
    cl.set("mode", JV::str(clip_name(a.pl.clip)));
    const char* kept = a.pl.clip == CLIP_ABOVE ? "above" : a.pl.clip == CLIP_BELOW ? "below" : a.pl.clip == CLIP_SLAB ? "slab"
                     : a.pl.clip == CLIP_GHOST ? (a.pl.ghostKeepAbove ? "above" : "below") : "all";
    cl.set("kept_side", JV::str(kept));
    cl.set("slab_mm", JV::num(a.pl.slabMm));
    cl.set("ghost_alpha", JV::num(a.prefs.ghostAlpha));
    j.set("clip", cl);

    JV sl = JV::obj();
    sl.set("mode", JV::str(slice_name(a.pl.slice)));
    GrayEntry* g = cur_gray(a);
    sl.set("channel", JV::str(g ? g->name : ""));
    JV chs = JV::arr();
    for (auto& e : a.grays) chs.push(JV::str(e.name));
    sl.set("channels", chs);
    if (g) {
        ensure_gray_stats(*g);
        JV w = JV::arr();
        w.push(JV::num(g->wc)); w.push(JV::num(g->ww));
        sl.set("window", w);
        sl.set("auto_window", JV::boolean(g->autoWL));
    }
    sl.set("blend_alpha", JV::num(a.pl.blend));
    sl.set("hidden_dark", JV::boolean(a.prefs.hiddenDark));
    sl.set("maskbody", JV::boolean(a.prefs.maskBody));
    sl.set("maskbody_active", JV::boolean(body_mask_active(a)));
    sl.set("has_labels", JV::boolean(a.hasLabels));
    sl.set("label_available", JV::boolean(a.hasLabels));
    sl.set("max_texture_3d", JV::num(a.maxTex3D));
    sl.set("gray_texture_dims", JV::vec3(a.grayTex.dims[0], a.grayTex.dims[1], a.grayTex.dims[2]));
    j.set("slice", sl);

    JV ui = JV::obj();
    ui.set("legend", JV::boolean(a.ui.legend));
    ui.set("inset", JV::boolean(a.ui.inset));
    ui.set("bbox", JV::boolean(a.ui.bbox));
    ui.set("help", JV::boolean(a.ui.help));
    ui.set("hud", JV::boolean(a.ui.hud));
    ui.set("axes", JV::boolean(a.ui.axes));
    ui.set("meshes", JV::boolean(a.ui.meshes));
    ui.set("tissue_panel", JV::boolean(a.ui.tissues));
    ui.set("prefs_dialog", JV::boolean(a.ui.prefs));
    ui.set("console", JV::boolean(a.ui.console));
    ui.set("console_history", JV::num((double)a.history.size()));
    ui.set("console_input", JV::str(ui_console_input()));
    ui.set("open_dialog", JV::boolean(a.dlg.open));
    ui.set("open_path", JV::str(a.dlg.browsePath));
    ui.set("series_dialog", JV::boolean(a.dlg.series));
    ui.set("export_model_dialog", JV::boolean(a.dlg.exportModel));
    ui.set("export_view_dialog", JV::boolean(a.dlg.exportView));
    ui.set("isolate_window", JV::boolean(a.dlg.isolate));
    ui.set("display_window", JV::boolean(a.dlg.volume));
    {
        JV r = JV::arr();
        for (int k = 0; k < 4; k++) r.push(JV::num(a.ui.inset ? a.insetRect[k] : 0));
        ui.set("inset_rect", r);
    }
    ui.set("auto_apply", JV::boolean(a.ui.autoApply));
    ui.set("selected_tissue", JV::num(a.selTissue));
    ui.set("rebinding", JV::str(a.rebinding));
    j.set("ui", ui);

    JV ts = JV::arr();
    for (auto& c : a.prj.cfg.classes) {
        JV t = JV::obj();
        t.set("id", JV::num(c.id));
        t.set("name", JV::str(c.name));
        t.set("label", JV::str(c.label));
        t.set("visible", JV::boolean(c.visible));
        t.set("color", JV::vec3(c.color[0], c.color[1], c.color[2]));
        t.set("opacity", JV::num(c.opacity));
        t.set("priority", JV::num(c.priority));
        t.set("enabled", JV::boolean(c.enabled));
        t.set("ranges", chans_json(a.prj.cfg, c));
        {
            JV rf = JV::arr();
            dicom::Json jr;
            if (dicom::Json::parse(c.refsJson, jr) && jr.isArray())
                for (auto& r : jr.items()) if (r.isString()) rf.push(JV::str(r.asString()));
            t.set("refs", rf);
            t.set("support", JV::str(c.supportJson));
            t.set("is_default", JV::boolean(tissue_is_default(a, c)));
        }
        long long vox = 0;
        double vol = 0;
        for (auto& s : a.stats) if (s.id == c.id) { vox = s.voxels; vol = s.volumeMm3; }
        t.set("voxels", JV::num((double)vox));
        t.set("volume_mm3", JV::num(vol));
        size_t tris = 0, full = 0;
        for (auto& m : a.gm) if (m.label == c.id) { tris = m.dispTris; full = m.fullTris; }
        t.set("display_triangles", JV::num((double)tris));
        t.set("triangles", JV::num((double)full));
        ts.push(t);
    }
    j.set("tissues", ts);
    JV lg = JV::arr();
    for (auto* c : legend_classes(a)) lg.push(JV::str(c->name));
    j.set("legend", lg);
    j.set("seg_dirty", JV::boolean(a.segDirty));

    JV pr = JV::obj();
    pr.set("source", JV::str(a.sourcePath));
    pr.set("kind", JV::str(a.sourceKind));
    pr.set("dir", JV::str(a.prj.dir));
    pr.set("cache_dir", JV::str(a.cacheDir));
    pr.set("has_project", JV::boolean(a.hasProject));
    {   // modality / preset / channels (scan result before a build, project after)
        bool scanOnly = !a.hasProject && a.scanned;
        pr.set("modality", JV::str(a.hasProject ? a.prj.mc.modality : scanOnly ? a.scanModality : ""));
        pr.set("preset", JV::str(a.hasProject ? a.prj.cfg.presetName : scanOnly ? a.scanPreset : ""));
        JV cn = JV::arr(), cu = JV::arr(), cd = JV::arr();
        if (a.hasProject) {
            for (int c = 0; c < dicom::kNumChannels; c++)
                if (a.prj.mc.has[c]) { cn.push(JV::str(a.prj.mc.label(c))); cu.push(JV::str(a.prj.mc.units[c])); }
        } else if (scanOnly) {
            for (auto& c : a.scanChannels) cn.push(JV::str(c));
        }
        for (int k = 0; k < a.prj.cfg.numChannels(); k++) {
            JV d = JV::obj();
            d.set("name", JV::str(a.prj.cfg.channels[(size_t)k].name));
            d.set("units", JV::str(a.prj.cfg.channels[(size_t)k].units));
            JV r = JV::arr();
            r.push(JV::num(a.prj.cfg.channels[(size_t)k].displayLo));
            r.push(JV::num(a.prj.cfg.channels[(size_t)k].displayHi));
            d.set("display_range", r);
            cd.push(d);
        }
        pr.set("channels", cn);
        pr.set("channel_units", cu);
        pr.set("config_channels", cd);
        JV pk = JV::obj();
        for (auto& p : a.pick) pk.set(p.first, JV::num(p.second));
        pr.set("stack_picks", pk);
    }
    pr.set("has_volume", JV::boolean(!a.grays.empty()));
    pr.set("has_labels", JV::boolean(a.hasLabels));
    pr.set("num_meshes", JV::num((double)a.gm.size()));
    pr.set("full_triangles", JV::num((double)a.totalFullTris));
    pr.set("display_triangles", JV::num((double)a.totalDispTris));
    if (g) pr.set("grid", JV::vec3(g->vol->nx, g->vol->ny, g->vol->nz));
    pr.set("scene_radius", JV::num(a.sceneRadius));
    pr.set("scene_center", JV::vec3(a.sceneCenter.x, a.sceneCenter.y, a.sceneCenter.z));
    j.set("project", pr);

    JV jb = JV::obj();
    jb.set("busy", JV::boolean(job_busy(a)));
    jb.set("name", JV::str(job_busy(a) ? a.job.name : ""));
    j.set("job", jb);

    JV pb = JV::obj();
    pb.set("valid", JV::boolean(a.probe.valid));
    pb.set("text", JV::str(a.probe.text));
    pb.set("world", JV::vec3(a.probe.world.x, a.probe.world.y, a.probe.world.z));
    pb.set("ijk", JV::vec3(a.probe.ijk.x, a.probe.ijk.y, a.probe.ijk.z));
    pb.set("value", JV::num(a.probe.value));
    pb.set("channel", JV::str(a.probe.channel));
    pb.set("units", JV::str(a.probe.units));
    pb.set("label", JV::num(a.probe.label));
    pb.set("label_name", JV::str(a.probe.labelName));
    j.set("probe", pb);

    JV rd = JV::obj();
    rd.set("gl_renderer", JV::str(a.glRenderer));
    rd.set("gl_version", JV::str(a.glVersion));
    rd.set("frames", JV::num((double)a.frames));
    rd.set("size", JV::vec3(a.viewW, a.viewH, 0));
    rd.set("window_size", JV::vec3(a.headless ? a.fbW : a.winW, a.headless ? a.fbH : a.winH, 0));
    rd.set("framebuffer_scale", JV::num(a.headless ? 1.0 : a.fbScale));
    rd.set("font_density", JV::num(a.fontDensity));
    rd.set("headless", JV::boolean(a.headless));
    rd.set("glsl", JV::str(a.glslHeader.substr(0, a.glslHeader.size() - 1)));
    rd.set("max_renderbuffer", JV::num(a.maxRenderbuffer));
    j.set("render", rd);

    JV ct = JV::obj();
    ct.set("commands_run", JV::num(a.commandsRun));
    ct.set("errors", JV::num(a.errors));
    ct.set("frames", JV::num((double)a.frames));
    j.set("counters", ct);
    volume_state_json(a, j);
    tools_state_json(a, j);
    export_state_json(a, j);
    j.set("prefs", prefs_to_json(a.prefs));
    return j;
}

}  // namespace mv
