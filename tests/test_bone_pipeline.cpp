// test_bone_pipeline.cpp - bone processing in the pipeline (bone_pipeline.h): ct_bone / mr_bone
// settings and overrides, field meshes on the zero level of a field (phantom), the field_band_mm /
// field_fallback class keys, the MRI bone class override and its priority rule, the
// adjacent_to_bone spatial hint and the CtBone compute-policy kernel.
// Usage: test_bone_pipeline <case> [scratch dir]
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "bone_pipeline.h"
#include "compute_policy.h"
#include "json.h"
#include "mesh.h"
#include "segment.h"
#include "tissue.h"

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

// Trilinear interpolation of v at a world (LPS) point; NaN outside the grid.
static double sample_world(const VolumeF& v, const Mat4& inv, float x, float y, float z) {
    Vec3 p = inv.apply(Vec3(x, y, z));
    double c[3] = {p.x, p.y, p.z};
    int n[3] = {v.nx, v.ny, v.nz}, i0[3];
    double w[3];
    for (int a = 0; a < 3; a++) {
        if (c[a] < 0 || c[a] > n[a] - 1) return NAN;
        i0[a] = std::min(n[a] - 2, (int)std::floor(c[a]));
        w[a] = c[a] - i0[a];
    }
    double s = 0;
    for (int dz = 0; dz < 2; dz++)
        for (int dy = 0; dy < 2; dy++)
            for (int dx = 0; dx < 2; dx++)
                s += (dx ? w[0] : 1 - w[0]) * (dy ? w[1] : 1 - w[1]) * (dz ? w[2] : 1 - w[2]) *
                     v.at(i0[0] + dx, i0[1] + dy, i0[2] + dz);
    return s;
}

