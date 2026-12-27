// model_export.cpp - multi-format 3D model export, readers and a minimal ZIP codec
// (see model_export.h and docs/export_formats.md).
#include "model_export.h"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>

#include "cgltf/cgltf.h"  // implementation lives in mesh_io.cpp
#include "json.h"

#ifndef DV_VERSION_STRING
#define DV_VERSION_STRING "0.7.0"
#endif

namespace dicom {

const char* model_export_version() { return DV_VERSION_STRING; }

static bool fail(std::string* err, const std::string& m) {
    if (err) *err = m;
    return false;
}

const char* model_format_name(ModelFormat f) {
    switch (f) {
    case ModelFormat::GLB: return "glb";
    case ModelFormat::GLTF: return "gltf";
    case ModelFormat::OBJ: return "obj";
    case ModelFormat::STL: return "stl";
    case ModelFormat::PLY: return "ply";
    case ModelFormat::ThreeMF: return "3mf";
    }
    return "?";
}

bool parse_model_format(const std::string& s0, ModelFormat& f) {
    std::string s;
    for (char c : s0) s += (char)std::tolower((unsigned char)c);
    if (!s.empty() && s[0] == '.') s = s.substr(1);
    if (s == "glb") f = ModelFormat::GLB;
    else if (s == "gltf") f = ModelFormat::GLTF;
    else if (s == "obj") f = ModelFormat::OBJ;
    else if (s == "stl") f = ModelFormat::STL;
    else if (s == "ply") f = ModelFormat::PLY;
    else if (s == "3mf") f = ModelFormat::ThreeMF;
    else return false;
    return true;
}

ModelFormat model_format_from_path(const std::string& path, bool* ok) {
    size_t d = path.find_last_of('.'), sl = path.find_last_of('/');
    ModelFormat f = ModelFormat::GLB;
    bool good = d != std::string::npos && (sl == std::string::npos || d > sl) && parse_model_format(path.substr(d + 1), f);
    if (ok) *ok = good;
    return f;
}

const char* model_units_name(ModelUnits u) { return u == ModelUnits::Meter ? "m" : "mm"; }
const char* model_frame_name(ModelFrame f) { return f == ModelFrame::LPS ? "LPS" : "RAS"; }

// ------------------------------------------------------------------ helpers
namespace {

struct PathParts {
    std::string dir, base, ext;  // dir includes trailing '/' (or empty)
};
PathParts split_path(const std::string& p) {
    PathParts r;
    size_t s = p.find_last_of('/');
    std::string f = s == std::string::npos ? p : p.substr(s + 1);
    r.dir = s == std::string::npos ? "" : p.substr(0, s + 1);
    size_t d = f.find_last_of('.');
    r.base = d == std::string::npos ? f : f.substr(0, d);
    r.ext = d == std::string::npos ? "" : f.substr(d);
    return r;
}

std::string safe_name(const std::string& n) {
    std::string r;
    for (char c : n) r += (std::isalnum((unsigned char)c) || c == '_' || c == '-' || c == '.') ? c : '_';
    return r.empty() ? "item" : r;
}

std::string file_name_only(const std::string& p) {
    size_t s = p.find_last_of('/');
    return s == std::string::npos ? p : p.substr(s + 1);
}

std::string xml_escape(const std::string& s) {
    std::string r;
    for (char c : s) {
        switch (c) {
        case '&': r += "&amp;"; break;
        case '<': r += "&lt;"; break;
        case '>': r += "&gt;"; break;
        case '"': r += "&quot;"; break;
        case '\'': r += "&apos;"; break;
        default: r += ((unsigned char)c < 32 && c != '\t') ? ' ' : c;
        }
    }
    return r;
}

std::string uri_escape(const std::string& s) {
    std::string r;
    char b[4];
    for (char c : s) {
        unsigned char u = (unsigned char)c;
        if (std::isalnum(u) || c == '-' || c == '_' || c == '.' || c == '~') r += c;
        else { std::snprintf(b, sizeof b, "%%%02X", u); r += b; }
    }
    return r;
}

struct Fnv {
    uint64_t h = 1469598103934665603ull;
    void add(const void* p, size_t n) {
        const uint8_t* b = (const uint8_t*)p;
        for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; }
    }
    void addStr(const std::string& s) { uint64_t n = s.size(); add(&n, 8); add(s.data(), s.size()); }
    std::string hex() const { char b[20]; std::snprintf(b, sizeof b, "%016llx", (unsigned long long)h); return b; }
};

// Buffered text writer.
struct TextOut {
    FILE* f = nullptr;
    std::string buf;
    bool ok = true;
    explicit TextOut(const std::string& path) { f = std::fopen(path.c_str(), "wb"); ok = f != nullptr; }
    ~TextOut() { close(); }
    void flush() {
        if (f && !buf.empty()) { if (std::fwrite(buf.data(), 1, buf.size(), f) != buf.size()) ok = false; }
        buf.clear();
    }
    void put(const std::string& s) { buf += s; if (buf.size() > (1 << 20)) flush(); }
    void put(const char* s) { buf += s; if (buf.size() > (1 << 20)) flush(); }
    bool close() {
        if (!f) return false;
        flush();
        if (std::fclose(f) != 0) ok = false;
        f = nullptr;
        return ok;
    }
};

std::string fmtf(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.9g", v);
    return b;
}

// Frame / unit transform for the non-glTF formats (a proper rotation + uniform scale).
struct Xf {
    double s = 1;
    bool ras = true;
    void pos(const float* p, double* o) const {
        if (ras) { o[0] = -p[0] * s; o[1] = -p[1] * s; o[2] = p[2] * s; }
        else { o[0] = p[0] * s; o[1] = p[1] * s; o[2] = p[2] * s; }
    }
    void dir(const float* p, double* o) const {
        if (ras) { o[0] = -p[0]; o[1] = -p[1]; o[2] = p[2]; }
        else { o[0] = p[0]; o[1] = p[1]; o[2] = p[2]; }
    }
};
Xf make_xf(const ModelExportOptions& o) {
    Xf x;
    x.s = o.units == ModelUnits::Meter ? 0.001 : 1.0;
    x.ras = o.frame == ModelFrame::RAS;
    return x;
}
inline void lps_to_gltf(const float* p, float* o, float s) { o[0] = -p[0] * s; o[1] = p[2] * s; o[2] = p[1] * s; }

struct Prepared {
    std::string name, fileTag;  // fileTag: unique sanitized name for file names / OBJ
    int label = 0;
    uint8_t rgba[4];
    Mesh mesh;
};

}  // namespace

// ------------------------------------------------------------------ analysis
MeshReport analyze_mesh(const Mesh& m) {
    MeshReport r;
    r.name = m.name;
    r.label = m.label;
    r.vertices = m.vertexCount();
    r.triangles = m.triangleCount();
    size_t nv = m.vertexCount();
    // weld by exact position
    struct Key { uint32_t a, b, c; bool operator==(const Key& o) const { return a == o.a && b == o.b && c == o.c; } };
    struct KH { size_t operator()(const Key& k) const { return ((size_t)k.a * 73856093u) ^ ((size_t)k.b * 19349663u) ^ ((size_t)k.c * 83492791u); } };
    std::unordered_map<Key, uint32_t, KH> weld;
    weld.reserve(nv * 2);
    std::vector<uint32_t> wid(nv);
    for (size_t v = 0; v < nv; v++) {
        Key k;
        float p[3] = {m.pos[v * 3], m.pos[v * 3 + 1], m.pos[v * 3 + 2]};
        for (float& q : p) if (q == 0.0f) q = 0.0f;  // -0 == +0
        std::memcpy(&k.a, &p[0], 4);
        std::memcpy(&k.b, &p[1], 4);
        std::memcpy(&k.c, &p[2], 4);
        auto it = weld.emplace(k, (uint32_t)weld.size());
        wid[v] = it.first->second;
    }
    size_t nw = weld.size();
    std::vector<uint32_t> par(nw);
    for (size_t i = 0; i < nw; i++) par[i] = (uint32_t)i;
    auto find = [&](uint32_t a) { while (par[a] != a) { par[a] = par[par[a]]; a = par[a]; } return a; };
    std::vector<char> used(nw, 0);
    std::unordered_map<uint64_t, std::pair<uint32_t, uint32_t>> edges;
    edges.reserve(m.idx.size());
    size_t faces = 0;
    for (size_t t = 0; t + 2 < m.idx.size(); t += 3) {
        uint32_t i0 = m.idx[t], i1 = m.idx[t + 1], i2 = m.idx[t + 2];
        if (i0 >= nv || i1 >= nv || i2 >= nv) { r.degenerateTriangles++; continue; }
        const float* a = &m.pos[(size_t)i0 * 3];
        const float* b = &m.pos[(size_t)i1 * 3];
        const float* c = &m.pos[(size_t)i2 * 3];
        double u[3] = {(double)b[0] - a[0], (double)b[1] - a[1], (double)b[2] - a[2]};
        double w[3] = {(double)c[0] - a[0], (double)c[1] - a[1], (double)c[2] - a[2]};
        double cr[3] = {u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]};
        double ar = 0.5 * std::sqrt(cr[0] * cr[0] + cr[1] * cr[1] + cr[2] * cr[2]);
        r.areaMm2 += ar;
        r.volumeMm3 += ((double)a[0] * ((double)b[1] * c[2] - (double)b[2] * c[1]) -
                        (double)a[1] * ((double)b[0] * c[2] - (double)b[2] * c[0]) +
                        (double)a[2] * ((double)b[0] * c[1] - (double)b[1] * c[0])) / 6.0;
        uint32_t w3[3] = {wid[i0], wid[i1], wid[i2]};
        if (w3[0] == w3[1] || w3[1] == w3[2] || w3[0] == w3[2]) { r.degenerateTriangles++; continue; }
        if (ar == 0.0) r.degenerateTriangles++;
        faces++;
        for (int k = 0; k < 3; k++) {
            used[w3[k]] = 1;
            uint64_t x = w3[k], y = w3[(k + 1) % 3];
            uint64_t key = (std::min(x, y) << 32) | std::max(x, y);
            auto& e = edges[key];
            if (x < y) e.first++;
            else e.second++;
            uint32_t ra = find(w3[k]), rb = find(w3[(k + 1) % 3]);
            if (ra != rb) par[ra] = rb;
        }
    }
    r.edges = edges.size();
    for (auto& kv : edges) {
        uint32_t tot = kv.second.first + kv.second.second;
        if (tot == 1) r.boundaryEdges++;
        else if (tot > 2) r.nonManifoldEdges++;
        else if (kv.second.first != 1) r.inconsistentEdges++;
    }
    size_t usedCount = 0;
    std::set<uint32_t> roots;
    for (size_t i = 0; i < nw; i++)
        if (used[i]) { usedCount++; roots.insert(find((uint32_t)i)); }
    r.weldedVertices = usedCount;
    r.components = roots.size();
    r.euler = (long long)usedCount - (long long)r.edges + (long long)faces;
    return r;
}

