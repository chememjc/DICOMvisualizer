// mesh_io.cpp - GLB / PLY / OBJ / STL writers and readers (see mesh.h for conventions).
#define CGLTF_IMPLEMENTATION
#include "../../third_party/cgltf/cgltf.h"

#include "mesh.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <unordered_map>

#include "json.h"

namespace dicom {

static bool fail(std::string* err, const std::string& m) {
    if (err) *err = m;
    return false;
}

// LPS <-> RAS / glTF conversions
static inline void lps_to_ras(const float* p, float* o) { o[0] = -p[0]; o[1] = -p[1]; o[2] = p[2]; }
static inline void ras_to_lps(const float* p, float* o) { o[0] = -p[0]; o[1] = -p[1]; o[2] = p[2]; }
static inline void lps_to_gltf(const float* p, float* o, float s) { o[0] = -p[0] * s; o[1] = p[2] * s; o[2] = p[1] * s; }
static inline void gltf_to_lps(const float* p, float* o, float s) { o[0] = -p[0] * s; o[1] = p[2] * s; o[2] = p[1] * s; }

static std::string base_name(const std::string& path) {
    size_t s = path.find_last_of('/');
    std::string f = s == std::string::npos ? path : path.substr(s + 1);
    size_t d = f.find_last_of('.');
    return d == std::string::npos ? f : f.substr(0, d);
}
static std::string safe_name(const std::string& n) {
    std::string r;
    for (char c : n) r += (std::isalnum((unsigned char)c) || c == '_' || c == '-') ? c : '_';
    return r.empty() ? "mesh" : r;
}

// ------------------------------------------------------------------ GLB
bool write_glb(const std::string& path, const std::vector<Mesh>& meshes, std::string* err) {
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
    for (const Mesh& m : meshes) {
        if (m.triangleCount() == 0) continue;
        size_t nv = m.vertexCount();
        std::vector<float> P(nv * 3), N(nv * 3);
        float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
        for (size_t v = 0; v < nv; v++) {
            lps_to_gltf(&m.pos[v * 3], &P[v * 3], 0.001f);
            if (m.nrm.size() == m.pos.size()) lps_to_gltf(&m.nrm[v * 3], &N[v * 3], 1.0f);
            else { N[v * 3] = 0; N[v * 3 + 1] = 1; N[v * 3 + 2] = 0; }
            for (int a = 0; a < 3; a++) { mn[a] = std::min(mn[a], P[v * 3 + a]); mx[a] = std::max(mx[a], P[v * 3 + a]); }
        }
        int vp = addView(P.data(), P.size() * 4, 34962), vn = addView(N.data(), N.size() * 4, 34962),
            vi = addView(m.idx.data(), m.idx.size() * 4, 34963);
        auto acc = [&](int view, int ctype, size_t count, const char* type) {
            Json a = Json::object();
            a.set("bufferView", view);
            a.set("componentType", ctype);
            a.set("count", count);
            a.set("type", type);
            accessors.push(a);
            return (int)accessors.size() - 1;
        };
        int ap = acc(vp, 5126, nv, "VEC3");
        {
            Json& a = const_cast<Json&>(accessors.at(ap));
            Json jmin = Json::array(), jmax = Json::array();
            for (int k = 0; k < 3; k++) { jmin.push((double)mn[k]); jmax.push((double)mx[k]); }
            a.set("min", jmin);
            a.set("max", jmax);
        }
        int an = acc(vn, 5126, nv, "VEC3");
        int ai = acc(vi, 5125, m.idx.size(), "SCALAR");
        Json mat = Json::object();
        mat.set("name", m.name);
        Json pbr = Json::object();
        Json col = Json::array();
        for (int k = 0; k < 4; k++) col.push(m.rgba[k] / 255.0);
        pbr.set("baseColorFactor", col);
        pbr.set("metallicFactor", 0.0);
        pbr.set("roughnessFactor", 0.6);
        mat.set("pbrMetallicRoughness", pbr);
        mat.set("doubleSided", true);
        if (m.rgba[3] < 255) mat.set("alphaMode", "BLEND");
        Json ex = Json::object();
        ex.set("label", m.label);
        mat.set("extras", ex);
        mats.push(mat);
        Json prim = Json::object();
        Json attr = Json::object();
        attr.set("POSITION", ap);
        attr.set("NORMAL", an);
        prim.set("attributes", attr);
        prim.set("indices", ai);
        prim.set("material", (int)mats.size() - 1);
        prim.set("mode", 4);
        Json prims = Json::array();
        prims.push(prim);
        Json jm = Json::object();
        jm.set("name", m.name);
        jm.set("primitives", prims);
        jmeshes.push(jm);
        Json node = Json::object();
        node.set("name", m.name);
        node.set("mesh", (int)jmeshes.size() - 1);
        node.set("extras", ex);
        nodes.push(node);
        sceneNodes.push((int)nodes.size() - 1);
    }
    if (nodes.size() == 0) return fail(err, "write_glb: no non-empty meshes");
    Json root = Json::object();
    Json asset = Json::object();
    asset.set("version", "2.0");
    asset.set("generator", "dicomproc");
    root.set("asset", asset);
    root.set("scene", 0);
    Json scene = Json::object();
    scene.set("name", "spine");
    scene.set("nodes", sceneNodes);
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
    Json bufs = Json::array();
    bufs.push(buf);
    root.set("buffers", bufs);
    std::string js = root.dump(-1);
    while (js.size() % 4) js += ' ';
    std::ofstream f(path, std::ios::binary);
    if (!f) return fail(err, "cannot write " + path);
    auto w32 = [&](uint32_t v) { f.write((const char*)&v, 4); };
    w32(0x46546C67);
    w32(2);
    w32((uint32_t)(12 + 8 + js.size() + 8 + bin.size()));
    w32((uint32_t)js.size());
    w32(0x4E4F534A);
    f.write(js.data(), (std::streamsize)js.size());
    w32((uint32_t)bin.size());
    w32(0x004E4942);
    f.write((const char*)bin.data(), (std::streamsize)bin.size());
    return (bool)f || fail(err, "write error " + path);
}

static bool read_glb(const std::string& path, std::vector<Mesh>& out, std::string* err) {
    cgltf_options opt;
    std::memset(&opt, 0, sizeof opt);
    cgltf_data* d = nullptr;
    if (cgltf_parse_file(&opt, path.c_str(), &d) != cgltf_result_success) return fail(err, "cgltf: cannot parse " + path);
    if (cgltf_load_buffers(&opt, d, path.c_str()) != cgltf_result_success) {
        cgltf_free(d);
        return fail(err, "cgltf: cannot load buffers of " + path);
    }
    for (cgltf_size ni = 0; ni < d->nodes_count; ni++) {
        cgltf_node* nd = &d->nodes[ni];
        if (!nd->mesh) continue;
        float W[16];
        cgltf_node_transform_world(nd, W);
        for (cgltf_size pi = 0; pi < nd->mesh->primitives_count; pi++) {
            cgltf_primitive* pr = &nd->mesh->primitives[pi];
            if (pr->type != cgltf_primitive_type_triangles) continue;
            cgltf_accessor *ap = nullptr, *an = nullptr;
            for (cgltf_size a = 0; a < pr->attributes_count; a++) {
                if (pr->attributes[a].type == cgltf_attribute_type_position) ap = pr->attributes[a].data;
                if (pr->attributes[a].type == cgltf_attribute_type_normal) an = pr->attributes[a].data;
            }
            if (!ap) continue;
            Mesh m;
            m.name = nd->name ? nd->name : (nd->mesh->name ? nd->mesh->name : "mesh");
            std::vector<float> P(ap->count * 3);
            cgltf_accessor_unpack_floats(ap, P.data(), P.size());
            m.pos.resize(P.size());
            for (size_t v = 0; v < ap->count; v++) {
                float x = P[v * 3], y = P[v * 3 + 1], z = P[v * 3 + 2];
                float q[3] = {W[0] * x + W[4] * y + W[8] * z + W[12], W[1] * x + W[5] * y + W[9] * z + W[13],
                              W[2] * x + W[6] * y + W[10] * z + W[14]};
                gltf_to_lps(q, &m.pos[v * 3], 1000.0f);
            }
            if (an && an->count == ap->count) {
                std::vector<float> N(an->count * 3);
                cgltf_accessor_unpack_floats(an, N.data(), N.size());
                m.nrm.resize(N.size());
                for (size_t v = 0; v < an->count; v++) gltf_to_lps(&N[v * 3], &m.nrm[v * 3], 1.0f);
            }
            if (pr->indices) {
                m.idx.resize(pr->indices->count);
                for (size_t i = 0; i < pr->indices->count; i++) m.idx[i] = (uint32_t)cgltf_accessor_read_index(pr->indices, i);
            } else {
                for (size_t i = 0; i < ap->count; i++) m.idx.push_back((uint32_t)i);
            }
            if (pr->material) {
                const float* c = pr->material->pbr_metallic_roughness.base_color_factor;
                for (int k = 0; k < 4; k++) m.rgba[k] = (uint8_t)std::lround(std::min(1.f, std::max(0.f, c[k])) * 255.f);
                Json j;
                const char* ex = pr->material->extras.data;
                if (!ex && nd->extras.data) ex = nd->extras.data;
                if (ex && Json::parse(ex, j) && j.has("label")) m.label = j.get("label").asInt(0);
            }
            if (nd->extras.data) {
                Json j;
                if (Json::parse(nd->extras.data, j) && j.has("label")) m.label = j.get("label").asInt(m.label);
            }
            if (m.nrm.empty()) mesh_compute_normals(m);
            out.push_back(std::move(m));
        }
    }
    cgltf_free(d);
    return true;
}

// ------------------------------------------------------------------ PLY
bool write_ply(const std::string& path, const std::vector<Mesh>& meshes, bool binary, std::string* err) {
    size_t nv = 0, nf = 0;
    for (auto& m : meshes) { nv += m.vertexCount(); nf += m.triangleCount(); }
    std::ofstream f(path, std::ios::binary);
    if (!f) return fail(err, "cannot write " + path);
    std::ostringstream h;
    h << "ply\nformat " << (binary ? "binary_little_endian" : "ascii") << " 1.0\n";
    h << "comment coordinates: RAS millimetres (x_ras=-x_lps, y_ras=-y_lps, z_ras=z_lps)\n";
    for (auto& m : meshes) {
        if (!m.triangleCount()) continue;
        h << "comment mesh " << m.label << " " << safe_name(m.name) << " " << (int)m.rgba[0] << " " << (int)m.rgba[1] << " "
          << (int)m.rgba[2] << " " << (int)m.rgba[3] << "\n";
    }
    h << "element vertex " << nv << "\nproperty float x\nproperty float y\nproperty float z\nproperty float nx\n"
      << "property float ny\nproperty float nz\nproperty uchar red\nproperty uchar green\nproperty uchar blue\n"
      << "property uchar label\nelement face " << nf << "\nproperty list uchar uint vertex_indices\nend_header\n";
    f << h.str();
    uint32_t off = 0;
    for (auto& m : meshes) {
        size_t n = m.vertexCount();
        for (size_t v = 0; v < n; v++) {
            float p[3], q[3] = {0, 0, 1};
            lps_to_ras(&m.pos[v * 3], p);
            if (m.nrm.size() == m.pos.size()) lps_to_ras(&m.nrm[v * 3], q);
            if (binary) {
                f.write((const char*)p, 12);
                f.write((const char*)q, 12);
                uint8_t c[4] = {m.rgba[0], m.rgba[1], m.rgba[2], (uint8_t)m.label};
                f.write((const char*)c, 4);
            } else {
                char b[200];
                std::snprintf(b, sizeof b, "%.7g %.7g %.7g %.6g %.6g %.6g %d %d %d %d\n", p[0], p[1], p[2], q[0], q[1], q[2],
                              m.rgba[0], m.rgba[1], m.rgba[2], m.label);
                f << b;
            }
        }
        (void)off;
    }
    off = 0;
    for (auto& m : meshes) {
        for (size_t t = 0; t + 2 < m.idx.size(); t += 3) {
            uint32_t i[3] = {m.idx[t] + off, m.idx[t + 1] + off, m.idx[t + 2] + off};
            if (binary) {
                uint8_t c = 3;
                f.write((const char*)&c, 1);
                f.write((const char*)i, 12);
            } else {
                f << "3 " << i[0] << " " << i[1] << " " << i[2] << "\n";
            }
        }
        off += (uint32_t)m.vertexCount();
    }
    return (bool)f || fail(err, "write error " + path);
}

namespace {
struct PlyProp { std::string name, type, countType; bool list = false; };
struct PlyElem { std::string name; size_t count = 0; std::vector<PlyProp> props; };
int ply_size(const std::string& t) {
    if (t == "char" || t == "uchar" || t == "int8" || t == "uint8") return 1;
    if (t == "short" || t == "ushort" || t == "int16" || t == "uint16") return 2;
    if (t == "int" || t == "uint" || t == "float" || t == "int32" || t == "uint32" || t == "float32") return 4;
    if (t == "double" || t == "float64") return 8;
    return 0;
}
double ply_conv(const unsigned char* p, const std::string& t, bool be) {
    unsigned char b[8];
    int n = ply_size(t);
    for (int i = 0; i < n; i++) b[i] = be ? p[n - 1 - i] : p[i];
    if (t == "char" || t == "int8") { int8_t v; std::memcpy(&v, b, 1); return v; }
    if (t == "uchar" || t == "uint8") return b[0];
    if (t == "short" || t == "int16") { int16_t v; std::memcpy(&v, b, 2); return v; }
    if (t == "ushort" || t == "uint16") { uint16_t v; std::memcpy(&v, b, 2); return v; }
    if (t == "int" || t == "int32") { int32_t v; std::memcpy(&v, b, 4); return v; }
    if (t == "uint" || t == "uint32") { uint32_t v; std::memcpy(&v, b, 4); return v; }
    if (t == "float" || t == "float32") { float v; std::memcpy(&v, b, 4); return v; }
    double v; std::memcpy(&v, b, 8); return v;
}
}  // namespace

static bool read_ply(const std::string& path, std::vector<Mesh>& out, std::string* err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return fail(err, "cannot open " + path);
    std::string line;
    std::getline(f, line);
    if (line.compare(0, 3, "ply") != 0) return fail(err, "not a PLY file");
    std::string fmt;
    std::vector<PlyElem> elems;
    struct Info { int label; std::string name; int rgba[4]; };
    std::vector<Info> infos;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream ss(line);
        std::string k;
        ss >> k;
        if (k == "format") ss >> fmt;
        else if (k == "comment") {
            std::string a;
            ss >> a;
            if (a == "mesh") {
                Info in;
                ss >> in.label >> in.name >> in.rgba[0] >> in.rgba[1] >> in.rgba[2] >> in.rgba[3];
                infos.push_back(in);
            }
        } else if (k == "element") {
            PlyElem e;
            ss >> e.name >> e.count;
            elems.push_back(e);
        } else if (k == "property" && !elems.empty()) {
            PlyProp p;
            std::string t;
            ss >> t;
            if (t == "list") { p.list = true; ss >> p.countType >> p.type >> p.name; }
            else { p.type = t; ss >> p.name; }
            elems.back().props.push_back(p);
        } else if (k == "end_header") break;
    }
    bool ascii = fmt == "ascii", be = fmt == "binary_big_endian";
    if (!ascii && fmt != "binary_little_endian" && !be) return fail(err, "unsupported PLY format " + fmt);
    std::vector<float> pos, nrm;
    std::vector<int> labels;
    std::vector<uint8_t> cols;
    std::vector<uint32_t> idx;
    bool hasN = false, hasL = false, hasC = false;
    for (auto& e : elems) {
        bool isV = e.name == "vertex", isF = e.name == "face";
        for (size_t r = 0; r < e.count; r++) {
            std::map<std::string, double> vals;
            std::vector<double> lst;
            for (auto& p : e.props) {
                if (p.list) {
                    double n;
                    lst.clear();
                    if (ascii) { f >> n; for (int i = 0; i < (int)n; i++) { double v; f >> v; lst.push_back(v); } }
                    else {
                        unsigned char b[8];
                        f.read((char*)b, ply_size(p.countType));
                        n = ply_conv(b, p.countType, be);
                        for (int i = 0; i < (int)n; i++) { f.read((char*)b, ply_size(p.type)); lst.push_back(ply_conv(b, p.type, be)); }
                    }
                    if (isF && (p.name == "vertex_indices" || p.name == "vertex_index"))
                        for (size_t i = 1; i + 1 < lst.size(); i++) {
                            idx.push_back((uint32_t)lst[0]); idx.push_back((uint32_t)lst[i]); idx.push_back((uint32_t)lst[i + 1]);
                        }
                } else {
                    double v;
                    if (ascii) f >> v;
                    else { unsigned char b[8]; f.read((char*)b, ply_size(p.type)); v = ply_conv(b, p.type, be); }
                    vals[p.name] = v;
                }
            }
            if (!f && !f.eof()) return fail(err, "PLY: truncated data");
            if (isV) {
                float p[3] = {(float)vals["x"], (float)vals["y"], (float)vals["z"]}, q[3];
                ras_to_lps(p, q);
                pos.insert(pos.end(), q, q + 3);
                if (vals.count("nx")) {
                    hasN = true;
                    float n[3] = {(float)vals["nx"], (float)vals["ny"], (float)vals["nz"]}, nq[3];
                    ras_to_lps(n, nq);
                    nrm.insert(nrm.end(), nq, nq + 3);
                }
                if (vals.count("red")) { hasC = true; cols.push_back((uint8_t)vals["red"]); cols.push_back((uint8_t)vals["green"]); cols.push_back((uint8_t)vals["blue"]); }
                if (vals.count("label")) { hasL = true; labels.push_back((int)vals["label"]); }
            }
        }
    }
    size_t nv = pos.size() / 3;
    std::map<int, Mesh> byLabel;
    std::vector<int> vl(nv, 0);
    if (hasL) vl = labels;
    for (size_t t = 0; t + 2 < idx.size(); t += 3)
        if (idx[t] >= nv || idx[t + 1] >= nv || idx[t + 2] >= nv) return fail(err, "PLY: index out of range");
    // vertices are kept in file order (compacted per label) so that round trips preserve indexing
    std::vector<char> used(nv, 0);
    for (size_t t = 0; t + 2 < idx.size(); t += 3)
        for (int k = 0; k < 3; k++) used[idx[t + k]] = 1;
    std::vector<int64_t> remap(nv, -1);
    for (size_t v = 0; v < nv; v++) {
        if (!used[v]) continue;
        Mesh& m = byLabel[vl[v]];
        m.label = vl[v];
        remap[v] = (int64_t)m.vertexCount();
        for (int a = 0; a < 3; a++) m.pos.push_back(pos[v * 3 + a]);
        if (hasN) for (int a = 0; a < 3; a++) m.nrm.push_back(nrm[v * 3 + a]);
        if (hasC && m.vertexCount() == 1) for (int a = 0; a < 3; a++) m.rgba[a] = cols[v * 3 + a];
    }
    for (size_t t = 0; t + 2 < idx.size(); t += 3) {
        Mesh& m = byLabel[vl[idx[t]]];
        for (int k = 0; k < 3; k++) m.idx.push_back((uint32_t)remap[idx[t + k]]);
    }
    for (auto& kv : byLabel) {
        Mesh m = std::move(kv.second);
        m.name = "label_" + std::to_string(kv.first);
        for (auto& in : infos)
            if (in.label == kv.first) { m.name = in.name; for (int a = 0; a < 4; a++) m.rgba[a] = (uint8_t)in.rgba[a]; }
        if (m.nrm.empty()) mesh_compute_normals(m);
        out.push_back(std::move(m));
    }
    return true;
}

