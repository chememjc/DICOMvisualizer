// cmd_measure.cpp - dicomproc measure / probe / world.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>

#include "cli_util.h"
#include "commands.h"
#include "measure.h"
#include "minijson.h"
#include "render.h"
#include "volume.h"

using namespace dicom;
using cliutil::parse_double;
using cliutil::parse_list;
using cliutil::parse_vec3;

namespace {

const char* kMeasureUsage =
    "usage: dicomproc measure --vol f.nii.gz --landmarks landmarks.json --out results.json [--csv]\n"
    "  landmarks.json: JSON array (or {\"vol\":..., \"measurements\":[...]}) of items with \"name\" and \"type\":\n"
    "    distance      p1, p2\n"
    "    angle         l1:[[x,y,z],[x,y,z]], l2:[[..],[..]]  [normal]   (acute angle between lines, deg)\n"
    "    point_line    p, a, b                                     (distance of p from line a-b)\n"
    "    listhesis     upper_post_inf, lower_post_sup, lower_post_inf, lower_ant_sup\n"
    "    dhi           upper_ant_inf, upper_post_inf, lower_ant_sup, lower_post_sup [depth_mm]\n"
    "    polygon_area  points:[[x,y,z],...]\n"
    "    csa           plane:{type|normal,up|three_points,center}, seed, [threshold|lo,hi|frac_of_seed], [mode above|below|auto],\n"
    "                  [window_mm 25] [pixel 0.25] [fill_holes true] [open_mm 0] [snap_mm 2] [interp]\n"
    "    roi           plane, center, radius_mm | polygon:[[x,y,z],...] [pixel] [interp]\n"
    "    profile_width p1, p2 [mode dark|bright] [fraction 0.5]  (width of a structure along a line, 50% edges)\n"
    "    radial_edges  center [normal] [radius_mm 14] [n_angles 36] [mode dark|bright] [fraction 0.5] [min_run_mm 1.5]\n"
    "                  (radial 50% edges around a centre + circle fit; value = fitted diameter mm)\n"
    "    peak          center, radius_mm [mode max|min] [normal, slab_mm]           (extremum of 3x3x3-smoothed intensity in a sphere)\n"
    "    ratio         roi1, roi2 (ROI objects or names of earlier roi items) [stat mean|median]\n"
    "  All coordinates are LPS mm. --csv also writes <out stem>.csv.\n"
    "  An optional per-item \"vol\" overrides the volume for csa/roi items.\n";

struct Cache {
    std::map<std::string, std::shared_ptr<VolumeF>> vols;
    std::shared_ptr<VolumeF> get(const std::string& path, std::string& err) {
        auto it = vols.find(path);
        if (it != vols.end()) return it->second;
        auto v = std::make_shared<VolumeF>();
        if (!read_volume(path, *v, &err)) return nullptr;
        vols[path] = v;
        return v;
    }
};

bool getPt(const mj::Value& o, const char* key, Vec3& p, std::string& err) {
    if (!o.getVec3(key, p)) {
        err = std::string("missing or invalid point \"") + key + "\" ([x,y,z])";
        return false;
    }
    return true;
}

bool pointsOf(const mj::Value* v, std::vector<Vec3>& pts) {
    pts.clear();
    if (!v || !v->isArr()) return false;
    for (auto& e : v->a) {
        Vec3 p;
        if (!e.asVec3(p)) return false;
        pts.push_back(p);
    }
    return true;
}

Interp parseInterp(const mj::Value& o, Interp def) {
    std::string s = o.getStr("interp");
    if (s == "nearest") return NEAREST;
    if (s == "cubic") return CUBIC;
    if (s == "linear") return LINEAR;
    return def;
}

bool parsePlane(const mj::Value* pv, const Vec3& defCenter, Plane& pl, std::string& err) {
    Plane p;
    Vec3 center = defCenter;
    std::string type;
    Vec3 n, up;
    bool haveN = false;
    std::vector<Vec3> tp;
    if (pv) {
        if (!pv->isObj()) { err = "\"plane\" must be an object"; return false; }
        pv->getVec3("center", center);
        type = pv->getStr("type");
        haveN = pv->getVec3("normal", n);
        pv->getVec3("up", up);
        if (pv->has("three_points") && !(pointsOf(pv->get("three_points"), tp) && tp.size() == 3)) {
            err = "plane.three_points must be 3 points";
            return false;
        }
    }
    if (!tp.empty()) {
        p = plane_three_points(tp[0], tp[1], tp[2], 100, 100, 0.25);
        if (!pv->has("center")) center = p.center;
    } else if (type == "sagittal") {
        p = plane_sagittal(center, 100, 100, 0.25);
    } else if (type == "coronal") {
        p = plane_coronal(center, 100, 100, 0.25);
    } else if (type == "oblique" || haveN) {
        if (!haveN || n.norm() < 1e-9) { err = "oblique plane needs \"normal\""; return false; }
        p = plane_oblique_radiological(center, n, up, 100, 100, 0.25);
    } else {
        p = plane_axial(center, 100, 100, 0.25);
    }
    p.center = center;
    pl = p;
    return true;
}

Measurement doRoi(const mj::Value& it, Cache& cache, const std::string& defVol, std::string& vperr) {
    std::string vp = it.getStr("vol", defVol);
    if (vp.empty()) return Measurement::failure("roi", "no volume (use --vol or item \"vol\")");
    auto vol = cache.get(vp, vperr);
    if (!vol) return Measurement::failure("roi", "cannot read volume: " + vperr);
    RoiSpec r;
    std::string err;
    Vec3 c;
    bool haveC = it.getVec3("center", c);
    std::vector<Vec3> poly;
    if (it.has("polygon")) {
        if (!pointsOf(it.get("polygon"), poly) || poly.size() < 3) return Measurement::failure("roi", "polygon needs >= 3 points");
        r.circle = false;
        r.polygon = poly;
        if (!haveC) {
            c = Vec3();
            for (auto& p : poly) c = c + p;
            c = c / (double)poly.size();
        }
    } else {
        if (!haveC) return Measurement::failure("roi", "roi needs \"center\" and \"radius_mm\" (or \"polygon\")");
        r.circle = true;
        r.radius = it.getNum("radius_mm", 0);
        if (r.radius <= 0) return Measurement::failure("roi", "missing radius_mm");
    }
    r.center = c;
    if (!parsePlane(it.get("plane"), c, r.plane, err)) return Measurement::failure("roi", err);
    r.pixel = it.getNum("pixel", 0);
    r.interp = parseInterp(it, LINEAR);
    return measure_roi(*vol, r);
}

Measurement runItem(const mj::Value& it, Cache& cache, const std::string& defVol,
                    const std::map<std::string, Measurement>& done) {
    std::string type = it.getStr("type"), err;
    Vec3 p1, p2, p3, p4;
    if (type == "distance") {
        if (!getPt(it, "p1", p1, err) || !getPt(it, "p2", p2, err)) return Measurement::failure(type, err);
        return measure_distance(p1, p2);
    }
    if (type == "angle") {
        std::vector<Vec3> l1, l2;
        if (!pointsOf(it.get("l1"), l1) || l1.size() != 2 || !pointsOf(it.get("l2"), l2) || l2.size() != 2)
            return Measurement::failure(type, "angle needs l1 and l2 as [[x,y,z],[x,y,z]]");
        Vec3 n;
        it.getVec3("normal", n);
        return measure_angle(l1[0], l1[1], l2[0], l2[1], n);
    }
    if (type == "point_line") {
        if (!getPt(it, "p", p1, err) || !getPt(it, "a", p2, err) || !getPt(it, "b", p3, err)) return Measurement::failure(type, err);
        return measure_point_line(p1, p2, p3);
    }
    if (type == "listhesis") {
        if (!getPt(it, "upper_post_inf", p1, err) || !getPt(it, "lower_post_sup", p2, err) ||
            !getPt(it, "lower_post_inf", p3, err) || !getPt(it, "lower_ant_sup", p4, err))
            return Measurement::failure(type, err);
        return measure_listhesis(p1, p2, p3, p4);
    }
    if (type == "dhi") {
        if (!getPt(it, "upper_ant_inf", p1, err) || !getPt(it, "upper_post_inf", p2, err) ||
            !getPt(it, "lower_ant_sup", p3, err) || !getPt(it, "lower_post_sup", p4, err))
            return Measurement::failure(type, err);
        return measure_dhi(p1, p2, p3, p4, it.getNum("depth_mm", 0));
    }
    if (type == "polygon_area") {
        std::vector<Vec3> pts;
        if (!pointsOf(it.get("points"), pts)) return Measurement::failure(type, "points must be [[x,y,z],...]");
        return measure_polygon_area(pts);
    }
    if (type == "csa") {
        std::string vp = it.getStr("vol", defVol);
        if (vp.empty()) return Measurement::failure(type, "no volume (use --vol or item \"vol\")");
        std::string verr;
        auto vol = cache.get(vp, verr);
        if (!vol) return Measurement::failure(type, "cannot read volume: " + verr);
        Vec3 seed;
        if (!getPt(it, "seed", seed, err)) return Measurement::failure(type, err);
        Plane pl;
        if (!parsePlane(it.get("plane"), seed, pl, err)) return Measurement::failure(type, err);
        CsaOptions o;
        o.windowMm = it.getNum("window_mm", o.windowMm);
        o.pixel = it.getNum("pixel", o.pixel);
        o.fillHoles = it.getBool("fill_holes", true);
        o.openMm = it.getNum("open_mm", 0);
        o.snapMm = it.getNum("snap_mm", o.snapMm);
        o.interp = parseInterp(it, LINEAR);
        if (it.has("lo")) { o.hasLo = true; o.lo = it.getNum("lo", 0); }
        if (it.has("hi")) { o.hasHi = true; o.hi = it.getNum("hi", 0); }
        const mj::Value* th = it.get("threshold");
        if (th && th->isNum()) { o.hasThreshold = true; o.threshold = th->n; }
        else if (th && th->isStr() && th->s != "otsu") return Measurement::failure(type, "threshold must be a number or \"otsu\"");
        o.fracOfSeed = it.getNum("frac_of_seed", 0);
        std::string md = it.getStr("mode", "auto");
        if (md == "above") o.mode = CsaOptions::ABOVE;
        else if (md == "below") o.mode = CsaOptions::BELOW;
        else if (md != "auto") return Measurement::failure(type, "mode must be auto|above|below");
        return measure_csa(*vol, pl, seed, o);
    }
    if (type == "roi") {
        std::string verr;
        return doRoi(it, cache, defVol, verr);
    }
    if (type == "profile_width" || type == "peak" || type == "radial_edges") {
        std::string vp = it.getStr("vol", defVol);
        if (vp.empty()) return Measurement::failure(type, "no volume (use --vol or item \"vol\")");
        std::string verr;
        auto vol = cache.get(vp, verr);
        if (!vol) return Measurement::failure(type, "cannot read volume: " + verr);
        if (type == "radial_edges") {
            if (!getPt(it, "center", p1, err)) return Measurement::failure(type, err);
            Vec3 pn(0, 0, 1);
            it.getVec3("normal", pn);
            return measure_radial_edges(*vol, p1, pn, it.getNum("radius_mm", 14), (int)it.getNum("n_angles", 36),
                                        it.getStr("mode", "dark") != "bright", it.getNum("fraction", 0.5), it.getNum("min_run_mm", 1.5));
        }
        if (type == "peak") {
            if (!getPt(it, "center", p1, err)) return Measurement::failure(type, err);
            Vec3 pn;
            it.getVec3("normal", pn);
            return measure_peak(*vol, p1, it.getNum("radius_mm", 4), it.getStr("mode", "max") != "min", pn, it.getNum("slab_mm", 0));
        }
        if (!getPt(it, "p1", p1, err) || !getPt(it, "p2", p2, err)) return Measurement::failure(type, err);
        return measure_profile_width(*vol, p1, p2, it.getStr("mode", "dark") != "bright", it.getNum("fraction", 0.5));
    }
    if (type == "ratio") {
        Measurement r[2];
        const char* keys[2] = {"roi1", "roi2"};
        for (int k = 0; k < 2; k++) {
            const mj::Value* v = it.get(keys[k]);
            if (!v) return Measurement::failure(type, std::string("missing ") + keys[k]);
            if (v->isStr()) {
                auto f = done.find(v->s);
                if (f == done.end()) return Measurement::failure(type, "unknown roi name \"" + v->s + "\" (must precede the ratio)");
                r[k] = f->second;
            } else {
                std::string verr;
                r[k] = doRoi(*v, cache, defVol, verr);
            }
            if (!r[k].ok) return Measurement::failure(type, std::string(keys[k]) + ": " + r[k].error);
        }
        return measure_ratio(r[0], r[1], it.getStr("stat", "mean"));
    }
    return Measurement::failure(type, "unknown measurement type \"" + type + "\"");
}

std::string toJson(const Measurement& m) {
    std::string s = "    {\"name\": " + mj::str(m.name) + ", \"type\": " + mj::str(m.type) + ", \"ok\": " + (m.ok ? "true" : "false");
    if (!m.ok) return s + ", \"error\": " + mj::str(m.error) + "}";
    s += ", \"value\": " + mj::num(m.value) + ", \"unit\": " + mj::str(m.unit) + ", \"text\": " + mj::str(m.text) +
         ", \"label_at\": " + mj::vec(m.labelAt);
    s += ", \"values\": {";
    for (size_t i = 0; i < m.values.size(); i++) s += (i ? ", " : "") + mj::str(m.values[i].first) + ": " + mj::num(m.values[i].second);
    s += "}, \"strings\": {";
    for (size_t i = 0; i < m.strings.size(); i++) s += (i ? ", " : "") + mj::str(m.strings[i].first) + ": " + mj::str(m.strings[i].second);
    s += "}, \"geometry\": [";
    for (size_t i = 0; i < m.geom.size(); i++) {
        const Geom& g = m.geom[i];
        s += std::string(i ? ", " : "") + "{\"kind\": " + mj::str(g.kind) + ", \"role\": " + mj::str(g.role) +
             ", \"points\": " + mj::vecs(g.pts);
        if (g.kind == "circle") s += ", \"radius_mm\": " + mj::num(g.radius);
        if (g.normal.norm() > 0) s += ", \"normal\": " + mj::vec(g.normal);
        s += "}";
    }
    return s + "]}";
}

std::string csvEsc(const std::string& s) {
    if (s.find_first_of(",\"\n") == std::string::npos) return s;
    std::string r = "\"";
    for (char c : s) r += c == '"' ? std::string("\"\"") : std::string(1, c);
    return r + "\"";
}

int run_measure(const std::vector<std::string>& args, const GlobalOpts&) {
    Args a(args, {"--vol", "--landmarks", "--out"});
    std::string lm = a.get("--landmarks"), out = a.get("--out"), vol = a.get("--vol");
    if (lm.empty() || out.empty()) {
        std::fputs(kMeasureUsage, stderr);
        return 2;
    }
    std::string text, err;
    if (!cliutil::read_text(lm, text)) {
        std::fprintf(stderr, "error: cannot read %s\n", lm.c_str());
        return 1;
    }
    mj::Value root;
    if (!mj::parse(text, root, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    const mj::Value* items = &root;
    if (root.isObj()) {
        items = root.get("measurements");
        if (vol.empty()) vol = root.getStr("vol");
        if (!items) {
            std::fprintf(stderr, "error: landmarks object needs \"measurements\"\n");
            return 1;
        }
    }
    if (!items->isArr()) {
        std::fprintf(stderr, "error: landmarks must be a JSON array\n");
        return 1;
    }
    Cache cache;
    std::map<std::string, Measurement> done;
    std::vector<Measurement> results;
    int bad = 0;
    for (size_t i = 0; i < items->a.size(); i++) {
        const mj::Value& it = items->a[i];
        Measurement m = runItem(it, cache, vol, done);
        m.name = it.getStr("name", "item" + std::to_string(i));
        if (m.type.empty()) m.type = it.getStr("type");
        if (!m.ok) {
            bad++;
            std::fprintf(stderr, "measurement \"%s\" failed: %s\n", m.name.c_str(), m.error.c_str());
        } else {
            std::printf("%-32s %-12s %10.4g %-9s %s\n", m.name.c_str(), m.type.c_str(), m.value, m.unit.c_str(), m.text.c_str());
        }
        done[m.name] = m;
        results.push_back(m);
    }
    std::string j = "{\"tool\": \"dicomproc measure\", \"volume\": " + mj::str(vol) +
                    ", \"coordinate_system\": \"LPS mm (+x patient left, +y posterior, +z superior)\", \"measurements\": [\n";
    for (size_t i = 0; i < results.size(); i++) j += toJson(results[i]) + (i + 1 < results.size() ? ",\n" : "\n");
    j += "]}\n";
    if (!cliutil::write_text(out, j)) {
        std::fprintf(stderr, "error: cannot write %s\n", out.c_str());
        return 1;
    }
    if (a.flag("--csv")) {
        std::string stem = out;
        size_t dot = stem.rfind('.');
        if (dot != std::string::npos && dot > stem.find_last_of('/') + 1) stem = stem.substr(0, dot);
        std::string c = "name,type,value,unit,text,details\n";
        for (auto& m : results) {
            std::string d;
            for (auto& kv : m.values) d += kv.first + "=" + mj::num(kv.second) + ";";
            for (auto& kv : m.strings) d += kv.first + "=" + kv.second + ";";
            c += csvEsc(m.name) + "," + csvEsc(m.type) + "," + (m.ok ? mj::num(m.value) : "") + "," + csvEsc(m.unit) + "," +
                 csvEsc(m.ok ? m.text : "ERROR: " + m.error) + "," + csvEsc(d) + "\n";
        }
        if (!cliutil::write_text(stem + ".csv", c)) {
            std::fprintf(stderr, "error: cannot write %s.csv\n", stem.c_str());
            return 1;
        }
    }
    return bad ? 1 : 0;
}

int run_probe(const std::vector<std::string>& args, const GlobalOpts&) {
    Args a(args, {"--vol", "--at"});
    Vec3 at;
    if (!a.has("--vol") || !a.has("--at") || !cliutil::parse_vec3(a.get("--at"), at)) {
        std::fprintf(stderr, "usage: dicomproc probe --vol f.nii.gz --at x,y,z   (LPS mm; prints index and values)\n");
        return 2;
    }
    VolumeF v;
    std::string err;
    if (!read_volume(a.get("--vol"), v, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    Vec3 q = v.worldToIndex(at);
    int i = (int)std::floor(q.x + 0.5), j = (int)std::floor(q.y + 0.5), k = (int)std::floor(q.z + 0.5);
    bool in = v.inside(i, j, k);
    Vec3 sp = v.spacing();
    std::printf("world_lps_mm  %.4f %.4f %.4f\n", at.x, at.y, at.z);
    std::printf("index_cont    %.4f %.4f %.4f\n", q.x, q.y, q.z);
    std::printf("index_nearest %d %d %d  (dims %d %d %d, spacing %.4f %.4f %.4f)\n", i, j, k, v.nx, v.ny, v.nz, sp.x, sp.y, sp.z);
    std::printf("inside        %s\n", in ? "yes" : "no");
    if (in) {
        std::printf("value_nearest %.6g\n", (double)v.at(i, j, k));
        std::printf("value_linear  %.6g\n", v.sampleLinear(q));
        Vec3 c = v.indexToWorld(Vec3(i, j, k));
        std::printf("voxel_centre  %.4f %.4f %.4f\n", c.x, c.y, c.z);
    }
    return in ? 0 : 3;
}

int run_world(const std::vector<std::string>& args, const GlobalOpts&) {
    Args a(args, {"--vol", "--ijk"});
    Vec3 ijk;
    if (!a.has("--vol") || !a.has("--ijk") || !cliutil::parse_vec3(a.get("--ijk"), ijk)) {
        std::fprintf(stderr, "usage: dicomproc world --vol f.nii.gz --ijk i,j,k   (voxel index -> LPS mm)\n");
        return 2;
    }
    VolumeF v;
    std::string err;
    if (!read_volume(a.get("--vol"), v, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    Vec3 w = v.indexToWorld(ijk);
    std::printf("index         %.4f %.4f %.4f\n", ijk.x, ijk.y, ijk.z);
    std::printf("world_lps_mm  %.4f %.4f %.4f\n", w.x, w.y, w.z);
    std::printf("world_ras_mm  %.4f %.4f %.4f\n", -w.x, -w.y, w.z);
    int i = (int)std::floor(ijk.x + 0.5), j = (int)std::floor(ijk.y + 0.5), k = (int)std::floor(ijk.z + 0.5);
    if (v.inside(i, j, k)) std::printf("value         %.6g\n", (double)v.at(i, j, k));
    else std::printf("value         (outside volume; dims %d %d %d)\n", v.nx, v.ny, v.nz);
    return 0;
}

CommandRegistrar reg_measure({"measure", "geometric / region measurements from landmarks (JSON in, JSON/CSV out)", kMeasureUsage, run_measure});
CommandRegistrar reg_probe({"probe", "print voxel value and index at a world (LPS mm) point", "usage: dicomproc probe --vol f --at x,y,z\n", run_probe});
CommandRegistrar reg_world({"world", "convert voxel index to world (LPS mm)", "usage: dicomproc world --vol f --ijk i,j,k\n", run_world});

}  // namespace