// ------------------------------------------------------------------ glTF / GLB
static bool write_gltf_family(const std::vector<Prepared>& items, const ModelExportOptions& opt, bool binary,
                              std::vector<std::string>& files, std::string* err) {
    PathParts pp = split_path(opt.path);
    std::vector<unsigned char> bin;
    Json accessors = Json::array(), views = Json::array(), jmeshes = Json::array(), nodes = Json::array(),
         mats = Json::array(), sceneNodes = Json::array();
    auto addView = [&](const void* data, size_t bytes, int target) {
        while (bin.size() % 4) bin.push_back(0);
        Json v = Json::object();
        v.set("buffer", 0);
        v.set("byteOffset", bin.size());
        v.set("byteLength", bytes);
        v.set("target", target);
        const unsigned char* p = (const unsigned char*)data;
        bin.insert(bin.end(), p, p + bytes);
        views.push(v);
        return (int)views.size() - 1;
    };
    auto addAcc = [&](int view, int ctype, size_t count, const char* type) {
        Json a = Json::object();
        a.set("bufferView", view);
        a.set("componentType", ctype);
        a.set("count", count);
        a.set("type", type);
        return a;
    };
    for (const Prepared& it : items) {
        const Mesh& m = it.mesh;
        size_t nv = m.vertexCount();
        bool withN = opt.normals && m.nrm.size() == m.pos.size();
        std::vector<float> P(nv * 3), N(withN ? nv * 3 : 0);
        float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
        for (size_t v = 0; v < nv; v++) {
            lps_to_gltf(&m.pos[v * 3], &P[v * 3], 0.001f);
            if (withN) lps_to_gltf(&m.nrm[v * 3], &N[v * 3], 1.0f);
            for (int a = 0; a < 3; a++) { mn[a] = std::min(mn[a], P[v * 3 + a]); mx[a] = std::max(mx[a], P[v * 3 + a]); }
        }
        Json attr = Json::object();
        {
            Json a = addAcc(addView(P.data(), P.size() * 4, 34962), 5126, nv, "VEC3");
            Json jmin = Json::array(), jmax = Json::array();
            for (int k = 0; k < 3; k++) { jmin.push((double)mn[k]); jmax.push((double)mx[k]); }
            a.set("min", jmin);
            a.set("max", jmax);
            accessors.push(a);
            attr.set("POSITION", (int)accessors.size() - 1);
        }
        if (withN) {
            accessors.push(addAcc(addView(N.data(), N.size() * 4, 34962), 5126, nv, "VEC3"));
            attr.set("NORMAL", (int)accessors.size() - 1);
        }
        accessors.push(addAcc(addView(m.idx.data(), m.idx.size() * 4, 34963), 5125, m.idx.size(), "SCALAR"));
        int ai = (int)accessors.size() - 1;
        Json ex = Json::object();
        ex.set("label", it.label);
        Json mat = Json::object();
        mat.set("name", it.name);
        Json pbr = Json::object(), col = Json::array();
        for (int k = 0; k < 4; k++) col.push(it.rgba[k] / 255.0);
        pbr.set("baseColorFactor", col);
        pbr.set("metallicFactor", 0.0);
        pbr.set("roughnessFactor", 0.6);
        mat.set("pbrMetallicRoughness", pbr);
        mat.set("doubleSided", true);
        mat.set("alphaMode", it.rgba[3] < 255 ? "BLEND" : "OPAQUE");
        mat.set("extras", ex);
        mats.push(mat);
        Json prim = Json::object();
        prim.set("attributes", attr);
        prim.set("indices", ai);
        prim.set("material", (int)mats.size() - 1);
        prim.set("mode", 4);
        Json prims = Json::array();
        prims.push(prim);
        Json jm = Json::object();
        jm.set("name", it.name);
        jm.set("primitives", prims);
        jmeshes.push(jm);
        Json node = Json::object();
        node.set("name", it.name);
        node.set("mesh", (int)jmeshes.size() - 1);
        node.set("extras", ex);
        nodes.push(node);
        sceneNodes.push((int)nodes.size() - 1);
    }
    Json root = Json::object();
    Json asset = Json::object();
    asset.set("version", "2.0");
    asset.set("generator", std::string("dicomviewer ") + (opt.programVersion.empty() ? model_export_version() : opt.programVersion.c_str()));
    root.set("asset", asset);
    root.set("scene", 0);
    Json scene = Json::object();
    scene.set("name", opt.sceneName.empty() ? std::string("dicomviewer") : opt.sceneName);
    scene.set("nodes", sceneNodes);
    Json sx = Json::object();
    sx.set("units", "m");
    sx.set("frame", "glTF +Y up, metres: x = toward patient right (RAS x), y = superior, z = posterior (-RAS y)");
    scene.set("extras", sx);
    Json scenes = Json::array();
    scenes.push(scene);
    root.set("scenes", scenes);
    root.set("nodes", nodes);
    root.set("meshes", jmeshes);
    root.set("materials", mats);
    root.set("accessors", accessors);
    root.set("bufferViews", views);
    while (bin.size() % 4) bin.push_back(0);
    Json buf = Json::object();
    buf.set("byteLength", bin.size());
    std::string binName = pp.base + ".bin";
    if (!binary) buf.set("uri", uri_escape(binName));
    Json bufs = Json::array();
    bufs.push(buf);
    root.set("buffers", bufs);
    if (binary) {
        std::string js = root.dump(-1);
        while (js.size() % 4) js += ' ';
        uint64_t total = 12 + 8 + js.size() + 8 + bin.size();
        if (total > 0xFFFFFFFFull) return fail(err, "glb: file would exceed 4 GiB");
        std::ofstream f(opt.path, std::ios::binary);
        if (!f) return fail(err, "cannot write " + opt.path);
        auto w32 = [&](uint32_t v) { f.write((const char*)&v, 4); };
        w32(0x46546C67);
        w32(2);
        w32((uint32_t)total);
        w32((uint32_t)js.size());
        w32(0x4E4F534A);
        f.write(js.data(), (std::streamsize)js.size());
        w32((uint32_t)bin.size());
        w32(0x004E4942);
        f.write((const char*)bin.data(), (std::streamsize)bin.size());
        f.close();
        if (!f) return fail(err, "write error " + opt.path);
        files.push_back(opt.path);
    } else {
        std::string binPath = pp.dir + binName;
        {
            std::ofstream f(binPath, std::ios::binary);
            if (!f) return fail(err, "cannot write " + binPath);
            f.write((const char*)bin.data(), (std::streamsize)bin.size());
            f.close();
            if (!f) return fail(err, "write error " + binPath);
        }
        std::ofstream f(opt.path, std::ios::binary);
        if (!f) return fail(err, "cannot write " + opt.path);
        std::string js = root.dump(1);
        f.write(js.data(), (std::streamsize)js.size());
        f.close();
        if (!f) return fail(err, "write error " + opt.path);
        files.push_back(opt.path);
        files.push_back(binPath);
    }
    return true;
}