// ---------------------------------------------------------------- settings
static void test_settings() {
    TissueConfig cfg;
    std::string err;
    // ct_bone block: parsed, validated, round trip through toJson
    const char* js = R"JSON({"version": 2, "id": "t", "modality": "CT",
      "channels": [{"name": "HU", "units": "HU", "accept": ["CT"]}, {"name": "BONE", "units": "HU", "accept": []}],
      "normalization": {"method": "ct_hu"},
      "ct_bone": {"method": "global", "level_hu": 300, "floor_hu": 250, "noise_floor": false, "notes": "x"},
      "classes": [
        {"id": 0, "name": "background", "priority": 0, "ranges": {}},
        {"id": 1, "name": "soft_tissue", "priority": 10, "ranges": {"HU": [-100, 150]}},
        {"id": 2, "name": "bone", "priority": 20, "ranges": {"HU": [150, null], "BONE": [0, null]},
         "mesh_field": "BONE", "mesh_iso": 0, "mesh_dilate": 3, "field_band_mm": 1.5, "field_fallback": "soft_tissue"}]})JSON";
    CHECK(cfg.loadFromString(js, &err));
    CtBoneSettings s;
    CHECK(ct_bone_settings(cfg, s, &err));
    CHECK(s.method == "global" && s.params.globalLevelHu == 300 && s.params.tFloorHu == 250 && !s.params.noiseAdaptiveFloor);
    CHECK(s.channel == "BONE" && s.source == "HU");
    const TissueClass* b = cfg.byName("bone");
    CHECK(b && b->meshField == "BONE" && b->meshIso == 0.f && b->meshDilate == 3 && b->fieldBandMm == 1.5 &&
          b->fieldFallback == "soft_tissue");
    TissueConfig back;
    CHECK(back.loadFromString(cfg.toJson(), &err));
    const TissueClass* bb = back.byName("bone");
    CHECK(bb && bb->meshField == "BONE" && bb->meshIso == 0.f && bb->meshDilate == 3 && bb->fieldBandMm == 1.5 &&
          bb->fieldFallback == "soft_tissue");
    CtBoneSettings s2;
    CHECK(ct_bone_settings(back, s2, &err) && s2.method == "global" && s2.params.globalLevelHu == 300);
    // defaults without the block: local half-max with the noise floor on
    TissueConfig none;
    std::string j2 = js;
    j2.erase(j2.find("\"ct_bone\""), j2.find("\"classes\"") - j2.find("\"ct_bone\""));
    CHECK(none.loadFromString(j2, &err));
    CtBoneSettings d;
    CHECK(ct_bone_settings(none, d, &err) && d.method == "local_halfmax" && d.params.noiseAdaptiveFloor);
    // overrides
    CtBoneOverrides o;
    CHECK(!o.any());
    o.method = "local_halfmax";
    o.floorHu = 180;
    o.ceilHu = 950;
    o.noiseFloor = 1;
    o.rPeakMm = 0.6;
    o.rBgMm = 1.2;
    o.sigmaTMm = 0.3;
    CHECK(o.any() && apply_ct_bone_overrides(o, s, &err));
    CHECK(s.method == "local_halfmax" && s.params.tFloorHu == 180 && s.params.tCeilHu == 950 && s.params.noiseAdaptiveFloor);
    CHECK(s.params.rPeakMm == 0.6 && s.params.rBgMm == 1.2 && s.params.sigmaTMm == 0.3);
    store_ct_bone_settings(cfg, s);
    CtBoneSettings s3;
    CHECK(ct_bone_settings(cfg, s3, &err) && s3.params.tFloorHu == 180 && s3.params.rBgMm == 1.2);
    CHECK(cfg.ctBoneJson.find("\"notes\"") != std::string::npos);   // unknown keys are kept
    CtBoneOverrides bad;
    bad.method = "bogus";
    CHECK(!apply_ct_bone_overrides(bad, s, &err));
    bad = CtBoneOverrides();
    bad.floorHu = 1000;   // floor above the ceiling
    CHECK(!apply_ct_bone_overrides(bad, s, &err));
    // invalid blocks / keys
    std::string j3 = js;
    j3.replace(j3.find("\"global\""), 8, "\"magic\"");
    CHECK(!cfg.loadFromString(j3, &err));
    std::string j4 = js;
    j4.replace(j4.find("\"mesh_dilate\": 3"), 16, "\"mesh_dilate\": 99");
    CHECK(!cfg.loadFromString(j4, &err));
    std::string j5 = js;
    j5.replace(j5.find("\"field_fallback\": \"soft_tissue\""), 31, "\"field_fallback\": \"nothing\"");
    CHECK(!cfg.loadFromString(j5, &err));

    // mr_bone block
    const char* jm = R"JSON({"version": 2, "id": "m", "modality": "MR", "channels": ["T1", "T2"],
      "mr_bone": {"classes": true, "field": false, "adjacent_mm": 2.5, "params": {"cortexMaxMm": 3, "fillSlices": false}},
      "classes": [
        {"id": 0, "name": "background", "priority": 0, "ranges": {}},
        {"id": 1, "name": "marrow", "priority": 50, "ranges": {"T1": [2, 4]}},
        {"id": 2, "name": "marrow_edema", "priority": 52, "ranges": {"T1": [1.6, 1.9]}},
        {"id": 3, "name": "cortical_bone", "priority": 95, "ranges": {}, "spatial": "inside_bone_cortex",
         "assigned_by": "mr_bone"}]})JSON";
    TissueConfig m;
    CHECK(m.loadFromString(jm, &err));
    MrBoneSettings ms;
    CHECK(mr_bone_settings(m, ms, &err));
    CHECK(ms.classes && !ms.field && ms.adjacentMm == 2.5 && ms.params.cortexMaxMm == 3 && !ms.params.fillSlices);
    CHECK(ms.marrowClass == "marrow" && ms.cortexClass == "cortical_bone");
    CHECK(ms.keepClasses.size() == 1 && ms.keepClasses[0] == "marrow_edema");
    CHECK(m.byName("cortical_bone")->assignedBy == "mr_bone");
    CHECK(mr_bone_needed(m, ms));
    MrBoneOverrides mo;
    mo.classes = 0;
    mo.field = 1;
    mo.params.push_back({"rimAdaptFrac", 0.6});
    CHECK(apply_mr_bone_overrides(mo, ms, &err) && !ms.classes && ms.field && ms.params.rimAdaptFrac == 0.6);
    mo.params.push_back({"noSuchParam", 1});
    CHECK(!apply_mr_bone_overrides(mo, ms, &err));
    MrBoneParams pp;
    CHECK(set_mr_bone_param(pp, "minShellVox", 2) && pp.minShellVox == 2 && !set_mr_bone_param(pp, "x", 1));
    auto names = mr_bone_param_names();
    CHECK(std::find(names.begin(), names.end(), "fillSlices") != names.end());
    CHECK(std::find(names.begin(), names.end(), "edgeKeepMm3") != names.end());
    store_mr_bone_settings(m, ms);
    MrBoneSettings ms2;
    CHECK(mr_bone_settings(m, ms2, &err) && ms2.field && !ms2.classes && ms2.params.rimAdaptFrac == 0.6 &&
          ms2.params.cortexMaxMm == 3);
    // off / off and no bone hint: the detection is not needed
    ms2.classes = ms2.field = false;
    TissueConfig m2;
    std::string jm2 = jm;
    const std::string sh = "\"spatial\": \"inside_bone_cortex\",";
    jm2.replace(jm2.find(sh), sh.size(), "");
    CHECK(m2.loadFromString(jm2, &err));
    CHECK(!mr_bone_needed(m2, ms2));
    CHECK(!mr_bone_needed(m, ms2));   // the hint of an assigned_by class does not count
    TissueConfig m5;
    std::string jm5 = jm;
    const std::string er = "\"ranges\": {\"T1\": [1.6, 1.9]}";
    jm5.replace(jm5.find(er), er.size(), er + ", \"spatial\": \"adjacent_to_bone\"");
    CHECK(m5.loadFromString(jm5, &err));
    CHECK(mr_bone_needed(m5, ms2));   // a range class with a bone hint needs the detection
    // unknown class names and bad numbers are errors
    std::string jm3 = jm;
    jm3.replace(jm3.find("\"adjacent_mm\": 2.5"), 18, "\"adjacent_mm\": -1");
    TissueConfig m3;
    CHECK(m3.loadFromString(jm3, &err));
    CHECK(!mr_bone_settings(m3, ms, &err));
    std::string jm4 = jm;
    jm4.replace(jm4.find("\"classes\": true"), 15, "\"classes\": true, \"marrow_class\": \"nope\"");
    TissueConfig m4;
    CHECK(m4.loadFromString(jm4, &err));
    CHECK(!mr_bone_settings(m4, ms, &err));
    // spine filter overlap: default 0.25, 0..1, stored with the settings
    MrBoneSettings ms6;
    CHECK(mr_bone_settings(m, ms6, &err) && ms6.spineOverlap == 0.25);
    for (const char* v : {"0.5", "2"}) {
        std::string j6 = jm;
        j6.replace(j6.find("\"adjacent_mm\": 2.5"), 18, std::string("\"adjacent_mm\": 2.5, \"spine_overlap\": ") + v);
        TissueConfig m6;
        CHECK(m6.loadFromString(j6, &err));
        bool ok = mr_bone_settings(m6, ms6, &err);
        CHECK(std::string(v) == "0.5" ? (ok && ms6.spineOverlap == 0.5) : !ok);
    }
    ms6.spineOverlap = 0.4;
    store_mr_bone_settings(m, ms6);
    MrBoneSettings ms7;
    CHECK(mr_bone_settings(m, ms7, &err) && ms7.spineOverlap == 0.4);
    CHECK(is_bone_hint("adjacent_to_bone") && is_bone_hint("inside_marrow") && !is_bone_hint("inside_body"));
}