// ------------------------------------------------------------------ OBJ
bool write_obj(const std::string& path, const std::vector<Mesh>& meshes, std::string* err) {
    std::ofstream f(path, std::ios::binary);
    if (!f) return fail(err, "cannot write " + path);
    std::string mtlPath = path;
    size_t d = mtlPath.find_last_of('.');
    mtlPath = (d == std::string::npos ? mtlPath : mtlPath.substr(0, d)) + ".mtl";
    std::string mtlName = mtlPath.substr(mtlPath.find_last_of('/') == std::string::npos ? 0 : mtlPath.find_last_of('/') + 1);
    f << "# dicomproc OBJ export, RAS millimetres (x_ras=-x_lps, y_ras=-y_lps, z_ras=z_lps)\nmtllib " << mtlName << "\n";
    std::ofstream mt(mtlPath, std::ios::binary);
    if (!mt) return fail(err, "cannot write " + mtlPath);
    size_t off = 0;
    char b[160];
    for (const Mesh& m : meshes) {
        if (!m.triangleCount()) continue;
        std::string nm = safe_name(m.name);
        f << "o " << nm << "\n# label " << m.label << "\nusemtl " << nm << "\n";
        size_t n = m.vertexCount();
        bool hn = m.nrm.size() == m.pos.size();
        for (size_t v = 0; v < n; v++) {
            float p[3];
            lps_to_ras(&m.pos[v * 3], p);
            std::snprintf(b, sizeof b, "v %.6f %.6f %.6f\n", p[0], p[1], p[2]);
            f << b;
        }
        if (hn)
            for (size_t v = 0; v < n; v++) {
                float p[3];
                lps_to_ras(&m.nrm[v * 3], p);
                std::snprintf(b, sizeof b, "vn %.5f %.5f %.5f\n", p[0], p[1], p[2]);
                f << b;
            }
        for (size_t t = 0; t + 2 < m.idx.size(); t += 3) {
            size_t a = m.idx[t] + off + 1, bb = m.idx[t + 1] + off + 1, c = m.idx[t + 2] + off + 1;
            if (hn) f << "f " << a << "//" << a << " " << bb << "//" << bb << " " << c << "//" << c << "\n";
            else f << "f " << a << " " << bb << " " << c << "\n";
        }
        off += n;
        std::snprintf(b, sizeof b, "newmtl %s\nKd %.4f %.4f %.4f\nKa 0 0 0\nKs 0.1 0.1 0.1\nd %.4f\nillum 2\n\n", nm.c_str(),
                      m.rgba[0] / 255.0, m.rgba[1] / 255.0, m.rgba[2] / 255.0, m.rgba[3] / 255.0);
        mt << b;
    }
    return (bool)f || fail(err, "write error " + path);
}

