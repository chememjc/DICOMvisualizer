// tissue.cpp - TissueConfig JSON load/save (schema v1 and v2), preset lookup.
#include "tissue.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

#include "json.h"
#include "platform.h"
#include "presets_embedded.h"


namespace dicom {

static std::string upper(std::string s) {
    for (auto& c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}

ChannelSpec default_channel_spec(const std::string& name) {
    ChannelSpec c;
    c.name = name;
    std::string u = upper(name);
    c.units = "x muscle";
    c.displayLo = 0.f;
    c.displayHi = 8.f;
    if (u == "STIR") c.accept = {"STIR", "T2FS", "PDFS"};
    else if (u == "T2FS") c.accept = {"T2FS", "STIR", "PDFS"};
    else if (u == "PDFS") c.accept = {"PDFS", "T2FS", "STIR"};
    else if (u == "HU") {
        c.units = "HU";
        c.displayLo = -1100.f;
        c.displayHi = 3100.f;
        c.accept = {"CT"};
    } else if (u == "BONE") {
        c.units = "HU";
        c.displayLo = -1100.f;
        c.displayHi = 3100.f;
    } else {
        c.accept = {u};
    }
    return c;
}

int TissueConfig::channelIndex(const std::string& name) const {
    std::string u = upper(name);
    for (size_t i = 0; i < channels.size(); i++)
        if (upper(channels[i].name) == u) return (int)i;
    return -1;
}

std::string TissueConfig::channelName(int slot) const {
    return (slot >= 0 && slot < (int)channels.size()) ? channels[(size_t)slot].name : std::string();
}

static bool read_text_file(const std::string& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

static bool parse_channel(const Json& j, ChannelSpec& c, std::string* err) {
    if (j.isString()) {
        c = default_channel_spec(j.asString());
        return !c.name.empty();
    }
    if (!j.isObject()) {
        if (err) *err = "tissue config: channel entries must be strings or objects";
        return false;
    }
    std::string name = j.get("name").asString("");
    if (name.empty()) {
        if (err) *err = "tissue config: channel without a name";
        return false;
    }
    c = default_channel_spec(name);
    if (j.has("units")) c.units = j.get("units").asString(c.units);
    const Json& dr = j.get("display_range");
    if (dr.isArray() && dr.size() >= 2) {
        c.displayLo = (float)dr.at(0).asNumber(c.displayLo);
        c.displayHi = (float)dr.at(1).asNumber(c.displayHi);
        if (!(c.displayHi > c.displayLo)) {
            if (err) *err = "tissue config: channel " + name + " has an empty display_range";
            return false;
        }
    }
    const Json& acc = j.has("accept") ? j.get("accept") : j.get("roles");
    if (acc.isArray()) {
        c.accept.clear();
        for (const Json& r : acc.items())
            if (r.isString() && !r.asString().empty()) c.accept.push_back(upper(r.asString()));
    }
    c.notes = j.get("notes").asString("");
    return true;
}

static std::string refs_text(const Json& j) {
    if (j.isArray()) return j.dump(-1);
    return "[]";
}

bool is_support_label(const std::string& s) {
    return s == "direct" || s == "derived" || s == "convention" || s == "local_calibration";
}

std::string class_support(const TissueConfig& cfg, const TissueClass& c, int slot) {
    if (c.supportJson.empty()) return std::string();
    Json j;
    if (!Json::parse(c.supportJson, j)) return std::string();
    if (j.isString()) return j.asString();
    if (j.isObject()) {
        std::string n = upper(cfg.channelName(slot));
        for (const auto& m : j.members())
            if (upper(m.first) == n) return m.second.asString("");
    }
    return std::string();
}

const WindowPreset* TissueConfig::window(const std::string& name) const {
    std::string u = upper(name);
    for (const auto& w : windows)
        if (upper(w.name) == u) return &w;
    return nullptr;
}

// "support": "label" or {"CH": "label", ...}; channel names must exist.
static bool parse_support(const Json& j, const TissueConfig& c, const std::string& what, std::string& out,
                          std::string* err) {
    out.clear();
    if (j.isNull()) return true;
    if (j.isString()) {
        if (!is_support_label(j.asString())) {
            if (err) *err = "tissue config: " + what + ": invalid support label '" + j.asString() +
                            "' (direct, derived, convention, local_calibration)";
            return false;
        }
        out = j.dump(-1);
        return true;
    }
    if (!j.isObject()) {
        if (err) *err = "tissue config: " + what + ": support must be a string or an object";
        return false;
    }
    for (const auto& m : j.members()) {
        if (c.channelIndex(m.first) < 0) {
            if (err) *err = "tissue config: " + what + ": support for unknown channel " + m.first;
            return false;
        }
        if (!m.second.isString() || !is_support_label(m.second.asString())) {
            if (err) *err = "tissue config: " + what + ": invalid support label for channel " + m.first;
            return false;
        }
    }
    out = j.dump(-1);
    return true;
}

bool TissueConfig::loadFromString(const std::string& text, std::string* err) {
    Json root;
    std::string e;
    if (!Json::parse(text, root, &e)) {
        if (err) *err = "tissue config: JSON parse error: " + e;
        return false;
    }
    if (!root.isObject() || !root.get("classes").isArray()) {
        if (err) *err = "tissue config: missing 'classes' array";
        return false;
    }
    TissueConfig c;
    c.version = root.get("version").asInt(1);
    c.presetName = root.get("id").asString("");
    c.label = root.get("label").asString("");
    c.description = root.get("description").asString("");
    c.status = root.get("status").asString("");
    c.modality = upper(root.get("modality").asString("MR"));
    if (c.modality != "MR" && c.modality != "CT") {
        if (err) *err = "tissue config: modality must be \"MR\" or \"CT\"";
        return false;
    }
    c.region = root.get("region").asString("");
    if (c.version < 2) {
        // Schema v1 (the lumbar spine config the program started from): MR spine semantics.
        if (c.region.empty()) c.region = "spine";
        if (c.presetName.empty()) c.presetName = "mr_spine";
    }
    if (c.region.empty()) c.region = c.modality == "CT" ? "any" : "generic";
    c.refsJson = refs_text(root.get("refs"));
    const Json& chs = root.get("channels");
    if (chs.isArray() && chs.size() > 0) {
        for (const Json& jc : chs.items()) {
            ChannelSpec cs;
            if (!parse_channel(jc, cs, err)) return false;
            if (c.channelIndex(cs.name) >= 0) {
                if (err) *err = "tissue config: duplicate channel " + cs.name;
                return false;
            }
            c.channels.push_back(cs);
        }
    } else {
        for (const char* n : {"T2", "T1", "STIR"}) c.channels.push_back(default_channel_spec(n));
    }
    if ((int)c.channels.size() > kNumChannels) {
        if (err) *err = "tissue config: at most " + std::to_string(kNumChannels) + " channels are supported";
        return false;
    }
    const Json& norm = root.get("normalization");
    if (norm.isObject()) {
        c.normMethod = norm.get("method").asString(c.modality == "CT" ? "ct_hu" : "muscle_ratio");
        c.normJson = norm.dump(2);
    } else {
        c.normMethod = c.modality == "CT" ? "ct_hu" : "muscle_ratio";
        Json n = Json::object();
        n.set("method", c.normMethod);
        c.normJson = n.dump(2);
    }
    for (const Json& jc : root.get("classes").items()) {
        TissueClass t;
        t.id = jc.get("id").asInt(-1);
        if (t.id < 0 || t.id > 254) {
            if (err) *err = "tissue config: class id out of range 0..254";
            return false;
        }
        t.name = jc.get("name").asString("");
        if (t.name.empty()) {
            if (err) *err = "tissue config: class " + std::to_string(t.id) + " has no name";
            return false;
        }
        t.label = jc.get("label").asString(t.name);
        const Json& col = jc.get("color");
        for (int i = 0; i < 3; i++) {
            int v = col.at(i).asInt(200);
            t.color[i] = (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
        }
        t.opacity = (float)jc.get("opacity").asNumber(1.0);
        t.visible = jc.get("visible").asBool(true);
        t.enabled = jc.get("enabled").asBool(true);
        t.priority = jc.get("priority").asInt(0);
        const Json& rg = jc.get("ranges");
        for (int ch = 0; ch < kNumChannels; ch++) {
            t.hasRange[ch] = false;
            t.lo[ch] = 0;
            t.hi[ch] = kOpenRange;
        }
        if (rg.isObject()) {
            for (auto& m : rg.members()) {
                int ch = c.channelIndex(m.first);
                if (ch < 0) {
                    if (err) *err = "tissue config: class " + t.name + " has a range for unknown channel " + m.first;
                    return false;
                }
                const Json& r = m.second;
                if (r.isNull()) continue;
                if (!r.isArray() || r.size() < 2) {
                    if (err) *err = "tissue config: class " + t.name + " range for " + m.first + " must be [lo, hi] or null";
                    return false;
                }
                t.hasRange[ch] = true;
                t.lo[ch] = r.at(0).isNull() ? -kOpenRange : (float)r.at(0).asNumber();
                t.hi[ch] = r.at(1).isNull() ? kOpenRange : (float)r.at(1).asNumber();
                if (t.lo[ch] > t.hi[ch]) {
                    if (err) *err = "tissue config: class " + t.name + " range for " + m.first + " has lo > hi";
                    return false;
                }
            }
        }
        t.allowSingleChannel = jc.get("allow_single_channel").asBool(false);
        t.spatial = jc.get("spatial").asString("");
        t.notes = jc.get("notes").asString("");
        t.refsJson = refs_text(jc.get("refs"));
        if (!parse_support(jc.get("support"), c, "class " + t.name, t.supportJson, err)) return false;
        const Json& mf = jc.get("mesh_field");
        if (mf.isString()) t.meshField = mf.asString();
        else if (!mf.isNull()) {
            if (err) *err = "tissue config: class " + t.name + ": mesh_field must be a string";
            return false;
        }
        const Json& mi = jc.get("mesh_iso");
        if (mi.isNumber()) t.meshIso = (float)mi.asNumber();
        else if (!mi.isNull()) {
            if (err) *err = "tissue config: class " + t.name + ": mesh_iso must be a number";
            return false;
        }
        t.assignedBy = jc.get("assigned_by").asString("");
        if (!t.assignedBy.empty() && t.assignedBy != "mr_bone") {
            if (err) *err = "tissue config: class " + t.name + ": assigned_by must be \"mr_bone\"";
            return false;
        }
        t.fieldBandMm = jc.get("field_band_mm").asNumber(0);
        if (!(t.fieldBandMm >= 0 && t.fieldBandMm <= 50)) {
            if (err) *err = "tissue config: class " + t.name + ": field_band_mm must be 0..50 mm";
            return false;
        }
        t.fieldFallback = jc.get("field_fallback").asString("");
        t.postFilter = jc.get("post_filter").asBool(true);
        if ((t.fieldBandMm > 0 || !t.fieldFallback.empty()) && jc.get("mesh_field").asString("").empty()) {
            if (err) *err = "tissue config: class " + t.name + ": field_band_mm / field_fallback need mesh_field";
            return false;
        }
        t.meshDilate = jc.get("mesh_dilate").asInt(2);
        if (t.meshDilate < 1 || t.meshDilate > 8) {
            if (err) *err = "tissue config: class " + t.name + ": mesh_dilate must be 1..8 voxels";
            return false;
        }
        const Json& cn = jc.get("connectivity");
        if (cn.isObject()) {
            ConnectivityRule& r = t.connectivity;
            r.enabled = cn.get("enabled").asBool(true);
            for (const Json& w : cn.get("with").items())
                if (w.isString() && !w.asString().empty()) r.with.push_back(w.asString());
            r.minComponentMm3 = cn.get("min_component_mm3").asNumber(0);
            r.minClassMm3 = cn.get("min_class_mm3").asNumber(0);
            r.minFraction = cn.get("min_fraction").asNumber(0);
            r.requireWithMm3 = cn.get("require_with_mm3").asNumber(0);
            r.fallback = cn.get("fallback").asString("");
            if (r.minComponentMm3 < 0 || r.minClassMm3 < 0 || r.requireWithMm3 < 0 || r.minFraction < 0 ||
                r.minFraction > 1) {
                if (err) *err = "tissue config: class " + t.name + ": connectivity values must be >= 0 (min_fraction <= 1)";
                return false;
            }
        } else if (!cn.isNull()) {
            if (err) *err = "tissue config: class " + t.name + ": connectivity must be an object";
            return false;
        }
        for (const auto& o : c.classes) {
            if (o.id == t.id) {
                if (err) *err = "tissue config: duplicate class id " + std::to_string(t.id);
                return false;
            }
            if (o.name == t.name) {
                if (err) *err = "tissue config: duplicate class name " + t.name;
                return false;
            }
        }
        c.classes.push_back(t);
    }
    std::stable_sort(c.classes.begin(), c.classes.end(),
                     [](const TissueClass& a, const TissueClass& b) { return a.id < b.id; });
    for (const auto& t : c.classes) {
        for (const auto& w : t.connectivity.with)
            if (!c.byName(w)) {
                if (err) *err = "tissue config: class " + t.name + ": connectivity refers to unknown class " + w;
                return false;
            }
        if (!t.fieldFallback.empty() && !c.byName(t.fieldFallback)) {
            if (err) *err = "tissue config: class " + t.name + ": unknown field_fallback " + t.fieldFallback;
            return false;
        }
        if (!t.connectivity.fallback.empty() && !c.byName(t.connectivity.fallback)) {
            if (err) *err = "tissue config: class " + t.name + ": unknown connectivity fallback " + t.connectivity.fallback;
            return false;
        }
    }
    const Json& sg = root.get("segment");
    if (sg.isObject()) {
        SegmentDefaults& d = c.segment;
        d.morphOpenRadius = sg.get("morphOpenRadius").asInt(-1);
        d.majorityRadius = sg.get("majorityRadius").asInt(-1);
        d.minComponentMm3 = sg.get("minComponentMm3").asNumber(-1);
        d.componentFrac = sg.get("componentFrac").asNumber(-1);
        d.minPresentChannels = sg.get("minPresentChannels").asInt(-1);
        if (d.morphOpenRadius > 8 || d.majorityRadius > 3 || d.minPresentChannels > kNumChannels ||
            (sg.has("minPresentChannels") && d.minPresentChannels < 1) || (d.componentFrac > 1)) {
            if (err) *err = "tissue config: segment values out of range (morphOpenRadius <= 8, majorityRadius <= 3, "
                            "1 <= minPresentChannels <= 4, componentFrac <= 1)";
            return false;
        }
    } else if (!sg.isNull()) {
        if (err) *err = "tissue config: 'segment' must be an object";
        return false;
    }
    for (const Json& jw : root.get("window_presets").items()) {
        WindowPreset w;
        w.name = jw.get("name").asString("");
        w.label = jw.get("label").asString(w.name);
        w.center = jw.get("center").asNumber(0);
        w.width = jw.get("width").asNumber(0);
        w.support = jw.get("support").asString("");
        w.refsJson = refs_text(jw.get("refs"));
        {   // comma separated copy of the keys for menus and tooltips
            const auto& jr = jw.get("refs");
            for (size_t k = 0; jr.isArray() && k < jr.size(); k++) {
                std::string key = jr.at(k).isString() ? jr.at(k).asString("") : jr.at(k).get("key").asString("");
                if (key.empty()) continue;
                if (!w.refs.empty()) w.refs += ", ";
                w.refs += key;
            }
        }
        w.notes = jw.get("notes").asString("");
        if (w.name.empty() || !(w.width > 0)) {
            if (err) *err = "tissue config: window preset needs a name and a width > 0";
            return false;
        }
        if (!w.support.empty() && !is_support_label(w.support)) {
            if (err) *err = "tissue config: window " + w.name + ": invalid support label '" + w.support + "'";
            return false;
        }
        if (c.window(w.name)) {
            if (err) *err = "tissue config: duplicate window preset " + w.name;
            return false;
        }
        c.windows.push_back(w);
    }
    const Json& dp = root.get("display");
    if (dp.isObject()) {
        c.display.grayChannel = dp.get("gray_channel").asString("");
        c.display.window = dp.get("window").asString("");
        if (!c.display.grayChannel.empty() && c.channelIndex(c.display.grayChannel) < 0) {
            if (err) *err = "tissue config: display gray_channel " + c.display.grayChannel + " is not a channel";
            return false;
        }
        if (!c.display.window.empty() && upper(c.display.window) != "AUTO" && !c.window(c.display.window)) {
            if (err) *err = "tissue config: display window " + c.display.window + " is not a window preset (or auto)";
            return false;
        }
    }
    for (const char* key : {"ct_bone", "mr_bone"}) {
        const Json& b = root.get(key);
        if (b.isNull()) continue;
        if (!b.isObject()) {
            if (err) *err = std::string("tissue config: '") + key + "' must be an object";
            return false;
        }
        (std::string(key) == "ct_bone" ? c.ctBoneJson : c.mrBoneJson) = b.dump(2);
    }
    if (!c.ctBoneJson.empty()) {
        Json b;
        Json::parse(c.ctBoneJson, b);
        std::string m = b.get("method").asString("local_halfmax");
        if (m != "local_halfmax" && m != "global" && m != "off") {
            if (err) *err = "tissue config: ct_bone method must be local_halfmax, global or off (got '" + m + "')";
            return false;
        }
    }
    c.version = 2;   // in memory everything is schema v2
    *this = c;
    return true;
}

bool TissueConfig::load(const std::string& path, std::string* err) {
    std::string text;
    if (!read_text_file(path, text)) {
        if (err) *err = "cannot read tissue config: " + path;
        return false;
    }
    return loadFromString(text, err);
}

static Json parse_or(const std::string& s, const Json& def) {
    Json j;
    if (!s.empty() && Json::parse(s, j)) return j;
    return def;
}

std::string TissueConfig::toJson() const {
    Json root = Json::object();
    root.set("version", 2);
    root.set("id", presetName);
    root.set("label", label);
    root.set("modality", modality);
    root.set("region", region);
    root.set("description", description);
    if (!status.empty()) root.set("status", status);
    Json chs = Json::array();
    for (const auto& c : channels) {
        Json jc = Json::object();
        jc.set("name", c.name);
        jc.set("units", c.units);
        Json dr = Json::array();
        dr.push((double)c.displayLo);
        dr.push((double)c.displayHi);
        jc.set("display_range", dr);
        Json acc = Json::array();
        for (auto& r : c.accept) acc.push(r);
        jc.set("accept", acc);
        if (!c.notes.empty()) jc.set("notes", c.notes);
        chs.push(jc);
    }
    root.set("channels", chs);
    Json norm;
    std::string e;
    if (normJson.empty() || !Json::parse(normJson, norm, &e) || !norm.isObject()) {
        norm = Json::object();
        norm.set("method", normMethod);
    }
    root.set("normalization", norm);
    Json cls = Json::array();
    for (const auto& t : classes) {
        Json jc = Json::object();
        jc.set("id", t.id);
        jc.set("name", t.name);
        jc.set("label", t.label);
        Json col = Json::array();
        for (int i = 0; i < 3; i++) col.push((int)t.color[i]);
        jc.set("color", col);
        jc.set("opacity", (double)(float)t.opacity);
        jc.set("visible", t.visible);
        jc.set("enabled", t.enabled);
        jc.set("priority", t.priority);
        Json rg = Json::object();
        for (int ch = 0; ch < (int)channels.size() && ch < kNumChannels; ch++) {
            if (!t.hasRange[ch]) {
                rg.set(channels[(size_t)ch].name, Json());
                continue;
            }
            Json r = Json::array();
            r.push(range_lo_open(t.lo[ch]) ? Json() : Json((double)t.lo[ch]));
            r.push(range_hi_open(t.hi[ch]) ? Json() : Json((double)t.hi[ch]));
            rg.set(channels[(size_t)ch].name, r);
        }
        jc.set("ranges", rg);
        jc.set("spatial", t.spatial.empty() ? Json() : Json(t.spatial));
        if (t.allowSingleChannel) jc.set("allow_single_channel", true);
        jc.set("notes", t.notes);
        jc.set("refs", parse_or(t.refsJson, Json::array()));
        if (!t.supportJson.empty()) jc.set("support", parse_or(t.supportJson, Json()));
        if (!t.assignedBy.empty()) jc.set("assigned_by", t.assignedBy);
        if (!t.meshField.empty()) {
            jc.set("mesh_field", t.meshField);
            if (std::isfinite(t.meshIso)) jc.set("mesh_iso", (double)t.meshIso);
            if (t.meshDilate != 2) jc.set("mesh_dilate", t.meshDilate);
        }
        if (t.fieldBandMm > 0) jc.set("field_band_mm", t.fieldBandMm);
        if (!t.fieldFallback.empty()) jc.set("field_fallback", t.fieldFallback);
        if (!t.postFilter) jc.set("post_filter", false);
        if (t.connectivity.enabled || !t.connectivity.with.empty() || !t.connectivity.fallback.empty()) {
            const ConnectivityRule& r = t.connectivity;
            Json cn = Json::object();
            cn.set("enabled", r.enabled);
            Json w = Json::array();
            for (auto& x : r.with) w.push(x);
            cn.set("with", w);
            cn.set("min_component_mm3", r.minComponentMm3);
            cn.set("min_class_mm3", r.minClassMm3);
            cn.set("min_fraction", r.minFraction);
            cn.set("require_with_mm3", r.requireWithMm3);
            cn.set("fallback", r.fallback);
            jc.set("connectivity", cn);
        }
        cls.push(jc);
    }
    root.set("classes", cls);
    {
        const SegmentDefaults& d = segment;
        Json sg = Json::object();
        if (d.morphOpenRadius >= 0) sg.set("morphOpenRadius", d.morphOpenRadius);
        if (d.majorityRadius >= 0) sg.set("majorityRadius", d.majorityRadius);
        if (d.minComponentMm3 >= 0) sg.set("minComponentMm3", d.minComponentMm3);
        if (d.componentFrac >= 0) sg.set("componentFrac", d.componentFrac);
        if (d.minPresentChannels >= 0) sg.set("minPresentChannels", d.minPresentChannels);
        if (sg.size()) root.set("segment", sg);
    }
    if (!windows.empty()) {
        Json wa = Json::array();
        for (const auto& w : windows) {
            Json jw = Json::object();
            jw.set("name", w.name);
            if (w.label != w.name) jw.set("label", w.label);
            jw.set("center", w.center);
            jw.set("width", w.width);
            if (!w.support.empty()) jw.set("support", w.support);
            jw.set("refs", parse_or(w.refsJson, Json::array()));
            if (!w.notes.empty()) jw.set("notes", w.notes);
            wa.push(jw);
        }
        root.set("window_presets", wa);
    }
    if (!display.grayChannel.empty() || !display.window.empty()) {
        Json dp = Json::object();
        if (!display.grayChannel.empty()) dp.set("gray_channel", display.grayChannel);
        if (!display.window.empty()) dp.set("window", display.window);
        root.set("display", dp);
    }
    if (!ctBoneJson.empty()) root.set("ct_bone", parse_or(ctBoneJson, Json::object()));
    if (!mrBoneJson.empty()) root.set("mr_bone", parse_or(mrBoneJson, Json::object()));
    root.set("refs", parse_or(refsJson, Json::array()));
    return root.dump(2) + "\n";
}

bool TissueConfig::save(const std::string& path, std::string* err) const {
    std::ofstream f(path, std::ios::binary);
    if (!f) {
        if (err) *err = "cannot write " + path;
        return false;
    }
    f << toJson();
    return (bool)f;
}

const TissueClass* TissueConfig::byId(int id) const {
    for (auto& c : classes)
        if (c.id == id) return &c;
    return nullptr;
}
TissueClass* TissueConfig::byId(int id) {
    for (auto& c : classes)
        if (c.id == id) return &c;
    return nullptr;
}
const TissueClass* TissueConfig::byName(const std::string& n) const {
    for (auto& c : classes)
        if (c.name == n) return &c;
    return nullptr;
}
TissueClass* TissueConfig::byName(const std::string& n) {
    for (auto& c : classes)
        if (c.name == n) return &c;
    return nullptr;
}

// ------------------------------------------------------------------ presets
static std::vector<std::string> preset_dirs() {
    std::vector<std::string> d;
    if (const char* e = std::getenv("DV_PRESET_DIR"))
        if (*e) d.push_back(e);
    std::string ed = plat::exe_dir();
    if (!ed.empty()) d.push_back(ed + "/../config/presets");
#ifdef DV_SOURCE_DIR
    d.push_back(std::string(DV_SOURCE_DIR) + "/config/presets");
#endif
    return d;
}

static std::string canonical_preset_id(const std::string& n) {
    std::string l = n;
    for (auto& c : l) c = (char)std::tolower((unsigned char)c);
    if (l == "default" || l == "tissues_default" || l == "lumbar" || l == "spine") return "mr_spine";
    if (l == "ct") return "ct_default";
    return l;
}

const char* embedded_preset_json(const std::string& id) {
    for (const auto& p : kEmbeddedPresets)
        if (id == p.id) return p.json;
    return nullptr;
}

std::vector<std::string> list_presets() {
    std::vector<std::string> r;
    for (const auto& p : kEmbeddedPresets)
        if (std::string(p.id) != "tissues_default") r.push_back(p.id);
    for (const auto& d : preset_dirs()) {
        std::vector<std::string> extra;
        for (const std::string& f : plat::list_dir(d)) {
            if (f.size() > 5 && f.substr(f.size() - 5) == ".json") {
                std::string id = f.substr(0, f.size() - 5);
                if (std::find(r.begin(), r.end(), id) == r.end()) extra.push_back(id);
            }
        }
        std::sort(extra.begin(), extra.end());
        r.insert(r.end(), extra.begin(), extra.end());
    }
    return r;
}

static bool file_exists(const std::string& p) { return plat::is_file(p); }

bool load_preset(const std::string& nameOrPath, TissueConfig& cfg, std::string* err) {
    if (nameOrPath.empty()) {
        if (err) *err = "empty preset name";
        return false;
    }
    bool isPath = plat::native_path_to_generic(nameOrPath).find('/') != std::string::npos ||
                  (nameOrPath.size() > 5 && nameOrPath.substr(nameOrPath.size() - 5) == ".json");
    if (isPath) return cfg.load(nameOrPath, err);
    std::string id = canonical_preset_id(nameOrPath);
    for (const auto& d : preset_dirs()) {
        std::string p = d + "/" + id + ".json";
        if (!file_exists(p)) continue;
        std::string e;
        if (cfg.load(p, &e)) {
            if (cfg.presetName.empty()) cfg.presetName = id;
            return true;
        }
        std::fprintf(stderr, "warning: ignoring preset file %s: %s\n", p.c_str(), e.c_str());
    }
    const char* js = embedded_preset_json(id);
    if (!js) {
        std::string known;
        for (auto& n : list_presets()) known += (known.empty() ? "" : ", ") + n;
        if (err) *err = "unknown preset '" + nameOrPath + "' (known: " + known + ")";
        return false;
    }
    if (!cfg.loadFromString(js, err)) return false;
    if (cfg.presetName.empty()) cfg.presetName = id;
    return true;
}

bool load_default_tissue_config(TissueConfig& cfg, std::string* err) {
    if (const char* e = std::getenv("DV_TISSUE_CONFIG"))
        if (*e) {
            std::string m;
            if (cfg.load(e, &m)) return true;
            std::fprintf(stderr, "warning: ignoring tissue config %s: %s\n", e, m.c_str());
        }
    return load_preset("mr_spine", cfg, err);
}

}  // namespace dicom
