// test_viewer_core.cpp - core pieces behind the viewer / CLI integration: CT window presets,
// project tools (edit layer file, bone classes, field meshes, isolation pipeline, export
// items, glTF facing orientation), LabelEdits::apply_volume, figure layouts and the CPU
// figure renderer. Also generates the synthetic test project used by tests/gui/*.sh.
// Usage: test_viewer_core <case> [scratch_dir]
//        test_viewer_core make_project <dir>     (synthetic MR spine-like project with field_BONE)
//        test_viewer_core read_model <file>      (re-import an exported model with the readers of
//                                                 model_export.h; prints items, triangles, LPS bounds)

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

#include "compat.h"
#include "figure.h"
#include "isolate.h"
#include "mesh.h"
#include "model_export.h"
#include "project.h"
#include "project_tools.h"
#include "tissue.h"
#include "window_presets.h"

using namespace dicom;

static int g_fail = 0;
#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::printf("CHECK FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            g_fail++;                                                           \
        }                                                                       \
    } while (0)

static std::string g_dir = ".";

static void mkdir_p(const std::string& d) { dicom::plat::make_dirs(d); }

static bool file_exists(const std::string& p) {
    return dicom::plat::exists(p);
}

// 1 mm grid with origin (ox, oy, oz).
template <class T>
static void set_grid(Volume<T>& v, double ox = 0, double oy = 0, double oz = 0) {
    v.ijk2lps = Mat4();
    v.ijk2lps.m[0][3] = ox;
    v.ijk2lps.m[1][3] = oy;
    v.ijk2lps.m[2][3] = oz;
}

static void box(LabelVolume& L, int x0, int y0, int z0, int x1, int y1, int z1, int lab) {
    for (int k = z0; k <= z1; k++)
        for (int j = y0; j <= y1; j++)
            for (int i = x0; i <= x1; i++)
                if (L.inside(i, j, k)) L.at(i, j, k) = (uint8_t)lab;
}