// ------------------------------------------------------------------ OBJ + MTL
static bool write_obj_mtl(const std::vector<Prepared>& items, const ModelExportOptions& opt,
                          std::vector<std::string>& files, std::string* err) {
    PathParts pp = split_path(opt.path);
    std::string mtlName = pp.base + ".mtl", mtlPath = pp.dir + mtlName;
    Xf xf = make_xf(opt);
    std::string hdr = std::string("# dicomviewer ") + (opt.programVersion.empty() ? model_export_version() : opt.programVersion) +
                      "\n# units " + model_units_name(opt.units) + " frame " + model_frame_name(opt.frame) + "\n";
    {
        TextOut m(mtlPath);
        if (!m.ok) return fail(err, "cannot write " + mtlPath);
        m.put(hdr);
        for (const Prepared& it : items) {
            char b[256];
            m.put("\nnewmtl mat_" + it.fileTag + "\n");
            std::snprintf(b, sizeof b, "Ka %.6f %.6f %.6f\nKd %.6f %.6f %.6f\nKs 0.1 0.1 0.1\nNs 20\nd %.6f\nTr %.6f\nillum 2\n",
                          it.rgba[0] / 255.0 * 0.2, it.rgba[1] / 255.0 * 0.2, it.rgba[2] / 255.0 * 0.2,
                          it.rgba[0] / 255.0, it.rgba[1] / 255.0, it.rgba[2] / 255.0, it.rgba[3] / 255.0,
                          1.0 - it.rgba[3] / 255.0);
            m.put(b);
        }
        if (!m.close()) return fail(err, "write error " + mtlPath);
    }
    TextOut o(opt.path);
    if (!o.ok) return fail(err, "cannot write " + opt.path);
    o.put(hdr);
    o.put("mtllib " + mtlName + "\n");
    size_t vbase = 1;
    for (const Prepared& it : items) {
        const Mesh& m = it.mesh;
        bool withN = opt.normals && m.nrm.size() == m.pos.size();
        o.put("\no " + it.fileTag + "\ng " + it.fileTag + "\n");
        o.put("# label " + std::to_string(it.label) + "\n");
        o.put("usemtl mat_" + it.fileTag + "\n");
        double q[3];
        for (size_t v = 0; v < m.vertexCount(); v++) {
            xf.pos(&m.pos[v * 3], q);
            o.put("v " + fmtf(q[0]) + " " + fmtf(q[1]) + " " + fmtf(q[2]) + "\n");
        }
        if (withN) {
            char b[96];
            for (size_t v = 0; v < m.vertexCount(); v++) {
                xf.dir(&m.nrm[v * 3], q);
                std::snprintf(b, sizeof b, "vn %.6f %.6f %.6f\n", q[0], q[1], q[2]);
                o.put(b);
            }
        }
        char b[128];
        for (size_t t = 0; t + 2 < m.idx.size(); t += 3) {
            size_t a = m.idx[t] + vbase, c1 = m.idx[t + 1] + vbase, c2 = m.idx[t + 2] + vbase;
            if (withN) std::snprintf(b, sizeof b, "f %zu//%zu %zu//%zu %zu//%zu\n", a, a, c1, c1, c2, c2);
            else std::snprintf(b, sizeof b, "f %zu %zu %zu\n", a, c1, c2);
            o.put(b);
        }
        vbase += m.vertexCount();
    }
    if (!o.close()) return fail(err, "write error " + opt.path);
    files.push_back(opt.path);
    files.push_back(mtlPath);
    return true;
}

// ------------------------------------------------------------------ STL (binary)
static uint16_t stl_color(const uint8_t* c) {
    return (uint16_t)(0x8000 | ((c[0] >> 3) << 10) | ((c[1] >> 3) << 5) | (c[2] >> 3));
}

static bool write_stl_file(const std::string& path, const std::vector<const Prepared*>& items, const std::string& title,
                           const ModelExportOptions& opt, std::string* err) {
    Xf xf = make_xf(opt);
    uint64_t ntri = 0;
    for (auto* it : items) ntri += it->mesh.triangleCount();
    if (ntri > 0xFFFFFFFFull) return fail(err, "stl: too many triangles");
    char header[80];
    std::memset(header, ' ', 80);
    std::string h = "dicomviewer STL " + title + " units=" + model_units_name(opt.units) + " frame=" + model_frame_name(opt.frame);
    // the header must not start with "solid" (ASCII STL detection); it never does here
    std::memcpy(header, h.data(), std::min<size_t>(80, h.size()));
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return fail(err, "cannot write " + path);
    std::vector<uint8_t> buf;
    buf.insert(buf.end(), header, header + 80);
    uint32_t n32 = (uint32_t)ntri;
    buf.insert(buf.end(), (uint8_t*)&n32, (uint8_t*)&n32 + 4);
    bool ok = true;
    for (auto* it : items) {
        const Mesh& m = it->mesh;
        uint16_t attr = opt.stlFaceColors ? stl_color(it->rgba) : 0;
        for (size_t t = 0; t + 2 < m.idx.size(); t += 3) {
            double p[3][3];
            for (int k = 0; k < 3; k++) xf.pos(&m.pos[(size_t)m.idx[t + k] * 3], p[k]);
            double u[3], w[3], n[3];
            for (int a = 0; a < 3; a++) { u[a] = p[1][a] - p[0][a]; w[a] = p[2][a] - p[0][a]; }
            n[0] = u[1] * w[2] - u[2] * w[1];
            n[1] = u[2] * w[0] - u[0] * w[2];
            n[2] = u[0] * w[1] - u[1] * w[0];
            double l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            float rec[12];
            for (int a = 0; a < 3; a++) rec[a] = l > 0 ? (float)(n[a] / l) : 0.f;
            for (int k = 0; k < 3; k++)
                for (int a = 0; a < 3; a++) rec[3 + k * 3 + a] = (float)p[k][a];
            buf.insert(buf.end(), (uint8_t*)rec, (uint8_t*)rec + 48);
            buf.push_back((uint8_t)(attr & 255));
            buf.push_back((uint8_t)(attr >> 8));
            if (buf.size() > (1 << 22)) {
                ok = ok && std::fwrite(buf.data(), 1, buf.size(), f) == buf.size();
                buf.clear();
            }
        }
    }
    ok = ok && std::fwrite(buf.data(), 1, buf.size(), f) == buf.size();
    ok = (std::fclose(f) == 0) && ok;
    return ok ? true : fail(err, "write error " + path);
}

// ------------------------------------------------------------------ PLY (binary little endian)
static bool write_ply_file(const std::string& path, const std::vector<const Prepared*>& items, const ModelExportOptions& opt,
                           std::string* err) {
    Xf xf = make_xf(opt);
    bool withN = opt.normals;
    for (auto* it : items)
        if (it->mesh.nrm.size() != it->mesh.pos.size()) withN = false;
    size_t nv = 0, nf = 0;
    for (auto* it : items) { nv += it->mesh.vertexCount(); nf += it->mesh.triangleCount(); }
    std::ostringstream h;
    h << "ply\nformat binary_little_endian 1.0\n";
    h << "comment generator dicomviewer " << (opt.programVersion.empty() ? model_export_version() : opt.programVersion) << "\n";
    h << "comment units " << model_units_name(opt.units) << " frame " << model_frame_name(opt.frame) << "\n";
    size_t v0 = 0, f0 = 0;
    for (auto* it : items) {
        h << "comment object vstart " << v0 << " vcount " << it->mesh.vertexCount() << " fstart " << f0 << " fcount "
          << it->mesh.triangleCount() << " label " << it->label << " name " << it->name << "\n";
        v0 += it->mesh.vertexCount();
        f0 += it->mesh.triangleCount();
    }
    h << "element vertex " << nv << "\nproperty float x\nproperty float y\nproperty float z\n";
    if (withN) h << "property float nx\nproperty float ny\nproperty float nz\n";
    h << "property uchar red\nproperty uchar green\nproperty uchar blue\nproperty uchar alpha\n";
    if (opt.plyLabel) h << "property int label\n";
    h << "element face " << nf << "\nproperty list uchar int vertex_indices\nend_header\n";
    std::string hs = h.str();
    for (char& c : hs)
        if ((unsigned char)c < 32 && c != '\n') c = ' ';
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return fail(err, "cannot write " + path);
    std::vector<uint8_t> buf(hs.begin(), hs.end());
    bool ok = true;
    auto flush = [&](bool force) {
        if (force || buf.size() > (1 << 22)) {
            ok = ok && std::fwrite(buf.data(), 1, buf.size(), f) == buf.size();
            buf.clear();
        }
    };
    auto putf = [&](float v) { buf.insert(buf.end(), (uint8_t*)&v, (uint8_t*)&v + 4); };
    for (auto* it : items) {
        const Mesh& m = it->mesh;
        int32_t lab = it->label;
        for (size_t v = 0; v < m.vertexCount(); v++) {
            double q[3];
            xf.pos(&m.pos[v * 3], q);
            for (int a = 0; a < 3; a++) putf((float)q[a]);
            if (withN) {
                xf.dir(&m.nrm[v * 3], q);
                for (int a = 0; a < 3; a++) putf((float)q[a]);
            }
            buf.insert(buf.end(), it->rgba, it->rgba + 4);
            if (opt.plyLabel) buf.insert(buf.end(), (uint8_t*)&lab, (uint8_t*)&lab + 4);
            flush(false);
        }
    }
    size_t vb = 0;
    for (auto* it : items) {
        const Mesh& m = it->mesh;
        for (size_t t = 0; t + 2 < m.idx.size(); t += 3) {
            buf.push_back(3);
            for (int k = 0; k < 3; k++) {
                int32_t i = (int32_t)(m.idx[t + k] + vb);
                buf.insert(buf.end(), (uint8_t*)&i, (uint8_t*)&i + 4);
            }
            flush(false);
        }
        vb += m.vertexCount();
    }
    flush(true);
    ok = (std::fclose(f) == 0) && ok;
    return ok ? true : fail(err, "write error " + path);
}

