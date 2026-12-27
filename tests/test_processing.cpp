// test_processing.cpp - tests for the processing pipeline. Usage: test_processing <case> [dicom_dir]

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <fstream>
#include <random>
#include <sstream>

#include "compat.h"
#include "compute_policy.h"
#include "json.h"
#include "mesh.h"
#include "project.h"
#include "series.h"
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

static std::string g_dicomDir;

static void test_json() {
    Json j;
    std::string err;
    CHECK(Json::parse("{\"a\": [1, 2.5, -3e2, true, false, null], \"s\": \"x\\n\\u0041\\\"\", \"o\": {}, \"e\": []}", j, &err));
    CHECK(j.get("a").size() == 6);
    CHECK(j.get("a").at(2).asNumber() == -300.0);
    CHECK(j.get("a").at(3).asBool() == true);
    CHECK(j.get("a").at(5).isNull());
    CHECK(j.get("s").asString() == "x\nA\"");
    CHECK(j.get("o").isObject() && j.get("e").isArray());
    Json k;
    CHECK(Json::parse(j.dump(2), k, &err));
    CHECK(k.dump(-1) == j.dump(-1));
    CHECK(!Json::parse("{\"a\": }", j, &err));
    CHECK(!err.empty());
    CHECK(!Json::parse("[1, 2", j, &err));
    CHECK(!Json::parse("{} x", j, &err));
    CHECK(Json::parse("  [ ]  ", j, &err));
}

static void test_tissue_roundtrip() {
    TissueConfig a, b;
    std::string err;
    CHECK(load_default_tissue_config(a, &err));
    CHECK(a.classes.size() >= 14);
    const int T2 = a.channelIndex("T2"), STIR = a.channelIndex("STIR");
    CHECK(T2 == 0 && a.channelIndex("T1") == 1 && STIR == 2);
    const TissueClass* csf = a.byName("csf");
    CHECK(csf && csf->hasRange[T2] && range_hi_open(csf->hi[T2]));
    TissueClass* ms = a.byName("muscle");
    CHECK(ms != nullptr);
    ms->hasRange[STIR] = false;  // null range
    std::string js = a.toJson();
    CHECK(b.loadFromString(js, &err));
    CHECK(b.classes.size() == a.classes.size());
    for (size_t i = 0; i < a.classes.size(); i++) {
        const TissueClass &x = a.classes[i], &y = b.classes[i];
        CHECK(x.id == y.id && x.name == y.name && x.priority == y.priority && x.spatial == y.spatial);
        for (int c = 0; c < kNumChannels; c++) {
            CHECK(x.hasRange[c] == y.hasRange[c]);
            if (x.hasRange[c]) { CHECK(x.lo[c] == y.lo[c]); CHECK(x.hi[c] == y.hi[c]); }
        }
        CHECK(x.color[0] == y.color[0] && x.color[2] == y.color[2]);
    }
    CHECK(!b.byName("muscle")->hasRange[STIR]);
    CHECK(b.presetName == a.presetName && b.modality == a.modality && b.numChannels() == a.numChannels());
    CHECK(!b.normJson.empty());
    TissueConfig bad;
    CHECK(!bad.loadFromString("{\"classes\": 5}", &err));
    CHECK(!bad.loadFromString("not json", &err));
}