// ------------------------------------------------------------------ synthetic project
// 64 x 64 x 64 at 1 mm, centred on the origin. mr_spine classes:
//   vertebral bodies (marrow_fatty 6) z 6..22 and 34..50, a disc (disc_annulus 5 with a
//   disc_nucleus 4 core) between them, posterior elements (14) behind each body, a CSF
//   column (1) through the canal and a small marrow island (6) far from everything.
// Channels T2 / T1 (+ normalized copies) and field_BONE.nii.gz (smooth field of the bone
// classes, surface at 0.5).
static bool build_synthetic_project(const std::string& dir, Project& p, std::string* err) {
    p = Project();
    p.dir = dir;
    if (!load_preset("mr_spine", p.cfg, err)) return false;
    p.modality = "MR";
    p.mc.modality = "MR";
    const int N = 64;
    LabelVolume L(N, N, N, 0);
    set_grid(L, -32, -32, -32);
    box(L, 20, 20, 6, 44, 40, 22, 6);    // body 1
    box(L, 20, 20, 34, 44, 40, 50, 6);   // body 2
    box(L, 20, 20, 23, 44, 40, 33, 5);   // disc annulus (touches both bodies)
    box(L, 26, 25, 26, 38, 35, 30, 4);   // nucleus
    box(L, 28, 44, 4, 36, 47, 52, 1);    // CSF column (canal)
    box(L, 22, 50, 8, 42, 58, 20, 14);   // posterior elements 1
    box(L, 22, 50, 36, 42, 58, 48, 14);  // posterior elements 2
    box(L, 4, 4, 56, 6, 6, 58, 6);       // marrow island (27 voxels)
    box(L, 30, 28, 12, 32, 30, 14, 0);   // cavity inside body 1 (27 voxels)
    p.labels = L;
    float t2v[15] = {0, 2.5f, 1.0f, 1.0f, 2.0f, 0.6f, 1.6f, 2.2f, 0.2f, 1.8f, 0.5f, 2.6f, 1.2f, 0.3f, 1.4f};
    float t1v[15] = {0, 0.5f, 1.0f, 1.0f, 0.8f, 0.9f, 1.8f, 0.8f, 0.2f, 2.2f, 1.0f, 0.4f, 1.0f, 0.3f, 1.6f};
    const char* names[2] = {"T2", "T1"};
    float* vals[2] = {t2v, t1v};
    for (int c = 0; c < 2; c++) {
        VolumeF v(N, N, N, 0.f);
        set_grid(v, -32, -32, -32);
        for (size_t i = 0; i < v.size(); i++) {
            int l = L.data[i];
            float noise = (float)((i * 2654435761u) % 1000) / 1000.f * 0.05f;
            v.data[i] = (l < 15 ? vals[c][l] : 1.f) * 100.f + noise * 100.f + 5.f;
        }
        p.mc.name[c] = names[c];
        p.mc.units[c] = "x muscle";
        p.mc.has[c] = true;
        p.mc.source[c] = std::string("synthetic ") + names[c];
        p.mc.ch[c] = v;
        p.mc.norm[c] = v;
        for (auto& x : p.mc.norm[c].data) x /= 50.f;
    }
    MeshOptions mo;
    mo.useGpu = false;
    if (!extract_all_meshes(p.labels, p.cfg, p.meshes, mo, nullptr, err)) return false;
    ProjectOptions po;
    po.writeExports = false;
    po.compress = true;
    mkdir_p(dir);
    if (!save_project(p, po, err)) return false;
    // save_project keeps the channel files of a built project; write them for the synthetic one
    for (int c = 0; c < 2; c++) {
        if (!write_volume(dir + "/ch_" + p.mc.name[c] + ".nii.gz", p.mc.ch[c], err)) return false;
        if (!write_volume(dir + "/norm_" + p.mc.name[c] + ".nii.gz", p.mc.norm[c], err)) return false;
    }
    // bone field: 1 inside bone (marrow / posterior elements), smoothed separable box blur
    VolumeF f(N, N, N, 0.f);
    set_grid(f, -32, -32, -32);
    for (size_t i = 0; i < f.size(); i++) f.data[i] = (L.data[i] == 6 || L.data[i] == 14) ? 1.f : 0.f;
    for (int axis = 0; axis < 3; axis++) {
        VolumeF g = f;
        for (int k = 0; k < N; k++)
            for (int j = 0; j < N; j++)
                for (int i = 0; i < N; i++) {
                    double s = 0;
                    int n = 0;
                    for (int d = -1; d <= 1; d++) {
                        int ii = i + (axis == 0 ? d : 0), jj = j + (axis == 1 ? d : 0), kk = k + (axis == 2 ? d : 0);
                        if (!f.inside(ii, jj, kk)) continue;
                        s += f.at(ii, jj, kk);
                        n++;
                    }
                    g.at(i, j, k) = (float)(s / n);
                }
        f = g;
    }
    if (!write_volume(field_volume_path(dir, "BONE"), f, err)) return false;
    return true;
}

// ------------------------------------------------------------------ window presets
static void test_window_presets() {
    const auto& v = ct_window_presets();
    CHECK(v.size() >= 10);
    const WindowPreset* b = find_window_preset(v, "bone");
    CHECK(b && b->center > 200 && b->width >= 1500);
    const WindowPreset* l = find_window_preset(v, "LUNG");   // case-insensitive
    CHECK(l && l->center < -400 && l->width >= 1200);
    const WindowPreset* br = find_window_preset(v, "brain");
    CHECK(br && br->center == 40 && br->width == 80);
    CHECK(find_window_preset(v, "no_such_preset") == nullptr);
    for (auto& p : v) {
        CHECK(!p.name.empty() && !p.label.empty() && p.width > 0);
        CHECK(!p.refs.empty() || p.name == "full");   // "full" is the scanner range, no reference
        for (char c : p.name) CHECK((c >= 'a' && c <= 'z') || c == '_' || (c >= '0' && c <= '9'));
    }
    CHECK(window_presets_for("CT", nullptr).size() == v.size());
    CHECK(window_presets_for("ct", nullptr).size() == v.size());
    CHECK(window_presets_for("MR", nullptr).empty());
    std::string names = window_preset_names(v);
    CHECK(names.find("bone") != std::string::npos && names.find("lung") != std::string::npos);
}