// ---------------------------------------------------------------- policy kernel
static void test_policy() {
    CHECK(std::string(kernel_name(Kernel::CtBone)) == "ct_bone");
    ComputePolicy& P = ComputePolicy::instance();
    std::string path = g_dir + "/bone_policy_test.json", err;
    CHECK(P.saveFile(path, &err));
    Json j;
    std::FILE* f = std::fopen(path.c_str(), "rb");
    CHECK(f != nullptr);
    std::string txt;
    if (f) {
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) txt.append(buf, n);
        std::fclose(f);
    }
    CHECK(Json::parse(txt, j, &err));
    CHECK(txt.find("ct_bone") != std::string::npos);
    CHECK(P.loadFile(path));
    std::remove(path.c_str());
    // CPU-only mode never selects the GPU for the bone field
    P.setMode(GpuMode::ForceCpu);
    CHECK(!P.useGpu(Kernel::CtBone, 100u << 20));
    P.setMode(GpuMode::Auto);
}

// ---------------------------------------------------------------- field mesh (phantom)
// Sphere f = R - |x - c| (mm) on an anisotropic grid with a flipped axis: the label is f >= 0 and
// the field mesh vertices must lie on f == 0 (locked vertices exactly, all within a fraction of a
// voxel), unlike the smoothed label mesh.
static void test_field_mesh() {
    const int n[3] = {48, 44, 36};
    const double sp[3] = {0.7, 0.8, 1.1};
    VolumeF f(n[0], n[1], n[2], 0.f);
    Mat4 M;
    M.m[0][0] = -sp[0];   // flipped x (negative determinant)
    M.m[1][1] = sp[1];
    M.m[2][2] = sp[2];
    M.m[0][3] = 10;
    M.m[1][3] = -5;
    M.m[2][3] = 3;
    f.ijk2lps = M;
    const double R = 11.3;
    Vec3 c = M.apply(Vec3(23.6, 21.2, 17.4));
    LabelVolume L(n[0], n[1], n[2], 0);
    L.ijk2lps = M;
    for (int k = 0; k < n[2]; k++)
        for (int j = 0; j < n[1]; j++)
            for (int i = 0; i < n[0]; i++) {
                Vec3 w = M.apply(Vec3(i, j, k));
                double d = std::sqrt((w.x - c.x) * (w.x - c.x) + (w.y - c.y) * (w.y - c.y) + (w.z - c.z) * (w.z - c.z));
                f.at(i, j, k) = (float)(R - d);
                L.at(i, j, k) = f.at(i, j, k) >= 0 ? 1 : 0;
            }
    MeshOptions opt;
    opt.useGpu = false;
    opt.maxTriangles = 0;
    Mesh m;
    FieldMeshStats st;
    std::string err;
    CHECK(extract_field_mesh(L, 1, f, 0.f, 2, m, opt, &st, &err));
    CHECK(m.triangleCount() > 1000 && st.vertices > 0);
    const double lockedFrac = (double)st.locked / std::max<size_t>(1, st.vertices);
    std::printf("  field mesh: %zu vertices, %zu triangles, %.1f%% locked\n", m.vertexCount(), m.triangleCount(),
                100 * lockedFrac);
    CHECK(lockedFrac > 0.99);
    Mat4 inv = M.inverse();
    double maxAbs = 0, sumAbs = 0, maxR = 0;
    for (size_t v = 0; v < m.vertexCount(); v++) {
        double s = sample_world(f, inv, m.pos[3 * v], m.pos[3 * v + 1], m.pos[3 * v + 2]);
        CHECK(s == s);
        maxAbs = std::max(maxAbs, std::fabs(s));
        sumAbs += std::fabs(s);
        double dx = m.pos[3 * v] - c.x, dy = m.pos[3 * v + 1] - c.y, dz = m.pos[3 * v + 2] - c.z;
        maxR = std::max(maxR, std::fabs(std::sqrt(dx * dx + dy * dy + dz * dz) - R));
    }
    const double meanAbs = sumAbs / std::max<size_t>(1, m.vertexCount());
    std::printf("  interpolated |field| at the vertices: mean %.2e mm, max %.2e mm; max |r - R| %.3f mm\n", meanAbs,
                maxAbs, maxR);
    // linear interpolation of a distance field along an edge: exact up to the curvature error
    CHECK(maxAbs < 0.02 && meanAbs < 0.005);
    CHECK(maxR < 0.05);
    // outward normals (consistent orientation after the determinant flip): normal . (p - c) > 0
    size_t outward = 0;
    for (size_t v = 0; v < m.vertexCount(); v++) {
        double dx = m.pos[3 * v] - c.x, dy = m.pos[3 * v + 1] - c.y, dz = m.pos[3 * v + 2] - c.z;
        outward += m.nrm[3 * v] * dx + m.nrm[3 * v + 1] * dy + m.nrm[3 * v + 2] * dz > 0;
    }
    CHECK(outward > 0.99 * m.vertexCount());
    // the label mesh of the same class is further from the surface
    TissueConfig cfg;
    CHECK(cfg.loadFromString(R"JSON({"version": 2, "id": "s", "modality": "CT",
      "channels": [{"name": "HU", "units": "HU", "accept": ["CT"]}, {"name": "BONE", "units": "HU", "accept": []}],
      "classes": [{"id": 0, "name": "background", "priority": 0, "ranges": {}},
                  {"id": 1, "name": "bone", "priority": 10, "ranges": {"HU": [0, null]}, "mesh_field": "BONE"}]})JSON",
                             &err));
    std::vector<Mesh> lab, fld;
    CHECK(extract_all_meshes(L, cfg, lab, opt, nullptr, nullptr, &err));
    std::vector<MeshField> fields = {{"BONE", &f, 0.f}};
    std::string log;
    CHECK(extract_all_meshes(L, cfg, fld, opt, &fields, &log, &err));
    CHECK(log.find("field BONE") != std::string::npos);
    CHECK(lab.size() == 1 && fld.size() == 1);
    if (lab.size() == 1 && fld.size() == 1) {
        auto meanDev = [&](const Mesh& q) {
            double s = 0;
            for (size_t v = 0; v < q.vertexCount(); v++)
                s += std::fabs(sample_world(f, inv, q.pos[3 * v], q.pos[3 * v + 1], q.pos[3 * v + 2]));
            return s / std::max<size_t>(1, q.vertexCount());
        };
        double dl = meanDev(lab[0]), df = meanDev(fld[0]);
        std::printf("  mean |field| at the vertices: label mesh %.3f mm, field mesh %.4f mm\n", dl, df);
        CHECK(df < 0.005 && df < 0.2 * dl);
    }
    // a missing field falls back to the label mesh (logged)
    std::vector<MeshField> wrong = {{"OTHER", &f, 0.f}};
    log.clear();
    CHECK(extract_all_meshes(L, cfg, fld, opt, &wrong, &log, &err));
    CHECK(log.find("not available") != std::string::npos && fld.size() == 1);
    // a field on another grid is rejected by the single-class call
    VolumeF small(4, 4, 4, 0.f);
    CHECK(!extract_field_mesh(L, 1, small, 0.f, 2, m, opt, nullptr, &err));
    // restricted to the dilated class region: a second sphere of the field without label is not meshed
    LabelVolume half = L;
    for (int k = 0; k < n[2]; k++)
        for (int j = 0; j < n[1]; j++)
            for (int i = 0; i < n[0] / 2; i++) half.at(i, j, k) = 0;   // only one half of the sphere labelled
    Mesh h;
    CHECK(extract_field_mesh(half, 1, f, 0.f, 2, h, opt, &st, &err));
    size_t onField = 0;
    for (size_t v = 0; v < h.vertexCount(); v++) {
        Vec3 ijk = inv.apply(Vec3(h.pos[3 * v], h.pos[3 * v + 1], h.pos[3 * v + 2]));
        CHECK(ijk.x >= n[0] / 2 - 4);   // nothing beyond the dilated half
        onField += std::fabs(sample_world(f, inv, h.pos[3 * v], h.pos[3 * v + 1], h.pos[3 * v + 2])) < 0.02;
    }
    std::printf("  half-labelled sphere: %zu vertices, %.1f%% on the field surface, %zu locked\n", h.vertexCount(),
                100.0 * onField / std::max<size_t>(1, h.vertexCount()), st.locked);
    CHECK(onField > 0.5 * h.vertexCount());
}