// ------------------------------------------------------------------ ZIP
namespace {
void z16(std::vector<uint8_t>& o, uint16_t v) { o.push_back((uint8_t)v); o.push_back((uint8_t)(v >> 8)); }
void z32(std::vector<uint8_t>& o, uint32_t v) { for (int i = 0; i < 4; i++) o.push_back((uint8_t)(v >> (8 * i))); }
uint16_t r16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
uint32_t r32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

bool raw_deflate(const std::vector<uint8_t>& in, std::vector<uint8_t>& out) {
    z_stream zs;
    std::memset(&zs, 0, sizeof zs);
    if (deflateInit2(&zs, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK) return false;
    out.resize(deflateBound(&zs, (uLong)in.size()) + 16);
    zs.next_in = (Bytef*)in.data();
    zs.avail_in = (uInt)in.size();
    zs.next_out = out.data();
    zs.avail_out = (uInt)out.size();
    int rc = deflate(&zs, Z_FINISH);
    out.resize(zs.total_out);
    deflateEnd(&zs);
    return rc == Z_STREAM_END;
}

bool raw_inflate(const uint8_t* in, size_t n, size_t expect, std::vector<uint8_t>& out) {
    z_stream zs;
    std::memset(&zs, 0, sizeof zs);
    if (inflateInit2(&zs, -15) != Z_OK) return false;
    out.resize(expect);
    zs.next_in = (Bytef*)in;
    zs.avail_in = (uInt)n;
    zs.next_out = out.data();
    zs.avail_out = (uInt)out.size();
    int rc = inflate(&zs, Z_FINISH);
    bool ok = rc == Z_STREAM_END && zs.total_out == expect;
    inflateEnd(&zs);
    return ok;
}
}  // namespace

bool zip_write(const std::string& path, const std::vector<ZipEntryIn>& entries, std::string* err) {
    std::vector<uint8_t> out, cd;
    const uint16_t kTime = 0, kDate = (0 << 9) | (1 << 5) | 1;  // 1980-01-01 00:00:00
    for (const ZipEntryIn& e : entries) {
        if (e.data.size() >= 0xFFFFFFFFull || out.size() >= 0xFFFFFFFFull) return fail(err, "zip: entry too large (no ZIP64)");
        uint32_t crc = (uint32_t)crc32(crc32(0L, Z_NULL, 0), e.data.data(), (uInt)e.data.size());
        std::vector<uint8_t> comp;
        uint16_t method = 8;
        if (!raw_deflate(e.data, comp) || comp.size() >= e.data.size()) {
            comp = e.data;
            method = 0;
        }
        uint32_t off = (uint32_t)out.size();
        z32(out, 0x04034b50);
        z16(out, 20);
        z16(out, 0);
        z16(out, method);
        z16(out, kTime);
        z16(out, kDate);
        z32(out, crc);
        z32(out, (uint32_t)comp.size());
        z32(out, (uint32_t)e.data.size());
        z16(out, (uint16_t)e.name.size());
        z16(out, 0);
        out.insert(out.end(), e.name.begin(), e.name.end());
        out.insert(out.end(), comp.begin(), comp.end());
        z32(cd, 0x02014b50);
        z16(cd, 20);
        z16(cd, 20);
        z16(cd, 0);
        z16(cd, method);
        z16(cd, kTime);
        z16(cd, kDate);
        z32(cd, crc);
        z32(cd, (uint32_t)comp.size());
        z32(cd, (uint32_t)e.data.size());
        z16(cd, (uint16_t)e.name.size());
        z16(cd, 0);
        z16(cd, 0);
        z16(cd, 0);
        z16(cd, 0);
        z32(cd, 0);
        z32(cd, off);
        cd.insert(cd.end(), e.name.begin(), e.name.end());
    }
    if (out.size() + cd.size() >= 0xFFFFFFFFull) return fail(err, "zip: archive too large (no ZIP64)");
    uint32_t cdOff = (uint32_t)out.size();
    out.insert(out.end(), cd.begin(), cd.end());
    z32(out, 0x06054b50);
    z16(out, 0);
    z16(out, 0);
    z16(out, (uint16_t)entries.size());
    z16(out, (uint16_t)entries.size());
    z32(out, (uint32_t)cd.size());
    z32(out, cdOff);
    z16(out, 0);
    std::ofstream f(path, std::ios::binary);
    if (!f) return fail(err, "cannot write " + path);
    f.write((const char*)out.data(), (std::streamsize)out.size());
    f.close();
    return f ? true : fail(err, "write error " + path);
}

bool zip_read(const std::string& path, std::vector<ZipEntryIn>& entries, std::string* err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return fail(err, "cannot open " + path);
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (d.size() < 22) return fail(err, "zip: too short");
    size_t eocd = std::string::npos;
    for (size_t p = d.size() - 22 + 1; p-- > 0 && d.size() - p <= 22 + 65535;)
        if (r32(&d[p]) == 0x06054b50) { eocd = p; break; }
    if (eocd == std::string::npos) return fail(err, "zip: no end of central directory");
    uint16_t n = r16(&d[eocd + 10]);
    uint32_t cdSize = r32(&d[eocd + 12]), cdOff = r32(&d[eocd + 16]);
    if ((size_t)cdOff + cdSize > eocd) return fail(err, "zip: bad central directory");
    entries.clear();
    size_t p = cdOff;
    for (uint16_t i = 0; i < n; i++) {
        if (p + 46 > d.size() || r32(&d[p]) != 0x02014b50) return fail(err, "zip: bad central header");
        uint16_t flags = r16(&d[p + 8]), method = r16(&d[p + 10]);
        uint32_t crc = r32(&d[p + 16]), csz = r32(&d[p + 20]), usz = r32(&d[p + 24]);
        uint16_t nl = r16(&d[p + 28]), xl = r16(&d[p + 30]), cl = r16(&d[p + 32]);
        uint32_t lo = r32(&d[p + 42]);
        if (p + 46 + nl > d.size()) return fail(err, "zip: truncated name");
        ZipEntryIn e;
        e.name.assign((const char*)&d[p + 46], nl);
        if (flags & 1) return fail(err, "zip: encrypted entry " + e.name);
        if ((size_t)lo + 30 > d.size() || r32(&d[lo]) != 0x04034b50) return fail(err, "zip: bad local header for " + e.name);
        if (r16(&d[lo + 26]) != nl || std::memcmp(&d[lo + 30], e.name.data(), nl) != 0)
            return fail(err, "zip: local/central name mismatch for " + e.name);
        size_t data = (size_t)lo + 30 + r16(&d[lo + 26]) + r16(&d[lo + 28]);
        if (!(flags & 8)) {
            if (r32(&d[lo + 14]) != crc || r32(&d[lo + 18]) != csz || r32(&d[lo + 22]) != usz)
                return fail(err, "zip: local/central header mismatch for " + e.name);
        }
        if (data + csz > d.size()) return fail(err, "zip: truncated data for " + e.name);
        if (method == 0) {
            if (csz != usz) return fail(err, "zip: stored size mismatch for " + e.name);
            e.data.assign(d.begin() + data, d.begin() + data + csz);
        } else if (method == 8) {
            if (!raw_inflate(&d[data], csz, usz, e.data)) return fail(err, "zip: inflate failed for " + e.name);
        } else {
            return fail(err, "zip: unsupported method for " + e.name);
        }
        uint32_t c = (uint32_t)crc32(crc32(0L, Z_NULL, 0), e.data.data(), (uInt)e.data.size());
        if (c != crc) return fail(err, "zip: CRC mismatch for " + e.name);
        entries.push_back(std::move(e));
        p += 46 + nl + xl + cl;
    }
    return true;
}

// ------------------------------------------------------------------ 3MF
static bool write_3mf(const std::vector<Prepared>& items, const ModelExportOptions& opt, std::vector<std::string>& files,
                      std::string* err) {
    Xf xf = make_xf(opt);
    std::string ver = opt.programVersion.empty() ? model_export_version() : opt.programVersion;
    std::string x;
    x.reserve(1 << 20);
    x += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    x += std::string("<model unit=\"") + (opt.units == ModelUnits::Meter ? "meter" : "millimeter") +
         "\" xml:lang=\"en-US\" xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\">\n";
    x += " <metadata name=\"Title\">" + xml_escape(opt.sceneName) + "</metadata>\n";
    x += " <metadata name=\"Application\">dicomviewer " + xml_escape(ver) + "</metadata>\n";
    x += std::string(" <metadata name=\"Description\">frame=") + model_frame_name(opt.frame) + " units=" +
         model_units_name(opt.units) + "</metadata>\n";
    x += " <resources>\n  <basematerials id=\"1\">\n";
    for (const Prepared& it : items) {
        char c[16];
        if (it.rgba[3] < 255) std::snprintf(c, sizeof c, "#%02X%02X%02X%02X", it.rgba[0], it.rgba[1], it.rgba[2], it.rgba[3]);
        else std::snprintf(c, sizeof c, "#%02X%02X%02X", it.rgba[0], it.rgba[1], it.rgba[2]);
        x += "   <base name=\"" + xml_escape(it.name) + "\" displaycolor=\"" + c + "\"/>\n";
    }
    x += "  </basematerials>\n";
    for (size_t i = 0; i < items.size(); i++) {
        const Prepared& it = items[i];
        const Mesh& m = it.mesh;
        x += "  <object id=\"" + std::to_string(i + 2) + "\" type=\"model\" name=\"" + xml_escape(it.name) +
             "\" partnumber=\"" + std::to_string(it.label) + "\" pid=\"1\" pindex=\"" + std::to_string(i) + "\">\n";
        x += "   <mesh>\n    <vertices>\n";
        for (size_t v = 0; v < m.vertexCount(); v++) {
            double q[3];
            xf.pos(&m.pos[v * 3], q);
            x += "     <vertex x=\"" + fmtf(q[0]) + "\" y=\"" + fmtf(q[1]) + "\" z=\"" + fmtf(q[2]) + "\"/>\n";
        }
        x += "    </vertices>\n    <triangles>\n";
        char b[96];
        for (size_t t = 0; t + 2 < m.idx.size(); t += 3) {
            std::snprintf(b, sizeof b, "     <triangle v1=\"%u\" v2=\"%u\" v3=\"%u\"/>\n", m.idx[t], m.idx[t + 1], m.idx[t + 2]);
            x += b;
        }
        x += "    </triangles>\n   </mesh>\n  </object>\n";
    }
    x += " </resources>\n <build>\n";
    for (size_t i = 0; i < items.size(); i++) x += "  <item objectid=\"" + std::to_string(i + 2) + "\"/>\n";
    x += " </build>\n</model>\n";
    std::vector<ZipEntryIn> z(3);
    z[0].name = "[Content_Types].xml";
    std::string ct =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">\n"
        " <Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>\n"
        " <Default Extension=\"model\" ContentType=\"application/vnd.ms-package.3dmanufacturing-3dmodel+xml\"/>\n"
        "</Types>\n";
    z[0].data.assign(ct.begin(), ct.end());
    z[1].name = "_rels/.rels";
    std::string rels =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">\n"
        " <Relationship Target=\"/3D/3dmodel.model\" Id=\"rel0\" "
        "Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\"/>\n"
        "</Relationships>\n";
    z[1].data.assign(rels.begin(), rels.end());
    z[2].name = "3D/3dmodel.model";
    z[2].data.assign(x.begin(), x.end());
    std::string().swap(x);
    if (!zip_write(opt.path, z, err)) return false;
    files.push_back(opt.path);
    return true;
}

// ------------------------------------------------------------------ export driver
bool export_models(const std::vector<ExportItem>& in, const ModelExportOptions& opt, std::string* report, std::string* err,
                   ModelExportResult* result) {
    if (opt.path.empty()) return fail(err, "export_models: no output path");
    if (opt.decimateFraction <= 0.f || opt.decimateFraction > 1.f) return fail(err, "export_models: decimateFraction must be in (0,1]");
    PathParts pp = split_path(opt.path);
    // input hash (before processing) -- geometry, names, labels, colours only
    Fnv hash;
    for (const ExportItem& it : in) {
        hash.addStr(it.name);
        int32_t l = it.label;
        hash.add(&l, 4);
        hash.add(it.rgba, 4);
        uint64_t nv = it.mesh.pos.size(), ni = it.mesh.idx.size();
        hash.add(&nv, 8);
        hash.add(it.mesh.pos.data(), it.mesh.pos.size() * 4);
        hash.add(&ni, 8);
        hash.add(it.mesh.idx.data(), it.mesh.idx.size() * 4);
    }
    std::vector<Prepared> items;
    std::set<std::string> tags;
    std::vector<size_t> inputTris;
    for (const ExportItem& it : in) {
        const Mesh& m = it.mesh;
        if (m.pos.size() % 3 || m.idx.size() % 3) return fail(err, "export_models: malformed mesh '" + it.name + "'");
        for (uint32_t i : m.idx)
            if ((size_t)i >= m.vertexCount()) return fail(err, "export_models: index out of range in '" + it.name + "'");
        if (m.triangleCount() == 0) continue;
        Prepared p;
        p.name = it.name.empty() ? "item" : it.name;
        p.label = it.label;
        std::memcpy(p.rgba, it.rgba, 4);
        std::string t = safe_name(p.name), t0 = t;
        for (int k = 2; tags.count(t); k++) t = t0 + "_" + std::to_string(k);
        tags.insert(t);
        p.fileTag = t;
        p.mesh = m;
        p.mesh.name = p.name;
        p.mesh.label = p.label;
        std::memcpy(p.mesh.rgba, p.rgba, 4);
        bool changed = false;
        if (opt.smoothIterations > 0) {
            mesh_taubin_smooth(p.mesh, opt.smoothIterations, opt.smoothLambda, opt.smoothMu);
            changed = true;
        }
        if (opt.decimateFraction < 0.999f) {
            mesh_decimate_qem(p.mesh, opt.decimateFraction);
            changed = true;
        }
        if (opt.normals && (changed || p.mesh.nrm.size() != p.mesh.pos.size())) mesh_compute_normals(p.mesh);
        if (!opt.normals) p.mesh.nrm.clear();
        inputTris.push_back(m.triangleCount());
        items.push_back(std::move(p));
    }
    if (items.empty()) return fail(err, "export_models: no non-empty items");

    std::vector<std::string> files;
    bool ok = true;
    switch (opt.format) {
    case ModelFormat::GLB: ok = write_gltf_family(items, opt, true, files, err); break;
    case ModelFormat::GLTF: ok = write_gltf_family(items, opt, false, files, err); break;
    case ModelFormat::OBJ: ok = write_obj_mtl(items, opt, files, err); break;
    case ModelFormat::ThreeMF: ok = write_3mf(items, opt, files, err); break;
    case ModelFormat::STL:
        if (opt.mergeStl) {
            std::vector<const Prepared*> all;
            for (auto& p : items) all.push_back(&p);
            ok = write_stl_file(opt.path, all, "merged items=" + std::to_string(items.size()), opt, err);
            if (ok) files.push_back(opt.path);
        } else {
            for (auto& p : items) {
                std::string fp = pp.dir + pp.base + "_" + p.fileTag + ".stl";
                ok = write_stl_file(fp, {&p}, "name=" + p.fileTag, opt, err);
                if (!ok) break;
                files.push_back(fp);
            }
        }
        break;
    case ModelFormat::PLY:
        if (opt.plySingleFile) {
            std::vector<const Prepared*> all;
            for (auto& p : items) all.push_back(&p);
            ok = write_ply_file(opt.path, all, opt, err);
            if (ok) files.push_back(opt.path);
        } else {
            for (auto& p : items) {
                std::string fp = pp.dir + pp.base + "_" + p.fileTag + ".ply";
                ok = write_ply_file(fp, {&p}, opt, err);
                if (!ok) break;
                files.push_back(fp);
            }
        }
        break;
    }
    if (!ok) return false;

    ModelExportResult res;
    res.inputHash = hash.hex();
    std::ostringstream rep;
    bool gl = opt.format == ModelFormat::GLB || opt.format == ModelFormat::GLTF;
    rep << "export " << model_format_name(opt.format) << ": " << items.size() << " item(s), units "
        << (gl ? "m" : model_units_name(opt.units)) << ", frame " << (gl ? "glTF(+Y up)" : model_frame_name(opt.frame)) << "\n";
    Json jitems = Json::array();
    for (size_t i = 0; i < items.size(); i++) {
        MeshReport r = analyze_mesh(items[i].mesh);
        r.name = items[i].name;
        r.label = items[i].label;
        char b[512];
        std::snprintf(b, sizeof b,
                      "  %-20s label %3d  tris %8zu  verts %8zu  %s  boundary %zu  nonmanifold %zu  inconsistent %zu  "
                      "components %zu  euler %lld  area %.1f mm2  volume %.1f mm3\n",
                      r.name.c_str(), r.label, r.triangles, r.vertices, r.watertight() ? "watertight" : "OPEN",
                      r.boundaryEdges, r.nonManifoldEdges, r.inconsistentEdges, r.components, r.euler, r.areaMm2,
                      r.volumeMm3);
        rep << b;
        Json j = Json::object();
        j.set("name", r.name);
        j.set("label", r.label);
        Json c = Json::array();
        for (int k = 0; k < 4; k++) c.push((int)items[i].rgba[k]);
        j.set("color", c);
        j.set("inputTriangles", inputTris[i]);
        j.set("triangles", r.triangles);
        j.set("vertices", r.vertices);
        Json t = Json::object();
        t.set("watertight", r.watertight());
        t.set("boundaryEdges", r.boundaryEdges);
        t.set("nonManifoldEdges", r.nonManifoldEdges);
        t.set("inconsistentEdges", r.inconsistentEdges);
        t.set("degenerateTriangles", r.degenerateTriangles);
        t.set("components", r.components);
        t.set("eulerCharacteristic", (double)r.euler);
        t.set("areaMm2", r.areaMm2);
        t.set("volumeMm3", r.volumeMm3);
        j.set("topology", t);
        jitems.push(j);
        res.items.push_back(r);
    }
    if (opt.writeSidecar) {
        std::string sc = pp.dir + pp.base + ".provenance.json";
        Json root = Json::object();
        root.set("generator", "dicomviewer model export");
        root.set("version", opt.programVersion.empty() ? std::string(model_export_version()) : opt.programVersion);
        root.set("format", model_format_name(opt.format));
        Json jf = Json::array();
        for (auto& f : files) jf.push(file_name_only(f));
        root.set("files", jf);
        root.set("units", gl ? "m" : model_units_name(opt.units));
        root.set("frame", gl ? "glTF +Y up: (x, y, z) = (x_ras, z_ras, -y_ras) = (-x_lps, z_lps, y_lps)"
                             : (opt.frame == ModelFrame::RAS ? "RAS: +x right, +y anterior, +z superior"
                                                             : "LPS: +x left, +y posterior, +z superior (DICOM)"));
        root.set("sceneName", opt.sceneName);
        root.set("inputHash", res.inputHash);
        if (!opt.inputDescription.empty()) root.set("input", opt.inputDescription);
        Json jo = Json::object();
        jo.set("smoothIterations", opt.smoothIterations);
        jo.set("smoothLambda", (double)opt.smoothLambda);
        jo.set("smoothMu", (double)opt.smoothMu);
        jo.set("decimateFraction", (double)opt.decimateFraction);
        jo.set("normals", opt.normals);
        if (opt.format == ModelFormat::STL) { jo.set("mergeStl", opt.mergeStl); jo.set("stlFaceColors", opt.stlFaceColors); }
        if (opt.format == ModelFormat::PLY) { jo.set("plySingleFile", opt.plySingleFile); jo.set("plyLabel", opt.plyLabel); }
        root.set("options", jo);
        root.set("items", jitems);
        std::ofstream f(sc, std::ios::binary);
        std::string js = root.dump(2) + "\n";
        f.write(js.data(), (std::streamsize)js.size());
        f.close();
        if (!f) return fail(err, "cannot write " + sc);
        files.push_back(sc);
        res.sidecarPath = sc;
    }
    for (auto& f : files) rep << "  wrote " << f << "\n";
    res.files = files;
    if (report) *report = rep.str();
    if (result) *result = std::move(res);
    return true;
}

// ================================================================== readers
namespace {

bool slurp(const std::string& path, std::vector<uint8_t>& d, std::string* err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return fail(err, "cannot open " + path);
    d.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return true;
}

// "key=value" token from a whitespace separated string.
std::string kv_token(const std::string& s, const std::string& key) {
    std::istringstream is(s);
    std::string t;
    while (is >> t)
        if (t.compare(0, key.size() + 1, key + "=") == 0) return t.substr(key.size() + 1);
    return "";
}

bool read_gltf(const std::string& path, ImportedModel& out, std::string* err) {
    cgltf_options o;
    std::memset(&o, 0, sizeof o);
    cgltf_data* d = nullptr;
    if (cgltf_parse_file(&o, path.c_str(), &d) != cgltf_result_success) return fail(err, "cgltf: cannot parse " + path);
    if (cgltf_load_buffers(&o, d, path.c_str()) != cgltf_result_success) {
        cgltf_free(d);
        return fail(err, "cgltf: cannot load buffers of " + path);
    }
    if (cgltf_validate(d) != cgltf_result_success) {
        cgltf_free(d);
        return fail(err, "cgltf: validation failed for " + path);
    }
    out.units = "m";
    out.frame = "glTF";
    if (d->scene && d->scene->name) out.sceneName = d->scene->name;
    else if (d->scenes_count && d->scenes[0].name) out.sceneName = d->scenes[0].name;
    for (cgltf_size ni = 0; ni < d->nodes_count; ni++) {
        cgltf_node* nd = &d->nodes[ni];
        if (!nd->mesh) continue;
        float W[16];
        cgltf_node_transform_world(nd, W);
        for (cgltf_size pi = 0; pi < nd->mesh->primitives_count; pi++) {
            cgltf_primitive* pr = &nd->mesh->primitives[pi];
            if (pr->type != cgltf_primitive_type_triangles) continue;
            cgltf_accessor* ap = nullptr;
            for (cgltf_size a = 0; a < pr->attributes_count; a++)
                if (pr->attributes[a].type == cgltf_attribute_type_position) ap = pr->attributes[a].data;
            if (!ap) continue;
            ImportedItem it;
            it.name = nd->name ? nd->name : (nd->mesh->name ? nd->mesh->name : "");
            std::vector<float> P(ap->count * 3);
            cgltf_accessor_unpack_floats(ap, P.data(), P.size());
            it.pos.resize(P.size());
            for (size_t v = 0; v < ap->count; v++) {
                const float* p = &P[v * 3];
                for (int r = 0; r < 3; r++) it.pos[v * 3 + r] = W[r] * p[0] + W[4 + r] * p[1] + W[8 + r] * p[2] + W[12 + r];
            }
            if (pr->indices) {
                it.idx.resize(pr->indices->count);
                for (size_t i = 0; i < pr->indices->count; i++) it.idx[i] = (uint32_t)cgltf_accessor_read_index(pr->indices, i);
            } else {
                it.idx.resize(ap->count);
                for (size_t i = 0; i < ap->count; i++) it.idx[i] = (uint32_t)i;
            }
            std::string alpha = "OPAQUE";
            bool ds = false;
            if (pr->material) {
                const float* c = pr->material->pbr_metallic_roughness.base_color_factor;
                for (int k = 0; k < 4; k++) it.rgba[k] = (uint8_t)std::lround(std::max(0.f, std::min(1.f, c[k])) * 255.f);
                it.hasColor = true;
                alpha = pr->material->alpha_mode == cgltf_alpha_mode_blend ? "BLEND"
                        : pr->material->alpha_mode == cgltf_alpha_mode_mask ? "MASK" : "OPAQUE";
                ds = pr->material->double_sided != 0;
            }
            const char* ex = nd->extras.data;
            if (!ex && pr->material) ex = pr->material->extras.data;
            if (ex) {
                Json j;
                if (Json::parse(ex, j) && j.has("label")) it.label = j.get("label").asInt(-1);
            }
            out.items.push_back(std::move(it));
            out.alphaModes.push_back(alpha);
            out.doubleSided.push_back(ds);
        }
    }
    cgltf_free(d);
    return true;
}

bool read_obj(const std::string& path, ImportedModel& out, std::string* err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return fail(err, "cannot open " + path);
    PathParts pp = split_path(path);
    std::vector<float> V;
    std::map<std::string, std::array<float, 4>> mtl;
    std::map<std::string, size_t> nameIndex;
    std::vector<std::string> itemMtl;
    struct Tmp { std::vector<int64_t> corners; };
    std::vector<Tmp> tmp;
    std::string line;
    auto ensure_item = [&](const std::string& name) {
        out.items.push_back(ImportedItem());
        out.items.back().name = name;
        tmp.push_back(Tmp());
        itemMtl.push_back("");
    };
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream is(line);
        std::string k;
        if (!(is >> k)) continue;
        if (k == "#") {
            std::string a;
            if (is >> a) {
                if (a == "units") {
                    std::string u, fw, fr;
                    is >> u >> fw >> fr;
                    out.units = u;
                    if (fw == "frame") out.frame = fr;
                } else if (a == "label" && !out.items.empty()) {
                    is >> out.items.back().label;
                }
            }
        } else if (k == "mtllib") {
            std::string mf;
            std::getline(is, mf);
            mf.erase(0, mf.find_first_not_of(' '));
            std::ifstream m(pp.dir + mf, std::ios::binary);
            std::string ml, cur;
            while (std::getline(m, ml)) {
                std::istringstream ms(ml);
                std::string mk;
                if (!(ms >> mk)) continue;
                if (mk == "newmtl") { ms >> cur; mtl[cur] = {0.8f, 0.8f, 0.8f, 1.f}; }
                else if (mk == "Kd" && !cur.empty()) ms >> mtl[cur][0] >> mtl[cur][1] >> mtl[cur][2];
                else if (mk == "d" && !cur.empty()) ms >> mtl[cur][3];
            }
        } else if (k == "o") {
            std::string n;
            is >> n;
            ensure_item(n);
        } else if (k == "g") {
            if (out.items.empty()) { std::string n; is >> n; ensure_item(n); }
        } else if (k == "usemtl") {
            if (out.items.empty()) ensure_item("default");
            is >> itemMtl.back();
        } else if (k == "v") {
            float x = 0, y = 0, z = 0;
            is >> x >> y >> z;
            V.push_back(x); V.push_back(y); V.push_back(z);
        } else if (k == "f") {
            if (out.items.empty()) ensure_item("default");
            std::vector<int64_t> poly;
            std::string t;
            while (is >> t) {
                long long vi = std::atoll(t.c_str());
                if (vi < 0) vi = (long long)(V.size() / 3) + vi + 1;
                poly.push_back(vi - 1);
            }
            for (size_t i = 1; i + 1 < poly.size(); i++) {
                tmp.back().corners.push_back(poly[0]);
                tmp.back().corners.push_back(poly[i]);
                tmp.back().corners.push_back(poly[i + 1]);
            }
        }
    }
    size_t nv = V.size() / 3;
    for (size_t i = 0; i < out.items.size(); i++) {
        ImportedItem& it = out.items[i];
        std::unordered_map<int64_t, uint32_t> remap;
        for (int64_t c : tmp[i].corners) {
            if (c < 0 || (size_t)c >= nv) return fail(err, "obj: face index out of range");
            auto r = remap.emplace(c, (uint32_t)(it.pos.size() / 3));
            if (r.second) for (int a = 0; a < 3; a++) it.pos.push_back(V[(size_t)c * 3 + a]);
            it.idx.push_back(r.first->second);
        }
        auto m = mtl.find(itemMtl[i]);
        if (m != mtl.end()) {
            it.hasColor = true;
            for (int k = 0; k < 4; k++) it.rgba[k] = (uint8_t)std::lround(std::max(0.f, std::min(1.f, m->second[k])) * 255.f);
        }
    }
    // drop items without faces (e.g. a 'g' line before an 'o')
    std::vector<ImportedItem> keep;
    for (auto& it : out.items) if (!it.idx.empty()) keep.push_back(std::move(it));
    out.items.swap(keep);
    return true;
}

bool read_stl(const std::string& path, ImportedModel& out, std::string* err) {
    std::vector<uint8_t> d;
    if (!slurp(path, d, err)) return false;
    if (d.size() < 84) return fail(err, "stl: too short");
    uint32_t n = r32(&d[80]);
    if (84 + (uint64_t)n * 50 != d.size()) return fail(err, "stl: not a binary STL (size mismatch)");
    std::string hdr((const char*)d.data(), 80);
    out.units = kv_token(hdr, "units");
    out.frame = kv_token(hdr, "frame");
    ImportedItem it;
    it.name = kv_token(hdr, "name");
    if (it.name.empty()) it.name = "merged";
    bool anyColor = false;
    for (uint32_t t = 0; t < n; t++) {
        const uint8_t* r = &d[84 + (size_t)t * 50];
        for (int k = 0; k < 3; k++) {
            float p[3];
            std::memcpy(p, r + 12 + k * 12, 12);
            for (int a = 0; a < 3; a++) it.pos.push_back(p[a]);
            it.idx.push_back(t * 3 + k);
        }
        uint16_t c = r16(r + 48);
        if (c & 0x8000) anyColor = true;
        it.faceRgb.push_back((uint8_t)(((c >> 10) & 31) << 3));
        it.faceRgb.push_back((uint8_t)(((c >> 5) & 31) << 3));
        it.faceRgb.push_back((uint8_t)((c & 31) << 3));
    }
    if (!anyColor) it.faceRgb.clear();
    else {
        it.hasColor = true;
        it.rgba[0] = it.faceRgb[0];
        it.rgba[1] = it.faceRgb[1];
        it.rgba[2] = it.faceRgb[2];
        it.rgba[3] = 255;
    }
    out.items.push_back(std::move(it));
    return true;
}

bool read_ply(const std::string& path, ImportedModel& out, std::string* err) {
    std::vector<uint8_t> d;
    if (!slurp(path, d, err)) return false;
    std::string head;
    size_t p = 0;
    {
        const char* e = "end_header\n";
        size_t at = std::string((const char*)d.data(), std::min<size_t>(d.size(), 1 << 20)).find(e);
        if (at == std::string::npos || d.size() < 4 || std::memcmp(d.data(), "ply", 3) != 0) return fail(err, "ply: bad header");
        head.assign((const char*)d.data(), at);
        p = at + std::strlen(e);
    }
    struct Prop { std::string name, type, countType; bool list = false; };
    struct Elem { std::string name; size_t count = 0; std::vector<Prop> props; };
    std::vector<Elem> elems;
    std::string fmt;
    struct Obj { size_t v0, vn, f0, fn; int label; std::string name; };
    std::vector<Obj> objs;
    std::istringstream hs(head);
    std::string line;
    while (std::getline(hs, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream ls(line);
        std::string k;
        ls >> k;
        if (k == "format") ls >> fmt;
        else if (k == "element") { Elem e; ls >> e.name >> e.count; elems.push_back(e); }
        else if (k == "property" && !elems.empty()) {
            Prop pr;
            std::string t;
            ls >> t;
            if (t == "list") { pr.list = true; ls >> pr.countType >> pr.type >> pr.name; }
            else { pr.type = t; ls >> pr.name; }
            elems.back().props.push_back(pr);
        } else if (k == "comment") {
            std::string a;
            ls >> a;
            if (a == "units") {
                std::string u, fw, fr;
                ls >> u >> fw >> fr;
                out.units = u;
                if (fw == "frame") out.frame = fr;
            } else if (a == "object") {
                Obj o{};
                std::string w;
                ls >> w >> o.v0 >> w >> o.vn >> w >> o.f0 >> w >> o.fn >> w >> o.label >> w;
                std::getline(ls, o.name);
                if (!o.name.empty() && o.name[0] == ' ') o.name.erase(0, 1);
                objs.push_back(o);
            }
        }
    }
    bool ascii = fmt == "ascii", le = fmt == "binary_little_endian";
    if (!ascii && !le) return fail(err, "ply: unsupported format " + fmt);
    auto tsize = [](const std::string& t) {
        if (t == "char" || t == "uchar" || t == "int8" || t == "uint8") return 1;
        if (t == "short" || t == "ushort" || t == "int16" || t == "uint16") return 2;
        if (t == "int" || t == "uint" || t == "float" || t == "int32" || t == "uint32" || t == "float32") return 4;
        if (t == "double" || t == "float64") return 8;
        return 0;
    };
    std::string asciiBody;
    std::istringstream as;
    if (ascii) { asciiBody.assign((const char*)d.data() + p, d.size() - p); as.str(asciiBody); }
    auto readv = [&](const std::string& t, bool& ok) -> double {
        if (ascii) { double v = 0; if (!(as >> v)) ok = false; return v; }
        int s = tsize(t);
        if (!s || p + s > d.size()) { ok = false; return 0; }
        const uint8_t* b = &d[p];
        p += s;
        if (t == "char" || t == "int8") return (int8_t)b[0];
        if (t == "uchar" || t == "uint8") return b[0];
        if (t == "short" || t == "int16") return (int16_t)r16(b);
        if (t == "ushort" || t == "uint16") return r16(b);
        if (t == "int" || t == "int32") return (int32_t)r32(b);
        if (t == "uint" || t == "uint32") return r32(b);
        if (t == "float" || t == "float32") { float f; std::memcpy(&f, b, 4); return f; }
        double v; std::memcpy(&v, b, 8); return v;
    };
    std::vector<float> P;
    std::vector<uint8_t> C;
    std::vector<int> L;
    std::vector<uint32_t> F;
    bool hasC = false, hasL = false;
    for (const Elem& e : elems) {
        for (size_t i = 0; i < e.count; i++) {
            float xyz[3] = {0, 0, 0};
            uint8_t col[4] = {200, 200, 200, 255};
            int lab = -1;
            for (const Prop& pr : e.props) {
                bool ok = true;
                if (pr.list) {
                    int n = (int)readv(pr.countType, ok);
                    std::vector<uint32_t> poly(n);
                    for (int q = 0; q < n; q++) poly[q] = (uint32_t)readv(pr.type, ok);
                    if (e.name == "face" && (pr.name == "vertex_indices" || pr.name == "vertex_index"))
                        for (int q = 1; q + 1 < n; q++) { F.push_back(poly[0]); F.push_back(poly[q]); F.push_back(poly[q + 1]); }
                } else {
                    double v = readv(pr.type, ok);
                    if (e.name == "vertex") {
                        if (pr.name == "x") xyz[0] = (float)v;
                        else if (pr.name == "y") xyz[1] = (float)v;
                        else if (pr.name == "z") xyz[2] = (float)v;
                        else if (pr.name == "red") { col[0] = (uint8_t)v; hasC = true; }
                        else if (pr.name == "green") col[1] = (uint8_t)v;
                        else if (pr.name == "blue") col[2] = (uint8_t)v;
                        else if (pr.name == "alpha") col[3] = (uint8_t)v;
                        else if (pr.name == "label") { lab = (int)v; hasL = true; }
                    }
                }
                if (!ok) return fail(err, "ply: truncated body");
            }
            if (e.name == "vertex") {
                P.insert(P.end(), xyz, xyz + 3);
                C.insert(C.end(), col, col + 4);
                L.push_back(lab);
            }
        }
    }
    size_t nv = P.size() / 3, nf = F.size() / 3;
    for (uint32_t i : F) if (i >= nv) return fail(err, "ply: face index out of range");
    if (objs.empty()) objs.push_back(Obj{0, nv, 0, nf, -1, "ply"});
    for (const Obj& o : objs) {
        if (o.v0 + o.vn > nv || o.f0 + o.fn > nf) return fail(err, "ply: object ranges exceed element counts");
        ImportedItem it;
        it.name = o.name;
        it.label = o.label;
        it.pos.assign(P.begin() + o.v0 * 3, P.begin() + (o.v0 + o.vn) * 3);
        for (size_t f = o.f0; f < o.f0 + o.fn; f++)
            for (int k = 0; k < 3; k++) {
                uint32_t i = F[f * 3 + k];
                if (i < o.v0 || i >= o.v0 + o.vn) return fail(err, "ply: object face references foreign vertex");
                it.idx.push_back((uint32_t)(i - o.v0));
            }
        if (hasC && o.vn) { it.hasColor = true; std::memcpy(it.rgba, &C[o.v0 * 4], 4); }
        if (hasL && o.vn && it.label < 0) it.label = L[o.v0];
        out.items.push_back(std::move(it));
    }
    return true;
}

// Minimal XML tag scanner: calls fn(name, attrs, selfClosing, closing, textAfter).
struct XmlTag {
    std::string name;
    std::map<std::string, std::string> attr;
    bool closing = false, selfClosing = false;
    std::string text;  // character data up to the next tag
};
std::string xml_unescape(const std::string& s) {
    std::string r;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != '&') { r += s[i]; continue; }
        size_t e = s.find(';', i);
        if (e == std::string::npos) { r += s[i]; continue; }
        std::string ent = s.substr(i + 1, e - i - 1);
        if (ent == "amp") r += '&';
        else if (ent == "lt") r += '<';
        else if (ent == "gt") r += '>';
        else if (ent == "quot") r += '"';
        else if (ent == "apos") r += '\'';
        else if (!ent.empty() && ent[0] == '#') r += (char)std::strtol(ent.c_str() + (ent.size() > 1 && ent[1] == 'x' ? 2 : 1), nullptr, ent.size() > 1 && ent[1] == 'x' ? 16 : 10);
        else r += "&" + ent + ";";
        i = e;
    }
    return r;
}
bool xml_scan(const std::string& x, std::vector<XmlTag>& tags) {
    size_t p = 0;
    while ((p = x.find('<', p)) != std::string::npos) {
        if (x.compare(p, 4, "<!--") == 0) { p = x.find("-->", p); if (p == std::string::npos) return false; p += 3; continue; }
        if (x.compare(p, 2, "<?") == 0) { p = x.find("?>", p); if (p == std::string::npos) return false; p += 2; continue; }
        size_t e = p + 1;
        char q = 0;
        while (e < x.size() && (q || x[e] != '>')) {
            if (q) { if (x[e] == q) q = 0; }
            else if (x[e] == '"' || x[e] == '\'') q = x[e];
            e++;
        }
        if (e >= x.size()) return false;
        std::string body = x.substr(p + 1, e - p - 1);
        XmlTag t;
        if (!body.empty() && body[0] == '/') { t.closing = true; body.erase(0, 1); }
        if (!body.empty() && body.back() == '/') { t.selfClosing = true; body.pop_back(); }
        size_t i = 0;
        while (i < body.size() && !std::isspace((unsigned char)body[i])) i++;
        t.name = body.substr(0, i);
        size_t c = t.name.find(':');
        if (c != std::string::npos && t.name.compare(0, 4, "xml:") != 0) t.name = t.name.substr(c + 1);
        while (i < body.size()) {
            while (i < body.size() && std::isspace((unsigned char)body[i])) i++;
            size_t eq = body.find('=', i);
            if (eq == std::string::npos) break;
            std::string k = body.substr(i, eq - i);
            while (!k.empty() && std::isspace((unsigned char)k.back())) k.pop_back();
            size_t vq = eq + 1;
            while (vq < body.size() && std::isspace((unsigned char)body[vq])) vq++;
            if (vq >= body.size()) return false;
            char qc = body[vq];
            size_t ve = body.find(qc, vq + 1);
            if (ve == std::string::npos) return false;
            t.attr[k] = xml_unescape(body.substr(vq + 1, ve - vq - 1));
            i = ve + 1;
        }
        size_t nx = x.find('<', e + 1);
        t.text = xml_unescape(x.substr(e + 1, (nx == std::string::npos ? x.size() : nx) - e - 1));
        tags.push_back(std::move(t));
        p = e + 1;
    }
    return true;
}