// ------------------------------------------------------------------ bone classes
static void test_bone_classes() {
    TissueConfig mr, ct;
    std::string err;
    CHECK(load_preset("mr_spine", mr, &err));
    CHECK(load_preset("ct_default", ct, &err));
    auto ids = bone_class_ids(mr);
    bool m6 = false, m14 = false, csf = false;
    for (int id : ids) {
        m6 |= id == 6;
        m14 |= id == 14;
        csf |= id == 1;
    }
    CHECK(m6 && m14 && !csf);
    auto cids = bone_class_ids(ct);
    CHECK(cids.size() >= 2);
    for (int id : cids) {
        const TissueClass* c = ct.byId(id);
        CHECK(c && (c->name.find("bone") != std::string::npos || c->name.find("cortical") != std::string::npos));
    }
    auto only = bone_class_ids(mr, "posterior");
    CHECK(only.size() == 1 && only[0] == 14);
    CHECK(bone_class_ids(mr, "nothing_matches").empty());
}

// ------------------------------------------------------------------ field meshes
static void test_field_mesh() {
    // sphere field r = 10 mm, value = 1 - |x|/20 -> 0.5 at r = 10
    VolumeF f(40, 40, 40, 0.f);
    set_grid(f, -20, -20, -20);
    for (int k = 0; k < 40; k++)
        for (int j = 0; j < 40; j++)
            for (int i = 0; i < 40; i++) {
                Vec3 p = f.indexToWorld(Vec3(i, j, k));
                f.at(i, j, k) = (float)(1.0 - p.norm() / 20.0);
            }
    Mesh m;
    std::string err;
    CHECK(field_mesh_from_volume(f, 0.5f, false, m, &err));
    CHECK(m.triangleCount() > 1000);
    MeshReport r = analyze_mesh(m);
    double vol = 4.0 / 3.0 * M_PI * 1000.0;
    std::printf("field sphere: %zu tris, volume %.1f (expected %.1f), watertight %d\n", r.triangles, r.volumeMm3, vol, (int)r.watertight());
    CHECK(r.watertight());
    CHECK(std::fabs(r.volumeMm3 - vol) / vol < 0.03);   // positive: outward normals
    double rmax = 0, rmin = 1e9;
    for (size_t i = 0; i + 2 < m.pos.size(); i += 3) {
        double rr = std::sqrt((double)m.pos[i] * m.pos[i] + (double)m.pos[i + 1] * m.pos[i + 1] + (double)m.pos[i + 2] * m.pos[i + 2]);
        rmax = std::max(rmax, rr);
        rmin = std::min(rmin, rr);
    }
    CHECK(rmin > 9.5 && rmax < 10.5);
    // flipped axis (det < 0): still outward
    VolumeF g = f;
    g.ijk2lps.m[0][0] = -1;
    g.ijk2lps.m[0][3] = 20;
    Mesh m2;
    CHECK(field_mesh_from_volume(g, 0.5f, false, m2, &err));
    CHECK(analyze_mesh(m2).volumeMm3 > 0);
    // from labels: cube 10^3 of id 3
    LabelVolume L(30, 30, 30, 0);
    set_grid(L);
    box(L, 10, 10, 10, 19, 19, 19, 3);
    Mesh m3;
    CHECK(field_mesh_from_labels(L, {3}, 0.8, false, m3, &err));
    MeshReport r3 = analyze_mesh(m3);
    std::printf("field labels: %zu tris, volume %.1f\n", r3.triangles, r3.volumeMm3);
    CHECK(r3.watertight() && r3.volumeMm3 > 700 && r3.volumeMm3 < 1100);
    Mesh m4;
    CHECK(field_mesh_from_labels(L, {5}, 0.8, false, m4, &err));    // no voxel of the class: empty mesh
    CHECK(m4.triangleCount() == 0);
}