static void test_resample() {
    // source: 20x16x5 voxels, spacing 1 x 1 x 4 mm, value = 2x+3y+5z (world), arbitrary offset
    VolumeF src(20, 16, 5, 0.f);
    src.ijk2lps = Mat4::identity();
    src.ijk2lps.m[2][2] = 4.0;
    src.ijk2lps.m[0][3] = 10; src.ijk2lps.m[1][3] = -5; src.ijk2lps.m[2][3] = 100;
    for (int k = 0; k < 5; k++)
        for (int j = 0; j < 16; j++)
            for (int i = 0; i < 20; i++) {
                Vec3 w = src.ijk2lps.apply(Vec3(i, j, k));
                src.at(i, j, k) = (float)(2 * w.x + 3 * w.y + 5 * w.z);
            }
    // destination grid: axes permuted (i -> world y, j -> world z, k -> world x), 0.5 mm
    Mat4 d = Mat4::zero();
    d.m[1][0] = 0.5; d.m[2][1] = 0.5; d.m[0][2] = 0.5; d.m[3][3] = 1;
    d.m[0][3] = 12; d.m[1][3] = -4; d.m[2][3] = 98;
    for (int mode = 0; mode < 2; mode++) {
        ComputePolicy::instance().setMode(mode ? GpuMode::ForceGpu : GpuMode::ForceCpu);
        if (mode && !ComputePolicy::instance().gpuAvailable()) { std::printf("  (no GPU, skipping GPU resample)\n"); continue; }
        VolumeF out;
        resample_volume(src, d, 40, 30, 40, out, mode == 1);
        int inside = 0, nan = 0, bad = 0;
        for (int k = 0; k < out.nz; k++)
            for (int j = 0; j < out.ny; j++)
                for (int i = 0; i < out.nx; i++) {
                    Vec3 w = out.ijk2lps.apply(Vec3(i, j, k));
                    Vec3 s = src.worldToIndex(w);
                    bool cov = s.x >= -0.5 && s.y >= -0.5 && s.z >= -0.5 && s.x <= 19.5 && s.y <= 15.5 && s.z <= 4.5;
                    float v = out.at(i, j, k);
                    if (!cov) { nan += v != v; continue; }
                    inside++;
                    // exact inside the sample hull; clamped (nearest-slice) within the outer half voxel
                    bool hull = s.x >= 0 && s.y >= 0 && s.z >= 0 && s.x <= 19 && s.y <= 15 && s.z <= 4;
                    double ref = 2 * w.x + 3 * w.y + 5 * w.z;
                    if (hull && std::fabs(v - ref) > 2e-2 * 1) bad++;
                    if (!hull && !(v == v)) bad++;
                }
        std::printf("  resample %s: %d covered, %d NaN outside, %d wrong\n", mode ? "GPU" : "CPU", inside, nan, bad);
        CHECK(inside > 1000);
        CHECK(nan > 1000);
        CHECK(bad == 0);
    }
    ComputePolicy::instance().setMode(GpuMode::Auto);
}

static void make_random_norm(MultiChannel& mc, int n, unsigned seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> U(0.f, 8.f);
    for (int c = 0; c < 3; c++) {
        mc.has[c] = true;
        mc.norm[c].resize(n, n, n, 0.f);
        mc.norm[c].ijk2lps = Mat4::identity();
        for (auto& x : mc.norm[c].data) x = U(rng);
    }
    for (size_t i = 0; i < mc.norm[1].size(); i += 5) mc.norm[1].data[i] = NAN;   // missing data
    for (size_t i = 0; i < mc.norm[2].size(); i += 7) mc.norm[2].data[i] = NAN;
}

static void test_classify() {
    TissueConfig cfg;
    load_default_tissue_config(cfg, nullptr);
    MultiChannel mc;
    make_random_norm(mc, 64, 5);
    for (int morph = 0; morph < 2; morph++)
        for (int minc = 1; minc <= 2; minc++) {
            SegmentOptions so;
            so.applySpatialHints = false;
            so.morphOpenRadius = morph;
            so.minComponentVoxels = 0;
            so.minComponentMm3 = 0;
            so.componentFrac = 0;
            so.majorityRadius = morph;   // also exercises the majority filter
            so.minPresentChannels = minc;
            LabelVolume a, b;
            ComputePolicy::instance().setMode(GpuMode::ForceCpu);
            so.useGpu = false;
            CHECK(classify(mc, cfg, a, so, nullptr, nullptr));
            auto h = label_histogram(a);
            size_t nonzero = a.size() - h[0];
            if (!morph) CHECK(nonzero > 1000);
            if (!ComputePolicy::instance().gpuAvailable()) { std::printf("  (no GPU, skipping GPU classify)\n"); continue; }
            ComputePolicy::instance().setMode(GpuMode::ForceGpu);
            so.useGpu = true;
            SegmentTiming t;
            so.timing = &t;
            CHECK(classify(mc, cfg, b, so, nullptr, nullptr));
            CHECK(t.usedGpu);
            CHECK(a.data == b.data);
            size_t diff = 0;
            for (size_t i = 0; i < a.size(); i++) diff += a.data[i] != b.data[i];
            std::printf("  classify morph=%d minPresent=%d: %zu labelled voxels, CPU/GPU differences %zu\n", morph, minc, nonzero, diff);
        }
    ComputePolicy::instance().setMode(GpuMode::Auto);
    classify_release_gpu_cache();
}

