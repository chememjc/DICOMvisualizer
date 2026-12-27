// test_writers.cpp - tests for model_export, image_io, annotate and volume_render.
// Usage: test_writers <case> [output dir for sample images]

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <thread>

#include "compat.h"
#include "annotate.h"
#include "image_io.h"
#include "json.h"
#include "model_export.h"
#include "volume_render.h"

using namespace dicom;

static int g_fail = 0;
#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::printf("CHECK FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            g_fail++;                                                           \
        }                                                                       \
    } while (0)
#define CHECK_NEAR(a, b, tol)                                                                         \
    do {                                                                                              \
        double va_ = (a), vb_ = (b);                                                                  \
        if (!(std::fabs(va_ - vb_) <= (tol))) {                                                       \
            std::printf("CHECK_NEAR FAILED %s:%d: %s=%.6g vs %s=%.6g (tol %g)\n", __FILE__, __LINE__, \
                        #a, va_, #b, vb_, (double)(tol));                                             \
            g_fail++;                                                                                 \
        }                                                                                             \
    } while (0)

static std::string g_out = "writers_out";

static void ensure_dir(const std::string& d) { dicom::plat::make_dirs(d); }
static std::string outp(const std::string& name) {
    ensure_dir(g_out);
    return g_out + "/" + name;
}
static bool file_exists(const std::string& p) {
    return dicom::plat::exists(p);
}
static std::string read_text(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}
static std::string run_cmd(const std::string& cmd, int* rc = nullptr) { return run_shell_capture(cmd, rc); }
static bool have_tool(const std::string& t) { return have_shell_tool(t); }

// ===================================================================== meshes
// Subdivided octahedron projected onto a sphere: closed, welded, outward CCW winding.
static Mesh make_sphere(double r, const Vec3& c, int levels) {
    std::vector<Vec3> V = {Vec3(1, 0, 0), Vec3(-1, 0, 0), Vec3(0, 1, 0), Vec3(0, -1, 0), Vec3(0, 0, 1), Vec3(0, 0, -1)};
    std::vector<std::array<uint32_t, 3>> F = {{0, 2, 4}, {2, 1, 4}, {1, 3, 4}, {3, 0, 4}, {2, 0, 5}, {1, 2, 5}, {3, 1, 5}, {0, 3, 5}};
    for (int l = 0; l < levels; l++) {
        std::map<std::pair<uint32_t, uint32_t>, uint32_t> mid;
        auto m = [&](uint32_t a, uint32_t b) {
            auto k = std::make_pair(std::min(a, b), std::max(a, b));
            auto it = mid.find(k);
            if (it != mid.end()) return it->second;
            V.push_back(((V[a] + V[b]) * 0.5).normalized());
            return mid[k] = (uint32_t)V.size() - 1;
        };
        std::vector<std::array<uint32_t, 3>> G;
        for (auto& f : F) {
            uint32_t ab = m(f[0], f[1]), bc = m(f[1], f[2]), ca = m(f[2], f[0]);
            G.push_back({f[0], ab, ca});
            G.push_back({ab, f[1], bc});
            G.push_back({ca, bc, f[2]});
            G.push_back({ab, bc, ca});
        }
        F.swap(G);
    }
    Mesh ms;
    for (auto& v : V) {
        Vec3 p = c + v * r;
        ms.pos.push_back((float)p.x);
        ms.pos.push_back((float)p.y);
        ms.pos.push_back((float)p.z);
    }
    for (auto& f : F)
        for (int k = 0; k < 3; k++) ms.idx.push_back(f[k]);
    return ms;
}

// Axis-aligned box; dropTop removes the +z face (2 triangles) -> open mesh.
static Mesh make_box(const Vec3& lo, const Vec3& hi, bool dropTop) {
    Mesh m;
    for (int i = 0; i < 8; i++) {
        m.pos.push_back((float)(i & 1 ? hi.x : lo.x));
        m.pos.push_back((float)(i & 2 ? hi.y : lo.y));
        m.pos.push_back((float)(i & 4 ? hi.z : lo.z));
    }
    // outward CCW quads
    int q[6][4] = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
    for (int f = 0; f < 6; f++) {
        if (dropTop && f == 1) continue;
        uint32_t a = q[f][0], b = q[f][1], c = q[f][2], d = q[f][3];
        for (uint32_t v : {a, b, c, a, c, d}) m.idx.push_back(v);
    }
    return m;
}

static std::vector<ExportItem> sample_items() {
    std::vector<ExportItem> items(3);
    items[0].name = "bone";
    items[0].label = 7;
    uint8_t c0[4] = {230, 220, 200, 255};
    std::memcpy(items[0].rgba, c0, 4);
    items[0].mesh = make_sphere(20.0, Vec3(-30.5, 12.25, 101.0), 3);
    items[1].name = "soft_tissue";
    items[1].label = 3;
    uint8_t c1[4] = {200, 80, 60, 128};
    std::memcpy(items[1].rgba, c1, 4);
    items[1].mesh = make_box(Vec3(10, -20, 80), Vec3(40, 5, 130), false);
    items[2].name = "open_cup";
    items[2].label = 12;
    uint8_t c2[4] = {40, 120, 240, 255};
    std::memcpy(items[2].rgba, c2, 4);
    items[2].mesh = make_box(Vec3(-10, 30, 60), Vec3(5, 50, 70), true);
    return items;
}

// Compare imported (converted to LPS mm) triangle corners against the originals.
static void compare_geometry(const ImportedItem& im, const Mesh& orig, double tol) {
    CHECK(im.idx.size() == orig.idx.size());
    if (im.idx.size() != orig.idx.size()) return;
    double worst = 0;
    for (size_t c = 0; c < orig.idx.size(); c++) {
        const float* a = &im.pos[(size_t)im.idx[c] * 3];
        const float* b = &orig.pos[(size_t)orig.idx[c] * 3];
        for (int k = 0; k < 3; k++) worst = std::max(worst, (double)std::fabs(a[k] - b[k]));
    }
    CHECK_NEAR(worst, 0.0, tol);
}

static const ExportItem* find_item(const std::vector<ExportItem>& items, const std::string& name) {
    for (auto& it : items)
        if (it.name == name) return &it;
    return nullptr;
}

static void check_sidecar(const ModelExportResult& res, const std::string& fmt, size_t nItems) {
    CHECK(!res.sidecarPath.empty() && file_exists(res.sidecarPath));
    Json j;
    std::string e;
    CHECK(Json::parse(read_text(res.sidecarPath), j, &e));
    CHECK(j.get("format").asString() == fmt);
    CHECK(j.get("inputHash").asString() == res.inputHash);
    CHECK(j.get("items").size() == nItems);
    CHECK(j.get("version").isString());
    std::string t = read_text(res.sidecarPath);
    CHECK(t.find("date") == std::string::npos && t.find("Date") == std::string::npos);
}

static int test_model_format(ModelFormat f) {
    auto items = sample_items();
    std::string ext = model_format_name(f);
    ModelExportOptions o;
    o.format = f;
    o.path = outp(std::string("model_") + ext + "." + ext);
    o.sceneName = "test scene";
    std::string rep, err;
    ModelExportResult res;
    if (!export_models(items, o, &rep, &err, &res)) {
        std::printf("export failed: %s\n", err.c_str());
        return 1;
    }
    std::printf("%s", rep.c_str());
    check_sidecar(res, ext, items.size());
    CHECK(res.items.size() == 3);
    // topology report
    for (auto& r : res.items) {
        if (r.name == "bone") {
            CHECK(r.watertight());
            CHECK(r.euler == 2);
            CHECK(r.components == 1);
            CHECK(r.boundaryEdges == 0);
            CHECK_NEAR(r.volumeMm3, 4.0 / 3.0 * M_PI * 8000.0, 4.0 / 3.0 * M_PI * 8000.0 * 0.05);
        } else if (r.name == "soft_tissue") {
            CHECK(r.watertight());
            CHECK_NEAR(r.volumeMm3, 30.0 * 25.0 * 50.0, 1e-3);
            CHECK_NEAR(r.areaMm2, 2 * (30.0 * 25 + 30.0 * 50 + 25.0 * 50), 1e-3);
            CHECK(r.euler == 2);
        } else if (r.name == "open_cup") {
            CHECK(!r.watertight());
            CHECK(r.boundaryEdges == 4);
            CHECK(r.nonManifoldEdges == 0);
            CHECK(r.euler == 1);
        }
    }
    std::vector<std::string> files;
    if (f == ModelFormat::STL) {
        for (auto& it : items) files.push_back(g_out + "/model_stl_" + it.name + ".stl");
    } else {
        files.push_back(o.path);
    }
    std::vector<ImportedItem> got;
    for (auto& fp : files) {
        ImportedModel m;
        if (!read_model_file(fp, m, &err)) {
            std::printf("read failed %s: %s\n", fp.c_str(), err.c_str());
            return 1;
        }
        if (f == ModelFormat::GLB || f == ModelFormat::GLTF) {
            CHECK(m.units == "m");
            CHECK(m.sceneName == "test scene");
            CHECK(m.alphaModes.size() == 3);
            for (size_t i = 0; i < m.items.size(); i++) {
                CHECK(m.doubleSided[i]);
                CHECK(m.alphaModes[i] == (m.items[i].rgba[3] < 255 ? "BLEND" : "OPAQUE"));
            }
            // glTF frame: +Y up = superior. bone centre z_lps = 101 mm -> y = 0.101 m
            double sy = 0;
            for (size_t v = 1; v < m.items[0].pos.size(); v += 3) sy += m.items[0].pos[v];
            CHECK_NEAR(sy / (m.items[0].pos.size() / 3), 0.101, 1e-3);
        } else {
            CHECK(m.units == "mm");
            CHECK(m.frame == "RAS");
        }
        if (f == ModelFormat::ThreeMF) CHECK(m.sceneName == "test scene");
        std::vector<ImportedItem> before = m.items;
        CHECK(imported_to_lps_mm(m, &err));
        for (auto& it : m.items) got.push_back(it);
    }
    CHECK(got.size() == 3);
    for (auto& im : got) {
        const ExportItem* ref = find_item(items, im.name);
        CHECK(ref != nullptr);
        if (!ref) { std::printf("unexpected item name '%s'\n", im.name.c_str()); continue; }
        compare_geometry(im, ref->mesh, f == ModelFormat::GLB || f == ModelFormat::GLTF ? 2e-4 : 1e-4);
        CHECK(im.hasColor);
        if (f == ModelFormat::STL) {
            for (int k = 0; k < 3; k++) CHECK(im.rgba[k] == (ref->rgba[k] & 0xF8));
        } else if (f == ModelFormat::OBJ) {
            for (int k = 0; k < 4; k++) CHECK(std::abs(im.rgba[k] - ref->rgba[k]) <= 1);
        } else {
            for (int k = 0; k < 4; k++) CHECK(im.rgba[k] == ref->rgba[k]);
        }
        if (f != ModelFormat::STL) CHECK(im.label == ref->label);
    }
    if (f == ModelFormat::ThreeMF) {
        if (have_tool("python3")) {
            int rc = 0;
            std::string r = run_cmd("python3 -I -c \"import zipfile,sys; z=zipfile.ZipFile(sys.argv[1]); "
                                    "print(z.testzip()); print(sorted(z.namelist()))\" '" + o.path + "' 2>&1", &rc);
            std::printf("python zipfile: %s", r.c_str());
            CHECK(rc == 0);
            CHECK(r.find("None") == 0);
            CHECK(r.find("3D/3dmodel.model") != std::string::npos);
        }
        if (have_tool("unzip")) {
            int rc = 0;
            std::string r = run_cmd("unzip -t '" + o.path + "' 2>&1", &rc);
            CHECK(rc == 0);
            CHECK(r.find("No errors") != std::string::npos);
        }
        std::vector<ZipEntryIn> z;
        CHECK(zip_read(o.path, z, &err));
        std::string model;
        for (auto& e : z)
            if (e.name == "3D/3dmodel.model") model.assign(e.data.begin(), e.data.end());
        CHECK(model.find("unit=\"millimeter\"") != std::string::npos);
        CHECK(model.find("displaycolor=\"#E6DCC8\"") != std::string::npos);
        CHECK(model.find("displaycolor=\"#C8503C80\"") != std::string::npos);
        CHECK(model.find("type=\"model\"") != std::string::npos);
    }
    if (f == ModelFormat::GLTF) CHECK(file_exists(g_out + "/model_gltf.bin"));
    if (f == ModelFormat::OBJ) {
        std::string mtl = read_text(g_out + "/model_obj.mtl");
        CHECK(mtl.find("newmtl mat_soft_tissue") != std::string::npos);
        CHECK(mtl.find("d 0.501961") != std::string::npos);
    }
    return 0;
}

static int test_model_variants() {
    auto items = sample_items();
    std::string err;
    // merged STL
    {
        ModelExportOptions o;
        o.format = ModelFormat::STL;
        o.mergeStl = true;
        o.path = outp("merged.stl");
        ModelExportResult res;
        CHECK(export_models(items, o, nullptr, &err, &res));
        ImportedModel m;
        CHECK(read_model_file(o.path, m, &err));
        CHECK(m.items.size() == 1);
        size_t tris = 0;
        for (auto& it : items) tris += it.mesh.triangleCount();
        CHECK(m.items[0].idx.size() == tris * 3);
        std::set<int> cols;
        for (size_t t = 0; t < m.items[0].faceRgb.size(); t += 3)
            cols.insert(m.items[0].faceRgb[t] << 16 | m.items[0].faceRgb[t + 1] << 8 | m.items[0].faceRgb[t + 2]);
        CHECK(cols.size() == 3);
        CHECK(res.files.size() == 2);  // stl + sidecar
    }
    // PLY per item, metres, LPS, no label property, no normals
    {
        ModelExportOptions o;
        o.format = ModelFormat::PLY;
        o.plySingleFile = false;
        o.plyLabel = false;
        o.normals = false;
        o.units = ModelUnits::Meter;
        o.frame = ModelFrame::LPS;
        o.path = outp("peritem.ply");
        ModelExportResult res;
        CHECK(export_models(items, o, nullptr, &err, &res));
        CHECK(res.files.size() == 4);
        for (auto& it : items) {
            ImportedModel m;
            CHECK(read_model_file(g_out + "/peritem_" + it.name + ".ply", m, &err));
            CHECK(m.units == "m" && m.frame == "LPS");
            CHECK(m.items.size() == 1);
            CHECK(m.items[0].name == it.name);
            CHECK(m.items[0].label == it.label);  // from the object comment
            // raw coordinates are LPS metres
            CHECK_NEAR(m.items[0].pos[0], it.mesh.pos[0] * 0.001, 1e-7);
            CHECK(imported_to_lps_mm(m, &err));
            compare_geometry(m.items[0], it.mesh, 1e-3);
        }
    }
    // 3MF in metres
    {
        ModelExportOptions o;
        o.format = ModelFormat::ThreeMF;
        o.units = ModelUnits::Meter;
        o.path = outp("metres.3mf");
        CHECK(export_models(items, o, nullptr, &err));
        ImportedModel m;
        CHECK(read_model_file(o.path, m, &err));
        CHECK(m.units == "m");
        CHECK(imported_to_lps_mm(m, &err));
        compare_geometry(m.items[0], items[0].mesh, 1e-3);
    }
    // smoothing + decimation
    {
        ModelExportOptions o;
        o.format = ModelFormat::GLB;
        o.path = outp("decimated.glb");
        o.decimateFraction = 0.25f;
        o.smoothIterations = 3;
        ModelExportResult res;
        std::vector<ExportItem> one(items.begin(), items.begin() + 1);
        CHECK(export_models(one, o, nullptr, &err, &res));
        CHECK(res.items.size() == 1);
        CHECK(res.items[0].triangles < one[0].mesh.triangleCount() / 2);
        CHECK(res.items[0].triangles > 0);
        ImportedModel m;
        CHECK(read_model_file(o.path, m, &err));
        CHECK(m.items.size() == 1 && m.items[0].idx.size() / 3 == res.items[0].triangles);
        Json j;
        CHECK(Json::parse(read_text(res.sidecarPath), j));
        CHECK(j.get("options").get("decimateFraction").asNumber() == 0.25);
        CHECK(j.get("items").at(0).get("inputTriangles").asInt() == (int)one[0].mesh.triangleCount());
    }
    // hash: deterministic, sensitive to geometry
    {
        ModelExportOptions o;
        o.format = ModelFormat::STL;
        o.mergeStl = true;
        o.path = outp("hash.stl");
        ModelExportResult a, b, c;
        CHECK(export_models(items, o, nullptr, &err, &a));
        CHECK(export_models(items, o, nullptr, &err, &b));
        CHECK(a.inputHash == b.inputHash);
        auto it2 = items;
        it2[0].mesh.pos[0] += 0.5f;
        CHECK(export_models(it2, o, nullptr, &err, &c));
        CHECK(a.inputHash != c.inputHash);
    }
    // errors
    {
        ModelExportOptions o;
        o.path = outp("bad.glb");
        auto bad = items;
        bad[0].mesh.idx[0] = 999999;
        CHECK(!export_models(bad, o, nullptr, &err));
        CHECK(!export_models({}, o, nullptr, &err));
        ImportedModel m;
        CHECK(!read_model_file(outp("does_not_exist.3mf"), m, &err));
    }
    // ZIP: roundtrip with stored + deflated entries and CRC corruption detection
    {
        std::vector<ZipEntryIn> z(2);
        z[0].name = "a.txt";
        std::string big(5000, 'x');
        z[0].data.assign(big.begin(), big.end());
        z[1].name = "dir/b.bin";
        for (int i = 0; i < 7; i++) z[1].data.push_back((uint8_t)(i * 37));
        std::string p = outp("t.zip");
        CHECK(zip_write(p, z, &err));
        std::vector<ZipEntryIn> r;
        CHECK(zip_read(p, r, &err));
        CHECK(r.size() == 2 && r[0].data == z[0].data && r[1].data == z[1].data && r[1].name == "dir/b.bin");
        std::string bytes = read_text(p);
        size_t at = bytes.find("dir/b.bin") + 9;  // data of the stored entry follows its local name
        bytes[at] ^= 0x55;
        std::ofstream(outp("t_bad.zip"), std::ios::binary) << bytes;
        CHECK(!zip_read(outp("t_bad.zip"), r, &err));
        CHECK(err.find("CRC") != std::string::npos);
    }
    return 0;
}

// Optional: import the GLB / OBJ / STL / PLY into Blender headless when available.
static int test_model_blender() {
    if (!have_tool("blender") || std::getenv("DV_SKIP_BLENDER")) return 77;
    auto items = sample_items();
    std::string err;
    std::string py = outp("blender_check.py");
    std::ofstream(py) << "import bpy, sys\n"
                         "p = sys.argv[-1]\n"
                         "bpy.ops.wm.read_factory_settings(use_empty=True)\n"
                         "if p.endswith('.glb'): bpy.ops.import_scene.gltf(filepath=p)\n"
                         "elif p.endswith('.obj'): bpy.ops.import_scene.obj(filepath=p, axis_forward='Y', axis_up='Z')\n"
                         "elif p.endswith('.stl'): bpy.ops.import_mesh.stl(filepath=p, axis_forward='Y', axis_up='Z')\n"
                         "elif p.endswith('.ply'): bpy.ops.import_mesh.ply(filepath=p)\n"
                         "for o in sorted(bpy.data.objects, key=lambda o: o.name):\n"
                         "    if o.type == 'MESH':\n"
                         "        m = o.data\n"
                         "        z = sum((o.matrix_world @ v.co).z for v in m.vertices) / len(m.vertices)\n"
                         "        print('OBJ', o.name, len(m.polygons), '%.4f' % z)\n";
    struct Case { ModelFormat f; std::string file; std::vector<std::string> expect; };
    // glTF is metres (+Y up converted to Blender +Z up); OBJ/STL/PLY are RAS mm (1 mm = 1 unit)
    std::vector<Case> cases = {
        {ModelFormat::GLB, "blender.glb", {"OBJ bone 512 0.1010", "OBJ soft_tissue 12 0.1050", "OBJ open_cup 10 0.0650"}},
        {ModelFormat::OBJ, "blender.obj", {"OBJ bone 512 101.0000", "OBJ soft_tissue 12 105.0000", "OBJ open_cup 10 65.0000"}},
        {ModelFormat::STL, "blender.stl", {"OBJ blender 534 100.0657"}},
        {ModelFormat::PLY, "blender.ply", {"OBJ blender 534 100.0657"}},
    };
    for (auto& c : cases) {
        ModelExportOptions o;
        o.format = c.f;
        o.mergeStl = true;
        o.path = outp(c.file);
        CHECK(export_models(items, o, nullptr, &err));
        int rc = 0;
        std::string r = run_cmd("blender -b --factory-startup --python '" + py + "' -- '" + o.path + "' 2>&1", &rc);
        if (rc != 0 || r.find("OBJ ") == std::string::npos) {
            std::printf("blender unusable here (rc %d); skipping\n", rc);
            return 77;
        }
        for (auto& e : c.expect) {
            bool ok = r.find(e) != std::string::npos;
            if (!ok) std::printf("blender %s: missing '%s'\n", c.file.c_str(), e.c_str());
            CHECK(ok);
        }
        if (g_fail) std::printf("%s\n", r.c_str());
    }
    return 0;
}

// ===================================================================== images
static Image pattern(PixelFormat f, int w, int h, unsigned seed) {
    Image img(w, h, f);
    unsigned s = seed;
    auto rnd = [&]() { s = s * 1664525u + 1013904223u; return s >> 8; };
    if (f == PixelFormat::Gray16)
        for (size_t i = 0; i < img.data16.size(); i++) img.data16[i] = (uint16_t)((i % w) * 997 + (i / w) * 31 + (rnd() & 255));
    else
        for (size_t i = 0; i < img.data8.size(); i++) img.data8[i] = (uint8_t)((i * 7 + (i / (w * 3)) * 3) ^ (rnd() & 15));
    return img;
}

static bool same_pixels(const Image& a, const Image& b) {
    return a.w == b.w && a.h == b.h && a.format == b.format && a.data8 == b.data8 && a.data16 == b.data16;
}

static int test_image_png() {
    PixelFormat fs[4] = {PixelFormat::Gray8, PixelFormat::Gray16, PixelFormat::RGB8, PixelFormat::RGBA8};
    for (PixelFormat f : fs) {
        Image img = pattern(f, 97, 61, 3);
        ImageWriteOptions o;
        o.pixelSizeMmX = 0.25;
        o.pixelSizeMmY = 0.5;
        o.description = "test slice axial";
        std::string p = outp(std::string("img_") + pixel_format_name(f) + ".png");
        std::string err;
        CHECK(write_image(p, img, o, &err));
        Image r;
        ImageMeta m;
        CHECK(read_image(p, r, &m, &err));
        CHECK(same_pixels(img, r));
        CHECK_NEAR(m.pixelSizeMmX, 0.25, 1e-6);
        CHECK_NEAR(m.pixelSizeMmY, 0.5, 1e-6);
        CHECK(m.description == "test slice axial");
        CHECK(m.bitsPerSample == (f == PixelFormat::Gray16 ? 16 : 8));
        if (have_tool("identify")) {
            std::string id = run_cmd("identify -format '%w %h %z %[channels]' '" + p + "' 2>&1");
            std::printf("identify %s: %s\n", pixel_format_name(f), id.c_str());
            CHECK(id.find("97 61 " + std::string(f == PixelFormat::Gray16 ? "16" : "8")) == 0);
        }
    }
    return 0;
}

static double psnr(const Image& a, const Image& b) {
    double se = 0;
    for (size_t i = 0; i < a.data8.size(); i++) se += (a.data8[i] - b.data8[i]) * (double)(a.data8[i] - b.data8[i]);
    se /= a.data8.size();
    return se == 0 ? 99 : 10 * std::log10(255.0 * 255.0 / se);
}

static int test_image_jpeg() {
    std::string err;
    for (PixelFormat f : {PixelFormat::Gray8, PixelFormat::RGB8}) {
        Image img(128, 96, f);
        int c = img.channels();
        for (int y = 0; y < img.h; y++)
            for (int x = 0; x < img.w; x++)
                for (int k = 0; k < c; k++) img.px(x, y)[k] = (uint8_t)(128 + 100 * std::sin(x * 0.05 + k) * std::cos(y * 0.04));
        std::string p = outp(std::string("img_") + pixel_format_name(f) + ".jpg");
        ImageWriteOptions o;
        o.jpegQuality = 95;
        CHECK(write_image(p, img, o, &err));
        Image r;
        CHECK(read_image(p, r, nullptr, &err));
        // stb_image_write always stores YCbCr; a gray image comes back as neutral RGB
        CHECK(r.w == 128 && r.h == 96 && r.format == PixelFormat::RGB8);
        if (f == PixelFormat::Gray8) r = to_gray8(r);
        double q = psnr(img, r);
        std::printf("jpeg %s psnr %.1f dB\n", pixel_format_name(f), q);
        CHECK(q > 38);
        o.jpegQuality = 20;
        CHECK(write_image(outp("img_q20.jpg"), img, o, &err));
        CHECK(read_text(outp("img_q20.jpg")).size() < read_text(p).size());
    }
    // RGBA is flattened on the background colour; Gray16 reduced to 8 bits
    Image rgba(16, 16, PixelFormat::RGBA8);
    uint8_t half[4] = {255, 0, 0, 128};
    rgba.fill(half);
    ImageWriteOptions o;
    o.flatten[2] = 255;
    CHECK(write_image(outp("img_rgba.jpg"), rgba, o, &err));
    Image r;
    CHECK(read_image(outp("img_rgba.jpg"), r, nullptr, &err));
    CHECK(r.format == PixelFormat::RGB8);
    CHECK(std::abs(r.px(8, 8)[0] - 128) < 6 && std::abs(r.px(8, 8)[2] - 127) < 6);
    Image g16 = pattern(PixelFormat::Gray16, 32, 32, 9);
    CHECK(write_image(outp("img_g16.jpg"), g16, o, &err));
    CHECK(read_image(outp("img_g16.jpg"), r, nullptr, &err) && r.w == 32);
    return 0;
}

static int test_image_tiff() {
    PixelFormat fs[4] = {PixelFormat::Gray8, PixelFormat::Gray16, PixelFormat::RGB8, PixelFormat::RGBA8};
    std::string err;
    for (PixelFormat f : fs)
        for (TiffCompression c : {TiffCompression::None, TiffCompression::Deflate}) {
            Image img = pattern(f, 301, 257, 5);  // several strips
            ImageWriteOptions o;
            o.tiffCompression = c;
            o.pixelSizeMmX = o.pixelSizeMmY = 0.3125;
            o.description = "coronal slice 12 of 40";
            std::string p = outp(std::string("img_") + pixel_format_name(f) + (c == TiffCompression::None ? "_raw" : "_zip") + ".tif");
            CHECK(write_image(p, img, o, &err));
            Image r;
            ImageMeta m;
            if (!read_image(p, r, &m, &err)) { std::printf("tiff read: %s\n", err.c_str()); g_fail++; continue; }
            CHECK(same_pixels(img, r));
            CHECK_NEAR(m.pixelSizeMmX, 0.3125, 1e-9);
            CHECK_NEAR(m.pixelSizeMmY, 0.3125, 1e-9);
            CHECK(m.description == "coronal slice 12 of 40");
            CHECK(m.compression == (int)c);
            CHECK(m.software == "dicomviewer");
            if (have_tool("identify")) {
                std::string id = run_cmd("identify -verbose '" + p + "' 2>&1");
                bool okGeom = id.find("Geometry: 301x257") != std::string::npos;
                bool okDepth = id.find(f == PixelFormat::Gray16 ? "Depth: 16-bit" : "Depth: 8-bit") != std::string::npos;
                bool okRes = id.find("Resolution: 32x32") != std::string::npos && id.find("PixelsPerCentimeter") != std::string::npos;
                bool okComp = id.find(c == TiffCompression::None ? "Compression: None" : "Compression: Zip") != std::string::npos;
                bool okDesc = id.find("coronal slice 12 of 40") != std::string::npos;
                if (!(okGeom && okDepth && okRes && okComp && okDesc)) std::printf("%s\n", id.c_str());
                CHECK(okGeom && okDepth && okRes && okComp && okDesc);
                // pixel values as seen by ImageMagick: compare a checksum of the decoded image
                std::string a = run_cmd("convert '" + p + "' -endian MSB -depth " + (f == PixelFormat::Gray16 ? "16" : "8") +
                                        " " + (f == PixelFormat::RGBA8 ? "rgba" : f == PixelFormat::RGB8 ? "rgb" : "gray") + ":- | md5sum");
                std::string raw = outp("tmp.raw");
                {
                    std::ofstream rf(raw, std::ios::binary);
                    if (f == PixelFormat::Gray16)
                        for (uint16_t v : img.data16) { char b2[2] = {(char)(v >> 8), (char)(v & 255)}; rf.write(b2, 2); }
                    else
                        rf.write((const char*)img.data8.data(), (std::streamsize)img.data8.size());
                }
                std::string b = run_cmd("md5sum < '" + raw + "'");
                CHECK(a.substr(0, 32) == b.substr(0, 32));
            }
            if (have_tool("tiffinfo")) {
                int rc = 0;
                run_cmd("tiffinfo '" + p + "' >/dev/null 2>&1", &rc);
                CHECK(rc == 0);
            }
        }
    // no pixel size -> 72 dpi; corrupt data rejected
    Image g = pattern(PixelFormat::Gray8, 10, 10, 1);
    std::vector<uint8_t> enc;
    CHECK(encode_tiff(g, ImageWriteOptions(), enc, &err));
    Image r;
    ImageMeta m;
    CHECK(decode_tiff(enc.data(), enc.size(), r, &m, &err));
    CHECK_NEAR(m.pixelSizeMmX, 25.4 / 72, 1e-9);
    CHECK(!decode_tiff(enc.data(), 6, r, &m, &err));
    return 0;
}

// ===================================================================== annotations
static Rect ink_bbox(const Image& img, const Rect& region, std::function<bool(const uint8_t*)> isInk) {
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
    for (int y = std::max(0, region.y); y < std::min(img.h, region.y1()); y++)
        for (int x = std::max(0, region.x); x < std::min(img.w, region.x1()); x++)
            if (isInk(img.px(x, y))) { x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y); }
    if (x1 < 0) return Rect{0, 0, 0, 0};
    return Rect{x0, y0, x1 - x0 + 1, y1 - y0 + 1};
}