// ------------------------------------------------------------------ isolation pipeline
static void test_isolation() {
    Project p;
    std::string err;
    CHECK(build_synthetic_project(g_dir + "/iso_prj", p, &err));
    // seed in body 1 (index (32, 30, 16) -> LPS (0, -2, -16))
    IsolationRequest rq;
    rq.seedLps = Vec3(0, -2, -16);
    IsolationOutput o;
    CHECK(run_isolation(p.labels, rq, o, &err));
    size_t body = 25 * 21 * 17 - 27;
    std::printf("isolate body: %zu voxels (expected %zu), seed label %d\n", o.res.voxels, body, o.seedLabel);
    CHECK(o.seedLabel == 6 && o.res.voxels == body);
    CHECK(std::fabs(o.res.volumeMm3 - (double)body) < 1e-6);
    // the marrow island and body 2 are not connected
    CHECK(o.mask.at(5, 5, 57) == 0 && o.mask.at(32, 30, 40) == 0);
    // fill holes: + 27 cavity voxels
    rq.fillHoles = true;
    CHECK(run_isolation(p.labels, rq, o, &err));
    CHECK(o.holeVoxels == 27 && o.res.voxels == body + 27);
    // classes: marrow + disc -> both bodies and the disc
    rq.fillHoles = false;
    rq.classes = {6, 5, 4};
    CHECK(run_isolation(p.labels, rq, o, &err));
    size_t disc = 25 * 21 * 11;
    std::printf("isolate classes 6,5,4: %zu voxels (expected %zu)\n", o.res.voxels, 2 * (25 * 21 * 17) - 27 + disc);
    CHECK(o.res.voxels == 2 * (25 * 21 * 17) - 27 + disc);
    // ROI: only z <= -16 (index k <= 16)
    rq.roi = true;
    rq.roiLo = Vec3(-40, -40, -40);
    rq.roiHi = Vec3(40, 40, -15.5);
    CHECK(run_isolation(p.labels, rq, o, &err));
    for (int k = 17; k < 64; k++) CHECK(o.mask.at(32, 22, k) == 0);
    CHECK(o.mask.at(32, 22, 10) == 1);
    // islands: seed in the 27-voxel marrow island with an island threshold below / above
    IsolationRequest r2;
    r2.seedLps = Vec3(5 - 32, 5 - 32, 57 - 32);
    CHECK(run_isolation(p.labels, r2, o, &err));
    CHECK(o.res.voxels == 27);
    // background seed with no classes: error
    IsolationRequest r3;
    r3.seedLps = Vec3(-31, -31, -31);
    CHECK(!run_isolation(p.labels, r3, o, &err));
    // seed outside: error
    r3.seedLps = Vec3(500, 0, 0);
    CHECK(!run_isolation(p.labels, r3, o, &err));
    // lps_roi_box
    VoxelBox b = lps_roi_box(p.labels, Vec3(-10, -10, -10), Vec3(10.4, 5, -20));
    CHECK(b.lo[0] == 22 && b.hi[0] == 43 && b.lo[2] == 12 && b.hi[2] == 23);
}

// ------------------------------------------------------------------ edit layer file
static void test_edits_file() {
    Project p;
    std::string err;
    std::string dir = g_dir + "/edit_prj";
    CHECK(build_synthetic_project(dir, p, &err));
    std::remove(label_edits_path(dir).c_str());
    LabelEdits ed(p.labels);
    Brush b;
    b.center = Vec3(32, 30, 16);   // voxel coordinates
    b.radiusMm = 3;
    b.mode = BrushMode::Paint;
    b.label = 1;
    size_t n = ed.apply_brush(p.labels, b);
    CHECK(n > 50);
    CHECK(ed.save(label_edits_path(dir), &err));
    CHECK(file_exists(label_edits_path(dir) + ".json"));
    Project q;
    CHECK(load_project(dir, q, false, &err));
    CHECK(q.labels.at(32, 30, 16) == 6);
    bool found = false;
    LabelEdits got;
    CHECK(apply_project_label_edits(q, &found, &got, &err));
    CHECK(found && got.edited_count() == ed.edited_count());
    CHECK(q.labels.at(32, 30, 16) == 1);
    // no file: found = false, labels untouched
    std::remove(label_edits_path(dir).c_str());
    Project r;
    CHECK(load_project(dir, r, false, &err));
    found = true;
    CHECK(apply_project_label_edits(r, &found, nullptr, &err));
    CHECK(!found && r.labels.at(32, 30, 16) == 6);
    // field file discovery
    std::string name;
    CHECK(find_field_volume(dir, &name) == field_volume_path(dir, "BONE") && name == "BONE");
    CHECK(find_field_volume(g_dir + "/no_such_dir").empty());
}