static bool read_obj(const std::string& path, std::vector<Mesh>& out, std::string* err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return fail(err, "cannot open " + path);
    std::vector<float> V, N;
    struct Obj { std::string name, mtl; int label = 0; std::vector<std::array<int, 6>> faces; bool hasN = false; };
    std::vector<Obj> objs;
    std::map<std::string, std::array<float, 4>> mats;
    std::string line, mtllib;
    auto cur = [&]() -> Obj& { if (objs.empty()) objs.push_back(Obj()); return objs.back(); };
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream ss(line);
        std::string k;
        ss >> k;
        if (k == "v") { float a, b, c; ss >> a >> b >> c; float q[3] = {a, b, c}, w[3]; ras_to_lps(q, w); V.insert(V.end(), w, w + 3); }
        else if (k == "vn") { float a, b, c; ss >> a >> b >> c; float q[3] = {a, b, c}, w[3]; ras_to_lps(q, w); N.insert(N.end(), w, w + 3); }
        else if (k == "o" || k == "g") {
            std::string n; ss >> n;
            if (!objs.empty() && objs.back().faces.empty()) objs.back().name = n;
            else { Obj o; o.name = n; objs.push_back(o); }
        } else if (k == "#") {
            std::string a; int l;
            ss >> a;
            if (a == "label" && (ss >> l) && !objs.empty()) objs.back().label = l;
        } else if (k == "usemtl") { std::string n; ss >> n; cur().mtl = n; }
        else if (k == "mtllib") ss >> mtllib;
        else if (k == "f") {
            std::vector<std::pair<int, int>> vs;
            std::string tok;
            while (ss >> tok) {
                int vi = 0, ni = 0;
                size_t s1 = tok.find('/');
                vi = std::atoi(tok.substr(0, s1).c_str());
                if (s1 != std::string::npos) {
                    size_t s2 = tok.find('/', s1 + 1);
                    if (s2 != std::string::npos && s2 + 1 < tok.size()) ni = std::atoi(tok.substr(s2 + 1).c_str());
                }
                int nvv = (int)(V.size() / 3), nnn = (int)(N.size() / 3);
                vi = vi < 0 ? nvv + vi : vi - 1;
                ni = ni < 0 ? nnn + ni : (ni > 0 ? ni - 1 : -1);
                vs.push_back({vi, ni});
            }
            Obj& o = cur();
            for (size_t i = 1; i + 1 < vs.size(); i++)
                o.faces.push_back({vs[0].first, vs[0].second, vs[i].first, vs[i].second, vs[i + 1].first, vs[i + 1].second});
        }
    }
    if (!mtllib.empty()) {
        std::string dir = path.find_last_of('/') == std::string::npos ? "" : path.substr(0, path.find_last_of('/') + 1);
        std::ifstream mf(dir + mtllib, std::ios::binary);
        std::string name;
        while (std::getline(mf, line)) {
            std::istringstream ss(line);
            std::string k;
            ss >> k;
            if (k == "newmtl") { ss >> name; mats[name] = {0.8f, 0.8f, 0.8f, 1.f}; }
            else if (k == "Kd") ss >> mats[name][0] >> mats[name][1] >> mats[name][2];
            else if (k == "d") ss >> mats[name][3];
        }
    }
    int nv = (int)(V.size() / 3);
    for (auto& o : objs) {
        if (o.faces.empty()) continue;
        Mesh m;
        m.name = o.name.empty() ? base_name(path) : o.name;
        m.label = o.label;
        auto it = mats.find(o.mtl);
        if (it != mats.end())
            for (int a = 0; a < 4; a++) m.rgba[a] = (uint8_t)std::lround(std::min(1.f, std::max(0.f, it->second[a])) * 255.f);
        bool hn = true;
        for (auto& fc : o.faces)
            for (int k = 0; k < 3; k++) {
                int vi = fc[k * 2], ni = fc[k * 2 + 1];
                if (vi < 0 || vi >= nv) return fail(err, "OBJ: vertex index out of range");
                if (ni < 0 || ni >= (int)(N.size() / 3)) hn = false;
            }
        std::vector<int64_t> keys;
        for (auto& fc : o.faces)
            for (int k = 0; k < 3; k++) keys.push_back(((int64_t)fc[k * 2] << 32) | (uint32_t)((hn ? fc[k * 2 + 1] : -1) + 1));
        std::sort(keys.begin(), keys.end());
        keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
        for (int64_t key : keys) {
            int vi = (int)(key >> 32), ni = (int)(key & 0xffffffff) - 1;
            for (int a = 0; a < 3; a++) m.pos.push_back(V[vi * 3 + a]);
            if (hn) for (int a = 0; a < 3; a++) m.nrm.push_back(N[ni * 3 + a]);
        }
        for (auto& fc : o.faces)
            for (int k = 0; k < 3; k++) {
                int64_t key = ((int64_t)fc[k * 2] << 32) | (uint32_t)((hn ? fc[k * 2 + 1] : -1) + 1);
                m.idx.push_back((uint32_t)(std::lower_bound(keys.begin(), keys.end(), key) - keys.begin()));
            }
        if (m.nrm.empty()) mesh_compute_normals(m);
        out.push_back(std::move(m));
    }
    return true;
}