bool read_3mf(const std::string& path, ImportedModel& out, std::string* err) {
    std::vector<ZipEntryIn> z;
    if (!zip_read(path, z, err)) return false;
    const ZipEntryIn *ct = nullptr, *rels = nullptr, *model = nullptr;
    for (auto& e : z) {
        if (e.name == "[Content_Types].xml") ct = &e;
        if (e.name == "_rels/.rels") rels = &e;
    }
    if (!ct || !rels) return fail(err, "3mf: missing [Content_Types].xml or _rels/.rels");
    std::string relsText(rels->data.begin(), rels->data.end()), ctText(ct->data.begin(), ct->data.end());
    if (ctText.find("application/vnd.ms-package.3dmanufacturing-3dmodel+xml") == std::string::npos)
        return fail(err, "3mf: content types lack the 3D model type");
    std::vector<XmlTag> rt;
    if (!xml_scan(relsText, rt)) return fail(err, "3mf: malformed _rels/.rels");
    std::string target;
    for (auto& t : rt)
        if (t.name == "Relationship" && t.attr["Type"] == "http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel")
            target = t.attr["Target"];
    if (target.empty()) return fail(err, "3mf: no 3D model relationship");
    if (target[0] == '/') target.erase(0, 1);
    for (auto& e : z)
        if (e.name == target) model = &e;
    if (!model) return fail(err, "3mf: model part " + target + " missing");
    std::string mx(model->data.begin(), model->data.end());
    std::vector<XmlTag> tags;
    if (!xml_scan(mx, tags)) return fail(err, "3mf: malformed model XML");
    std::map<std::string, std::vector<std::pair<std::string, std::string>>> bases;  // group id -> (name, color)
    std::string curGroup, curMeta;
    std::map<std::string, size_t> objIndex;
    std::vector<std::string> buildIds;
    ImportedItem* cur = nullptr;
    std::vector<ImportedItem> objs;
    std::vector<std::string> objIds;
    bool sawModel = false;
    for (auto& t : tags) {
        if (t.closing) {
            if (t.name == "object") cur = nullptr;
            continue;
        }
        if (t.name == "model") {
            sawModel = true;
            std::string u = t.attr.count("unit") ? t.attr["unit"] : "millimeter";
            out.units = u == "millimeter" ? "mm" : u == "meter" ? "m" : u;
        } else if (t.name == "metadata") {
            if (t.attr["name"] == "Title") out.sceneName = t.text;
            if (t.attr["name"] == "Description") out.frame = kv_token(t.text, "frame");
        } else if (t.name == "basematerials") {
            curGroup = t.attr["id"];
        } else if (t.name == "base") {
            bases[curGroup].push_back({t.attr["name"], t.attr["displaycolor"]});
        } else if (t.name == "object") {
            objs.push_back(ImportedItem());
            objIds.push_back(t.attr["id"]);
            cur = &objs.back();
            cur->name = t.attr["name"];
            if (t.attr.count("partnumber")) cur->label = std::atoi(t.attr["partnumber"].c_str());
            if (t.attr.count("pid")) {
                auto g = bases.find(t.attr["pid"]);
                size_t pi = (size_t)std::atoi(t.attr["pindex"].c_str());
                if (g != bases.end() && pi < g->second.size()) {
                    const std::string& c = g->second[pi].second;
                    if (c.size() >= 7 && c[0] == '#') {
                        cur->hasColor = true;
                        for (int k = 0; k < 3; k++) cur->rgba[k] = (uint8_t)std::strtol(c.substr(1 + k * 2, 2).c_str(), nullptr, 16);
                        cur->rgba[3] = c.size() >= 9 ? (uint8_t)std::strtol(c.substr(7, 2).c_str(), nullptr, 16) : 255;
                    }
                }
            }
        } else if (t.name == "vertex" && cur) {
            cur->pos.push_back(std::strtof(t.attr["x"].c_str(), nullptr));
            cur->pos.push_back(std::strtof(t.attr["y"].c_str(), nullptr));
            cur->pos.push_back(std::strtof(t.attr["z"].c_str(), nullptr));
        } else if (t.name == "triangle" && cur) {
            for (const char* k : {"v1", "v2", "v3"}) cur->idx.push_back((uint32_t)std::strtoul(t.attr[k].c_str(), nullptr, 10));
        } else if (t.name == "item") {
            buildIds.push_back(t.attr["objectid"]);
        }
    }
    if (!sawModel) return fail(err, "3mf: no <model> element");
    for (size_t i = 0; i < objs.size(); i++) {
        for (uint32_t v : objs[i].idx)
            if ((size_t)v * 3 >= objs[i].pos.size()) return fail(err, "3mf: triangle index out of range");
        objIndex[objIds[i]] = i;
    }
    for (auto& id : buildIds) {
        auto it = objIndex.find(id);
        if (it == objIndex.end()) return fail(err, "3mf: build item references unknown object " + id);
        out.items.push_back(objs[it->second]);
    }
    return true;
}

}  // namespace