// ------------------------------------------------------------------ LabelEdits::apply_volume
static void test_apply_volume() {
    LabelVolume base(10, 10, 10, 0);
    set_grid(base);
    box(base, 2, 2, 2, 7, 7, 7, 3);
    LabelEdits ed(base);
    LabelVolume target = base;
    box(target, 0, 0, 0, 1, 1, 1, 5);    // 8 new voxels
    target.at(4, 4, 4) = 0;              // 1 removed
    size_t ch = ed.apply_volume(base, target);
    CHECK(ch == 9);
    CHECK(ed.undo_depth() == 1);
    LabelVolume m = ed.merged(base);
    CHECK(m.data == target.data);
    // identical target: no change, no undo step
    CHECK(ed.apply_volume(base, target) == 0 && ed.undo_depth() == 1);
    // back to base: the overlay becomes empty
    CHECK(ed.apply_volume(base, base) == 9);
    CHECK(ed.edited_count() == 0);
    CHECK(ed.undo());
    CHECK(ed.merged(base).data == target.data);
    CHECK(ed.undo());
    CHECK(ed.merged(base).data == base.data);
    CHECK(ed.redo() && ed.merged(base).data == target.data);
}

// ------------------------------------------------------------------ export items
static void test_export_items() {
    Project p;
    std::string err;
    CHECK(build_synthetic_project(g_dir + "/exp_prj", p, &err));
    ExportSelection sel;
    sel.ids = {6, 1};
    sel.mesh.useGpu = false;
    std::vector<ExportItem> items;
    CHECK(build_export_items(p, sel, {}, items, &err));
    CHECK(items.size() == 2);
    CHECK(items.size() == 2 && items[0].label == 6 && items[0].name == "marrow_fatty");
    const TissueClass* c6 = p.cfg.byId(6);
    CHECK(c6 && items[0].rgba[0] == c6->color[0] && items[0].rgba[1] == c6->color[1]);
    // full re-extraction is watertight
    sel.full = true;
    CHECK(build_export_items(p, sel, {}, items, &err));
    for (auto& it : items) CHECK(analyze_mesh(it.mesh).watertight());
    // ROI: only the lower body; everything stays inside the box (+ 1 voxel)
    sel.ids = {6};
    sel.roi = true;
    sel.roiLo = Vec3(-40, -40, -40);
    sel.roiHi = Vec3(40, 40, -12);
    CHECK(build_export_items(p, sel, {}, items, &err));
    CHECK(items.size() == 1);
    if (!items.empty()) {
        float zmax = -1e9f;
        for (size_t i = 2; i < items[0].mesh.pos.size(); i += 3) zmax = std::max(zmax, items[0].mesh.pos[i]);
        CHECK(zmax <= -12 + 1.01f);
        MeshReport r = analyze_mesh(items[0].mesh);
        CHECK(r.watertight());
    }
    // ROI outside the volume: error
    sel.roiLo = Vec3(100, 100, 100);
    sel.roiHi = Vec3(120, 120, 120);
    CHECK(!build_export_items(p, sel, {}, items, &err));
    // extra mesh (isolated) with a label unknown to the config
    Mesh extra = p.meshes[0];
    extra.label = 250;
    extra.name = "isolated";
    ExportSelection s2;
    s2.ids = {250};
    CHECK(build_export_items(p, s2, {extra}, items, &err));
    CHECK(items.size() == 1 && items[0].label == 250);
    // facing +Z: (x, y, z) -> (-x, -y, z)
    std::vector<ExportItem> f = items;
    orient_items_facing_plus_z(f);
    CHECK(f[0].mesh.pos[0] == -items[0].mesh.pos[0] && f[0].mesh.pos[1] == -items[0].mesh.pos[1] &&
          f[0].mesh.pos[2] == items[0].mesh.pos[2]);
    CHECK(std::fabs(analyze_mesh(f[0].mesh).volumeMm3 - analyze_mesh(items[0].mesh).volumeMm3) < 1e-3);
    // GLB round trip of the export items (re-import with the reader)
    ModelExportOptions o;
    o.format = ModelFormat::GLB;
    o.path = g_dir + "/exp_items.glb";
    ExportSelection s3;
    s3.ids = {6, 14, 1};
    CHECK(build_export_items(p, s3, {}, items, &err));
    CHECK(export_models(items, o, nullptr, &err));
    ImportedModel im;
    CHECK(read_model_file(o.path, im, &err));
    CHECK(im.items.size() == 3);
    CHECK(imported_to_lps_mm(im, &err));
    if (im.items.size() == 3) {
        CHECK(im.items[0].pos.size() == items[0].mesh.pos.size());
        double md = 0;
        for (size_t i = 0; i < im.items[0].pos.size() && i < items[0].mesh.pos.size(); i++)
            md = std::max(md, (double)std::fabs(im.items[0].pos[i] - items[0].mesh.pos[i]));
        CHECK(md < 1e-3);
    }
}