// ------------------------------------------------------------------ STL
bool write_stl(const std::string& path, const Mesh& m, std::string* err) {
    std::ofstream f(path, std::ios::binary);
    if (!f) return fail(err, "cannot write " + path);
    char hdr[80] = {0};
    std::snprintf(hdr, sizeof hdr, "dicomproc STL %s RAS mm", safe_name(m.name).c_str());
    f.write(hdr, 80);
    uint32_t nt = (uint32_t)m.triangleCount();
    f.write((const char*)&nt, 4);
    for (size_t t = 0; t < nt; t++) {
        float p[3][3];
        for (int k = 0; k < 3; k++) lps_to_ras(&m.pos[(size_t)m.idx[t * 3 + k] * 3], p[k]);
        Vec3 a(p[0][0], p[0][1], p[0][2]), b(p[1][0], p[1][1], p[1][2]), c(p[2][0], p[2][1], p[2][2]);
        Vec3 n = (b - a).cross(c - a).normalized();
        float rec[12] = {(float)n.x, (float)n.y, (float)n.z, p[0][0], p[0][1], p[0][2], p[1][0], p[1][1], p[1][2], p[2][0], p[2][1], p[2][2]};
        f.write((const char*)rec, 48);
        uint16_t attr = 0;
        f.write((const char*)&attr, 2);
    }
    return (bool)f || fail(err, "write error " + path);
}

