// tools.cpp - CT window presets, MRI bone display options, ROI box, isolation (seed
// component as a temporary class), paint / erase label editing with undo / redo (saved
// in the project as labels_edit.nii.gz), island removal and hole filling.
//
// Label layers: a.labBase holds the classifier output; a.paint.edits is the sparse edit
// overlay (dicom::LabelEdits); a.prj.labels is the effective volume = base + edits, plus
// the isolated structure written with its temporary class id. Project saves write the
// base labels and the edit layer separately, so the edits are re-applied on load.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>

#include "platform.h"
#include "app.h"
#include "project_tools.h"
#include "window_presets.h"

namespace mv {

#define ERR(...) return CmdResult{false, fmt(__VA_ARGS__)}
#define OKMSG(...) return CmdResult{true, fmt(__VA_ARGS__)}
typedef const std::vector<std::string>& Args;

static bool flag_arg(Args v, size_t i, bool cur, bool& out) {
    if (v.size() <= i) { out = !cur; return true; }
    bool ok;
    out = parse_bool(v[i], cur, &ok);
    return ok;
}

std::vector<int> bone_class_ids(const App& a) { return dicom::bone_class_ids(a.prj.cfg, a.prefs.boneOutlineClasses); }

// ------------------------------------------------------------------ temporary classes / meshes
static bool is_temp_id(const App& a, int id) {
    return id > 0 && ((a.iso.id > 0 && id == a.iso.id) || (a.field.id > 0 && id == a.field.id));
}

static int free_class_id(const App& a, int prefer) {
    auto used = [&](int id) { return a.prj.cfg.byId(id) != nullptr || (a.iso.id == id && a.iso.id > 0) || (a.field.id == id && a.field.id > 0); };
    for (int id = prefer; id >= 1; id--)
        if (!used(id)) return id;
    return 0;
}

static void add_temp_class(App& a, int id, const std::string& name, const std::string& label, const uint8_t rgb[3], float opacity) {
    dicom::TissueClass c;
    c.id = id;
    c.name = name;
    c.label = label;
    for (int k = 0; k < 3; k++) c.color[k] = rgb[k];
    c.opacity = opacity;
    c.visible = true;
    c.enabled = false;   // never assigned by the classifier
    c.priority = -1000;
    auto ins = [&](dicom::TissueConfig& cfg) {
        auto& v = cfg.classes;
        v.erase(std::remove_if(v.begin(), v.end(), [id](const dicom::TissueClass& x) { return x.id == id; }), v.end());
        auto it = std::lower_bound(v.begin(), v.end(), id, [](const dicom::TissueClass& x, int i) { return x.id < i; });
        v.insert(it, c);
    };
    ins(a.prj.cfg);
    ins(a.cfgApplied);
    a.lutDirty = true;
}

static void remove_class(App& a, int id) {
    auto rm = [id](dicom::TissueConfig& cfg) {
        auto& v = cfg.classes;
        v.erase(std::remove_if(v.begin(), v.end(), [id](const dicom::TissueClass& x) { return x.id == id; }), v.end());
    };
    rm(a.prj.cfg);
    rm(a.cfgApplied);
    a.lutDirty = true;
    if (a.selTissue >= (int)a.prj.cfg.classes.size()) a.selTissue = a.prj.cfg.classes.empty() ? -1 : 0;
}

void replace_meshes(App& a, const std::set<int>& ids, std::vector<dicom::Mesh>&& ms) {
    for (int id : ids) {
        auto& pm = a.prj.meshes;
        pm.erase(std::remove_if(pm.begin(), pm.end(), [id](const dicom::Mesh& m) { return m.label == id; }), pm.end());
        for (size_t i = 0; i < a.gm.size();) {
            if (a.gm[i].label == id) {
                glDeleteBuffers(1, &a.gm[i].vbo);
                glDeleteBuffers(1, &a.gm[i].ebo);
                glDeleteVertexArrays(1, &a.gm[i].vao);
                a.gm.erase(a.gm.begin() + (long)i);
            } else i++;
        }
    }
    for (auto& m : ms)
        if (m.triangleCount() > 0) {
            upload_one_mesh(a, m);
            a.prj.meshes.push_back(std::move(m));
        }
    a.totalFullTris = 0;
    for (auto& m : a.prj.meshes) a.totalFullTris += m.triangleCount();
    a.totalDispTris = 0;
    for (auto& g : a.gm) a.totalDispTris += g.dispTris;
}

static dicom::MeshOptions view_mesh_options(App& a) {
    dicom::MeshOptions mo;
    mo.preSmoothSigma = a.prefs.meshSmoothSigma;
    mo.smoothIterations = a.prefs.meshSmoothIters;
    mo.decimateRatio = a.prefs.meshDecimate;
    mo.downsample = a.prefs.meshDownsample;
    mo.maxTriangles = a.prefs.meshMaxTris;
    mo.useGpu = !a.noGpu;
    return mo;
}

// ------------------------------------------------------------------ label layers
static void clear_isolation(App& a, bool keepLabels = false);

// Effective labels from base + edits (+ isolated overlay).
// Voxel counts / volumes of the tissue statistics from the effective labels (after edits,
// cleanup and isolation; the channel means of the classifier statistics are kept).
static void refresh_label_counts(App& a) {
    const dicom::LabelVolume& L = a.prj.labels;
    if (L.empty() || a.stats.empty()) return;   // no statistics loaded: nothing to update
    std::vector<long long> n(256, 0);
    for (uint8_t v : L.data) n[v]++;
    Vec3 sp = L.spacing();
    double vv = sp.x * sp.y * sp.z;
    std::vector<bool> seen(256, false);
    for (auto& s : a.stats) {
        if (s.id < 0 || s.id > 255) continue;
        s.voxels = n[(size_t)s.id];
        s.volumeMm3 = (double)s.voxels * vv;
        seen[(size_t)s.id] = true;
    }
    for (int id = 1; id < 256; id++)
        if (n[(size_t)id] > 0 && !seen[(size_t)id]) {
            dicom::ClassStats s;
            s.id = id;
            s.voxels = n[(size_t)id];
            s.volumeMm3 = (double)s.voxels * vv;
            a.stats.push_back(s);
        }
}

void tools_refresh_counts(App& a) { refresh_label_counts(a); }

void refresh_effective_labels(App& a) {
    if (!a.haveBase) return;
    if (a.paint.edits.compatible(a.labBase) && a.paint.edits.edited_count() > 0) a.prj.labels = a.paint.edits.merged(a.labBase);
    else a.prj.labels = a.labBase;
    if (a.iso.active && a.iso.id > 0)
        for (uint32_t i : a.iso.idx) a.prj.labels.data[i] = (uint8_t)a.iso.id;
    a.labelVersion++;
    refresh_label_counts(a);
}

// Recomputes the effective labels inside a voxel box (inclusive) after brush dabs and
// schedules a partial texture upload.
static void refresh_labels_box(App& a, const int lo[3], const int hi[3]) {
    dicom::LabelVolume& L = a.prj.labels;
    for (int k = lo[2]; k <= hi[2]; k++)
        for (int j = lo[1]; j <= hi[1]; j++)
            for (int i = lo[0]; i <= hi[0]; i++) {
                size_t idx = L.index(i, j, k);
                uint8_t v = (uint8_t)a.paint.edits.label_at(a.labBase, idx);
                L.data[idx] = v;
            }
    if (a.iso.active && a.iso.id > 0)
        for (uint32_t i : a.iso.idx) L.data[i] = (uint8_t)a.iso.id;
    for (int q = 0; q < 3; q++) {
        a.labSub.lo[q] = a.labSub.pending ? std::min(a.labSub.lo[q], lo[q]) : lo[q];
        a.labSub.hi[q] = a.labSub.pending ? std::max(a.labSub.hi[q], hi[q]) : hi[q];
    }
    a.labSub.pending = true;
}

// Classes whose voxels differ between two label volumes of the same size.
static std::set<int> changed_classes(const dicom::LabelVolume& x, const dicom::LabelVolume& y) {
    std::set<int> s;
    if (x.size() != y.size()) return s;
    bool seen[256] = {false};
    for (size_t i = 0; i < x.size(); i++)
        if (x.data[i] != y.data[i]) { seen[x.data[i]] = true; seen[y.data[i]] = true; }
    for (int i = 1; i < 256; i++)
        if (seen[i]) s.insert(i);
    return s;
}

// Re-mesh the given classes from the current effective labels (background job; queued if busy).
void start_class_remesh(App& a, const std::set<int>& idsIn) {
    for (int id : idsIn)
        if (!is_temp_id(a, id) && a.prj.cfg.byId(id)) a.remeshPending.insert(id);
    if (a.remeshPending.empty() || job_busy(a)) return;
    std::set<int> ids = a.remeshPending;
    a.remeshPending.clear();
    auto lab = std::make_shared<dicom::LabelVolume>(a.prj.labels);
    dicom::TissueConfig cfg = a.prj.cfg;
    dicom::MeshOptions mo = view_mesh_options(a);
    const dicom::MultiChannel* mc = &a.prj.mc;
    bool anyCh = false;
    for (int c = 0; c < dicom::kNumChannels; c++) anyCh = anyCh || (a.prj.mc.has[c] && !a.prj.mc.ch[c].empty());
    struct Res { std::vector<dicom::Mesh> meshes; std::vector<dicom::ClassStats> stats; };
    auto res = std::make_shared<Res>();
    start_job(a, "re-mesh edited tissues", [lab, cfg, mo, ids, res, mc, anyCh](Job& j) {
        for (int id : ids) {
            const dicom::TissueClass* c = cfg.byId(id);
            if (!c) continue;
            j.say("meshing " + c->name);
            dicom::Mesh m;
            std::string e;
            if (!dicom::extract_label_mesh(*lab, id, m, mo, &e)) j.say("mesh failed for " + c->name + ": " + e);
            m.name = c->name;
            m.label = id;
            for (int k = 0; k < 3; k++) m.rgba[k] = c->color[k];
            m.rgba[3] = (uint8_t)std::lround(c->opacity * 255);
            res->meshes.push_back(std::move(m));
        }
        if (anyCh) {
            j.say("statistics");
            res->stats = dicom::class_statistics(*mc, *lab);
        }
    }, [&a, ids, res]() {
        replace_meshes(a, ids, std::move(res->meshes));
        if (!res->stats.empty()) a.stats = res->stats;
        log(a, fmt("re-meshed %zu edited tissue(s)", ids.size()));
        if (!a.remeshPending.empty()) start_class_remesh(a, {});
    });
}

// Applies a new merged (base + edits, no isolation overlay) volume as one undo step.
static size_t apply_label_volume(App& a, const dicom::LabelVolume& target) {
    if (!a.haveBase) return 0;
    if (!a.paint.edits.compatible(a.labBase)) a.paint.edits.reset(a.labBase);
    dicom::LabelVolume before = a.prj.labels;
    size_t n = a.paint.edits.apply_volume(a.labBase, target);
    refresh_effective_labels(a);
    if (n) start_class_remesh(a, changed_classes(before, a.prj.labels));
    return n;
}

static dicom::LabelVolume merged_labels(App& a) {
    if (a.paint.edits.compatible(a.labBase) && a.paint.edits.edited_count() > 0) return a.paint.edits.merged(a.labBase);
    return a.labBase;
}

// ------------------------------------------------------------------ lifecycle hooks
void tools_clear(App& a) {
    a.iso = IsoState();
    a.paint.edits = dicom::LabelEdits();
    a.paint.stroking = false;
    a.paint.loaded = false;
    a.paint.file.clear();
    a.field = BoneFieldState();
    a.labBase = dicom::LabelVolume();
    a.haveBase = false;
    a.roi = RoiState();
    a.remeshPending.clear();
    a.labSub.pending = false;
}

static void build_bone_field(App& a);

void tools_after_adopt(App& a) {
    if (!a.hasLabels) return;
    a.labBase = a.prj.labels;
    a.haveBase = true;
    a.paint.edits.reset(a.labBase);
    if (a.sourceKind == "project" && !a.prj.dir.empty()) {
        std::string p = dicom::label_edits_path(a.prj.dir);
        if (dicom::plat::exists(p)) {
            dicom::LabelEdits e;
            std::string err;
            if (!e.load(p, &err)) log(a, "label edits not applied: " + err);
            else if (!e.compatible(a.labBase)) log(a, "label edits not applied: " + p + " does not match the label grid");
            else {
                a.paint.edits = std::move(e);
                a.paint.loaded = true;
                a.paint.file = p;
                refresh_effective_labels(a);
                log(a, fmt("applied %zu edited voxel(s) from %s", a.paint.edits.edited_count(), p.c_str()));
            }
        }
    }
    // bone classes option (a): disabled bone classes are applied to the project
    if (!a.prefs.boneClasses) {
        bool changed = false;
        for (int id : dicom::bone_class_ids(a.prj.cfg))
            if (dicom::TissueClass* c = const_cast<dicom::TissueClass*>(a.prj.cfg.byId(id)))
                if (c->enabled) { c->enabled = false; c->visible = false; changed = true; }
        if (changed) {
            mark_seg_dirty(a);
            std::string e;
            if (start_remesh(a, false, &e)) log(a, "bone classes disabled: re-classifying");
        }
    }
    if (a.prefs.boneField && !job_busy(a)) build_bone_field(a);
}

// Called by start_remesh after a re-classification replaced labBase / labels.
void tools_after_reclassify(App& a) {
    if (a.iso.active || a.iso.id > 0) clear_isolation(a, true);
    if (a.field.active && a.field.source == "labels") build_bone_field(a);
}

bool tools_save_project(App& a, std::string* err) {
    if (job_busy(a)) { if (err) *err = "a job is running"; return false; }
    if (!a.hasProject) { if (err) *err = "no project loaded (open a DICOM study or project directory)"; return false; }
    if (a.prj.dir.empty()) a.prj.dir = a.cacheDir.empty() ? a.sourcePath : a.cacheDir;
    dicom::ProjectOptions opt = a.popt;
    opt.mesh.maxTriangles = a.prefs.meshMaxTris;
    if (a.noGpu) opt.mesh.useGpu = false;
    // strip temporary classes / meshes and the edit layer; restore afterwards
    std::vector<dicom::TissueClass> tempCls;
    std::vector<dicom::Mesh> tempMeshes;
    for (auto& c : a.prj.cfg.classes)
        if (is_temp_id(a, c.id)) tempCls.push_back(c);
    auto& pm = a.prj.meshes;
    for (auto& m : pm)
        if (is_temp_id(a, m.label)) tempMeshes.push_back(m);
    auto& cls = a.prj.cfg.classes;
    cls.erase(std::remove_if(cls.begin(), cls.end(), [&](const dicom::TissueClass& c) { return is_temp_id(a, c.id); }), cls.end());
    pm.erase(std::remove_if(pm.begin(), pm.end(), [&](const dicom::Mesh& m) { return is_temp_id(a, m.label); }), pm.end());
    bool swapped = false;
    if (a.haveBase) {
        std::swap(a.prj.labels, a.labBase);
        swapped = true;
    }
    bool ok = dicom::save_project(a.prj, opt, err);
    if (swapped) std::swap(a.prj.labels, a.labBase);
    for (auto& c : tempCls) {
        auto it = std::lower_bound(cls.begin(), cls.end(), c.id, [](const dicom::TissueClass& x, int i) { return x.id < i; });
        cls.insert(it, c);
    }
    for (auto& m : tempMeshes) pm.push_back(m);
    if (!ok) return false;
    std::string ep = dicom::label_edits_path(a.prj.dir);
    if (a.haveBase && a.paint.edits.edited_count() > 0) {
        if (!a.paint.edits.save(ep, err)) return false;
        a.paint.file = ep;
        log(a, fmt("saved %zu edited voxel(s) to %s", a.paint.edits.edited_count(), ep.c_str()));
    } else {
        dicom::plat::remove_file(ep);
        dicom::plat::remove_file(ep + ".json");
        a.paint.file.clear();
    }
    return true;
}

// ------------------------------------------------------------------ window presets
static std::vector<dicom::WindowPreset> presets_now(App& a) {
    std::string mod = a.hasProject ? a.prj.mc.modality : (a.scanned ? a.scanModality : "");
    return dicom::window_presets_for(mod, &a.prj.cfg);
}

// The HU gray source (switching to it when the current one is not in HU).
static GrayEntry* hu_gray(App& a) {
    GrayEntry* g = cur_gray(a);
    if (g && g->units == "HU") return g;
    for (size_t i = 0; i < a.grays.size(); i++)
        if (a.grays[i].units == "HU") {
            a.grayCur = (int)i;
            a.pl.channel = a.grays[i].name;
            return &a.grays[i];
        }
    return nullptr;
}

static CmdResult c_window_preset(App& a, Args v) {
    std::vector<dicom::WindowPreset> ps = presets_now(a);
    if (v.empty() || lower(v[0]) == "list") {
        if (ps.empty()) OKMSG("no window presets for this modality (CT only)");
        std::string s;
        for (auto& p : ps) s += fmt("%-14s %-22s C %6g W %6g  [%s]\n", p.name.c_str(), p.label.c_str(), p.center, p.width, p.refs.c_str());
        return CmdResult{true, s};
    }
    if (ps.empty()) ERR("window presets are defined for CT studies (this study is %s)", a.hasProject ? a.prj.mc.modality.c_str() : "not loaded");
    GrayEntry* g = hu_gray(a);
    if (!g) ERR("no gray source in HU loaded");
    ensure_gray_stats(*g);
    std::string n = lower(v[0]);
    if (n == "auto" || n == "off") {
        g->autoWL = true;
        g->wc = 0.5f * (g->lo + g->hi);
        g->ww = g->hi - g->lo;
        g->preset.clear();
        a.vol.tfKey.clear();
        OKMSG("window auto: center %g width %g HU", g->wc, g->ww);
    }
    const dicom::WindowPreset* p = nullptr;
    if (n == "next" || n == "prev") {
        int cur = -1;
        for (size_t i = 0; i < ps.size(); i++)
            if (ps[i].name == g->preset) cur = (int)i;
        int k = n == "next" ? (cur + 1) % (int)ps.size() : (cur <= 0 ? (int)ps.size() - 1 : cur - 1);
        p = &ps[(size_t)k];
    } else p = dicom::find_window_preset(ps, v[0]);
    if (!p) ERR("unknown window preset %s (%s)", v[0].c_str(), dicom::window_preset_names(ps).c_str());
    g->wc = (float)p->center;
    g->ww = (float)p->width;
    g->autoWL = false;
    g->preset = p->name;
    a.vol.tfKey.clear();
    OKMSG("window preset %s: center %g width %g HU (%s)", p->name.c_str(), p->center, p->width, p->refs.c_str());
}

// ------------------------------------------------------------------ bone display
static CmdResult c_bone_outline(App& a, Args v) {
    bool nv;
    if (!flag_arg(v, 0, a.prefs.boneOutline, nv)) ERR("usage: bone.outline [0|1]");
    a.prefs.boneOutline = nv;
    size_t n = bone_class_ids(a).size();
    OKMSG("bone outline %s (%zu bone class(es))", nv ? "on" : "off", n);
}
static CmdResult c_bone_outline_color(App& a, Args v) {
    double c[3];
    if (v.size() < 3) ERR("usage: bone.outline_color R G B (0-255 or 0-1)");
    for (int i = 0; i < 3; i++)
        if (!parse_double(v[(size_t)i], c[i])) ERR("bad number %s", v[(size_t)i].c_str());
    bool big = c[0] > 1.0001 || c[1] > 1.0001 || c[2] > 1.0001;
    for (int i = 0; i < 3; i++) a.prefs.boneOutlineColor[i] = (float)std::max(0.0, std::min(1.0, big ? c[i] / 255.0 : c[i]));
    OKMSG("bone outline color %g %g %g", a.prefs.boneOutlineColor[0], a.prefs.boneOutlineColor[1], a.prefs.boneOutlineColor[2]);
}
static CmdResult c_bone_outline_width(App& a, Args v) {
    double d;
    if (v.empty() || !parse_double(v[0], d) || d <= 0) ERR("usage: bone.outline_width PIXELS");
    a.prefs.boneOutlineWidth = (float)std::max(0.5, std::min(10.0, d));
    OKMSG("bone outline width %g px", a.prefs.boneOutlineWidth);
}
static CmdResult c_bone_outline_classes(App& a, Args v) {
    std::string s;
    for (auto& x : v) s += (s.empty() ? "" : ",") + x;
    if (lower(s) == "default") s.clear();
    a.prefs.boneOutlineClasses = s;
    std::vector<int> ids = bone_class_ids(a);
    std::string names;
    for (int id : ids)
        if (auto* c = a.prj.cfg.byId(id)) names += (names.empty() ? "" : ",") + c->name;
    OKMSG("bone classes: %s", names.empty() ? "(none in this project)" : names.c_str());
}
static CmdResult c_bone_edge(App& a, Args v) {
    bool nv;
    if (!flag_arg(v, 0, a.prefs.boneEdge, nv)) ERR("usage: bone.edge [0|1]");
    a.prefs.boneEdge = nv;
    OKMSG("edge-enhanced gray %s (strength %g)", nv ? "on" : "off", a.prefs.boneEdgeStrength);
}
static CmdResult c_bone_edge_strength(App& a, Args v) {
    double d;
    if (v.empty() || !parse_double(v[0], d) || d < 0) ERR("usage: bone.edge_strength S (0..2)");
    a.prefs.boneEdgeStrength = (float)std::min(2.0, d);
    OKMSG("edge strength %g", a.prefs.boneEdgeStrength);
}
static CmdResult c_bone_classes(App& a, Args v) {
    bool nv;
    if (!flag_arg(v, 0, a.prefs.boneClasses, nv)) ERR("usage: bone.classes [0|1]");
    a.prefs.boneClasses = nv;
    if (!a.hasProject) OKMSG("bone classes %s (applied to the next project)", nv ? "enabled" : "disabled");
    std::vector<int> ids = dicom::bone_class_ids(a.prj.cfg);
    int n = 0;
    for (int id : ids)
        if (dicom::TissueClass* c = const_cast<dicom::TissueClass*>(a.prj.cfg.byId(id))) {
            if (c->enabled != nv) n++;
            c->enabled = nv;
            c->visible = nv;
        }
    a.lutDirty = true;
    mark_seg_dirty(a);
    OKMSG("bone classes %s: %d class(es) changed%s", nv ? "enabled" : "disabled", n, n && a.segDirty ? " (tissue.apply re-classifies)" : "");
}

static void build_bone_field(App& a) {
    if (!a.hasLabels && a.prj.dir.empty()) return;
    std::string fname;
    std::string fpath = dicom::find_field_volume(a.prj.dir, &fname);
    std::vector<int> ids = dicom::bone_class_ids(a.prj.cfg);
    if (fpath.empty() && ids.empty()) {
        log(a, "bone field: no field_<name>.nii.gz in the project and no bone classes");
        return;
    }
    if (!a.field.id) a.field.id = free_class_id(a, 251);
    if (!a.field.id) return;
    auto lab = std::make_shared<dicom::LabelVolume>();
    if (fpath.empty()) *lab = a.prj.labels;
    bool gpu = !a.noGpu;
    double iso = a.field.iso;
    auto mesh = std::make_shared<dicom::Mesh>();
    auto src = std::make_shared<std::string>(fpath.empty() ? std::string("labels") : "file:" + fname);
    bool ok = start_job(a, "bone field surface", [fpath, lab, ids, gpu, iso, mesh](Job& j) {
        std::string e;
        if (!fpath.empty()) {
            j.say("reading " + fpath);
            dicom::VolumeF f;
            if (!dicom::read_volume(fpath, f, &e)) { j.failed = true; j.err = e; return; }
            j.say("marching cubes");
            if (!dicom::field_mesh_from_volume(f, (float)iso, gpu, *mesh, &e)) { j.failed = true; j.err = e; return; }
        } else {
            j.say("bone field from labels");
            if (!dicom::field_mesh_from_labels(*lab, ids, 0.8, gpu, *mesh, &e)) { j.failed = true; j.err = e; return; }
        }
    }, [&a, mesh, src]() {
        if (!a.prefs.boneField) return;
        static const uint8_t col[3] = {236, 226, 198};
        add_temp_class(a, a.field.id, "bone_field", "Bone field", col, 0.55f);
        mesh->name = "bone_field";
        mesh->label = a.field.id;
        std::vector<dicom::Mesh> v;
        a.field.triangles = mesh->triangleCount();
        v.push_back(std::move(*mesh));
        replace_meshes(a, {a.field.id}, std::move(v));
        a.field.active = true;
        a.field.source = *src;
        rebuild_bounds(a);
        log(a, fmt("bone field surface (%s): %zu triangles", a.field.source.c_str(), a.field.triangles));
    });
    if (!ok) log(a, "bone field: busy, try again when the current job is done");
}

static void remove_bone_field(App& a) {
    if (a.field.id > 0) {
        replace_meshes(a, {a.field.id}, {});
        remove_class(a, a.field.id);
    }
    a.field.active = false;
    a.field.triangles = 0;
    a.field.id = 0;
}

static CmdResult c_bone_field(App& a, Args v) {
    bool nv;
    if (!flag_arg(v, 0, a.prefs.boneField, nv)) ERR("usage: bone.field [0|1]");
    a.prefs.boneField = nv;
    if (!nv) {
        remove_bone_field(a);
        OKMSG("bone field off");
    }
    if (!a.hasProject) OKMSG("bone field on (built when a project is loaded)");
    if (job_busy(a)) ERR("a job is running");
    build_bone_field(a);
    a.blockJobs = a.headless;
    OKMSG("bone field: building (%s)", dicom::find_field_volume(a.prj.dir).empty() ? "from bone classes" : "from the project field volume");
}

// ------------------------------------------------------------------ ROI
static void roi_normalize(App& a) {
    Vec3 lo(std::min(a.roi.lo.x, a.roi.hi.x), std::min(a.roi.lo.y, a.roi.hi.y), std::min(a.roi.lo.z, a.roi.hi.z));
    Vec3 hi(std::max(a.roi.lo.x, a.roi.hi.x), std::max(a.roi.lo.y, a.roi.hi.y), std::max(a.roi.lo.z, a.roi.hi.z));
    a.roi.lo = lo;
    a.roi.hi = hi;
}

static void roi_changed(App& a) {
    a.vol.cpuKey.clear();
    mark_seg_dirty(a);
}

static CmdResult c_roi_set(App& a, Args v) {
    double d[6];
    if (v.size() < 6) ERR("usage: roi.set X0 Y0 Z0 X1 Y1 Z1 (LPS mm, opposite corners)");
    for (int i = 0; i < 6; i++)
        if (!parse_double(v[(size_t)i], d[i])) ERR("bad number %s", v[(size_t)i].c_str());
    a.roi.lo = Vec3(d[0], d[1], d[2]);
    a.roi.hi = Vec3(d[3], d[4], d[5]);
    roi_normalize(a);
    a.roi.active = true;
    roi_changed(a);
    OKMSG("ROI (%.1f, %.1f, %.1f) - (%.1f, %.1f, %.1f) mm", a.roi.lo.x, a.roi.lo.y, a.roi.lo.z, a.roi.hi.x, a.roi.hi.y, a.roi.hi.z);
}
static CmdResult c_roi_axis(App& a, Args v) {
    double lo, hi;
    if (v.size() < 3 || !parse_double(v[1], lo) || !parse_double(v[2], hi)) ERR("usage: roi.axis x|y|z MIN MAX (LPS mm)");
    std::string ax = lower(v[0]);
    int k = ax == "x" ? 0 : ax == "y" ? 1 : ax == "z" ? 2 : -1;
    if (k < 0) ERR("usage: roi.axis x|y|z MIN MAX");
    if (!a.roi.active) {
        if (!a.haveBounds) ERR("no data loaded");
        a.roi.lo = a.bmin;
        a.roi.hi = a.bmax;
    }
    a.roi.lo[k] = std::min(lo, hi);
    a.roi.hi[k] = std::max(lo, hi);
    a.roi.active = true;
    roi_changed(a);
    OKMSG("ROI %s %.1f..%.1f mm", ax.c_str(), a.roi.lo[k], a.roi.hi[k]);
}
static CmdResult c_roi_clear(App& a, Args) {
    a.roi.active = false;
    roi_changed(a);
    OKMSG("ROI cleared");
}
// Bounding box of (volume box) intersected with the kept region of the clip mode.
static CmdResult c_roi_from_clip(App& a, Args) {
    if (a.volCorners.size() != 8) ERR("no volume loaded");
    double h = a.pl.slabMm * 0.5;
    std::vector<std::pair<double, double>> cons;   // keep s*(d) + o >= 0 with d = signed distance
    switch (a.pl.clip) {
        case CLIP_ABOVE: cons.push_back({1, 0}); break;
        case CLIP_BELOW: cons.push_back({-1, 0}); break;
        case CLIP_SLAB: cons.push_back({1, h}); cons.push_back({-1, h}); break;
        case CLIP_GHOST: cons.push_back({a.pl.ghostKeepAbove ? 1.0 : -1.0, 0}); break;
        default: break;
    }
    auto ok = [&](const Vec3& p) {
        double d = plane_dist(a, p);
        for (auto& c : cons)
            if (c.first * d + c.second < -1e-6) return false;
        return true;
    };
    std::vector<Vec3> pts;
    for (auto& c : a.volCorners)
        if (ok(c)) pts.push_back(c);
    static const int E[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (auto& c : cons)
        for (auto& e : E) {
            Vec3 p = a.volCorners[(size_t)e[0]], q = a.volCorners[(size_t)e[1]];
            double fp = c.first * plane_dist(a, p) + c.second, fq = c.first * plane_dist(a, q) + c.second;
            if ((fp > 0) == (fq > 0) || fp == fq) continue;
            Vec3 x = p + (q - p) * (fp / (fp - fq));
            if (ok(x)) pts.push_back(x);
        }
    if (pts.empty()) ERR("the kept region does not intersect the volume");
    Vec3 lo = pts[0], hi = pts[0];
    for (auto& p : pts)
        for (int k = 0; k < 3; k++) { lo[k] = std::min(lo[k], p[k]); hi[k] = std::max(hi[k], p[k]); }
    a.roi.lo = lo;
    a.roi.hi = hi;
    a.roi.active = true;
    roi_changed(a);
    OKMSG("ROI from clip (%s): (%.1f, %.1f, %.1f) - (%.1f, %.1f, %.1f) mm", clip_name(a.pl.clip), lo.x, lo.y, lo.z, hi.x, hi.y, hi.z);
}

// ------------------------------------------------------------------ isolation
static void clear_isolation(App& a, bool keepLabels) {
    int id = a.iso.id;
    bool had = a.iso.active;
    a.iso.active = false;
    a.iso.idx.clear();
    a.iso.voxels = 0;
    a.iso.mm3 = 0;
    if (id > 0) {
        replace_meshes(a, {id}, {});
        remove_class(a, id);
    }
    a.iso.id = 0;
    if (had && !keepLabels) refresh_effective_labels(a);
}

static bool parse_class_list(App& a, const std::string& spec, std::vector<int>& ids, std::string* err) {
    ids.clear();
    std::string s = lower(spec);
    if (s == "auto" || s.empty()) return true;
    if (s == "all") {
        for (auto& c : a.prj.cfg.classes)
            if (c.id > 0 && !is_temp_id(a, c.id)) ids.push_back(c.id);
        return true;
    }
    if (s == "selected") {
        if (a.selTissue < 0 || a.selTissue >= (int)a.prj.cfg.classes.size()) { if (err) *err = "no tissue selected"; return false; }
        ids.push_back(a.prj.cfg.classes[(size_t)a.selTissue].id);
        return true;
    }
    std::string cur;
    for (char c : spec + ",") {
        if (c == ',') {
            if (!cur.empty()) {
                const dicom::TissueClass* t = tissue_find(a, cur);
                if (!t) { if (err) *err = "unknown tissue " + cur; return false; }
                ids.push_back(t->id);
            }
            cur.clear();
        } else cur += c;
    }
    return true;
}

bool isolate_start(App& a, const Vec3& w, std::string* err) {
    if (!a.hasLabels || !a.haveBase) { if (err) *err = "no label volume loaded"; return false; }
    if (job_busy(a)) { if (err) *err = "a job is running"; return false; }
    std::vector<int> cls;
    if (!parse_class_list(a, a.iso.classes, cls, err)) return false;
    // isolate on base + edits (without a previous isolated overlay)
    auto lab = std::make_shared<dicom::LabelVolume>(merged_labels(a));
    dicom::IsolationRequest rq;
    rq.seedLps = w;
    rq.classes = cls;
    rq.connectivity = a.iso.connectivity;
    rq.splitMm = a.iso.splitMm;
    rq.roi = a.roi.active;
    rq.roiLo = a.roi.lo;
    rq.roiHi = a.roi.hi;
    // validate synchronously (clear errors in scripts)
    Vec3 q = lab->worldToIndex(w);
    int si = (int)std::lround(q.x), sj = (int)std::lround(q.y), sk = (int)std::lround(q.z);
    if (!lab->inside(si, sj, sk)) { if (err) *err = "seed point lies outside the label volume"; return false; }
    if (cls.empty() && lab->at(si, sj, sk) == 0) { if (err) *err = "seed point lies on background; set isolate.classes"; return false; }
    struct Res { dicom::IsolationOutput out; dicom::Mesh mesh; std::vector<uint32_t> idx; std::string err; };
    auto res = std::make_shared<Res>();
    dicom::MeshOptions mo = view_mesh_options(a);
    mo.downsample = 1;
    bool ok = start_job(a, "isolate structure", [lab, rq, res, mo](Job& j) {
        j.say("seed component");
        std::string e;
        if (!dicom::run_isolation(*lab, rq, res->out, &e)) { j.failed = true; j.err = e; return; }
        for (size_t i = 0; i < res->out.mask.size(); i++)
            if (res->out.mask.data[i]) res->idx.push_back((uint32_t)i);
        j.say("meshing");
        if (!dicom::extract_label_mesh(res->out.mask, 1, res->mesh, mo, &e)) { j.failed = true; j.err = e; }
    }, [&a, res, w]() {
        clear_isolation(a, true);
        a.iso.id = free_class_id(a, 250);
        static const uint8_t col[3] = {255, 70, 200};
        add_temp_class(a, a.iso.id, a.iso.name, "Isolated structure", col, 1.f);
        a.iso.active = true;
        a.iso.idx = std::move(res->idx);
        a.iso.voxels = res->out.res.voxels;
        a.iso.mm3 = res->out.res.volumeMm3;
        a.iso.splitApplied = res->out.res.splitApplied;
        a.iso.seedMoved = res->out.res.seedMoved;
        a.iso.seedWorld = w;
        for (int k = 0; k < 3; k++) a.iso.seedIjk[k] = res->out.res.seedUsed[k];
        a.iso.classIds = res->out.classes;
        res->mesh.name = a.iso.name;
        res->mesh.label = a.iso.id;
        std::vector<dicom::Mesh> v;
        v.push_back(std::move(res->mesh));
        replace_meshes(a, {a.iso.id}, std::move(v));
        refresh_effective_labels(a);
        a.iso.msg = fmt("isolated %zu voxels (%.1f cm3)%s%s", a.iso.voxels, a.iso.mm3 / 1000.0, a.iso.splitApplied ? ", split applied" : "",
                        a.iso.seedMoved ? ", seed moved" : "");
        log(a, a.iso.msg);
    });
    if (!ok) { if (err) *err = "busy"; return false; }
    a.blockJobs = a.headless;
    return true;
}

static CmdResult c_isolate_mode(App& a, Args v) {
    bool nv;
    if (!flag_arg(v, 0, a.iso.pickMode, nv)) ERR("usage: isolate.mode [0|1]");
    a.iso.pickMode = nv;
    if (nv) a.paint.mode = 0;
    OKMSG("isolation pick mode %s (click a structure in 3D or on the plane image)", nv ? "on" : "off");
}
static CmdResult c_isolate_pick(App& a, Args v) {
    double d[3];
    if (v.size() < 3) ERR("usage: isolate.pick X Y Z (LPS mm)");
    for (int i = 0; i < 3; i++)
        if (!parse_double(v[(size_t)i], d[i])) ERR("bad number %s", v[(size_t)i].c_str());
    std::string e;
    if (!isolate_start(a, Vec3(d[0], d[1], d[2]), &e)) ERR("%s", e.c_str());
    OKMSG("isolating from seed (%.1f, %.1f, %.1f)", d[0], d[1], d[2]);
}
static CmdResult c_isolate_seed_screen(App& a, Args v) {
    double x, y;
    if (v.size() < 2 || !parse_double(v[0], x) || !parse_double(v[1], y)) ERR("usage: isolate.seed_screen PX PY (pixels of the 3D view)");
    if (!a.hasLabels) ERR("no label volume loaded");
    a.pickX = (int)x;
    a.pickY = (int)y;
    a.pickReq = true;
    a.pickPurpose = 1;
    a.blockFrames = std::max(a.blockFrames, 2);
    OKMSG("seed pick at pixel %d %d", (int)x, (int)y);
}
static CmdResult c_isolate_seed_inset(App& a, Args v) {
    double x, y;
    if (v.size() < 2 || !parse_double(v[0], x) || !parse_double(v[1], y)) ERR("usage: isolate.seed_inset NX NY (0..1 of the plane image)");
    Vec3 w = inset_to_world(a, x, y);
    std::string e;
    if (!isolate_start(a, w, &e)) ERR("%s", e.c_str());
    OKMSG("isolating from seed (%.1f, %.1f, %.1f)", w.x, w.y, w.z);
}
static CmdResult c_isolate_classes(App& a, Args v) {
    std::string s;
    for (auto& x : v) s += (s.empty() ? "" : ",") + x;
    if (s.empty()) ERR("usage: isolate.classes auto|all|selected|NAME[,NAME...]");
    std::vector<int> ids;
    std::string e;
    if (!parse_class_list(a, s, ids, &e)) ERR("%s", e.c_str());
    a.iso.classes = s;
    OKMSG("isolation classes: %s", s.c_str());
}
static CmdResult c_isolate_split(App& a, Args v) {
    double d;
    if (v.empty() || !parse_double(v[0], d) || d < 0) ERR("usage: isolate.split MM (0 = off)");
    a.iso.splitMm = (float)std::min(20.0, d);
    if (a.iso.active) {
        std::string e;
        if (!isolate_start(a, a.iso.seedWorld, &e)) ERR("%s", e.c_str());
        OKMSG("erosion split %g mm (re-isolating)", a.iso.splitMm);
    }
    OKMSG("erosion split %g mm", a.iso.splitMm);
}
static CmdResult c_isolate_connectivity(App& a, Args v) {
    double d;
    if (v.empty() || !parse_double(v[0], d) || (d != 6 && d != 18 && d != 26)) ERR("usage: isolate.connectivity 6|18|26");
    a.iso.connectivity = (int)d;
    OKMSG("connectivity %d", a.iso.connectivity);
}
static CmdResult c_isolate_clear(App& a, Args) {
    if (!a.iso.active && a.iso.id == 0) OKMSG("nothing isolated");
    clear_isolation(a, false);
    OKMSG("isolation cleared");
}
static CmdResult c_isolate_solo(App& a, Args) {
    if (!a.iso.active) ERR("nothing isolated");
    for (auto& c : a.prj.cfg.classes) c.visible = c.id == a.iso.id;
    a.lutDirty = true;
    OKMSG("solo isolated structure");
}

// ------------------------------------------------------------------ paint / erase
static CmdResult c_paint_mode(App& a, Args v) {
    if (v.empty()) ERR("usage: paint.mode off|paint|erase|restore");
    std::string s = lower(v[0]);
    int m = s == "off" || s == "0" ? 0 : s == "paint" || s == "1" ? 1 : s == "erase" ? 2 : s == "restore" ? 3 : -1;
    if (m < 0) ERR("usage: paint.mode off|paint|erase|restore");
    if (m && !a.haveBase) ERR("no label volume loaded");
    if (m == 1 && a.paint.cls.empty()) {
        if (a.selTissue >= 0 && a.selTissue < (int)a.prj.cfg.classes.size()) a.paint.cls = a.prj.cfg.classes[(size_t)a.selTissue].name;
    }
    a.paint.mode = m;
    if (m) {
        a.iso.pickMode = false;
        a.ui.inset = true;
    }
    OKMSG("paint mode %s%s%s", s.c_str(), m == 1 ? ", class " : "", m == 1 ? a.paint.cls.c_str() : "");
}
static CmdResult c_paint_radius(App& a, Args v) {
    double d;
    if (v.empty() || !parse_double(v[0], d) || d <= 0) ERR("usage: paint.radius MM");
    a.paint.radiusMm = (float)std::min(100.0, d);
    OKMSG("brush radius %g mm", a.paint.radiusMm);
}
static CmdResult c_paint_shape(App& a, Args v) {
    if (v.empty() || (lower(v[0]) != "disc" && lower(v[0]) != "sphere")) ERR("usage: paint.shape disc|sphere");
    a.paint.disc = lower(v[0]) == "disc";
    OKMSG("brush shape %s", a.paint.disc ? "disc (in the plane)" : "sphere");
}
static CmdResult c_paint_class(App& a, Args v) {
    if (v.empty()) ERR("usage: paint.class NAME");
    const dicom::TissueClass* c = tissue_find(a, v[0]);
    if (!c || c->id <= 0) ERR("unknown tissue %s", v[0].c_str());
    if (is_temp_id(a, c->id)) ERR("cannot paint the temporary class %s", c->name.c_str());
    a.paint.cls = c->name;
    OKMSG("paint class %s", c->name.c_str());
}

void paint_begin(App& a) {
    if (!a.haveBase || a.paint.mode == 0) return;
    if (!a.paint.edits.compatible(a.labBase)) a.paint.edits.reset(a.labBase);
    a.paint.edits.begin_stroke();
    a.paint.stroking = true;
    a.paint.strokeBefore = a.prj.labels;
    a.paint.lastDabValid = false;
}

static bool paint_one(App& a, const Vec3& w) {
    const dicom::LabelVolume& L = a.labBase;
    dicom::Brush b;
    b.center = L.worldToIndex(w);
    b.radiusMm = a.paint.radiusMm;
    b.shape = a.paint.disc ? dicom::BrushShape::Disc : dicom::BrushShape::Sphere;
    b.planeNormal = a.pl.n;
    if (a.paint.mode == 1) {
        const dicom::TissueClass* c = tissue_find(a, a.paint.cls);
        if (!c) return false;
        b.mode = dicom::BrushMode::Paint;
        b.label = (uint8_t)c->id;
    } else b.mode = a.paint.mode == 2 ? dicom::BrushMode::EraseToBackground : dicom::BrushMode::EraseToPrevious;
    a.paint.edits.apply_brush(L, b);
    // refresh the box of the dab
    Mat4 lin = L.ijk2lps;
    lin.m[0][3] = lin.m[1][3] = lin.m[2][3] = 0;
    Mat4 inv = lin.inverse();
    int lo[3], hi[3], n[3] = {L.nx, L.ny, L.nz};
    for (int k = 0; k < 3; k++) {
        double rn = std::sqrt(inv.m[k][0] * inv.m[k][0] + inv.m[k][1] * inv.m[k][1] + inv.m[k][2] * inv.m[k][2]);
        lo[k] = std::max(0, (int)std::floor(b.center[k] - b.radiusMm * rn) - 1);
        hi[k] = std::min(n[k] - 1, (int)std::ceil(b.center[k] + b.radiusMm * rn) + 1);
        if (lo[k] > hi[k]) return true;
    }
    refresh_labels_box(a, lo, hi);
    return true;
}

void paint_dab(App& a, const Vec3& w) {
    if (!a.paint.stroking) return;
    if (a.paint.lastDabValid) {   // dabs every radius/2 along the drag
        Vec3 d = w - a.paint.lastDab;
        double len = d.norm(), step = std::max(0.25, a.paint.radiusMm * 0.5);
        int n = (int)std::floor(len / step);
        for (int i = 1; i <= n; i++) paint_one(a, a.paint.lastDab + d * (i * step / len));
    }
    paint_one(a, w);
    a.paint.lastDab = w;
    a.paint.lastDabValid = true;
}

void paint_end(App& a) {
    if (!a.paint.stroking) return;
    a.paint.edits.end_stroke();
    a.paint.stroking = false;
    a.paint.strokes++;
    a.labelVersion++;
    a.labSub.pending = false;
    refresh_label_counts(a);
    std::set<int> ch = changed_classes(a.paint.strokeBefore, a.prj.labels);
    a.paint.strokeBefore = dicom::LabelVolume();
    start_class_remesh(a, ch);
}

static CmdResult c_paint_stroke(App& a, Args v) {
    if (a.paint.mode == 0) ERR("paint mode is off (paint.mode paint|erase|restore)");
    if (!a.haveBase) ERR("no label volume loaded");
    std::vector<Vec3> pts;
    if (!v.empty() && lower(v[0]) == "world") {
        if (v.size() < 4 || (v.size() - 1) % 3 != 0) ERR("usage: paint.stroke world X Y Z [X Y Z ...]");
        for (size_t i = 1; i + 2 < v.size(); i += 3) {
            double d[3];
            for (int k = 0; k < 3; k++)
                if (!parse_double(v[i + (size_t)k], d[k])) ERR("bad number %s", v[i + (size_t)k].c_str());
            pts.push_back(Vec3(d[0], d[1], d[2]));
        }
    } else {
        if (v.size() < 2 || v.size() % 2 != 0) ERR("usage: paint.stroke NX NY [NX NY ...] (plane image 0..1) | world X Y Z ...");
        for (size_t i = 0; i + 1 < v.size(); i += 2) {
            double x, y;
            if (!parse_double(v[i], x) || !parse_double(v[i + 1], y)) ERR("bad number");
            pts.push_back(inset_to_world(a, x, y));
        }
    }
    if (a.paint.mode == 1 && !tissue_find(a, a.paint.cls)) ERR("no paint class set (paint.class NAME)");
    size_t before = a.paint.edits.edited_count();
    paint_begin(a);
    for (auto& p : pts) paint_dab(a, p);
    paint_end(a);
    a.blockJobs = a.headless;
    OKMSG("stroke of %zu point(s): %zu edited voxel(s) (was %zu), undo depth %zu", pts.size(), a.paint.edits.edited_count(), before,
          a.paint.edits.undo_depth());
}

static CmdResult undo_redo(App& a, bool undo) {
    if (!a.haveBase) ERR("no label volume loaded");
    if (a.paint.stroking) paint_end(a);
    dicom::LabelVolume before = a.prj.labels;
    bool ok = undo ? a.paint.edits.undo() : a.paint.edits.redo();
    if (!ok) ERR("nothing to %s", undo ? "undo" : "redo");
    refresh_effective_labels(a);
    start_class_remesh(a, changed_classes(before, a.prj.labels));
    a.blockJobs = a.headless;
    OKMSG("%s: %zu edited voxel(s), undo %zu, redo %zu", undo ? "undo" : "redo", a.paint.edits.edited_count(), a.paint.edits.undo_depth(),
          a.paint.edits.redo_depth());
}
static CmdResult c_paint_undo(App& a, Args) { return undo_redo(a, true); }
static CmdResult c_paint_redo(App& a, Args) { return undo_redo(a, false); }
static CmdResult c_paint_clear(App& a, Args) {
    if (!a.haveBase) ERR("no label volume loaded");
    dicom::LabelVolume before = a.prj.labels;
    a.paint.edits.clear();
    a.paint.edits.reset(a.labBase);
    refresh_effective_labels(a);
    start_class_remesh(a, changed_classes(before, a.prj.labels));
    a.blockJobs = a.headless;
    OKMSG("all label edits removed");
}

// ------------------------------------------------------------------ islands / holes
static CmdResult c_islands_remove(App& a, Args v) {
    double mm3;
    if (v.empty() || !parse_double(v[0], mm3) || mm3 <= 0) ERR("usage: islands.remove MM3 [all|selected|NAME,...]");
    if (!a.haveBase) ERR("no label volume loaded");
    if (job_busy(a)) ERR("a job is running");
    std::vector<int> ids;
    std::string e;
    if (!parse_class_list(a, v.size() > 1 ? v[1] : "all", ids, &e)) ERR("%s", e.c_str());
    if (ids.empty() && !parse_class_list(a, "all", ids, &e)) ERR("%s", e.c_str());
    dicom::ClassSelection sel;
    for (int id : ids) sel.add(id);
    dicom::LabelVolume work = merged_labels(a);
    dicom::IslandOptions io;
    io.minMm3 = mm3;
    dicom::IslandReport r = dicom::remove_islands(work, sel, io);
    size_t n = apply_label_volume(a, work);
    a.blockJobs = a.headless;
    a.lastCleanup = fmt("islands < %g mm3: %zu component(s), %zu voxel(s)", mm3, r.componentsRemoved, n);
    OKMSG("%s (undo with paint.undo)", a.lastCleanup.c_str());
}
static CmdResult c_holes_fill(App& a, Args v) {
    if (!a.haveBase) ERR("no label volume loaded");
    if (job_busy(a)) ERR("a job is running");
    std::vector<int> ids;
    std::string e;
    if (!parse_class_list(a, v.empty() ? "all" : v[0], ids, &e)) ERR("%s", e.c_str());
    if (ids.empty() && !parse_class_list(a, "all", ids, &e)) ERR("%s", e.c_str());
    dicom::ClassSelection sel;
    for (int id : ids) sel.add(id);
    dicom::LabelVolume work = merged_labels(a);
    size_t filled = dicom::fill_holes_per_class(work, sel);
    size_t n = apply_label_volume(a, work);
    a.blockJobs = a.headless;
    a.lastCleanup = fmt("holes filled: %zu voxel(s) (%zu changed)", filled, n);
    OKMSG("%s (undo with paint.undo)", a.lastCleanup.c_str());
}

// ------------------------------------------------------------------ registry / state
const std::vector<CmdDef>& tools_commands() {
    static const std::vector<CmdDef> t = {
        {"window.preset", "NAME|next|prev|auto|list", "CT window preset (soft_tissue, lung, bone, brain, ...; HU); list prints centers/widths and references", c_window_preset},
        {"bone.outline", "[0|1]", "outline of the bone classes on slices and caps", c_bone_outline},
        {"bone.outline_color", "R G B", "bone outline colour (0-255 or 0-1)", c_bone_outline_color},
        {"bone.outline_width", "PX", "bone outline width in screen pixels", c_bone_outline_width},
        {"bone.outline_classes", "PATTERNS|default", "bone class name patterns (comma list, substrings)", c_bone_outline_classes},
        {"bone.edge", "[0|1]", "edge-enhanced gray display (unsharp mask)", c_bone_edge},
        {"bone.edge_strength", "S", "edge enhancement strength 0..2", c_bone_edge_strength},
        {"bone.classes", "[0|1]", "enable / disable the bone classes (marrow, cortex, ...) in the classification", c_bone_classes},
        {"bone.field", "[0|1]", "smooth bone field surface (field_<name>.nii.gz in the project, else from the bone classes)", c_bone_field},
        {"roi.set", "X0 Y0 Z0 X1 Y1 Z1", "ROI box (LPS mm) applied to display, volume rendering, classification and export", c_roi_set},
        {"roi.axis", "x|y|z MIN MAX", "set one axis of the ROI box (LPS mm)", c_roi_axis},
        {"roi.from_clip", "", "ROI = bounding box of the region kept by the current clip / slab", c_roi_from_clip},
        {"roi.clear", "", "remove the ROI box", c_roi_clear},
        {"isolate.mode", "[0|1]", "pick mode: the next click in 3D or on the plane image isolates the structure under it", c_isolate_mode},
        {"isolate.pick", "X Y Z", "isolate the connected structure at an LPS point (temporary class 'isolated')", c_isolate_pick},
        {"isolate.seed_screen", "PX PY", "isolate the structure under a pixel of the 3D view", c_isolate_seed_screen},
        {"isolate.seed_inset", "NX NY", "isolate the structure at a point of the plane image (0..1)", c_isolate_seed_inset},
        {"isolate.classes", "auto|all|selected|NAMES", "classes the component may grow through (auto = class at the seed)", c_isolate_classes},
        {"isolate.split", "MM", "erosion split radius that cuts thin bridges (0 = off); re-isolates", c_isolate_split},
        {"isolate.connectivity", "6|18|26", "voxel connectivity of the component", c_isolate_connectivity},
        {"isolate.solo", "", "show only the isolated structure", c_isolate_solo},
        {"isolate.clear", "", "remove the isolated structure", c_isolate_clear},
        {"paint.mode", "off|paint|erase|restore", "label brush on the plane image (erase = background, restore = undo edits locally)", c_paint_mode},
        {"paint.radius", "MM", "brush radius", c_paint_radius},
        {"paint.shape", "disc|sphere", "brush shape (disc = in the current plane)", c_paint_shape},
        {"paint.class", "NAME", "tissue painted by the brush", c_paint_class},
        {"paint.stroke", "NX NY [NX NY ...] | world X Y Z ...", "one brush stroke (one undo step) through plane-image or LPS points", c_paint_stroke},
        {"paint.undo", "", "undo the last label edit (stroke, island removal, hole fill)", c_paint_undo},
        {"paint.redo", "", "redo a label edit", c_paint_redo},
        {"paint.clear", "", "remove all label edits", c_paint_clear},
        {"islands.remove", "MM3 [all|selected|NAMES]", "remove components smaller than MM3 (reassigned to the neighbours); undoable", c_islands_remove},
        {"holes.fill", "[all|selected|NAMES]", "fill enclosed cavities of the classes; undoable", c_holes_fill},
    };
    return t;
}

void tools_state_json(App& a, JV& j) {
    JV w = JV::obj();
    GrayEntry* g = cur_gray(a);
    w.set("preset", JV::str(g ? g->preset : ""));
    w.set("units", JV::str(g ? g->units : ""));
    if (g) {
        w.set("center", JV::num(g->wc));
        w.set("width", JV::num(g->ww));
    }
    JV pl = JV::arr();
    for (auto& p : presets_now(a)) pl.push(JV::str(p.name));
    w.set("presets", pl);
    j.set("window", w);

    JV b = JV::obj();
    b.set("outline", JV::boolean(a.prefs.boneOutline));
    b.set("outline_color", JV::vec3(a.prefs.boneOutlineColor[0], a.prefs.boneOutlineColor[1], a.prefs.boneOutlineColor[2]));
    b.set("outline_width", JV::num(a.prefs.boneOutlineWidth));
    b.set("outline_patterns", JV::str(a.prefs.boneOutlineClasses));
    JV bc = JV::arr();
    for (int id : bone_class_ids(a))
        if (auto* c = a.prj.cfg.byId(id)) bc.push(JV::str(c->name));
    b.set("bone_classes", bc);
    b.set("edge", JV::boolean(a.prefs.boneEdge));
    b.set("edge_strength", JV::num(a.prefs.boneEdgeStrength));
    b.set("classes_enabled", JV::boolean(a.prefs.boneClasses));
    b.set("field", JV::boolean(a.prefs.boneField));
    b.set("field_active", JV::boolean(a.field.active));
    b.set("field_source", JV::str(a.field.source));
    b.set("field_triangles", JV::num((double)a.field.triangles));
    b.set("field_file", JV::str(dicom::find_field_volume(a.prj.dir)));
    j.set("bone", b);

    JV r = JV::obj();
    r.set("active", JV::boolean(a.roi.active));
    r.set("min", JV::vec3(a.roi.lo.x, a.roi.lo.y, a.roi.lo.z));
    r.set("max", JV::vec3(a.roi.hi.x, a.roi.hi.y, a.roi.hi.z));
    j.set("roi", r);

    JV is = JV::obj();
    is.set("pick_mode", JV::boolean(a.iso.pickMode));
    is.set("active", JV::boolean(a.iso.active));
    is.set("class_id", JV::num(a.iso.id));
    is.set("name", JV::str(a.iso.name));
    is.set("classes", JV::str(a.iso.classes));
    JV ci = JV::arr();
    for (int id : a.iso.classIds) ci.push(JV::num(id));
    is.set("class_ids", ci);
    is.set("connectivity", JV::num(a.iso.connectivity));
    is.set("split_mm", JV::num(a.iso.splitMm));
    is.set("voxels", JV::num((double)a.iso.voxels));
    is.set("volume_mm3", JV::num(a.iso.mm3));
    is.set("split_applied", JV::boolean(a.iso.splitApplied));
    is.set("seed", JV::vec3(a.iso.seedWorld.x, a.iso.seedWorld.y, a.iso.seedWorld.z));
    size_t tris = 0;
    for (auto& m : a.prj.meshes)
        if (a.iso.id > 0 && m.label == a.iso.id) tris = m.triangleCount();
    is.set("triangles", JV::num((double)tris));
    j.set("isolate", is);

    JV p = JV::obj();
    static const char* modes[] = {"off", "paint", "erase", "restore"};
    p.set("mode", JV::str(modes[std::max(0, std::min(3, a.paint.mode))]));
    p.set("radius_mm", JV::num(a.paint.radiusMm));
    p.set("shape", JV::str(a.paint.disc ? "disc" : "sphere"));
    p.set("class", JV::str(a.paint.cls));
    p.set("edited_voxels", JV::num((double)a.paint.edits.edited_count()));
    p.set("undo_depth", JV::num((double)a.paint.edits.undo_depth()));
    p.set("redo_depth", JV::num((double)a.paint.edits.redo_depth()));
    p.set("strokes", JV::num((double)a.paint.strokes));
    p.set("file", JV::str(a.paint.file));
    p.set("loaded_from_project", JV::boolean(a.paint.loaded));
    p.set("last_cleanup", JV::str(a.lastCleanup));
    p.set("remesh_pending", JV::num((double)a.remeshPending.size()));
    j.set("paint", p);
}

}  // namespace mv