static std::vector<float> sphere_field(int n, float R) {
    std::vector<float> f((size_t)n * n * n);
    float c = (n - 1) * 0.5f + 0.13f;   // off-centre so no vertex hits a grid node
    for (int k = 0; k < n; k++)
        for (int j = 0; j < n; j++)
            for (int i = 0; i < n; i++) {
                float d = std::sqrt((i - c) * (i - c) + (j - c) * (j - c) + (k - c) * (k - c));
                f[((size_t)k * n + j) * n + i] = 0.5f + 0.1f * (R - d);
            }
    return f;
}

static Mesh sphere_mesh(const char* name, int label, float cx, float R) {
    int n = 48;
    std::vector<float> f = sphere_field(n, R);
    Mesh m;
    m.name = name;
    m.label = label;
    std::vector<float> v;
    std::vector<uint32_t> idx;
    marching_cubes_field(f, n, n, n, 0.5f, false, v, idx);
    m.pos.resize(v.size());
    for (size_t i = 0; i < v.size() / 3; i++) {
        m.pos[i * 3] = v[i * 3] * 0.8f + cx;
        m.pos[i * 3 + 1] = v[i * 3 + 1] * 0.8f - 20.f;
        m.pos[i * 3 + 2] = v[i * 3 + 2] * 0.8f + 100.f;
    }
    m.idx = idx;
    mesh_compute_normals(m);
    m.rgba[0] = 10 + label; m.rgba[1] = 200; m.rgba[2] = 30; m.rgba[3] = label == 2 ? 128 : 255;
    return m;
}

static void test_mc_sphere() {
    int n = 64;
    float R = 20.f;
    std::vector<float> f = sphere_field(n, R);
    std::vector<float> v1, v2;
    std::vector<uint32_t> i1, i2;
    bool g1 = false, g2 = false;
    CHECK(marching_cubes_field(f, n, n, n, 0.5f, false, v1, i1, &g1));
    Mesh m;
    m.pos = v1;
    m.idx = i1;
    MeshTopology t = mesh_topology(m);
    std::printf("  sphere: %zu verts, %zu tris, edges %zu open %zu nonmanifold %zu inconsistent %zu\n", m.vertexCount(),
                m.triangleCount(), t.edges, t.openEdges, t.nonManifoldEdges, t.inconsistentEdges);
    CHECK(t.closedManifold());
    CHECK(t.edges * 2 == m.triangleCount() * 3);
    double vol = mesh_signed_volume(m), ref = 4.0 / 3.0 * M_PI * R * R * R;
    std::printf("  volume %.1f vs analytic %.1f (%.2f%%)\n", vol, ref, 100.0 * (vol - ref) / ref);
    CHECK(vol > 0 && std::fabs(vol - ref) / ref < 0.02);
    // Euler characteristic of a sphere: V - E + F = 2
    CHECK((long)m.vertexCount() - (long)t.edges + (long)m.triangleCount() == 2);
    if (ComputePolicy::instance().gpuAvailable()) {
        ComputePolicy::instance().setMode(GpuMode::ForceGpu);
        CHECK(marching_cubes_field(f, n, n, n, 0.5f, true, v2, i2, &g2));
        CHECK(g2);
        CHECK(i1.size() == i2.size());
        CHECK(v1.size() == v2.size());
        CHECK(i1 == i2);
        size_t bad = 0;
        for (size_t k = 0; k < v1.size() && k < v2.size(); k++) bad += std::fabs(v1[k] - v2[k]) > 1e-4f;
        CHECK(bad == 0);
        std::printf("  GPU: %zu tris (CPU %zu), identical indices: %d\n", i2.size() / 3, i1.size() / 3, (int)(i1 == i2));
        ComputePolicy::instance().setMode(GpuMode::Auto);
    } else {
        std::printf("  (no GPU, skipping GPU marching cubes)\n");
    }
    // smoothing + decimation keep a closed manifold
    Mesh s = m;
    mesh_taubin_smooth(s, 5, 0.5f, -0.53f);
    mesh_decimate_qem(s, 0.3f);
    MeshTopology t2 = mesh_topology(s);
    double v2v = mesh_signed_volume(s);
    std::printf("  decimated: %zu tris, closed=%d, volume %.1f\n", s.triangleCount(), (int)t2.closedManifold(), v2v);
    CHECK(t2.closedManifold());
    CHECK(s.triangleCount() < m.triangleCount() * 0.4);
    CHECK(std::fabs(v2v - ref) / ref < 0.05);
}

