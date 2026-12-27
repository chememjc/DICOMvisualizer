// bone_pipeline.cpp - CT bone channel, MR bone detection stage and their settings (see
// bone_pipeline.h).
#include "bone_pipeline.h"
#include "vol_morph.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

#include "cpu_affinity.h"
#include "json.h"
#include "mesh.h"
#include "proc_util.h"
#include "spatial.h"

namespace dicom {

using pu::logf;

namespace {

std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

Json parse_obj(const std::string& s) {
    Json j;
    if (s.empty() || !Json::parse(s, j) || !j.isObject()) return Json::object();
    return j;
}

bool num_key(const Json& j, const char* key, double& v, double lo, double hi, std::string* err, const char* block) {
    const Json& x = j.get(key);
    if (x.isNull()) return true;
    if (!x.isNumber() || !(x.asNumber() >= lo && x.asNumber() <= hi)) {
        if (err) *err = std::string(block) + "." + key + " must be a number in [" + std::to_string(lo) + ", " +
                        std::to_string(hi) + "]";
        return false;
    }
    v = x.asNumber();
    return true;
}

bool bool_key(const Json& j, const char* key, bool& v, std::string* err, const char* block) {
    const Json& x = j.get(key);
    if (x.isNull()) return true;
    if (!x.isBool()) {
        if (err) *err = std::string(block) + "." + key + " must be true or false";
        return false;
    }
    v = x.asBool();
    return true;
}

// ---- MrBoneParams fields by name
struct ParamRef {
    const char* name;
    double MrBoneParams::*d;
    bool MrBoneParams::*b;
    int MrBoneParams::*i;
};
const std::vector<ParamRef>& param_table() {
    static const std::vector<ParamRef> t = {
        {"t1FatLo", &MrBoneParams::t1FatLo, nullptr, nullptr},
        {"fsFatHi", &MrBoneParams::fsFatHi, nullptr, nullptr},
        {"t2FatLo", &MrBoneParams::t2FatLo, nullptr, nullptr},
        {"pdFatLo", &MrBoneParams::pdFatLo, nullptr, nullptr},
        {"fsAdaptive", nullptr, &MrBoneParams::fsAdaptive, nullptr},
        {"fsAdaptK", &MrBoneParams::fsAdaptK, nullptr, nullptr},
        {"fsFatCap", &MrBoneParams::fsFatCap, nullptr, nullptr},
        {"lowHi", &MrBoneParams::lowHi, nullptr, nullptr},
        {"fsLowHi", &MrBoneParams::fsLowHi, nullptr, nullptr},
        {"subcutDepthMm", &MrBoneParams::subcutDepthMm, nullptr, nullptr},
        {"skinTouchMm", &MrBoneParams::skinTouchMm, nullptr, nullptr},
        {"subcutContactFrac", &MrBoneParams::subcutContactFrac, nullptr, nullptr},
        {"rimReachVox", nullptr, nullptr, &MrBoneParams::rimReachVox},
        {"rimFrac", &MrBoneParams::rimFrac, nullptr, nullptr},
        {"rimDarkHi", &MrBoneParams::rimDarkHi, nullptr, nullptr},
        {"maxRayMm", &MrBoneParams::maxRayMm, nullptr, nullptr},
        {"enclosureFrac", &MrBoneParams::enclosureFrac, nullptr, nullptr},
        {"enclosureSigmaMm", &MrBoneParams::enclosureSigmaMm, nullptr, nullptr},
        {"marrowT1MaxRel", &MrBoneParams::marrowT1MaxRel, nullptr, nullptr},
        {"marrowFsMinRel", &MrBoneParams::marrowFsMinRel, nullptr, nullptr},
        {"minMarrowMm3", &MrBoneParams::minMarrowMm3, nullptr, nullptr},
        {"splitMm", &MrBoneParams::splitMm, nullptr, nullptr},
        {"marrowGrowMm", &MrBoneParams::marrowGrowMm, nullptr, nullptr},
        {"envelopeCloseMm", &MrBoneParams::envelopeCloseMm, nullptr, nullptr},
        {"fillSlices", nullptr, &MrBoneParams::fillSlices, nullptr},
        {"edgeKeepMm3", &MrBoneParams::edgeKeepMm3, nullptr, nullptr},
        {"redT1Lo", &MrBoneParams::redT1Lo, nullptr, nullptr},
        {"redFsHi", &MrBoneParams::redFsHi, nullptr, nullptr},
        {"rimAdaptive", nullptr, &MrBoneParams::rimAdaptive, nullptr},
        {"rimAdaptFrac", &MrBoneParams::rimAdaptFrac, nullptr, nullptr},
        {"rimDarkPct", &MrBoneParams::rimDarkPct, nullptr, nullptr},
        {"minShellVox", nullptr, nullptr, &MrBoneParams::minShellVox},
        {"cortexMaxMm", &MrBoneParams::cortexMaxMm, nullptr, nullptr},
        {"cortexMinMm3", &MrBoneParams::cortexMinMm3, nullptr, nullptr},
        {"cortexOpen", nullptr, &MrBoneParams::cortexOpen, nullptr},
        {"boneCloseMm", &MrBoneParams::boneCloseMm, nullptr, nullptr},
        {"sigmaMm", &MrBoneParams::sigmaMm, nullptr, nullptr},
        {"allowT2Only", nullptr, &MrBoneParams::allowT2Only, nullptr},
    };
    return t;
}

double param_value(const MrBoneParams& p, const ParamRef& r) {
    if (r.d) return p.*(r.d);
    if (r.b) return (p.*(r.b)) ? 1.0 : 0.0;
    return (double)(p.*(r.i));
}

const char* ct_method_name(CtBoneMethod m) { return m == CtBoneMethod::Global ? "global" : "local_halfmax"; }

}  // namespace

// ================================================================= CT settings
bool CtBoneOverrides::any() const {
    return !method.empty() || std::isfinite(levelHu) || std::isfinite(floorHu) || std::isfinite(ceilHu) ||
           noiseFloor >= 0 || std::isfinite(rPeakMm) || std::isfinite(rBgMm) || std::isfinite(sigmaTMm);
}

bool ct_bone_settings(const TissueConfig& cfg, CtBoneSettings& s, std::string* err) {
    s = CtBoneSettings();
    s.params.noiseAdaptiveFloor = true;
    Json j = parse_obj(cfg.ctBoneJson);
    const char* B = "ct_bone";
    s.method = j.get("method").asString(s.method);
    if (s.method != "local_halfmax" && s.method != "global" && s.method != "off") {
        if (err) *err = "ct_bone.method must be local_halfmax, global or off";
        return false;
    }
    s.channel = j.get("channel").asString(s.channel);
    s.source = j.get("source").asString(s.source);
    CtBoneParams& p = s.params;
    p.method = s.method == "global" ? CtBoneMethod::Global : CtBoneMethod::LocalHalfMax;
    double v;
    struct K { const char* k; double* dst; double lo, hi; };
    const K keys[] = {{"level_hu", &p.globalLevelHu, -1000, 4000},  {"floor_hu", &p.tFloorHu, -1000, 4000},
                      {"ceil_hu", &p.tCeilHu, -1000, 4000},         {"r_peak_mm", &p.rPeakMm, 0, 20},
                      {"r_bg_mm", &p.rBgMm, 0, 20},                 {"sigma_peak_mm", &p.sigmaPeakMm, 0, 10},
                      {"bg_sigma_mm", &p.bgSigmaMm, 0, 10},         {"sigma_t_mm", &p.sigmaTMm, 0, 10},
                      {"bg_lo_hu", &p.bgLoHu, -2000, 4000},         {"bg_hi_hu", &p.bgHiHu, -2000, 4000},
                      {"noise_target_hu", &p.noiseTargetHu, 0, 1000}, {"floor_k_sd", &p.floorKSd, 0, 20},
                      {"noise_box_mm", &p.noiseBoxMm, 0, 10000}};
    for (const K& k : keys) {
        v = *k.dst;
        if (!num_key(j, k.k, v, k.lo, k.hi, err, B)) return false;
        *k.dst = v;
    }
    if (!bool_key(j, "noise_floor", p.noiseAdaptiveFloor, err, B)) return false;
    if (p.tFloorHu > p.tCeilHu) {
        if (err) *err = "ct_bone.floor_hu must not exceed ct_bone.ceil_hu";
        return false;
    }
    if (p.bgLoHu > p.bgHiHu) {
        if (err) *err = "ct_bone.bg_lo_hu must not exceed ct_bone.bg_hi_hu";
        return false;
    }
    return true;
}

void store_ct_bone_settings(TissueConfig& cfg, const CtBoneSettings& s) {
    Json j = parse_obj(cfg.ctBoneJson);
    const CtBoneParams& p = s.params;
    j.set("method", s.method);
    j.set("channel", s.channel);
    j.set("source", s.source);
    j.set("level_hu", p.globalLevelHu);
    j.set("floor_hu", p.tFloorHu);
    j.set("ceil_hu", p.tCeilHu);
    j.set("noise_floor", p.noiseAdaptiveFloor);
    j.set("noise_target_hu", p.noiseTargetHu);
    j.set("floor_k_sd", p.floorKSd);
    j.set("noise_box_mm", p.noiseBoxMm);
    j.set("r_peak_mm", p.rPeakMm);
    j.set("r_bg_mm", p.rBgMm);
    j.set("sigma_peak_mm", p.sigmaPeakMm);
    j.set("bg_sigma_mm", p.bgSigmaMm);
    j.set("sigma_t_mm", p.sigmaTMm);
    j.set("bg_lo_hu", p.bgLoHu);
    j.set("bg_hi_hu", p.bgHiHu);
    cfg.ctBoneJson = j.dump(2);
}

bool apply_ct_bone_overrides(const CtBoneOverrides& o, CtBoneSettings& s, std::string* err) {
    CtBoneParams& p = s.params;
    if (!o.method.empty()) {
        std::string m = lower(o.method);
        if (m == "local" || m == "halfmax" || m == "local-halfmax") m = "local_halfmax";
        if (m != "local_halfmax" && m != "global" && m != "off") {
            if (err) *err = "--ct-bone must be local_halfmax, global or off (got '" + o.method + "')";
            return false;
        }
        s.method = m;
        p.method = m == "global" ? CtBoneMethod::Global : CtBoneMethod::LocalHalfMax;
    }
    if (std::isfinite(o.levelHu)) p.globalLevelHu = o.levelHu;
    if (std::isfinite(o.floorHu)) p.tFloorHu = o.floorHu;
    if (std::isfinite(o.ceilHu)) p.tCeilHu = o.ceilHu;
    if (o.noiseFloor >= 0) p.noiseAdaptiveFloor = o.noiseFloor != 0;
    if (std::isfinite(o.rPeakMm)) p.rPeakMm = o.rPeakMm;
    if (std::isfinite(o.rBgMm)) p.rBgMm = o.rBgMm;
    if (std::isfinite(o.sigmaTMm)) p.sigmaTMm = o.sigmaTMm;
    if (p.tFloorHu > p.tCeilHu) {
        if (err) *err = "--ct-bone-floor must not exceed --ct-bone-ceil";
        return false;
    }
    if (!(p.rPeakMm >= 0 && p.rBgMm >= 0 && p.sigmaTMm >= 0)) {
        if (err) *err = "--ct-bone-params values must be >= 0";
        return false;
    }
    return true;
}

bool compute_ct_bone_channel(MultiChannel& mc, const TissueConfig& cfg, CtBoneRun& run, std::string* log,
                             std::string* err, ThreadPool* pool) {
    run = CtBoneRun();
    CtBoneSettings s;
    if (!ct_bone_settings(cfg, s, err)) return false;
    int dst = mc.index(s.channel), src = mc.index(s.source);
    run.method = s.method;
    run.params = s.params;
    if (dst < 0) {
        logf(log, "ct bone: the preset has no %s channel; bone field not computed\n", s.channel.c_str());
        return true;
    }
    if (s.method == "off") {
        mc.has[dst] = false;
        mc.ch[dst] = VolumeF();
        mc.norm[dst] = VolumeF();
        mc.source[dst].clear();
        logf(log, "ct bone: off (no %s channel; bone classes are not constrained by it)\n", s.channel.c_str());
        return true;
    }
    if (src < 0 || !mc.has[src] || mc.norm[src].empty()) {
        if (err) *err = "ct bone: no normalized " + s.source + " channel";
        return false;
    }
    pu::Timer t;
    VolumeF field;
    if (!ct_bone_field(mc.norm[src], field, s.params, &run.report, pool, err)) return false;
    run.seconds = t.sec();
    run.ran = true;
    if (log) *log += run.report.log;
    size_t nb = 0;
    const bool body = mc.body.size() == field.size();
    for (size_t q = 0; q < field.size(); q++) {
        float f = field.data[q];
        if (f > 0.f && (!body || mc.body.data[q])) nb++;
    }
    run.boneMm3 = (double)nb * std::fabs(field.ijk2lps.det3());
    mc.ch[dst] = field;
    mc.norm[dst] = std::move(field);
    mc.has[dst] = true;
    char b[256];
    std::snprintf(b, sizeof b, "derived: %s bone field of %s (HU above the local threshold)", ct_method_name(s.params.method),
                  s.source.c_str());
    mc.source[dst] = b;
    mc.spatial.reset();
    logf(log, "ct bone: %s channel (%s, %s, T_floor %.1f HU%s): bone volume %.1f cm3, %.2f s\n", s.channel.c_str(),
         s.method.c_str(), run.report.usedGpu ? "GPU" : "CPU", run.report.tFloorHu,
         run.report.noise.raised ? " raised by the noise floor" : "", run.boneMm3 / 1000.0, run.seconds);
    return true;
}

// ================================================================= MR settings
std::vector<std::string> mr_bone_param_names() {
    std::vector<std::string> n;
    for (const auto& r : param_table()) n.push_back(r.name);
    return n;
}

std::vector<std::pair<std::string, double>> mr_bone_param_values(const MrBoneParams& p) {
    std::vector<std::pair<std::string, double>> v;
    for (const auto& r : param_table()) v.push_back({r.name, param_value(p, r)});
    return v;
}

bool set_mr_bone_param(MrBoneParams& p, const std::string& name, double value) {
    for (const auto& r : param_table()) {
        if (lower(r.name) != lower(name)) continue;
        if (r.d) p.*(r.d) = value;
        else if (r.b) p.*(r.b) = value != 0;
        else p.*(r.i) = (int)std::lround(value);
        return true;
    }
    return false;
}

bool mr_bone_settings(const TissueConfig& cfg, MrBoneSettings& s, std::string* err) {
    s = MrBoneSettings();
    for (const auto& c : cfg.classes)
        if (s.marrowClass.empty() && lower(c.name).find("marrow") != std::string::npos &&
            lower(c.name).find("edema") == std::string::npos && lower(c.name).find("red") == std::string::npos)
            s.marrowClass = c.name;
    for (const char* n : {"cortical_bone", "cortex", "bone_cortex"})
        if (s.cortexClass.empty() && cfg.byName(n)) s.cortexClass = n;
    if (cfg.mrBoneJson.empty()) return true;
    Json j = parse_obj(cfg.mrBoneJson);
    const char* B = "mr_bone";
    if (!bool_key(j, "classes", s.classes, err, B) || !bool_key(j, "field", s.field, err, B) ||
        !bool_key(j, "refine", s.refine, err, B))
        return false;
    s.marrowClass = j.get("marrow_class").asString(s.marrowClass);
    s.cortexClass = j.get("cortex_class").asString(s.cortexClass);
    if (j.has("keep_classes")) {
        for (const Json& k : j.get("keep_classes").items())
            if (k.isString()) s.keepClasses.push_back(k.asString());
    }
    if (!num_key(j, "adjacent_mm", s.adjacentMm, 0, 100, err, B) || !num_key(j, "field_iso", s.fieldIso, 0, 1, err, B) ||
        !num_key(j, "grid_mm", s.gridMm, 0, 5, err, B) || !num_key(j, "refine_mm", s.refineMm, 0, 100, err, B) ||
        !num_key(j, "refine_min_ratio", s.refineMinRatio, 0, 10, err, B) ||
        !num_key(j, "min_marrow_cm3", s.minMarrowCm3, 0, 1e5, err, B) ||
        !num_key(j, "spine_overlap", s.spineOverlap, 0, 1, err, B))
        return false;
    s.fieldName = j.get("field_name").asString(s.fieldName);
    const Json& ch = j.get("channels");
    s.chT1 = ch.get("t1").asString("");
    s.chT2 = ch.get("t2").asString("");
    s.chFS = ch.get("fs").asString("");
    s.chPD = ch.get("pd").asString("");
    for (const auto& m : j.get("params").members()) {
        const Json& v = m.second;
        double x = v.isBool() ? (v.asBool() ? 1.0 : 0.0) : v.asNumber(NAN);
        if (!std::isfinite(x) || !set_mr_bone_param(s.params, m.first, x)) {
            if (err) *err = "mr_bone.params." + m.first + ": unknown parameter or not a number";
            return false;
        }
    }
    if (!j.has("keep_classes"))   // default: the other marrow classes (edema, red marrow) and posterior elements
        for (const auto& c : cfg.classes) {
            std::string n = lower(c.name);
            if (c.name != s.marrowClass && (n.find("marrow") != std::string::npos || n == "posterior_elements"))
                s.keepClasses.push_back(c.name);
        }
    for (const std::string* n : {&s.marrowClass, &s.cortexClass})
        if (!n->empty() && !cfg.byName(*n)) {
            if (err) *err = "mr_bone: unknown class " + *n;
            return false;
        }
    for (const auto& n : s.keepClasses)
        if (!cfg.byName(n)) {
            if (err) *err = "mr_bone.keep_classes: unknown class " + n;
            return false;
        }
    return true;
}

void store_mr_bone_settings(TissueConfig& cfg, const MrBoneSettings& s) {
    Json j = parse_obj(cfg.mrBoneJson);
    j.set("classes", s.classes);
    j.set("field", s.field);
    j.set("refine", s.refine);
    if (!s.marrowClass.empty()) j.set("marrow_class", s.marrowClass);
    if (!s.cortexClass.empty()) j.set("cortex_class", s.cortexClass);
    Json kc = Json::array();
    for (auto& k : s.keepClasses) kc.push(k);
    j.set("keep_classes", kc);
    j.set("adjacent_mm", s.adjacentMm);
    j.set("field_name", s.fieldName);
    j.set("field_iso", s.fieldIso);
    j.set("grid_mm", s.gridMm);
    j.set("refine_mm", s.refineMm);
    j.set("refine_min_ratio", s.refineMinRatio);
    j.set("min_marrow_cm3", s.minMarrowCm3);
    j.set("spine_overlap", s.spineOverlap);
    // parameters that differ from the built-in defaults
    Json pj = Json::object();
    const MrBoneParams def;
    for (const auto& r : param_table()) {
        double v = param_value(s.params, r);
        if (v != param_value(def, r)) {
            if (r.b) pj.set(r.name, v != 0);
            else pj.set(r.name, v);
        }
    }
    j.set("params", pj);
    cfg.mrBoneJson = j.dump(2);
}

bool apply_mr_bone_overrides(const MrBoneOverrides& o, MrBoneSettings& s, std::string* err) {
    if (o.classes >= 0) s.classes = o.classes != 0;
    if (o.field >= 0) s.field = o.field != 0;
    for (const auto& kv : o.params)
        if (!set_mr_bone_param(s.params, kv.first, kv.second)) {
            std::string names;
            for (auto& n : mr_bone_param_names()) names += (names.empty() ? "" : ", ") + n;
            if (err) *err = "--mr-bone-param: unknown parameter " + kv.first + " (known: " + names + ")";
            return false;
        }
    return true;
}

bool is_bone_hint(const std::string& h) {
    return h == "inside_bone" || h == "outside_bone" || h == "inside_marrow" || h == "inside_bone_cortex" ||
           h == "adjacent_to_bone";
}

bool mr_bone_needed(const TissueConfig& cfg, const MrBoneSettings& s) {
    if (cfg.isCT()) return false;
    if (s.classes || s.field) return true;
    for (const auto& c : cfg.classes) {
        if (!c.enabled || !c.assignedBy.empty()) continue;   // assigned_by classes only follow the masks
        if (is_bone_hint(c.spatial)) return true;
    }
    return false;
}

// Loose body mask for the bone detection (receive-coil fall-off keeps faint tissue): smoothed
// channel (1.5 mm) above 8 % of the median of its Otsu foreground, largest 6-connected component.
static bool loose_body_mask(const VolumeF& v, LabelVolume& out, ThreadPool* pool) {
    vm::Dims d(v.nx, v.ny, v.nz);
    const size_t N = d.n();
    if (!N) return false;
    std::vector<float> sm(v.data);
    for (auto& x : sm)
        if (!std::isfinite(x) || x < 0) x = 0;
    Vec3 sp = v.spacing();
    double sg[3] = {1.5 / std::max(1e-3, sp.x), 1.5 / std::max(1e-3, sp.y), 1.5 / std::max(1e-3, sp.z)};
    vm::gauss_separable(sm, d, sg, vm::Boundary::Nearest, pool);
    std::vector<float> s2(sm);
    size_t k995 = s2.size() * 995 / 1000;
    std::nth_element(s2.begin(), s2.begin() + k995, s2.end());
    const float hi = s2[k995];
    if (!(hi > 0)) return false;
    std::vector<double> hist(256, 0);
    for (float x : sm) hist[std::min(255, std::max(0, (int)(x / hi * 255)))] += 1;
    double tot = 0, sumAll = 0;
    for (int i = 0; i < 256; i++) tot += hist[i], sumAll += i * hist[i];
    double wB = 0, sumB = 0, best = -1;
    int thr = 0;
    for (int i = 0; i < 256; i++) {
        wB += hist[i];
        if (wB == 0 || wB == tot) continue;
        sumB += i * hist[i];
        double mB = sumB / wB, mF = (sumAll - sumB) / (tot - wB);
        double between = wB * (tot - wB) * (mB - mF) * (mB - mF);
        if (between > best) best = between, thr = i;
    }
    const float ot = (thr + 0.5f) / 255.f * hi;
    std::vector<float> fg;
    for (float x : sm)
        if (x > ot) fg.push_back(x);
    if (fg.empty()) return false;
    std::nth_element(fg.begin(), fg.begin() + fg.size() / 2, fg.end());
    const float bt = 0.08f * fg[fg.size() / 2];
    std::vector<uint8_t> bm(N);
    for (size_t q = 0; q < N; q++) bm[q] = sm[q] > bt;
    std::vector<int32_t> lab;
    std::vector<int64_t> sz;
    int nl = vm::label_components(bm.data(), d, 6, lab, &sz, pool);
    if (nl < 1) return false;
    int big = 1;
    for (int l = 1; l <= nl; l++)
        if (sz[l] > sz[big]) big = l;
    out.resize(v.nx, v.ny, v.nz, 0);
    out.ijk2lps = v.ijk2lps;
    for (size_t q = 0; q < N; q++) out.data[q] = lab[q] == big;
    return true;
}

bool run_mr_bone(MultiChannel& mc, const TissueConfig& cfg, const MrBoneSettings& s, MrBoneRun& run, VolumeF* field,
                 std::string* log, std::string* err, ThreadPool* pool) {
    (void)cfg;
    run = MrBoneRun();
    mc.bone = LabelVolume();
    mc.boneVersion++;   // spatial hint cache: only the bone bits are recomputed
    auto pick = [&](const std::string& want, std::initializer_list<const char*> names) -> const VolumeF* {
        std::vector<std::string> cand;
        if (!want.empty()) cand.push_back(want);
        else
            for (const char* n : names) cand.push_back(n);
        for (auto& n : cand) {
            int c = mc.index(n);
            if (c >= 0 && mc.has[c] && !mc.norm[c].empty()) return &mc.norm[c];
        }
        return nullptr;
    };
    const VolumeF* t1 = pick(s.chT1, {"T1"});
    const VolumeF* t2 = pick(s.chT2, {"T2"});
    const VolumeF* fs = pick(s.chFS, {"STIR", "T2FS", "PDFS"});
    const VolumeF* pd = pick(s.chPD, {"PD"});
    const VolumeF* ref = t1 ? t1 : (t2 ? t2 : (fs ? fs : pd));
    if (!ref) {
        run.skipped = "no T1 / T2 / fat-suppressed / PD channel";
        logf(log, "mr bone: not run (%s)\n", run.skipped.c_str());
        return true;
    }
    ThreadPool& tp = pool ? *pool : global_pool();
    pu::Timer tStage;
    // detection grid (integer factor per axis)
    const int fn[3] = {ref->nx, ref->ny, ref->nz};
    int fac[3] = {1, 1, 1};
    Vec3 spv = ref->spacing();
    const double sp[3] = {spv.x, spv.y, spv.z};
    bool coarse = false;
    if (s.gridMm > 0)
        for (int a = 0; a < 3; a++) {
            fac[a] = std::max(1, (int)std::floor(s.gridMm / sp[a] + 0.25));
            coarse |= fac[a] > 1;
        }
    VolumeF ct1, ct2, cfs, cpd;
    LabelVolume cbody;
    Mat4 G = ref->ijk2lps;
    int cn[3] = {fn[0], fn[1], fn[2]};
    if (coarse) {
        for (int a = 0; a < 3; a++) {
            G.setCol(a, ref->ijk2lps.col(a) * (double)fac[a]);
            cn[a] = std::max(1, fn[a] / fac[a]);
        }
        // the coarse voxel centre (i) sits at the centre of the fine voxels i*f .. i*f+f-1
        Vec3 o = ref->ijk2lps.apply(Vec3(0.5 * (fac[0] - 1), 0.5 * (fac[1] - 1), 0.5 * (fac[2] - 1)));
        G.m[0][3] = o.x;
        G.m[1][3] = o.y;
        G.m[2][3] = o.z;
        auto rs = [&](const VolumeF* v, VolumeF& o2) -> const VolumeF* {
            if (!v) return nullptr;
            // box average of the fine voxels (NaN-aware) keeps the SNR gain of the coarse grid
            o2.resize(cn[0], cn[1], cn[2], NAN);
            o2.ijk2lps = G;
            tp.parallel_for(0, cn[2], [&](int64_t k64) {
                const int k = (int)k64;
                for (int j = 0; j < cn[1]; j++)
                    for (int i = 0; i < cn[0]; i++) {
                        double sum = 0;
                        int n = 0;
                        for (int c = 0; c < fac[2]; c++)
                            for (int b = 0; b < fac[1]; b++)
                                for (int a = 0; a < fac[0]; a++) {
                                    float x = v->at(i * fac[0] + a, j * fac[1] + b, k * fac[2] + c);
                                    if (x == x) { sum += x; n++; }
                                }
                        if (n * 2 >= fac[0] * fac[1] * fac[2]) o2.at(i, j, k) = (float)(sum / n);
                    }
            });
            return &o2;
        };
        t1 = rs(t1, ct1);
        t2 = rs(t2, ct2);
        fs = rs(fs, cfs);
        pd = rs(pd, cpd);
        if (!mc.body.empty()) {
            cbody.resize(cn[0], cn[1], cn[2], 0);
            cbody.ijk2lps = G;
            tp.parallel_for(0, cn[2], [&](int64_t k64) {
                const int k = (int)k64;
                for (int j = 0; j < cn[1]; j++)
                    for (int i = 0; i < cn[0]; i++) {
                        int n = 0;
                        for (int c = 0; c < fac[2]; c++)
                            for (int b = 0; b < fac[1]; b++)
                                for (int a = 0; a < fac[0]; a++)
                                    n += mc.body.at(i * fac[0] + a, j * fac[1] + b, k * fac[2] + c) != 0;
                        cbody.at(i, j, k) = n * 2 >= fac[0] * fac[1] * fac[2];
                    }
            });
        }
        logf(log, "mr bone: detection grid %dx%dx%d (factor %d/%d/%d of the project grid, %.2f s)\n", cn[0], cn[1],
             cn[2], fac[0], fac[1], fac[2], tStage.sec());
    }
    // body mask for the detection: closed (3 mm) and hole-filled (slices in 3 orientations, 3-D),
    // so that dark interior regions (gas, flow voids, cortex) are not mistaken for the skin
    LabelVolume dbody;
    const LabelVolume* srcBody = coarse ? (cbody.empty() ? nullptr : &cbody) : (mc.body.empty() ? nullptr : &mc.body);
    LabelVolume loose;
    {
        const VolumeF* bref = t2 ? t2 : (t1 ? t1 : (fs ? fs : pd));
        if (loose_body_mask(*bref, loose, pool) && srcBody && srcBody->size() == loose.size())
            for (size_t q = 0; q < loose.size(); q++) loose.data[q] |= srcBody->data[q];
        if (!loose.empty()) srcBody = &loose;
    }
    if (srcBody) {
        dbody = *srcBody;
        vm::Dims d(dbody.nx, dbody.ny, dbody.nz);
        Vec3 bs = dbody.spacing();
        const double bsp[3] = {bs.x, bs.y, bs.z};
        std::vector<uint8_t> m(dbody.data.begin(), dbody.data.end()), t;
        vm::dilate_mm(m.data(), d, bsp, 3.0, t, pool);
        vm::erode_mm(t.data(), d, bsp, 3.0, m, pool);
        for (size_t q = 0; q < m.size(); q++) m[q] |= dbody.data[q] ? 1 : 0;
        for (int a = 0; a < 3; a++) vm::fill_holes_2d(m.data(), d, a, pool);
        vm::fill_holes_3d(m.data(), d, pool);
        size_t added = 0;
        for (size_t q = 0; q < m.size(); q++) {
            added += m[q] && !dbody.data[q];
            dbody.data[q] = m[q];
        }
        logf(log, "mr bone: body mask closed and hole-filled for the detection (+%.1f cm3)\n",
             added * std::fabs(dbody.ijk2lps.det3()) / 1000.0);
    }
    MrBoneInputs in;
    in.t1 = t1;
    in.t2 = t2;
    in.fs = fs;
    in.pd = pd;
    in.body = srcBody ? &dbody : nullptr;
    std::string e;
    if (!mr_bone_detect(in, s.params, run.res, &e, pool)) {
        run.skipped = e;
        logf(log, "mr bone: not run (%s)\n", e.c_str());
        return true;
    }
    run.ran = true;
    if (log) *log += run.res.log;
    MrBoneResult& R = run.res;
    if (coarse) {
        // back to the project grid: linear interpolation of the field and of the mask indicators
        auto up = [&](const VolumeF& c, VolumeF& f) {
            // trilinear with clamped coordinates (edges take the nearest coarse value), NaN = 0
            const VolumeF& cc = c;
            f.resize(fn[0], fn[1], fn[2], 0.f);
            f.ijk2lps = ref->ijk2lps;
            tp.parallel_for(0, fn[2], [&](int64_t k64) {
                const int k = (int)k64;
                double z = (k - 0.5 * (fac[2] - 1)) / fac[2];
                z = std::min((double)cn[2] - 1, std::max(0.0, z));
                int z0 = std::min(cn[2] - 1, (int)z), z1 = std::min(cn[2] - 1, z0 + 1);
                double wz = z - z0;
                for (int j = 0; j < fn[1]; j++) {
                    double y = (j - 0.5 * (fac[1] - 1)) / fac[1];
                    y = std::min((double)cn[1] - 1, std::max(0.0, y));
                    int y0 = std::min(cn[1] - 1, (int)y), y1 = std::min(cn[1] - 1, y0 + 1);
                    double wy = y - y0;
                    for (int i = 0; i < fn[0]; i++) {
                        double x = (i - 0.5 * (fac[0] - 1)) / fac[0];
                        x = std::min((double)cn[0] - 1, std::max(0.0, x));
                        int x0 = std::min(cn[0] - 1, (int)x), x1 = std::min(cn[0] - 1, x0 + 1);
                        double wx = x - x0;
                        auto g = [&](int a, int b, int c2) {
                            float v = cc.at(a, b, c2);
                            return v == v ? (double)v : 0.0;
                        };
                        double v = (1 - wz) * ((1 - wy) * ((1 - wx) * g(x0, y0, z0) + wx * g(x1, y0, z0)) +
                                               wy * ((1 - wx) * g(x0, y1, z0) + wx * g(x1, y1, z0))) +
                                   wz * ((1 - wy) * ((1 - wx) * g(x0, y0, z1) + wx * g(x1, y0, z1)) +
                                         wy * ((1 - wx) * g(x0, y1, z1) + wx * g(x1, y1, z1)));
                        f.at(i, j, k) = (float)v;
                    }
                }
            });
        };
        auto ind = [&](const LabelVolume& L) {
            VolumeF v(L.nx, L.ny, L.nz, 0.f);
            for (size_t q = 0; q < L.size(); q++) v.data[q] = L.data[q] ? 1.f : 0.f;
            return v;
        };
        pu::Timer tUp;
        VolumeF fField, fMarrowEnv, fMarrow;
        up(R.field, fField);
        up(ind(R.marrowEnvelope), fMarrowEnv);
        up(ind(R.marrow), fMarrow);
        const size_t FN = (size_t)fn[0] * fn[1] * fn[2];
        LabelVolume env(fn[0], fn[1], fn[2], 0), menv(fn[0], fn[1], fn[2], 0), mar(fn[0], fn[1], fn[2], 0);
        for (LabelVolume* L : {&env, &menv, &mar}) L->ijk2lps = ref->ijk2lps;
        tp.parallel_for(0, fn[2], [&](int64_t k) {
            const size_t a = (size_t)k * fn[0] * fn[1], b = std::min(FN, a + (size_t)fn[0] * fn[1]);
            for (size_t q = a; q < b; q++) {
                env.data[q] = fField.data[q] >= (float)s.fieldIso;
                menv.data[q] = fMarrowEnv.data[q] >= 0.5f;
                mar.data[q] = menv.data[q] && fMarrow.data[q] >= 0.5f;
                if (menv.data[q]) env.data[q] = 1;
            }
        });
        logf(log, "mr bone: field and masks interpolated to the project grid (%.2f s)\n", tUp.sec());
        R.field = std::move(fField);
        R.envelope = std::move(env);
        R.marrowEnvelope = std::move(menv);
        R.marrow = std::move(mar);
    }
    const size_t N = R.envelope.size();
    mc.bone.resize(R.envelope.nx, R.envelope.ny, R.envelope.nz, 0);
    mc.bone.ijk2lps = R.envelope.ijk2lps;
    size_t nm = 0, nc = 0;
    for (size_t q = 0; q < N; q++) {
        uint8_t c = kBoneNone;
        if (R.marrowEnvelope.data[q]) c = R.marrow.data[q] ? kBoneMarrow : kBoneMarrowSpace;
        else if (R.envelope.data[q]) c = kBoneCortex;
        mc.bone.data[q] = c;
        nm += c == kBoneMarrow || c == kBoneMarrowSpace;
        nc += c == kBoneCortex;
    }
    const double vox = std::fabs(mc.bone.ijk2lps.det3());
    // spine presets: keep only bone components in the spine anatomy (vertebral bodies, column
    // band, posterior arch); enclosed fat elsewhere (paraspinal, retroperitoneal) is dropped
    if (s.spineOverlap > 0 && cfg_uses_spine_hints(cfg) && mc.body.size() == N) {
        std::shared_ptr<SpatialMasks> sm = get_spatial_masks(mc, cfg, log, pool);
        if (sm && sm->canalFound && sm->bits.size() == N) {
            const uint16_t spineBits = HB_VERTEBRA | HB_COLUMN;
            vm::Dims d(mc.bone.nx, mc.bone.ny, mc.bone.nz);
            std::vector<uint8_t> env(N);
            for (size_t q = 0; q < N; q++) env[q] = mc.bone.data[q] ? 1 : 0;
            std::vector<int32_t> lab;
            std::vector<int64_t> sizes;
            const int n = vm::label_components(env.data(), d, 26, lab, &sizes, pool);
            std::vector<int64_t> in((size_t)n + 1, 0);
            for (size_t q = 0; q < N; q++)
                if (lab[q] && (sm->bits[q] & spineBits)) in[(size_t)lab[q]]++;
            std::vector<uint8_t> drop((size_t)n + 1, 0);
            for (int c = 1; c <= n; c++) {
                drop[(size_t)c] = (double)in[(size_t)c] < s.spineOverlap * (double)sizes[(size_t)c];
                if (drop[(size_t)c]) {
                    run.spineDropped++;
                    run.spineDroppedMm3 += (double)sizes[(size_t)c] * vox;
                } else {
                    run.spineKept++;
                }
            }
            if (run.spineDropped) {
                nm = nc = 0;
                for (size_t q = 0; q < N; q++) {
                    if (lab[q] && drop[(size_t)lab[q]]) mc.bone.data[q] = kBoneNone;
                    const uint8_t c = mc.bone.data[q];
                    nm += c == kBoneMarrow || c == kBoneMarrowSpace;
                    nc += c == kBoneCortex;
                }
                // the field follows the kept envelope (same Gaussian as mr_bone_detect)
                if (!R.field.empty() && R.field.size() == N) {
                    std::vector<float> f(N);
                    for (size_t q = 0; q < N; q++) f[q] = mc.bone.data[q] ? 1.f : 0.f;
                    Vec3 fs = mc.bone.spacing();
                    double sig[3] = {s.params.sigmaMm / fs.x, s.params.sigmaMm / fs.y, s.params.sigmaMm / fs.z};
                    vm::gauss_separable(f, d, sig, vm::Boundary::Nearest, pool);
                    R.field.data.assign(f.begin(), f.end());
                }
            }
            logf(log, "mr bone: spine filter: %d bone component(s) in the vertebral bodies / column kept, %d "
                      "dropped (%.1f cm3, < %.0f %% of their voxels in the spine anatomy)\n",
                 run.spineKept, run.spineDropped, run.spineDroppedMm3 / 1000, 100 * s.spineOverlap);
        }
    }
    mc.boneVersion++;
    run.marrowSpaceMm3 = nm * vox;
    run.cortexMm3 = nc * vox;
    run.envelopeMm3 = (nm + nc) * vox;
    logf(log, "mr bone: marrow space %.1f cm3, cortex (bone envelope minus marrow space) %.1f cm3, envelope %.1f cm3\n",
         run.marrowSpaceMm3 / 1000, run.cortexMm3 / 1000, run.envelopeMm3 / 1000);
    if (run.marrowSpaceMm3 / 1000 < s.minMarrowCm3) {
        // an unreliable (partial) detection would remove marrow labels and give a fragmentary bone
        // mesh: not used (bone hints are then ignored, the classes keep their ranges, no field)
        char b[160];
        std::snprintf(b, sizeof b, "detected marrow space %.1f cm3 < min_marrow_cm3 %.0f: not used",
                      run.marrowSpaceMm3 / 1000, s.minMarrowCm3);
        run.skipped = b;
        run.ran = false;
        logf(log, "mr bone: %s\n", b);
        mc.bone = LabelVolume();
        mc.boneVersion++;
        run.res.marrow = LabelVolume();
        run.res.cortex = LabelVolume();
        run.res.envelope = LabelVolume();
        run.res.outline = LabelVolume();
        run.res.marrowEnvelope = LabelVolume();
        run.res.field = VolumeF();
        return true;
    }
    if (field) *field = std::move(run.res.field);
    // the masks are in mc.bone now
    run.res.marrow = LabelVolume();
    run.res.cortex = LabelVolume();
    run.res.envelope = LabelVolume();
    run.res.outline = LabelVolume();
    run.res.marrowEnvelope = LabelVolume();
    run.res.field = VolumeF();
    return true;
}

void mesh_fields_for(const MultiChannel& mc, const std::vector<std::pair<std::string, const VolumeF*>>& fieldVolumes,
                     std::vector<MeshField>& out) {
    out.clear();
    for (const auto& f : fieldVolumes)
        if (f.second && !f.second->empty()) out.push_back({f.first, f.second, 0.5f});
    for (int c = 0; c < kNumChannels; c++)
        if (mc.has[c] && !mc.norm[c].empty() && !mc.name[c].empty()) out.push_back({mc.name[c], &mc.norm[c], 0.f});
}

}  // namespace dicom