static Image gray_background(int w, int h, uint8_t v) {
    Image img(w, h, PixelFormat::RGBA8);
    uint8_t c[4] = {v, v, v, 255};
    img.fill(c);
    return img;
}

static void save(const Image& img, const std::string& name) {
    std::string err;
    if (!write_image(outp(name), img, ImageWriteOptions(), &err)) {
        std::printf("save %s: %s\n", name.c_str(), err.c_str());
        g_fail++;
    }
}

static int test_annot_text() {
    CHECK(annotate_font_ok());
    TextMetrics a = measure_text("Hello", 20), b = measure_text("Hello", 40);
    CHECK(a.width > 20 && b.width > a.width * 1.8 && b.width < a.width * 2.2);
    CHECK(a.lineHeight >= 20 && a.lineHeight <= 26);
    TextMetrics two = measure_text("a\nbb", 20);
    CHECK(two.lines == 2 && two.height == 2 * two.lineHeight);
    auto lines = wrap_text("the quick brown fox jumps over the lazy dog", 16, 80);
    CHECK(lines.size() >= 3);
    for (auto& l : lines) CHECK(measure_text(l, 16).width <= 80);
    // degree sign is a real glyph (differs from the '?' fallback)
    Image d1 = gray_background(60, 40, 0), d2 = gray_background(60, 40, 0);
    TextStyle ts;
    ts.sizePx = 24;
    draw_text(d1, 5, 5, "\xC2\xB0", ts);
    draw_text(d2, 5, 5, "?", ts);
    CHECK(d1.data8 != d2.data8);
    Rect inkDeg = ink_bbox(d1, Rect{0, 0, 60, 40}, [](const uint8_t* p) { return p[0] > 128; });
    CHECK(inkDeg.w > 3 && inkDeg.h > 3 && inkDeg.h < 14);  // small ring near the top
    // deterministic, anchored, transparent background gets straight-alpha text
    Image t1(200, 60, PixelFormat::RGBA8), t2(200, 60, PixelFormat::RGBA8);
    ts.color[0] = 255; ts.color[1] = 200; ts.color[2] = 0;
    Rect r1 = draw_text(t1, 100, 30, "Scale 45\xC2\xB0 tilt", ts, Anchor::Center);
    Rect r2 = draw_text(t2, 100, 30, "Scale 45\xC2\xB0 tilt", ts, Anchor::Center);
    CHECK(t1.data8 == t2.data8 && r1.x == r2.x && r1.y == r2.y);
    CHECK(std::abs(r1.x + r1.w / 2 - 100) <= 1 && std::abs(r1.y + r1.h / 2 - 30) <= 1);
    bool colorOk = true, anyFull = false;
    for (int y = 0; y < t1.h; y++)
        for (int x = 0; x < t1.w; x++) {
            const uint8_t* p = t1.px(x, y);
            if (p[3] == 0) continue;
            if (p[3] == 255) anyFull = true;
            if (p[0] != 255 || std::abs(p[1] - 200) > 1 || p[2] != 0) colorOk = false;  // straight colour exact
        }
    CHECK(colorOk && anyFull);
    // anti-aliasing: partial coverage exists
    int partial = 0;
    for (int i = 3; i < (int)t1.data8.size(); i += 4) partial += t1.data8[i] > 0 && t1.data8[i] < 255;
    CHECK(partial > 20);
    // halo
    Image h = gray_background(200, 60, 255);
    TextStyle hs;
    hs.sizePx = 28;
    hs.haloPx = 2;
    draw_text(h, 10, 10, "R", hs);
    Rect inkDark = ink_bbox(h, Rect{0, 0, 200, 60}, [](const uint8_t* p) { return p[0] < 100; });
    CHECK(inkDark.w > 0);
    save(t1, "text_transparent.png");
    return 0;
}