bool read_model_file(const std::string& path, ImportedModel& out, std::string* err) {
    out = ImportedModel();
    bool ok = false;
    ModelFormat f = model_format_from_path(path, &ok);
    if (!ok) return fail(err, "unknown model extension: " + path);
    out.format = f;
    switch (f) {
    case ModelFormat::GLB:
    case ModelFormat::GLTF: return read_gltf(path, out, err);
    case ModelFormat::OBJ: return read_obj(path, out, err);
    case ModelFormat::STL: return read_stl(path, out, err);
    case ModelFormat::PLY: return read_ply(path, out, err);
    case ModelFormat::ThreeMF: return read_3mf(path, out, err);
    }
    return false;
}

bool imported_to_lps_mm(ImportedModel& m, std::string* err) {
    if (m.frame == "glTF") {
        for (auto& it : m.items)
            for (size_t v = 0; v + 2 < it.pos.size(); v += 3) {
                float x = it.pos[v], y = it.pos[v + 1], z = it.pos[v + 2];
                it.pos[v] = -x * 1000.f;
                it.pos[v + 1] = z * 1000.f;
                it.pos[v + 2] = y * 1000.f;
            }
        m.frame = "LPS";
        m.units = "mm";
        return true;
    }
    double s;
    if (m.units == "mm") s = 1;
    else if (m.units == "m") s = 1000;
    else return fail(err, "unknown units '" + m.units + "'");
    bool ras;
    if (m.frame == "RAS") ras = true;
    else if (m.frame == "LPS") ras = false;
    else return fail(err, "unknown frame '" + m.frame + "'");
    for (auto& it : m.items)
        for (size_t v = 0; v + 2 < it.pos.size(); v += 3) {
            double sx = ras ? -s : s;
            it.pos[v] = (float)(it.pos[v] * sx);
            it.pos[v + 1] = (float)(it.pos[v + 1] * sx);
            it.pos[v + 2] = (float)(it.pos[v + 2] * s);
        }
    m.frame = "LPS";
    m.units = "mm";
    return true;
}

}  // namespace dicom