// ------------------------------------------------------------------ figure layouts
static void test_figure_spec() {
    FigureSpec s;
    std::string err;
    CHECK(figure_spec_from_kv({{"rows", "2"}, {"cols", "2"}, {"panels", "3d,axial,coronal,sagittal"}, {"titles", "A,B,C,D"},
                               {"size", "300x200"}, {"gap", "4"}, {"title", "Test"}, {"legend", "bottom"}, {"transparent", "1"}},
                              s, &err));
    CHECK(s.rows == 2 && s.cols == 2 && s.panels.size() == 4 && s.panelW == 300 && s.panelH == 200 && s.gap == 4);
    CHECK(s.panels[0].type == "3d" && s.panels[3].type == "sagittal" && s.panels[2].title == "C");
    CHECK(s.legend == "bottom" && s.background[3] == 0 && s.title == "Test");
    CHECK(!figure_spec_from_kv({{"panels", "axial,bogus"}}, s, &err));
    CHECK(!figure_spec_from_kv({{"nosuchkey", "1"}}, s, &err));
    CHECK(!figure_spec_from_kv({{"legend", "sideways"}}, s, &err));
    // JSON round trip
    FigureSpec a;
    CHECK(figure_spec_from_kv({{"panels", "axial,oblique,3d"}, {"title", "T"}, {"legend", "none"}}, a, &err));
    a.panels[1].hasCenter = true;
    a.panels[1].center = Vec3(1, 2, 3);
    a.panels[1].normal = Vec3(0, 0.6, 0.8);
    a.panels[2].view = "left";
    a.panels[0].fovMm = 120;
    std::string path = g_dir + "/layout.json";
    CHECK(save_figure_spec(path, a, &err));
    FigureSpec b;
    CHECK(load_figure_spec(path, b, &err));
    CHECK(b.panels.size() == 3 && b.panels[1].hasCenter && b.panels[1].center.y == 2 && std::fabs(b.panels[1].normal.z - 0.8) < 1e-9);
    CHECK(b.panels[2].view == "left" && b.panels[0].fovMm == 120 && b.legend == "none" && b.title == "T");
    int r, c;
    figure_grid(b, r, c);
    CHECK(r * c >= 3);
    Json bad;
    CHECK(Json::parse("{\"panels\": [{\"type\": \"nope\"}]}", bad));
    CHECK(!figure_spec_from_json(bad, b, &err));
    // axes
    Vec3 rt, up, vd;
    CHECK(figure_plane_axes("axial", Vec3(), Vec3(), rt, up));
    CHECK(rt.x == 1 && up.y == -1);           // radiological: patient left on the right, anterior up
    CHECK(figure_plane_axes("coronal", Vec3(), Vec3(), rt, up));
    CHECK(rt.x == 1 && up.z == 1);
    CHECK(figure_plane_axes("sagittal", Vec3(), Vec3(), rt, up));
    CHECK(rt.y == 1 && up.z == 1);
    CHECK(figure_view_axes("anterior", rt, up, vd));
    CHECK(vd.y == 1 && up.z == 1);
    CHECK(!figure_view_axes("sideways", rt, up, vd));
    bool ok;
    CHECK(corner_from_name("bl", &ok) == Corner::BottomLeft && ok);
    corner_from_name("xx", &ok);
    CHECK(!ok);
}