static bool read_stl(const std::string& path, std::vector<Mesh>& out, std::string* err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return fail(err, "cannot open " + path);
    std::stringstream ss;
    ss << f.rdbuf();
    std::string data = ss.str();
    std::vector<float> tri;  // 9 floats per triangle, RAS
    bool binary = false;
    if (data.size() >= 84) {
        uint32_t nt;
        std::memcpy(&nt, data.data() + 80, 4);
        if (84 + (size_t)nt * 50 == data.size()) binary = true;
    }
    if (binary) {
        uint32_t nt;
        std::memcpy(&nt, data.data() + 80, 4);
        for (uint32_t t = 0; t < nt; t++) {
            float rec[12];
            std::memcpy(rec, data.data() + 84 + (size_t)t * 50, 48);
            tri.insert(tri.end(), rec + 3, rec + 12);
        }
    } else {
        std::istringstream is(data);
        std::string tok;
        while (is >> tok)
            if (tok == "vertex") { float a, b, c; is >> a >> b >> c; tri.push_back(a); tri.push_back(b); tri.push_back(c); }
    }
    if (tri.empty() || tri.size() % 9) return fail(err, "STL: no triangles / malformed");
    Mesh m;
    m.name = base_name(path);
    std::map<std::array<float, 3>, uint32_t> w;
    for (size_t i = 0; i < tri.size() / 3; i++) {
        std::array<float, 3> k = {tri[i * 3], tri[i * 3 + 1], tri[i * 3 + 2]};
        auto it = w.find(k);
        if (it == w.end()) {
            uint32_t id = (uint32_t)m.vertexCount();
            w[k] = id;
            float q[3];
            ras_to_lps(k.data(), q);
            m.pos.insert(m.pos.end(), q, q + 3);
            m.idx.push_back(id);
        } else {
            m.idx.push_back(it->second);
        }
    }
    mesh_compute_normals(m);
    out.push_back(std::move(m));
    return true;
}

bool read_mesh_any(const std::string& path, std::vector<Mesh>& out, std::string* err) {
    std::string ext;
    size_t d = path.find_last_of('.');
    if (d != std::string::npos)
        for (char c : path.substr(d + 1)) ext += (char)std::tolower((unsigned char)c);
    out.clear();
    if (ext == "glb" || ext == "gltf") return read_glb(path, out, err);
    if (ext == "ply") return read_ply(path, out, err);
    if (ext == "obj") return read_obj(path, out, err);
    if (ext == "stl") return read_stl(path, out, err);
    return fail(err, "unknown mesh format: " + path);
}

}  // namespace dicom