static int test_annot_legend() {
    std::vector<LegendEntry> e(4);
    const char* names[4] = {"Cortical bone", "Cancellous bone (marrow-like signal, long label wraps)", "Muscle", "Fat"};
    uint8_t cols[4][3] = {{240, 230, 200}, {200, 150, 90}, {190, 40, 40}, {240, 220, 60}};
    const char* vals[4] = {"12.4 cm3", "33.0 cm3", "", "-100..-30 HU"};
    for (int i = 0; i < 4; i++) {
        e[i].label = names[i];
        e[i].value = vals[i];
        for (int k = 0; k < 3; k++) e[i].color[k] = cols[i][k];
    }
    for (Corner c : {Corner::TopLeft, Corner::TopRight, Corner::BottomLeft, Corner::BottomRight, Corner::Explicit}) {
        Image img = gray_background(640, 480, 60);
        LegendStyle st;
        st.title = "Tissues";
        st.corner = c;
        st.x = 100;
        st.y = 50;
        st.fontPx = 18;
        LegendLayout L = draw_legend(img, e, st);
        CHECK(L.box.x >= 0 && L.box.y >= 0 && L.box.x1() <= img.w && L.box.y1() <= img.h);
        if (c == Corner::TopLeft) CHECK(L.box.x == st.margin && L.box.y == st.margin);
        if (c == Corner::BottomRight) CHECK(L.box.x1() == img.w - st.margin && L.box.y1() == img.h - st.margin);
        if (c == Corner::Explicit) CHECK(L.box.x == 100 && L.box.y == 50);
        CHECK(L.box.w <= (int)(img.w * 0.45) + 2);
        CHECK(L.lines[1].size() >= 2);  // the long label wrapped
        CHECK(L.swatches.size() == 4);
        for (int i = 0; i < 4; i++) {
            const Rect& s = L.swatches[i];
            CHECK(L.box.contains(s.x, s.y) && L.box.contains(s.x1() - 1, s.y1() - 1));
            const uint8_t* p = img.px(s.x + s.w / 2, s.y + s.h / 2);
            CHECK(p[0] == cols[i][0] && p[1] == cols[i][1] && p[2] == cols[i][2]);
            if (i) CHECK(s.y >= L.swatches[i - 1].y1());
        }
        // background darkened inside the box (opacity 0.6 of black over 60 -> 24), untouched outside
        int bx = L.box.x + L.box.w - 3, by = L.box.y + L.box.h - 3;
        CHECK(std::abs(img.px(bx, by)[0] - 24) <= 1);
        if (c == Corner::TopLeft) {
            CHECK(img.px(img.w - 1, img.h - 1)[0] == 60);
            save(img, "legend_tl.png");
        }
        if (c == Corner::BottomRight) save(img, "legend_br.png");
    }
    // transparent canvas: legend box becomes semi-transparent black
    Image tr(480, 360, PixelFormat::RGBA8);
    LegendStyle st;
    st.border = false;
    LegendLayout L = draw_legend(tr, e, st);
    CHECK(L.box.y1() <= tr.h && std::abs(tr.px(L.box.x + 2, L.box.y1() - 2)[3] - 153) <= 1);
    save(tr, "legend_transparent.png");
    return 0;
}