static bool same_mesh(const Mesh& a, const Mesh& b, double tol) {
    if (a.vertexCount() != b.vertexCount() || a.idx != b.idx) return false;
    for (size_t i = 0; i < a.pos.size(); i++)
        if (std::fabs(a.pos[i] - b.pos[i]) > tol) return false;
    return true;
}

static void test_glb_roundtrip() {
    std::vector<Mesh> ms = {sphere_mesh("csf", 1, 10.f, 14.f), sphere_mesh("fat", 2, -30.f, 10.f)};
    std::string err;
    CHECK(write_glb("rt.glb", ms, &err));
    std::vector<Mesh> back;
    CHECK(read_mesh_any("rt.glb", back, &err));
    CHECK(back.size() == 2);
    for (size_t i = 0; i < back.size() && i < 2; i++) {
        CHECK(back[i].name == ms[i].name);
        CHECK(back[i].label == ms[i].label);
        CHECK(same_mesh(ms[i], back[i], 1e-4));
        for (int k = 0; k < 4; k++) CHECK(std::abs((int)back[i].rgba[k] - (int)ms[i].rgba[k]) <= 1);
        double nerr = 0;
        for (size_t q = 0; q < ms[i].nrm.size() && q < back[i].nrm.size(); q++) nerr = std::max(nerr, (double)std::fabs(ms[i].nrm[q] - back[i].nrm[q]));
        CHECK(nerr < 1e-5);
    }
    // validate the container: JSON chunk has accessors with min/max and alphaMode BLEND for alpha < 255
    std::ifstream f("rt.glb", std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    std::string s = ss.str();
    CHECK(s.compare(0, 4, "glTF") == 0);
    CHECK(s.find("\"alphaMode\":\"BLEND\"") != std::string::npos);
    CHECK(s.find("\"min\"") != std::string::npos && s.find("\"max\"") != std::string::npos);
}

static void test_mesh_formats() {
    std::vector<Mesh> ms = {sphere_mesh("csf", 1, 10.f, 14.f), sphere_mesh("fat", 2, -30.f, 10.f)};
    std::string err;
    std::vector<Mesh> back;
    // PLY binary + ascii
    for (int bin = 0; bin < 2; bin++) {
        CHECK(write_ply("rt.ply", ms, bin == 1, &err));
        CHECK(read_mesh_any("rt.ply", back, &err));
        CHECK(back.size() == 2);
        if (back.size() == 2) {
            CHECK(back[0].name == "csf" && back[1].name == "fat");
            CHECK(back[1].label == 2);
            CHECK(same_mesh(ms[0], back[0], bin ? 1e-6 : 1e-4));
            CHECK(same_mesh(ms[1], back[1], bin ? 1e-6 : 1e-4));
        }
    }
    // OBJ + MTL
    CHECK(write_obj("rt.obj", ms, &err));
    CHECK(read_mesh_any("rt.obj", back, &err));
    CHECK(back.size() == 2);
    if (back.size() == 2) {
        CHECK(back[0].name == "csf" && back[1].label == 2);
        CHECK(same_mesh(ms[0], back[0], 2e-6));
        CHECK(back[0].rgba[0] == ms[0].rgba[0] && back[1].rgba[3] == ms[1].rgba[3]);
    }
    // STL (binary), vertices re-welded on read
    CHECK(write_stl("rt.stl", ms[0], &err));
    CHECK(read_mesh_any("rt.stl", back, &err));
    CHECK(back.size() == 1);
    if (back.size() == 1) {
        CHECK(back[0].vertexCount() == ms[0].vertexCount());
        CHECK(back[0].triangleCount() == ms[0].triangleCount());
        CHECK(mesh_topology(back[0]).closedManifold());
        // vertex order may differ: compare as sets of triangle centroids via volume + bbox
        CHECK(std::fabs(mesh_signed_volume(back[0]) - mesh_signed_volume(ms[0])) < 1e-2 * std::fabs(mesh_signed_volume(ms[0])));
    }
    // RAS conversion: x flips, y flips, z stays
    {
        std::ifstream f("rt.stl", std::ios::binary);
        std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        float rec[12];
        std::memcpy(rec, s.data() + 84, 48);
        uint32_t i0 = ms[0].idx[0];
        CHECK(std::fabs(rec[3] + ms[0].pos[i0 * 3]) < 1e-4);
        CHECK(std::fabs(rec[4] + ms[0].pos[i0 * 3 + 1]) < 1e-4);
        CHECK(std::fabs(rec[5] - ms[0].pos[i0 * 3 + 2]) < 1e-4);
    }
    CHECK(!read_mesh_any("does_not_exist.ply", back, &err));
}


// ---- minimal explicit-VR little-endian DICOM writer for synthetic studies
static void put_el(std::string& o, uint16_t g, uint16_t e, const char* vr, const std::string& val) {
    auto w16 = [&](uint16_t v) { o.append((const char*)&v, 2); };
    w16(g); w16(e);
    o.append(vr, 2);
    std::string v = val;
    if (v.size() % 2) v.push_back(std::string(vr) == "UI" ? '\0' : ' ');
    bool longVr = std::string(vr) == "OW" || std::string(vr) == "OB";
    if (longVr) { w16(0); uint32_t l = (uint32_t)v.size(); o.append((const char*)&l, 4); }
    else w16((uint16_t)v.size());
    o += v;
}
static std::string us_bytes(uint16_t v) { return std::string((const char*)&v, 2); }

// Writes nslices single-frame 16-bit images (cols x rows, 1 mm voxels, axial) with the given
// series description and NO TR/TE/TI tags.
static bool write_synthetic_series(const std::string& dir, const std::string& desc, int cols, int rows, int nslices, int seriesNo) {
    dicom::plat::make_dirs(dir);
    for (int k = 0; k < nslices; k++) {
        std::string meta;
        put_el(meta, 0x0002, 0x0010, "UI", "1.2.840.10008.1.2.1");
        std::string o(128, '\0');
        o += "DICM";
        std::string glen;
        uint32_t ml = (uint32_t)(meta.size() + 12);
        (void)ml;
        std::string g;
        put_el(g, 0x0002, 0x0000, "UL", std::string((const char*)&(const uint32_t&)(uint32_t)meta.size(), 4));
        o += g + meta;
        put_el(o, 0x0008, 0x0016, "UI", "1.2.840.10008.5.1.4.1.1.4");
        put_el(o, 0x0008, 0x0018, "UI", "1.2.3.4." + std::to_string(seriesNo) + "." + std::to_string(k));
        put_el(o, 0x0008, 0x0060, "CS", "MR");
        put_el(o, 0x0008, 0x103E, "LO", desc);
        put_el(o, 0x0020, 0x000D, "UI", "1.2.3.4.100");
        put_el(o, 0x0020, 0x000E, "UI", "1.2.3.4." + std::to_string(seriesNo));
        put_el(o, 0x0020, 0x0011, "IS", std::to_string(seriesNo));
        put_el(o, 0x0020, 0x0013, "IS", std::to_string(k + 1));
        put_el(o, 0x0020, 0x0032, "DS", "0\\0\\" + std::to_string(k));
        put_el(o, 0x0020, 0x0037, "DS", "1\\0\\0\\0\\1\\0");
        put_el(o, 0x0028, 0x0002, "US", us_bytes(1));
        put_el(o, 0x0028, 0x0004, "CS", "MONOCHROME2");
        put_el(o, 0x0028, 0x0010, "US", us_bytes((uint16_t)rows));
        put_el(o, 0x0028, 0x0011, "US", us_bytes((uint16_t)cols));
        put_el(o, 0x0028, 0x0030, "DS", "1\\1");
        put_el(o, 0x0018, 0x0050, "DS", "1");
        put_el(o, 0x0028, 0x0100, "US", us_bytes(16));
        put_el(o, 0x0028, 0x0101, "US", us_bytes(16));
        put_el(o, 0x0028, 0x0102, "US", us_bytes(15));
        put_el(o, 0x0028, 0x0103, "US", us_bytes(0));
        std::string px((size_t)cols * rows * 2, '\0');
        for (int j = 0; j < rows; j++)
            for (int i = 0; i < cols; i++) {
                double dx = i - cols / 2.0, dy = j - rows / 2.0, dz = k - nslices / 2.0;
                uint16_t v = (dx * dx + dy * dy + dz * dz < 150) ? 800 : 100 + (uint16_t)((i * 7 + j * 3 + k) % 40);
                std::memcpy(&px[((size_t)j * cols + i) * 2], &v, 2);
            }
        put_el(o, 0x7FE0, 0x0010, "OW", px);
        char name[64];
        std::snprintf(name, sizeof name, "/s%d_%03d.dcm", seriesNo, k);
        std::ofstream f(dir + name, std::ios::binary);
        f.write(o.data(), (std::streamsize)o.size());
        if (!f) return false;
    }
    return true;
}

static void test_channel_detection() {
    std::string base = "synth_study";
    dicom::plat::make_dirs(base);
    // 1) description keywords only
    std::string d1 = base + "/kw";
    dicom::plat::make_dirs(d1);
    CHECK(write_synthetic_series(d1, "anat-T1w MPRAGE", 64, 64, 20, 1));
    CHECK(write_synthetic_series(d1, "t2_space_stir_extra", 64, 64, 12, 2));
    ScanResult sc;
    std::string err;
    CHECK(scan_directory(d1, sc, &err));
    CHECK(sc.stacks.size() == 2);
    MultiChannel mc;
    std::string log;
    PreprocessOptions po;
    int ids[kNumChannels] = {-1, -1, -1, -1};
    TissueConfig cfg;
    CHECK(load_default_tissue_config(cfg, &err));
    const int T2 = cfg.channelIndex("T2"), T1 = cfg.channelIndex("T1"), STIR = cfg.channelIndex("STIR");
    CHECK(assemble_channels(sc.stacks, cfg, mc, ids, po, &log, &err));
    std::printf("%s", log.c_str());
    CHECK(mc.has[T1] && mc.has[STIR] && !mc.has[T2]);
    CHECK(mc.name[T1] == "T1" && mc.name[STIR] == "STIR" && mc.modality == "MR");
    CHECK(!mc.contrastUnknown);
    CHECK(log.find("matches T1 keywords") != std::string::npos);
    // 2) nothing recognisable -> single fallback channel (largest stack)
    std::string d2 = base + "/none";
    dicom::plat::make_dirs(d2);
    CHECK(write_synthetic_series(d2, "series 9", 64, 64, 10, 1));
    CHECK(write_synthetic_series(d2, "series 10", 64, 64, 24, 2));
    ScanResult sc2;
    CHECK(scan_directory(d2, sc2, &err));
    MultiChannel mc2;
    log.clear();
    CHECK(assemble_channels(sc2.stacks, cfg, mc2, ids, po, &log, &err));
    CHECK(mc2.has[T2] && !mc2.has[T1] && !mc2.has[STIR]);
    CHECK(mc2.contrastUnknown);
    CHECK(mc2.ch[T2].nz == 24);
    CHECK(log.find("WARNING") != std::string::npos);
    // build_project must succeed and report QC as not applicable
    ProjectOptions o;
    o.writeExports = false;
    o.writeMeshes = false;
    o.pre.biasCorrect = false;
    o.pre.denoise = false;
    o.preset = "mr_spine";   // the synthetic series carry no body part: force the legacy preset
    Project p;
    bool ok = build_project(d2, base + "/prj", o, p, &err);
    if (!ok) std::printf("build failed: %s\n", err.c_str());
    CHECK(ok);
    CHECK(!p.norm.qcApplicable);
}

// --max-voxels: the reference stack is block-averaged below the cap, every channel shares the
// reduced grid, and the pipeline still labels the study.
static void test_project_capped() {
    if (!dicom::plat::exists(g_dicomDir)) { std::printf("SKIP: no study at %s\n", g_dicomDir.c_str()); std::exit(77); }
    ProjectOptions o;
    o.writeExports = false;
    o.writeMeshes = false;
    o.pre.maxVoxels = (size_t)4 << 20;
    Project p;
    std::string err;
    bool ok = build_project(g_dicomDir, "proc_test_capped", o, p, &err);
    if (!ok) std::printf("build failed: %s\n", err.c_str());
    CHECK(ok);
    if (!ok) return;
    std::printf("  capped grid %dx%dx%d = %zu voxels (cap %zu)\n", p.labels.nx, p.labels.ny, p.labels.nz,
                p.labels.size(), o.pre.maxVoxels);
    CHECK(p.labels.size() <= o.pre.maxVoxels && p.labels.size() > o.pre.maxVoxels / 16);
    for (int c = 0; c < kNumChannels; c++)
        if (p.mc.has[c]) CHECK(p.mc.ch[c].nx == p.labels.nx && p.mc.ch[c].ny == p.labels.ny && p.mc.ch[c].nz == p.labels.nz);
    CHECK(p.log.find("exceeds the voxel cap") != std::string::npos);
    auto h = label_histogram(p.labels);
    int present = 0;
    for (int l = 1; l < 256; l++) present += h[l] > 0;
    std::printf("  %d tissue labels present\n", present);
    CHECK(present >= 5);
}

static void test_project_real() {
    if (!dicom::plat::exists(g_dicomDir)) { std::printf("SKIP: no study at %s\n", g_dicomDir.c_str()); std::exit(77); }
    ProjectOptions o;
    o.writeExports = false;
    o.mesh.maxTriangles = 50000;
    o.mesh.smoothIterations = 5;
    Project p;
    std::string err;
    std::string dir = "proc_test_project";
    bool ok = build_project(g_dicomDir, dir, o, p, &err);
    if (!ok) std::printf("build failed: %s\n", err.c_str());
    CHECK(ok);
    if (!ok) return;
    const int T2 = p.mc.index("T2"), T1 = p.mc.index("T1"), STIR = p.mc.index("STIR");
    CHECK(T2 >= 0 && T1 >= 0 && STIR >= 0);
    if (T2 < 0 || T1 < 0 || STIR < 0) return;
    CHECK(p.mc.has[T2] && p.mc.has[T1] && p.mc.has[STIR]);
    CHECK(p.mc.modality == "MR" && p.cfg.presetName == "mr_spine");
    auto h = label_histogram(p.labels);
    int present = 0;
    for (int l = 1; l < 256; l++) present += h[l] > 0;
    std::printf("  %d tissue labels present\n", present);
    CHECK(present >= 6);
    const TissueClass* csf = p.cfg.byName("csf");
    CHECK(csf && h[csf->id] > 0);
    CHECK(p.norm.refRaw[T1] > 0 && p.norm.noiseFloor[T1] >= 0);
    CHECK(p.norm.fatOverMuscleT1 > 0 && p.norm.csfP99OverMuscleT2 > 0);
    CHECK(!p.meshes.empty());
    CHECK(dicom::plat::exists(dir + "/project.json"));
    CHECK(dicom::plat::exists(dir + "/labels.nii.gz"));
    CHECK(dicom::plat::exists(dir + "/labels_lut.txt"));
    CHECK(dicom::plat::exists(dir + "/model.glb"));
    // manifest content
    std::ifstream f(dir + "/project.json");
    std::stringstream ss;
    ss << f.rdbuf();
    Json j;
    CHECK(Json::parse(ss.str(), j, &err));
    CHECK(j.get("qc").has("noise_floor") && j.get("qc").has("ref_raw") && j.get("qc").has("qc_pass"));
    CHECK(j.get("modality").asString() == "MR" && j.get("preset").asString() == "mr_spine");
    CHECK(j.get("channel_order").size() == 3 && j.get("channel_order").at(0).asString() == "T2");
    CHECK(j.get("timings_sec").has("total"));
    // reload
    Project q;
    CHECK(load_project(dir, q, true, &err));
    CHECK(q.labels.data == p.labels.data);
    CHECK(q.meshes.size() == p.meshes.size());
    // re-classify gives the same labels
    LabelVolume again;
    SegmentOptions so;
    CHECK(classify(q.mc, q.cfg, again, so, nullptr, &err));
    size_t diff = 0;
    for (size_t i = 0; i < again.size(); i++) diff += again.data[i] != p.labels.data[i];
    std::printf("  reload + re-classify: %zu differing voxels\n", diff);
    CHECK(diff * 1000 < again.size());
}

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: test_processing <case> [dicom_dir]\n"); return 2; }
    std::string c = argv[1];
    g_dicomDir = argc > 2 ? argv[2] : "local/data/mri_lumbar";
    if (c == "json") test_json();
    else if (c == "tissue_roundtrip") test_tissue_roundtrip();
    else if (c == "resample") test_resample();
    else if (c == "classify") test_classify();
    else if (c == "mc_sphere") test_mc_sphere();
    else if (c == "glb_roundtrip") test_glb_roundtrip();
    else if (c == "mesh_formats") test_mesh_formats();
    else if (c == "channel_detection") test_channel_detection();
    else if (c == "project_real") test_project_real();
    else if (c == "project_capped") test_project_capped();
    else { std::printf("unknown case %s\n", c.c_str()); return 2; }
    std::printf("%s: %s\n", c.c_str(), g_fail ? "FAIL" : "ok");
    return g_fail ? 1 : 0;
}