// ---------------------------------------------------------------- locked smoothing
static void test_locked_smooth() {
    // a noisy planar grid: locked vertices keep their positions, the others are smoothed
    Mesh m;
    const int W = 20;
    for (int j = 0; j < W; j++)
        for (int i = 0; i < W; i++) {
            m.pos.push_back((float)i);
            m.pos.push_back((float)j);
            m.pos.push_back(((i * 7 + j * 3) % 5) * 0.1f);
        }
    for (int j = 0; j + 1 < W; j++)
        for (int i = 0; i + 1 < W; i++) {
            uint32_t a = j * W + i, b = a + 1, c = a + W, d = c + 1;
            m.idx.insert(m.idx.end(), {a, b, d, a, d, c});
        }
    std::vector<uint8_t> locked(W * W, 0);
    for (int v = 0; v < W * W; v += 3) locked[v] = 1;
    Mesh ref = m;
    mesh_taubin_smooth_locked(m, 10, 0.5f, -0.53f, locked);
    size_t moved = 0;
    for (int v = 0; v < W * W; v++) {
        bool same = m.pos[3 * v] == ref.pos[3 * v] && m.pos[3 * v + 1] == ref.pos[3 * v + 1] &&
                    m.pos[3 * v + 2] == ref.pos[3 * v + 2];
        if (locked[v]) CHECK(same);
        else moved += !same;
    }
    CHECK(moved > 0);
    // no lock vector: the plain Taubin smoothing
    Mesh a = ref, b = ref;
    mesh_taubin_smooth(a, 5, 0.5f, -0.53f);
    mesh_taubin_smooth_locked(b, 5, 0.5f, -0.53f, {});
    CHECK(a.pos == b.pos);
}