static int test_annot_scalebar() {
    CHECK_NEAR(nice_scale_length_mm(0.5, 512, 0.2), 50, 1e-9);   // target 51.2 mm
    CHECK_NEAR(nice_scale_length_mm(0.1, 1000, 0.2), 20, 1e-9);  // target 20 mm
    CHECK_NEAR(nice_scale_length_mm(0.03, 400, 0.2), 2, 1e-9);   // target 2.4 mm
    CHECK_NEAR(nice_scale_length_mm(0.7, 512, 0.2), 100, 1e-9);  // target 71.7 -> 100 (log closer than 50)
    CHECK_NEAR(nice_scale_length_mm(0.002, 300, 0.2), 0.1, 1e-12);
    CHECK(scale_label(50) == "5 cm");
    CHECK(scale_label(5) == "5 mm");
    CHECK(scale_label(0.5) == "0.5 mm");
    CHECK(scale_label(10) == "1 cm");
    CHECK(scale_label(200) == "20 cm");
    double mmpps[] = {0.37, 0.5, 0.9765625, 1.3, 0.1, 2.7};
    int n = 0;
    for (double mmpp : mmpps) {
        for (Corner c : {Corner::BottomLeft, Corner::BottomRight, Corner::TopLeft}) {
            Image img = gray_background(512, 384, 40);
            ScaleBarStyle st;
            st.corner = c;
            ScaleBarInfo s = draw_scale_bar(img, mmpp, st);
            double want = s.lengthMm / mmpp;
            CHECK(std::fabs(s.lengthPx - want) <= 1.0);
            // count white pixels along the middle row of the bar
            int y = s.barY0 + s.barThickness / 2, count = 0, first = -1;
            for (int x = 0; x < img.w; x++) {
                const uint8_t* p = img.px(x, y);
                if (p[0] == 255 && p[1] == 255 && p[2] == 255) { count++; if (first < 0) first = x; }
            }
            CHECK(std::fabs(count - want) <= 1.0);
            CHECK(first == s.barX0);
            CHECK(s.box.x >= 0 && s.box.y >= 0 && s.box.x1() <= img.w && s.box.y1() <= img.h);
            // halo pixels just outside the bar ends are darker than the background
            CHECK(img.px(s.barX0 - 1, y)[0] < 40);
            if (c == Corner::BottomRight) CHECK(s.barX0 + s.lengthPx == img.w - st.margin);
            if (n++ == 0) save(img, "scalebar.png");
        }
    }
    return 0;
}