// ------------------------------------------------------------------ CPU figure rendering
static size_t count_color(const Image& im, const uint8_t* rgb, int tol) {
    size_t n = 0;
    for (int i = 0; i < im.w * im.h; i++) {
        const uint8_t* p = &im.data8[(size_t)i * 4];
        if (std::abs(p[0] - rgb[0]) <= tol && std::abs(p[1] - rgb[1]) <= tol && std::abs(p[2] - rgb[2]) <= tol) n++;
    }
    return n;
}

static void test_figure_render() {
    Project p;
    std::string err;
    CHECK(build_synthetic_project(g_dir + "/fig_prj", p, &err));
    TissueConfig cfg = p.cfg;   // opaque classes: exact label colours in the images
    for (auto& c : cfg.classes) c.opacity = 1.f;
    FigureCpuInput in;
    in.gray = &p.mc.norm[0];
    in.labels = &p.labels;
    in.cfg = &cfg;
    in.labelAlpha = 1.f;
    // axial plane through the CSF column: CSF colour present, image orientation: posterior
    // elements (y > 0, posterior) are below the body (screen up = anterior)
    Image ax;
    CHECK(render_plane_cpu(in, Vec3(0, 0, -16), Vec3(1, 0, 0), Vec3(0, -1, 0), 64, 128, 128, true, ax, &err));
    CHECK(ax.w == 128 && ax.h == 128 && ax.format == PixelFormat::RGBA8);
    const TissueClass* csf = p.cfg.byId(1);
    const TissueClass* pe = p.cfg.byId(14);
    const TissueClass* mar = p.cfg.byId(6);
    CHECK(count_color(ax, csf->color, 2) > 20);
    double peY = 0, marY = 0;
    size_t npe = 0, nmar = 0;
    for (int y = 0; y < ax.h; y++)
        for (int x = 0; x < ax.w; x++) {
            const uint8_t* q = &ax.data8[((size_t)y * ax.w + x) * 4];
            if (std::abs(q[0] - pe->color[0]) <= 2 && std::abs(q[1] - pe->color[1]) <= 2 && std::abs(q[2] - pe->color[2]) <= 2) { peY += y; npe++; }
            if (std::abs(q[0] - mar->color[0]) <= 2 && std::abs(q[1] - mar->color[1]) <= 2 && std::abs(q[2] - mar->color[2]) <= 2) { marY += y; nmar++; }
        }
    CHECK(npe > 50 && nmar > 50);
    if (npe && nmar) CHECK(peY / npe > marY / nmar);
    // transparent outside the volume
    Image wide;
    CHECK(render_plane_cpu(in, Vec3(0, 0, -16), Vec3(1, 0, 0), Vec3(0, -1, 0), 200, 100, 100, true, wide, &err));
    CHECK(wide.data8[3] == 0);
    // 3-D label rendering, anterior view
    Image v3;
    Vec3 r, u;
    double mm = 0;
    CHECK(render_3d_cpu(in, "anterior", 160, 120, true, v3, &r, &u, &err, &mm));
    CHECK(v3.w == 160 && v3.h == 120 && mm > 0);
    size_t opaque = 0;
    for (int i = 0; i < v3.w * v3.h; i++) opaque += v3.data8[(size_t)i * 4 + 3] > 128;
    CHECK(opaque > 1000 && opaque < (size_t)(v3.w * v3.h));
    // full figure: 2 x 2, legend right, title
    FigureSpec s;
    CHECK(figure_spec_from_kv({{"panels", "3d,axial,coronal,sagittal"}, {"size", "128x128"}, {"title", "Synthetic"}}, s, &err));
    Image fig;
    Json info;
    CHECK(render_figure_cpu(in, s, fig, &info, &err));
    std::printf("figure %dx%d, legend entries %d\n", fig.w, fig.h, info["legend_entries"].asInt());
    CHECK(fig.w > 2 * 128 && fig.h > 2 * 128);
    CHECK(info["panels"].size() == 4);
    CHECK(info["legend_entries"].asInt() == 5);   // csf, nucleus, annulus, marrow, posterior elements
    CHECK(count_color(fig, mar->color, 2) > 100);
    // legend entries with volumes
    auto le = tissue_legend_entries(p.cfg, &p.labels, true);
    CHECK(le.size() == 5);
    bool hasCm3 = false;
    for (auto& e : le) hasCm3 |= e.value.find("cm3") != std::string::npos;
    CHECK(hasCm3);
    std::vector<int> only = {1};
    CHECK(tissue_legend_entries(p.cfg, &p.labels, false, &only).size() == 1);
    CHECK(write_image(g_dir + "/figure.png", fig, ImageWriteOptions(), &err));
}