// ---------------------------------------------------------------- field band / fallback
// Box of cancellous HU (300) with a cortical shell (1000 HU) and an outer partial-volume layer
// (200 HU). BONE: shell +500, PV layer -50, interior -100 (below the local threshold of the shell).
static void build_ct_box(MultiChannel& mc, int N) {
    mc = MultiChannel();
    mc.modality = "CT";
    mc.name[0] = "HU";
    mc.name[1] = "BONE";
    mc.units[0] = mc.units[1] = "HU";
    for (int c = 0; c < 2; c++) {
        mc.norm[c].resize(N, N, N, 0.f);
        mc.ch[c].resize(N, N, N, 0.f);
        mc.has[c] = true;
    }
    mc.body.resize(N, N, N, 1);
    for (int k = 0; k < N; k++)
        for (int j = 0; j < N; j++)
            for (int i = 0; i < N; i++) {
                int d = std::min({i, j, k, N - 1 - i, N - 1 - j, N - 1 - k});   // depth from the volume edge
                float hu = 40, bone = -300;
                if (d == 9) hu = 200, bone = -50;                // partial-volume layer outside the surface
                else if (d == 10 || d == 11) hu = 1000, bone = 500;   // cortex
                else if (d >= 12) hu = 300, bone = -100;         // trabecular interior below the local threshold
                mc.norm[0].at(i, j, k) = mc.ch[0].at(i, j, k) = hu;
                mc.norm[1].at(i, j, k) = mc.ch[1].at(i, j, k) = bone;
            }
}

static const char* kCtBandCfg = R"JSON({"version": 2, "id": "b", "modality": "CT",
  "channels": [{"name": "HU", "units": "HU", "accept": ["CT"]}, {"name": "BONE", "units": "HU", "accept": []}],
  "normalization": {"method": "ct_hu"},
  "segment": {"morphOpenRadius": 0, "majorityRadius": 0, "minComponentMm3": 0, "componentFrac": 0, "minPresentChannels": 1},
  "classes": [{"id": 0, "name": "background", "priority": 0, "ranges": {}},
    {"id": 1, "name": "soft_tissue", "priority": 60, "ranges": {"HU": [-100, 150]}},
    {"id": 2, "name": "contrast_enhanced", "priority": 80, "ranges": {"HU": [150, 700]}},
    {"id": 3, "name": "cancellous_bone", "priority": 85, "ranges": {"HU": [150, 700], "BONE": [0, null]},
     "mesh_field": "BONE", "mesh_iso": 0 %BAND%,
     "connectivity": {"enabled": true, "with": ["cortical_bone"], "require_with_mm3": 50, "fallback": "contrast_enhanced"}},
    {"id": 4, "name": "cortical_bone", "priority": 90, "ranges": {"HU": [700, null], "BONE": [0, null]},
     "mesh_field": "BONE", "mesh_iso": 0}]})JSON";