// Compare the ink of a rendered string in a region with a reference rendering of `s`.
static bool letters_match(const Image& img, const Rect& region, const std::string& s, const OrientationLabelStyle& st) {
    auto ink = [](const uint8_t* p) { return p[0] > 200 && p[1] > 200 && p[2] < 160; };  // yellow text
    Rect a = ink_bbox(img, region, ink);
    Image ref = gray_background(200, 100, 0);
    TextStyle ts;
    ts.sizePx = st.fontPx;
    std::memcpy(ts.color, st.color, 4);
    ts.haloPx = st.haloPx;
    std::memcpy(ts.haloColor, st.haloColor, 4);
    draw_text(ref, 20, 20, s, ts);
    Rect b = ink_bbox(ref, Rect{0, 0, 200, 100}, ink);
    if (a.w != b.w || a.h != b.h || a.w == 0) return false;
    for (int y = 0; y < a.h; y++)
        for (int x = 0; x < a.w; x++)
            if (ink(img.px(a.x + x, a.y + y)) != ink(ref.px(b.x + x, b.y + y))) return false;
    return true;
}

static int test_annot_orientation() {
    CHECK(patient_direction_letters(Vec3(1, 0, 0)) == "L");
    CHECK(patient_direction_letters(Vec3(-1, 0, 0)) == "R");
    CHECK(patient_direction_letters(Vec3(0, -1, 0)) == "A");
    CHECK(patient_direction_letters(Vec3(0, 1, 0)) == "P");
    CHECK(patient_direction_letters(Vec3(0, 0, 1)) == "S");
    CHECK(patient_direction_letters(Vec3(0, 0, -1)) == "I");
    CHECK(patient_direction_letters(Vec3(-1, -1, 0)) == "RA");
    CHECK(patient_direction_letters(Vec3(-0.3, -1, 0)) == "A");
    CHECK(patient_direction_letters(Vec3(0.2, 0.5, 1)) == "SP");
    struct View { const char* name; Vec3 r, u; const char *L, *R, *T, *B; };
    // radiological conventions (render.h): axial viewed from the feet, coronal from the front,
    // sagittal with anterior on the left
    View views[3] = {{"axial", Vec3(1, 0, 0), Vec3(0, -1, 0), "R", "L", "A", "P"},
                     {"coronal", Vec3(1, 0, 0), Vec3(0, 0, 1), "R", "L", "S", "I"},
                     {"sagittal", Vec3(0, 1, 0), Vec3(0, 0, 1), "A", "P", "S", "I"}};
    for (auto& v : views) {
        OrientationLetters o = orientation_letters(v.r, v.u);
        CHECK(o.left == v.L && o.right == v.R && o.top == v.T && o.bottom == v.B);
        Image img = gray_background(400, 300, 0);
        OrientationLabelStyle st;
        std::vector<Rect> rects;
        OrientationLetters d = draw_orientation_labels(img, v.r, v.u, st, &rects);
        CHECK(d.left == v.L && rects.size() == 4);
        CHECK(letters_match(img, Rect{0, 100, 60, 100}, v.L, st));
        CHECK(letters_match(img, Rect{340, 100, 60, 100}, v.R, st));
        CHECK(letters_match(img, Rect{150, 0, 100, 60}, v.T, st));
        CHECK(letters_match(img, Rect{150, 240, 100, 60}, v.B, st));
        CHECK(!letters_match(img, Rect{0, 100, 60, 100}, v.R, st));  // sanity: wrong letter does not match
        save(img, std::string("orient_") + v.name + ".png");
    }
    // oblique: axial rotated 45 degrees in-plane
    double s = std::sqrt(0.5);
    OrientationLetters o = orientation_letters(Vec3(s, -s, 0), Vec3(-s, -s, 0));
    CHECK(o.right == "LA" && o.left == "RP" && o.top == "RA" && o.bottom == "LP");
    return 0;
}