static int make_project(const std::string& dir) {
    Project p;
    std::string err;
    if (!build_synthetic_project(dir, p, &err)) {
        std::printf("error: %s\n", err.c_str());
        return 1;
    }
    std::printf("synthetic project written to %s (%zu meshes, field_BONE)\n", dir.c_str(), p.meshes.size());
    return 0;
}

// Prints "items N", one "item NAME label L tris T" line per item and "bounds x0 y0 z0 x1 y1 z1" (LPS mm).
static int read_model(const std::string& path) {
    ImportedModel m;
    std::string err;
    if (!read_model_file(path, m, &err)) {
        std::printf("error: %s\n", err.c_str());
        return 1;
    }
    bool lps = imported_to_lps_mm(m, &err);
    std::printf("format %s units %s frame %s\n", model_format_name(m.format), m.units.c_str(), m.frame.c_str());
    std::printf("items %zu\n", m.items.size());
    double lo[3] = {1e30, 1e30, 1e30}, hi[3] = {-1e30, -1e30, -1e30};
    for (auto& it : m.items) {
        std::printf("item %s label %d tris %zu color %d\n", it.name.c_str(), it.label, it.idx.size() / 3, (int)it.hasColor);
        for (size_t i = 0; i + 2 < it.pos.size(); i += 3)
            for (int a = 0; a < 3; a++) {
                lo[a] = std::min(lo[a], (double)it.pos[i + a]);
                hi[a] = std::max(hi[a], (double)it.pos[i + a]);
            }
    }
    if (lps) std::printf("bounds %.2f %.2f %.2f %.2f %.2f %.2f\n", lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]);
    else std::printf("bounds unknown (%s)\n", err.c_str());
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: test_viewer_core <case> [scratch_dir] | make_project <dir>\n");
        return 2;
    }
    std::string c = argv[1];
    if (c == "make_project") return argc > 2 ? make_project(argv[2]) : 2;
    if (c == "read_model") return argc > 2 ? read_model(argv[2]) : 2;
    if (argc > 2) g_dir = argv[2];
    g_dir += "/viewer_core_" + c;
    mkdir_p(g_dir);
    if (c == "window_presets") test_window_presets();
    else if (c == "bone_classes") test_bone_classes();
    else if (c == "field_mesh") test_field_mesh();
    else if (c == "isolation") test_isolation();
    else if (c == "edits_file") test_edits_file();
    else if (c == "apply_volume") test_apply_volume();
    else if (c == "export_items") test_export_items();
    else if (c == "figure_spec") test_figure_spec();
    else if (c == "figure_render") test_figure_render();
    else {
        std::printf("unknown case %s\n", c.c_str());
        return 2;
    }
    if (g_fail) {
        std::printf("%s: %d check(s) failed\n", c.c_str(), g_fail);
        return 1;
    }
    std::printf("%s: OK\n", c.c_str());
    return 0;
}