static void test_field_band() {
    const int N = 40;
    MultiChannel mc;
    build_ct_box(mc, N);
    std::string err;
    auto run = [&](const std::string& band, LabelVolume& L) {
        std::string js = kCtBandCfg;
        js.replace(js.find("%BAND%"), 6, band);
        TissueConfig cfg;
        CHECK(cfg.loadFromString(js, &err));
        SegmentOptions o;
        o.useGpu = false;
        std::string log;
        CHECK(classify(mc, cfg, L, o, &log, &err));
        return log;
    };
    LabelVolume strict, band;
    run("", strict);
    std::string log = run(", \"field_band_mm\": 2, \"field_fallback\": \"soft_tissue\"", band);
    std::printf("%s", log.c_str());
    // strict BONE >= 0: the interior below the local threshold is not bone, the PV layer neither
    CHECK(strict.at(20, 20, 20) == 2 && strict.at(9, 20, 20) == 2 && strict.at(10, 20, 20) == 4);
    // band: the interior is cancellous, the PV layer outside the half-max surface is soft tissue,
    // the cortex is unchanged
    CHECK(band.at(20, 20, 20) == 3 && band.at(13, 20, 20) == 3);
    CHECK(band.at(9, 20, 20) == 1 && band.at(10, 20, 20) == 4 && band.at(11, 20, 20) == 4);
    CHECK(band.at(3, 20, 20) == 1);
    CHECK(log.find("field band cancellous_bone") != std::string::npos);
    CHECK(log.find("field fallback cancellous_bone") != std::string::npos);
    // an isolated 300 HU region (vessel) away from the bone is untouched by the band and the fallback
    MultiChannel mv = mc;
    for (int k = 1; k < 6; k++)
        for (int j = 1; j < 6; j++)
            for (int i = 1; i < 6; i++) mv.norm[0].at(i, j, k) = 300, mv.norm[1].at(i, j, k) = 100;
    std::string js = kCtBandCfg;
    js.replace(js.find("%BAND%"), 6, ", \"field_band_mm\": 2, \"field_fallback\": \"soft_tissue\"");
    TissueConfig cfg;
    CHECK(cfg.loadFromString(js, &err));
    LabelVolume L;
    SegmentOptions o;
    o.useGpu = false;
    CHECK(classify(mv, cfg, L, o, nullptr, &err));
    CHECK(L.at(3, 3, 3) == 2);   // cancellous by the ranges, rejected by the connectivity rule (vessel)
    // the same region below the field: the band fills its interior, the connectivity rule rejects
    // it, and the fallback (after the rules) does not touch its rim: far from the accepted bone
    for (int k = 1; k < 6; k++)
        for (int j = 1; j < 6; j++)
            for (int i = 1; i < 6; i++) mv.norm[1].at(i, j, k) = -20;
    CHECK(classify(mv, cfg, L, o, nullptr, &err));
    CHECK(L.at(3, 3, 3) == 2 && L.at(1, 3, 3) == 2);
    // the band and the fallback respect the spatial hints of the rows: outside the body mask
    // (here the half k < 20) no voxel gets a tissue class
    MultiChannel mh = mc;
    for (int k = 0; k < 20; k++)
        for (int j = 0; j < N; j++)
            for (int i = 0; i < N; i++) mh.body.at(i, j, k) = 0;
    mh.spatial.reset();   // the copy shares the cached hint masks of the full body
    std::string jh = kCtBandCfg;
    jh.replace(jh.find("%BAND%"), 6, ", \"field_band_mm\": 2, \"field_fallback\": \"soft_tissue\"");
    for (size_t at = jh.find("\"ranges\": {\""); at != std::string::npos; at = jh.find("\"ranges\": {\"", at + 40))
        jh.insert(at, "\"spatial\": \"inside_body\", ");
    TissueConfig ch;
    CHECK(ch.loadFromString(jh, &err));
    LabelVolume H;
    CHECK(classify(mh, ch, H, o, nullptr, &err));
    size_t outside = 0;
    for (int k = 0; k < 20; k++)
        for (int j = 0; j < N; j++)
            for (int i = 0; i < N; i++) outside += H.at(i, j, k) != 0;
    std::printf("  outside the body: %zu labelled voxels; label at (20,20,5) %d, (9,20,5) %d\n", outside, H.at(20, 20, 5),
                H.at(9, 20, 5));
    CHECK(outside == 0);
    CHECK(H.at(20, 20, 25) == 3 && H.at(9, 20, 25) == 1);
}