static int test_annot_cube() {
    // anterior 3D view: looking at the face; screen right = patient left, up = superior
    ViewRotation front = view_rotation(Vec3(1, 0, 0), Vec3(0, 0, 1));
    auto vis = orientation_cube_visible_faces(front);
    CHECK(vis.size() == 1 && vis[0] == "A");
    // oblique: from anterior-left-superior
    Vec3 eyeDir = Vec3(1, -1, 1).normalized();   // toward the viewer
    Vec3 up0(0, 0, 1);
    Vec3 r = up0.cross(eyeDir).normalized();      // screen right = up x back
    Vec3 u = eyeDir.cross(r);
    ViewRotation obl = view_rotation(r, u);
    auto v2 = orientation_cube_visible_faces(obl);
    CHECK(v2.size() == 3);
    std::set<std::string> vs(v2.begin(), v2.end());
    CHECK(vs.count("A") && vs.count("L") && vs.count("S"));
    OrientationCubeStyle st;
    Image img = gray_background(300, 300, 20);
    Rect sq = draw_orientation_cube(img, front, st);
    CHECK(sq.x1() == 300 - st.margin && sq.y1() == 300 - st.margin);
    // the A face fills the centre: AP colour (green dominant) away from the letter strokes
    const uint8_t* p = img.px(sq.x + sq.w / 2, sq.y + sq.h / 2 - sq.h / 5);
    CHECK(p[1] > p[0] + 30 && p[1] > p[2] + 30);
    // letter pixels (white) exist inside the face
    Rect ink = ink_bbox(img, sq, [](const uint8_t* q) { return q[0] > 220 && q[1] > 220 && q[2] > 220; });
    CHECK(ink.w > 5 && ink.h > 5);
    save(img, "cube_front.png");
    Image img2 = gray_background(300, 300, 20);
    st.corner = Corner::TopLeft;
    st.sizePx = 160;
    draw_orientation_cube(img2, obl, st);
    // three different face colours present
    bool red = false, green = false, blue = false;
    for (int y = 0; y < 180; y++)
        for (int x = 0; x < 180; x++) {
            const uint8_t* q = img2.px(x, y);
            if (q[0] > q[1] + 40 && q[0] > q[2] + 40) red = true;
            if (q[1] > q[0] + 30 && q[1] > q[2] + 30) green = true;
            if (q[2] > q[0] + 40 && q[2] > q[1] + 20) blue = true;
        }
    CHECK(red && green && blue);
    save(img2, "cube_oblique.png");
    return 0;
}

static int test_annot_figure() {
    std::vector<FigurePanel> panels(4);
    const char* titles[4] = {"Axial", "Coronal", "Sagittal", "3D"};
    for (int i = 0; i < 4; i++) {
        panels[i].image = gray_background(i == 3 ? 300 : 200, i == 3 ? 300 : 160, (uint8_t)(60 + 40 * i));
        panels[i].title = titles[i];
        ScaleBarStyle sb;
        sb.fontPx = 12;
        draw_scale_bar(panels[i].image, 0.8, sb);
    }
    OrientationLabelStyle os;
    os.fontPx = 14;
    draw_orientation_labels(panels[0].image, Vec3(1, 0, 0), Vec3(0, -1, 0), os);
    FigureLayout L;
    L.rows = 2;
    L.cols = 2;
    L.figureTitle = "Figure 1";
    L.legend.resize(2);
    L.legend[0].label = "Bone";
    uint8_t cb[4] = {240, 230, 200, 255}, cm[4] = {190, 40, 40, 255};
    std::memcpy(L.legend[0].color, cb, 4);
    L.legend[1].label = "Muscle";
    std::memcpy(L.legend[1].color, cm, 4);
    L.legendStyle.title = "Key";
    Image out;
    FigureResult res;
    std::string err;
    CHECK(compose_figure(panels, L, out, &res, &err));
    CHECK(res.panelRects.size() == 4);
    CHECK(out.w > 2 * 300 + L.gapPx && out.h > 2 * 300);
    for (int i = 0; i < 4; i++) {
        const Rect& r = res.panelRects[i];
        CHECK(r.x >= 0 && r.y >= 0 && r.x1() <= out.w && r.y1() <= out.h);
        // fitted to the 300x300 cell keeping aspect
        if (i < 3) CHECK(r.w == 300 && r.h == 240);
        const uint8_t* p = out.px(r.x + r.w / 2, r.y + 5);
        CHECK(std::abs(p[0] - (60 + 40 * i)) <= 1);
        CHECK(res.titleRects[i].y1() <= r.y);
        for (int j = 0; j < i; j++) {  // no overlap
            const Rect& q = res.panelRects[j];
            CHECK(r.x >= q.x1() || q.x >= r.x1() || r.y >= q.y1() || q.y >= r.y1());
        }
    }
    CHECK(res.legendBox.x >= res.panelRects[1].x1());
    CHECK(res.legendBox.x1() <= out.w);
    save(out, "figure_2x2.png");
    // transparent background, auto grid, legend at the bottom
    L.rows = L.cols = 0;
    L.background[3] = 0;
    L.legendPlacement = LegendPlacement::Bottom;
    panels.resize(3);
    CHECK(compose_figure(panels, L, out, &res, &err));
    CHECK(out.px(1, 1)[3] == 0);
    CHECK(res.legendBox.y >= res.panelRects[2].y1());
    save(out, "figure_transparent.png");
    CHECK(!compose_figure({}, L, out, &res, &err));
    // composite sample: everything on one image
    Image all = gray_background(640, 480, 30);
    for (int y = 0; y < 480; y++)
        for (int x = 0; x < 640; x++) {
            double rr = std::hypot(x - 320.0, (y - 240.0) * 1.2);
            uint8_t v = (uint8_t)(rr < 180 ? 90 + 60 * std::cos(rr / 18) : 15);
            uint8_t c[4] = {v, v, v, 255};
            std::memcpy(all.px(x, y), c, 4);
        }
    std::vector<LegendEntry> e = L.legend;
    e[0].value = "41.2 cm3";
    e[1].value = "-29..150 HU";
    LegendStyle ls;
    ls.title = "Tissue key";
    draw_legend(all, e, ls);
    draw_scale_bar(all, 0.45, ScaleBarStyle());
    draw_orientation_labels(all, Vec3(1, 0, 0), Vec3(0, -1, 0), OrientationLabelStyle());
    OrientationCubeStyle cs;
    Vec3 back = Vec3(1, -1, 1).normalized(), rgt = Vec3(0, 0, 1).cross(back).normalized();
    draw_orientation_cube(all, view_rotation(rgt, back.cross(rgt)), cs);
    TextStyle ts;
    ts.sizePx = 18;
    ts.haloPx = 1.5f;
    draw_text(all, 12, 12, "W 400 / L 40  tilt 12\xC2\xB0", ts);
    save(all, "all_annotations.png");
    return 0;
}

// ===================================================================== volume rendering
static VolumeF cube_volume(int n, double sp, float v) {
    VolumeF vol(n, n, n, v);
    vol.ijk2lps = Mat4::identity();
    for (int a = 0; a < 3; a++) vol.ijk2lps.m[a][a] = sp;
    return vol;
}

// Camera looking along +z (from the feet) with pixel centres on voxel centres for a
// 1 mm grid of n voxels and an n x n image.
static VRCamera axial_cam(int n, double sp = 1.0) {
    VRCamera c;
    double ctr = (n - 1) / 2.0 * sp;
    c.target = Vec3(ctr, ctr, ctr);
    c.eye = Vec3(ctr, ctr, -1000);
    c.up = Vec3(0, -1, 0);
    c.orthoHeightMm = n * sp;
    return c;
}

static int test_vr_slab() {
    // homogeneous volume: n samples along a ray -> alpha = 1 - (1 - a)^n
    int n = 40;
    double sp = 0.8;
    VolumeF vol = cube_volume(n, sp, 100.f);
    TransferFunction tf;
    tf.mode = VRMode::Intensity;
    tf.shading = false;
    tf.intensity.opacityLo = 50;
    tf.intensity.opacityHi = 50;  // step: constant opacity above 50
    tf.intensity.opacityMax = 0.03f;
    tf.intensity.windowCenter = 50;
    tf.intensity.windowWidth = 1;  // colour = white for v >= 50.5
    VROptions o;
    o.width = o.height = 16;
    o.stepVoxels = 0.5;
    o.jitter = false;
    tf.opacityUnitMm = (float)(o.stepVoxels * sp);  // opacity per step
    VRCamera cam = axial_cam(n, sp);
    Image img;
    std::string err;
    CHECK(render_volume(&vol, nullptr, tf, cam, o, img, &err));
    double steps = n / o.stepVoxels;  // path length n*sp / (step*sp)
    double want = 1 - std::pow(1 - 0.03, steps);
    CHECK_NEAR(img.px(8, 8)[3] / 255.0, want, 0.6 / 255);
    CHECK(img.px(8, 8)[0] == 255);
    // jittered start partitions the same path: identical opacity
    o.jitter = true;
    CHECK(render_volume(&vol, nullptr, tf, cam, o, img, &err));
    CHECK_NEAR(img.px(3, 11)[3] / 255.0, want, 0.6 / 255);
    // opacity unit independent of the step: half the step, same result
    o.stepVoxels = 0.25;
    CHECK(render_volume(&vol, nullptr, tf, cam, o, img, &err));
    CHECK_NEAR(img.px(5, 5)[3] / 255.0, want, 0.6 / 255);
    // opaque background: colour composited over it
    o.background[0] = 0; o.background[1] = 0; o.background[2] = 255; o.background[3] = 255;
    CHECK(render_volume(&vol, nullptr, tf, cam, o, img, &err));
    CHECK(img.px(8, 8)[3] == 255);
    CHECK_NEAR(img.px(8, 8)[2], 255, 1);
    CHECK_NEAR(img.px(8, 8)[0], want * 255, 1);
    // oblique ray through the slab: path length from the geometry
    VROptions o2;
    o2.width = o2.height = 8;
    o2.jitter = false;
    VRCamera c2 = cam;
    double ang = 30 * M_PI / 180;
    Vec3 ctr = cam.target;
    c2.eye = ctr - Vec3(std::sin(ang), 0, std::cos(ang)) * 1000.0;
    c2.orthoHeightMm = 2;  // all rays near the centre
    tf.opacityUnitMm = 1.0f;
    CHECK(render_volume(&vol, nullptr, tf, c2, o2, img, &err));
    double L = n * sp / std::cos(ang);
    CHECK_NEAR(img.px(4, 4)[3] / 255.0, 1 - std::pow(1 - 0.03, L), 0.6 / 255);
    return 0;
}

static int test_vr_mip() {
    int n = 48;
    VolumeF vol = cube_volume(n, 1.0, 0.f);
    for (int k = 0; k < n; k++)
        for (int j = 0; j < n; j++)
            for (int i = 0; i < n; i++) vol.at(i, j, k) = (float)(10 * i + ((k * 7 + j * 3) % n));
    TransferFunction tf;
    CHECK(tf_preset("ct_mip", tf));
    tf.intensity.windowCenter = 255;
    tf.intensity.windowWidth = 510;  // value v -> gray v/2
    VROptions o;
    o.width = o.height = n;
    o.jitter = false;
    o.stepVoxels = 0.5;
    Image img;
    std::string err;
    CHECK(render_volume(&vol, nullptr, tf, axial_cam(n), o, img, &err));
    int bad = 0;
    for (int py = 0; py < n; py++)
        for (int px = 0; px < n; px++) {
            // pixel (px, py) -> voxel column (i = px, j = py); samples at voxel centres hit
            // integer k positions -> max over the column
            float mx = 0;
            for (int k = 0; k < n; k++) mx = std::max(mx, vol.at(px, py, k));
            double want = std::max(0.0, std::min(1.0, mx / 510.0)) * 255;
            if (std::fabs(img.px(px, py)[0] - want) > 1.01) bad++;
        }
    CHECK(bad == 0);
    if (bad) std::printf("%d MIP pixels differ\n", bad);
    CHECK(img.px(0, 0)[3] == 255);
    save(img, "vr_mip.png");
    return 0;
}

static VolumeF sphere_volume(int n, double sp, double radiusFrac) {
    VolumeF vol = cube_volume(n, sp, -1000.f);
    double c = (n - 1) / 2.0, r = radiusFrac * n;
    for (int k = 0; k < n; k++)
        for (int j = 0; j < n; j++)
            for (int i = 0; i < n; i++) {
                double d = std::sqrt((i - c) * (i - c) + (j - c) * (j - c) + (k - c) * (k - c));
                // smooth edge: 1000 HU inside, -1000 outside, 2-voxel ramp
                double t = std::max(0.0, std::min(1.0, (r - d) / 2 + 0.5));
                vol.at(i, j, k) = (float)(-1000 + 2000 * t);
            }
    return vol;
}

static int count_opaque(const Image& img, const Rect& r) {
    int c = 0;
    for (int y = r.y; y < r.y1(); y++)
        for (int x = r.x; x < r.x1(); x++) c += img.px(x, y)[3] > 128;
    return c;
}

static int test_vr_clip() {
    int n = 64;
    VolumeF vol = sphere_volume(n, 1.0, 0.4);
    TransferFunction tf;
    CHECK(tf_preset("ct_bone", tf));
    VROptions o;
    o.width = o.height = 64;
    Image full, clipped, planed;
    std::string err;
    VRCamera cam = axial_cam(n);
    CHECK(render_volume(&vol, nullptr, tf, cam, o, full, &err));
    Rect left{0, 0, 32, 64}, right{32, 0, 32, 64};
    int fl = count_opaque(full, left), fr = count_opaque(full, right);
    CHECK(fl > 500 && std::abs(fl - fr) < 40);
    // clip box keeps x >= 31.5 mm (screen right = +x)
    o.clipBox = true;
    o.clipMin = Vec3(31.5, -100, -100);
    o.clipMax = Vec3(100, 100, 100);
    CHECK(render_volume(&vol, nullptr, tf, cam, o, clipped, &err));
    CHECK(count_opaque(clipped, left) == 0);
    CHECK(std::abs(count_opaque(clipped, right) - fr) < 10);
    // the cut face is visible: opaque where the full render was also opaque
    // clip plane removing the near half (z < 31.5): rays see the cut sphere -> same footprint
    o.clipBox = false;
    VRClipPlane p;
    p.point = Vec3(0, 0, 31.5);
    p.normal = Vec3(0, 0, 1);
    o.clipPlanes.push_back(p);
    CHECK(render_volume(&vol, nullptr, tf, cam, o, planed, &err));
    CHECK(std::abs(count_opaque(planed, Rect{0, 0, 64, 64}) - (fl + fr)) < 20);
    // second plane keeping y <= 20 (screen up = -y: top half of the image survives)
    VRClipPlane q;
    q.point = Vec3(0, 20, 0);
    q.normal = Vec3(0, -1, 0);
    o.clipPlanes.push_back(q);
    CHECK(render_volume(&vol, nullptr, tf, cam, o, planed, &err));
    CHECK(count_opaque(planed, Rect{0, 22, 64, 42}) == 0);
    CHECK(count_opaque(planed, Rect{0, 0, 64, 20}) > 200);
    save(clipped, "vr_clip_box.png");
    return 0;
}