// ---------------------------------------------------------------- MRI bone classes + hints
static const char* kMrCfg = R"JSON({"version": 2, "id": "m", "modality": "MR", "channels": ["T1"],
  "normalization": {"method": "muscle"},
  "segment": {"morphOpenRadius": 0, "majorityRadius": 0, "minComponentMm3": 0, "componentFrac": 0, "minPresentChannels": 1},
  "mr_bone": {"classes": %CLASSES%, "field": false, "refine": true, "refine_mm": 2, "adjacent_mm": 2},
  "classes": [{"id": 0, "name": "background", "priority": 0, "ranges": {}},
    {"id": 1, "name": "muscle", "priority": 40, "ranges": {"T1": [0.5, 1.5]}},
    {"id": 2, "name": "marrow", "priority": 55, "ranges": {"T1": [2, 4]}},
    {"id": 3, "name": "marrow_edema", "priority": 62, "ranges": {"T1": [1.6, 1.9]}},
    {"id": 4, "name": "cartilage", "priority": 45, "ranges": {"T1": [0.9, 1.1]}, "spatial": "adjacent_to_bone"},
    {"id": 5, "name": "cortical_bone", "priority": 95, "ranges": {}, "spatial": "inside_bone_cortex",
     "assigned_by": "mr_bone"}]})JSON";

static void build_mr_box(MultiChannel& mc, int N) {
    mc = MultiChannel();
    mc.modality = "MR";
    mc.name[0] = "T1";
    mc.units[0] = "x muscle";
    mc.norm[0].resize(N, N, N, 1.3f);   // muscle (not cartilage-like)
    mc.ch[0] = mc.norm[0];
    mc.has[0] = true;
    mc.body.resize(N, N, N, 1);
    mc.bone.resize(N, N, N, 0);
    // bone: marrow space 14..25 (code 2, signal muscle-like: red marrow), cortex shell 12..13 / 26..27
    for (int k = 0; k < N; k++)
        for (int j = 0; j < N; j++)
            for (int i = 0; i < N; i++) {
                int d = std::min({i - 12, j - 12, k - 12, 27 - i, 27 - j, 27 - k});
                if (d >= 2) mc.bone.at(i, j, k) = kBoneMarrowSpace;
                else if (d >= 0) mc.bone.at(i, j, k) = kBoneCortex;
            }
    mc.bone.at(20, 20, 20) = kBoneMarrow;
    mc.norm[0].at(20, 20, 20) = 3.f;
    mc.norm[0].at(18, 18, 18) = 1.7f;   // edema-like inside the bone (keep class)
    // marrow-range voxels outside the bone: one next to it (1 voxel away), one far away
    mc.norm[0].at(11, 20, 20) = 3.f;
    mc.norm[0].at(3, 3, 3) = 3.f;
    // cartilage-like signal next to the bone (within 2 mm) and far from it
    mc.norm[0].at(20, 10, 20) = 1.0f;   // 2 voxels from the cortex
    mc.norm[0].at(20, 4, 20) = 1.0f;    // 8 voxels away
    mc.boneVersion++;
}

static void test_mr_classes() {
    const int N = 40;
    MultiChannel mc;
    build_mr_box(mc, N);
    std::string err;
    auto cfgFor = [&](bool classes) {
        std::string js = kMrCfg;
        js.replace(js.find("%CLASSES%"), 9, classes ? "true" : "false");
        TissueConfig cfg;
        CHECK(cfg.loadFromString(js, &err));
        return cfg;
    };
    TissueConfig on = cfgFor(true), off = cfgFor(false);
    SegmentOptions o;
    o.useGpu = false;
    LabelVolume L, Loff;
    std::string log;
    CHECK(classify(mc, on, L, o, &log, &err));
    std::printf("%s", log.c_str());
    CHECK(classify(mc, off, Loff, o, nullptr, &err));
    // priority rule
    CHECK(L.at(20, 20, 20) == 2);   // marrow (code 1)
    CHECK(L.at(15, 15, 15) == 2);   // marrow space with muscle-like signal -> marrow
    CHECK(L.at(18, 18, 18) == 3);   // keep class (marrow_edema) never changed
    CHECK(L.at(12, 20, 20) == 5 && L.at(13, 20, 20) == 5);   // cortex
    CHECK(L.at(11, 20, 20) == 2);   // marrow-range voxel next to the bone stays (within refine_mm)
    CHECK(L.at(3, 3, 3) == 0);      // far marrow-range voxel: no other class matches -> unlabelled
    CHECK(log.find("mr bone classes") != std::string::npos);
    // classes off: the range labels, the cortex class is never assigned
    CHECK(Loff.at(15, 15, 15) == 1 && Loff.at(12, 20, 20) == 1 && Loff.at(3, 3, 3) == 2);
    size_t cortexOff = 0;
    for (uint8_t v : Loff.data) cortexOff += v == 5;
    CHECK(cortexOff == 0);
    // adjacent_to_bone: cartilage-like signal only near the bone envelope (both configs: the hint
    // uses the detection, not the classes toggle)
    CHECK(L.at(20, 10, 20) == 4 && Loff.at(20, 10, 20) == 4);
    CHECK(L.at(20, 4, 20) == 1 && Loff.at(20, 4, 20) == 1);
    // without detection results the bone hints are ignored (range classification as before), and
    // the cortex class (assigned_by mr_bone) is never assigned
    MultiChannel nb = mc;
    nb.bone = LabelVolume();
    nb.boneVersion++;
    LabelVolume Lnb;
    CHECK(classify(nb, on, Lnb, o, nullptr, &err));
    CHECK(Lnb.at(20, 10, 20) == 4 && Lnb.at(20, 4, 20) == 4 && Lnb.at(12, 20, 20) == 1);
    // direct call: returns the number of changed voxels, 0 when the classes are absent
    LabelVolume L2 = Loff;
    size_t changed = apply_mr_bone_classes(mc, on, L2, nullptr, nullptr);
    CHECK(changed > 0 && L2.at(12, 20, 20) == 5 && L2.at(15, 15, 15) == 2);
}