static int test_vr_label() {
    int n = 48;
    LabelVolume lab(n, n, n, 0);
    lab.ijk2lps = Mat4::identity();
    double c = (n - 1) / 2.0;
    for (int k = 0; k < n; k++)
        for (int j = 0; j < n; j++)
            for (int i = 0; i < n; i++) {
                double d = std::sqrt((i - c) * (i - c) + (j - c) * (j - c) + (k - c) * (k - c));
                if (d < 10) lab.at(i, j, k) = 2;        // inner core (hidden)
                else if (d < 18) lab.at(i, j, k) = 1;   // shell
                if (i < 8 && d >= 18) lab.at(i, j, k) = 3;  // slab at the left
            }
    TransferFunction tf;
    CHECK(tf_preset("label", tf));
    LabelTF a, b, d3;
    a.label = 1; a.rgba[0] = 220; a.rgba[1] = 40; a.rgba[2] = 40; a.rgba[3] = 255;
    b.label = 2; b.rgba[0] = 40; b.rgba[1] = 220; b.rgba[2] = 40; b.rgba[3] = 255; b.visible = false;
    d3.label = 3; d3.rgba[0] = 40; d3.rgba[1] = 40; d3.rgba[2] = 230; d3.rgba[3] = 255;
    tf.labels = {a, b, d3};
    tf.shading = false;
    VROptions o;
    o.width = o.height = n;
    o.jitter = false;
    Image img;
    std::string err;
    CHECK(render_volume(nullptr, &lab, tf, axial_cam(n), o, img, &err));
    const uint8_t* p = img.px(n / 2, n / 2);
    CHECK(p[3] == 255 && p[0] >= 215 && p[1] <= 45);  // red shell, hidden green core never shows
    const uint8_t* q = img.px(3, 3);
    CHECK(q[2] > 200 && q[0] < 60);                    // blue slab
    CHECK(img.px(30, 2)[3] == 0);                      // empty
    // hiding the shell reveals nothing (core hidden too)
    tf.labels[0].visible = false;
    CHECK(render_volume(nullptr, &lab, tf, axial_cam(n), o, img, &err));
    CHECK(img.px(n / 2, n / 2)[3] == 0);
    // shaded with the label-opacity gradient: centre (facing the viewer) brighter than the rim
    tf.labels[0].visible = true;
    tf.shading = true;
    tf.gradient = VRGradient::LabelOpacity;
    CHECK(render_volume(nullptr, &lab, tf, axial_cam(n), o, img, &err));
    CHECK(img.px(n / 2, n / 2)[0] > img.px(n / 2 + 16, n / 2)[0] + 20);
    save(img, "vr_label.png");
    CHECK(!render_volume(nullptr, nullptr, tf, axial_cam(n), o, img, &err));
    return 0;
}

static int test_vr_tf_json() {
    for (auto& name : tf_preset_names()) {
        TransferFunction t, r;
        CHECK(tf_preset(name, t));
        LabelTF l;
        l.label = 9;
        l.visible = false;
        t.labels.push_back(l);
        Json j = tf_to_json(t);
        Json j2;
        CHECK(Json::parse(j.dump(2), j2));
        std::string err;
        CHECK(tf_from_json(j2, r, &err));
        CHECK(tf_to_json(r).dump(-1) == j.dump(-1));
        CHECK(r.name == name && r.mode == t.mode && r.labels.size() == 1 && !r.labels[0].visible);
        CHECK(r.intensity.colors.size() == t.intensity.colors.size());
    }
    TransferFunction t;
    std::string err;
    Json bad;
    CHECK(Json::parse("{\"mode\":\"bogus\"}", bad));
    CHECK(!tf_from_json(bad, t, &err));
    // relative resolution
    VolumeF v = cube_volume(20, 1, 0);
    for (size_t i = 0; i < v.data.size(); i++) v.data[i] = (float)(i % 1000);
    CHECK(tf_preset("mr_generic", t));
    TransferFunction rr = tf_resolve_relative(t, v);
    CHECK(!rr.intensity.relative);
    CHECK_NEAR(rr.intensity.windowCenter, 500, 15);
    CHECK_NEAR(rr.intensity.opacityLo, 0.3 * 980 + 10, 15);
    // LUTs mirror the evaluation
    CHECK(tf_preset("ct_bone", t));
    std::vector<float> lut;
    tf_intensity_lut(t, -1000, 3000, 401, lut);
    float e[4];
    t.evalIntensity(700, e);
    for (int k = 0; k < 4; k++) CHECK_NEAR(lut[170 * 4 + k], e[k], 1e-6);
    CHECK(lut[0 * 4 + 3] == 0 && lut[400 * 4 + 3] == t.intensity.opacityMax);
    t.labels.resize(1);
    t.labels[0].label = 4;
    t.labels[0].rgba[3] = 128;
    t.labelOpacityScale = 0.5f;
    tf_label_lut(t, lut);
    CHECK_NEAR(lut[4 * 4 + 3], 128 / 255.0 * 0.5, 1e-6);
    CHECK(lut[5 * 4 + 3] == 0);
    return 0;
}

static int test_vr_perf() {
    int n = 256;
    VolumeF vol = sphere_volume(n, 0.7, 0.35);
    TransferFunction tf;
    CHECK(tf_preset("ct_bone", tf));
    VROptions o;
    o.width = o.height = 512;
    Vec3 dir = Vec3(-1, 1, -0.6).normalized();
    VRCamera cam = vr_camera_fit(vol.ijk2lps, n, n, n, dir, Vec3(0, 0, 1), true);
    Image a, b;
    std::string err;
    VRStats st;
    CHECK(render_volume(&vol, nullptr, tf, cam, o, a, &err, &st));
    std::printf("256^3 -> 512x512 perspective: %.3f s, %llu samples, %d threads\n", st.seconds,
                (unsigned long long)st.samples, st.threads);
    unsigned hw = std::thread::hardware_concurrency();
    if (hw >= 8) CHECK(st.seconds < 2.0);
    // determinism across thread counts
    o.threads = 3;
    o.width = o.height = 200;
    CHECK(render_volume(&vol, nullptr, tf, cam, o, a, &err));
    o.threads = 0;
    CHECK(render_volume(&vol, nullptr, tf, cam, o, b, &err));
    CHECK(a.data8 == b.data8);
    save(b, "vr_sphere_bone.png");
    // orthographic, soft-tissue preset, intensity mode, opaque background
    TransferFunction soft;
    CHECK(tf_preset("ct_soft_tissue", soft));
    VRCamera oc = vr_camera_fit(vol.ijk2lps, n, n, n, Vec3(0, 1, 0), Vec3(0, 0, 1), false);
    o.background[3] = 255;
    CHECK(render_volume(&vol, nullptr, soft, oc, o, a, &err, &st));
    CHECK(a.px(100, 100)[3] == 255);
    std::printf("ortho 200x200: %.3f s\n", st.seconds);
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: test_writers <case> [output dir]\n");
        return 2;
    }
    if (argc > 2) g_out = argv[2];
    std::string c = argv[1];
    int rc = 0;
    if (c == "model_glb") rc = test_model_format(ModelFormat::GLB);
    else if (c == "model_gltf") rc = test_model_format(ModelFormat::GLTF);
    else if (c == "model_obj") rc = test_model_format(ModelFormat::OBJ);
    else if (c == "model_stl") rc = test_model_format(ModelFormat::STL);
    else if (c == "model_ply") rc = test_model_format(ModelFormat::PLY);
    else if (c == "model_3mf") rc = test_model_format(ModelFormat::ThreeMF);
    else if (c == "model_variants") rc = test_model_variants();
    else if (c == "model_blender") rc = test_model_blender();
    else if (c == "image_png") rc = test_image_png();
    else if (c == "image_jpeg") rc = test_image_jpeg();
    else if (c == "image_tiff") rc = test_image_tiff();
    else if (c == "annot_text") rc = test_annot_text();
    else if (c == "annot_legend") rc = test_annot_legend();
    else if (c == "annot_scalebar") rc = test_annot_scalebar();
    else if (c == "annot_orientation") rc = test_annot_orientation();
    else if (c == "annot_cube") rc = test_annot_cube();
    else if (c == "annot_figure") rc = test_annot_figure();
    else if (c == "vr_slab") rc = test_vr_slab();
    else if (c == "vr_mip") rc = test_vr_mip();
    else if (c == "vr_clip") rc = test_vr_clip();
    else if (c == "vr_label") rc = test_vr_label();
    else if (c == "vr_tf_json") rc = test_vr_tf_json();
    else if (c == "vr_perf") rc = test_vr_perf();
    else {
        std::fprintf(stderr, "unknown case %s\n", c.c_str());
        return 2;
    }
    if (rc == 77) return 77;
    if (g_fail) {
        std::printf("%d check(s) failed\n", g_fail);
        return 1;
    }
    std::printf("%s: OK\n", c.c_str());
    return rc;
}