// ---------------------------------------------------------------- post_filter false
// A one-voxel, checkerboard-sparse layer (T1 1.0) on a slab of class "bulk" (T1 2.0) inside muscle (T1 0.5..1.5 except
// the layer value): the opening, majority filter and speckle removal erase the layer unless its
// class has post_filter false; the other classes are filtered as before.
static void test_post_filter() {
    const int N = 24;
    MultiChannel mc;
    mc.modality = "MR";
    mc.name[0] = "T1";
    mc.units[0] = "x muscle";
    mc.norm[0].resize(N, N, N, 0.8f);
    mc.ch[0].resize(N, N, N, 0.8f);
    mc.has[0] = true;
    mc.body.resize(N, N, N, 1);
    for (int k = 0; k < N; k++)
        for (int j = 0; j < N; j++)
            for (int i = 0; i < N; i++) {
                float v = 0.8f;
                if (i >= 8 && i < 14) v = 2.0f;        // bulk slab
                else if (i == 14 && (j + k) % 2 == 0) v = 1.0f;   // thin, sparse layer on it
                if (i == 3 && j == 3 && k == 3) v = 2.0f;   // bulk speckle
                mc.norm[0].at(i, j, k) = mc.ch[0].at(i, j, k) = v;
            }
    const char* js = R"JSON({"version": 2, "id": "p", "modality": "MR", "channels": ["T1"],
      "normalization": {"method": "muscle"},
      "classes": [{"id": 0, "name": "background", "priority": 0, "ranges": {}},
        {"id": 1, "name": "muscle", "priority": 40, "ranges": {"T1": [0.5, 1.5]}},
        {"id": 2, "name": "bulk", "priority": 55, "ranges": {"T1": [1.8, 2.2]}},
        {"id": 3, "name": "layer", "priority": 45, "ranges": {"T1": [0.95, 1.05]} %PF%}]})JSON";
    std::string err;
    auto run = [&](const std::string& pf, LabelVolume& L, std::string& log) {
        std::string s = js;
        s.replace(s.find("%PF%"), 4, pf);
        TissueConfig cfg;
        CHECK(cfg.loadFromString(s, &err));
        if (!pf.empty()) {
            CHECK(!cfg.byName("layer")->postFilter);
            CHECK(cfg.toJson().find("\"post_filter\": false") != std::string::npos);
        }
        SegmentOptions o;
        o.useGpu = false;
        o.morphOpenRadius = 1;
        o.majorityRadius = 1;
        o.minComponentMm3 = 5;
        CHECK(classify(mc, cfg, L, o, &log, &err));
    };
    LabelVolume a, b;
    std::string la, lb;
    run("", a, la);
    run(", \"post_filter\": false", b, lb);
    std::printf("%s", lb.c_str());
    CHECK(a.at(14, 12, 12) != 3);                          // filtered away
    CHECK(b.at(14, 12, 12) == 3 && b.at(14, 2, 20) == 3 && b.at(14, 3, 20) == 1);  // kept
    CHECK(a.at(10, 12, 12) == 2 && b.at(10, 12, 12) == 2);
    CHECK(a.at(3, 3, 3) == 1 && b.at(3, 3, 3) == 1);       // speckle of a filtered class still removed
    CHECK(lb.find("post_filter=false classes restored") != std::string::npos);
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: test_bone_pipeline <case> [scratch dir]\n");
        return 2;
    }
    std::string c = argv[1];
    if (argc > 2) g_dir = argv[2];
    if (c == "settings") test_settings();
    else if (c == "policy") test_policy();
    else if (c == "field_mesh") test_field_mesh();
    else if (c == "locked_smooth") test_locked_smooth();
    else if (c == "field_band") test_field_band();
    else if (c == "mr_classes") test_mr_classes();
    else if (c == "post_filter") test_post_filter();
    else {
        std::printf("unknown case %s\n", c.c_str());
        return 2;
    }
    std::printf("%s: %s\n", c.c_str(), g_fail ? "FAIL" : "ok");
    return g_fail ? 1 : 0;
}
