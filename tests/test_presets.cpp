// test_presets.cpp - tests for the MR/CT generalization: presets, auto-selection, stack roles,
// signed ranges, body masks, channel naming, CT pipeline, CPU/GPU parity and real-data regressions.
// Usage: test_presets <case> [args]   (exit 77 = skipped)

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <sstream>

#include "compat.h"
#include "analyze.h"
#include "compute_policy.h"
#include "json.h"
#include "modality.h"
#include "proc_util.h"
#include "project.h"
#include "segment.h"
#include "series.h"
#include "spatial.h"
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

static bool exists(const std::string& p) {
    return dicom::plat::exists(p);
}
static std::string read_file(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
static void skip(const std::string& why) {
    std::printf("SKIP: %s\n", why.c_str());
    std::exit(77);
}

// Segment options without spatial hints and post-processing: pure range classification.
static SegmentOptions raw_seg(bool gpu, int minPresent = 1) {
    SegmentOptions so;
    so.useGpu = gpu;
    so.applySpatialHints = false;
    so.morphOpenRadius = 0;
    so.minComponentVoxels = 0;
    so.minComponentMm3 = 0;
    so.componentFrac = 0;
    so.majorityRadius = 0;
    so.minPresentChannels = minPresent;
    return so;
}

// ------------------------------------------------------------------ presets
static void test_presets_parse(const std::string& srcDir) {
    std::vector<std::string> ids = list_presets();
    std::printf("  presets:");
    for (auto& i : ids) std::printf(" %s", i.c_str());
    std::printf("\n");
    for (const char* want : {"mr_spine", "mr_spine_cervicothoracic", "mr_generic", "mr_brain", "mr_joint",
                             "mr_abdomen_pelvis", "ct_default"})
        CHECK(std::find(ids.begin(), ids.end(), want) != ids.end());
    std::set<std::string> seen;
    for (const auto& id : ids) {
        CHECK(seen.insert(id).second);   // unique ids
        TissueConfig c;
        std::string err;
        bool ok = load_preset(id, c, &err);
        if (!ok) std::printf("  %s: %s\n", id.c_str(), err.c_str());
        CHECK(ok);
        if (!ok) continue;
        CHECK(c.presetName == id);
        CHECK(c.version == 2);
        CHECK(c.modality == "MR" || c.modality == "CT");
        CHECK(!c.region.empty() && !c.label.empty() && !c.description.empty());
        CHECK(c.numChannels() >= 1 && c.numChannels() <= kNumChannels);
        CHECK(c.isCT() == (c.normMethod == "ct_hu"));
        // phase 4/5: no provisional preset left; status fits the 12-column list
        CHECK(!c.status.empty() && c.status.size() <= 32 && c.status.find("provisional") == std::string::npos);
        // explicit post-processing defaults in every preset
        CHECK(c.segment.morphOpenRadius >= 0 && c.segment.majorityRadius >= 0 && c.segment.minComponentMm3 >= 0 &&
              c.segment.componentFrac >= 0 && c.segment.minPresentChannels >= 1);
        CHECK(!c.display.grayChannel.empty());
        if (c.isCT()) CHECK(c.windows.size() >= 10 && c.window(c.display.window) != nullptr);
        std::set<std::string> chn;
        for (auto& ch : c.channels) {
            CHECK(chn.insert(ch.name).second);
            CHECK(ch.displayHi > ch.displayLo);
            CHECK(!ch.units.empty());
        }
        std::set<int> cid;
        std::set<std::string> cname;
        CHECK(c.byId(0) != nullptr);
        for (auto& t : c.classes) {
            CHECK(cid.insert(t.id).second && cname.insert(t.name).second);
            CHECK(t.id >= 0 && t.id <= 254);
            CHECK(!t.label.empty());
            CHECK(t.opacity >= 0.f && t.opacity <= 1.f);
            for (int k = 0; k < c.numChannels(); k++)
                if (t.hasRange[k]) CHECK(t.lo[k] <= t.hi[k]);
        }
        // raw JSON: colors, refs, notes, enabled on every class; embedded copy present
        const char* emb = embedded_preset_json(id);
        CHECK(emb != nullptr);
        if (!emb) continue;
        Json j;
        CHECK(Json::parse(emb, j, &err));
        CHECK(j.get("id").asString() == id);
        CHECK(j.get("refs").isArray());
        // preset-level refs are full entries {key, citation, doi|pmid}
        CHECK(j.get("refs").size() >= 1);
        for (size_t i = 0; i < j.get("refs").size(); i++) {
            const Json& r = j.get("refs").at(i);
            CHECK(r.isObject() && !r.get("key").asString().empty() && !r.get("citation").asString().empty());
        }
        for (size_t i = 0; i < j.get("classes").size(); i++) {
            const Json& k = j.get("classes").at(i);
            CHECK(k.get("color").isArray() && k.get("color").size() == 3);
            for (size_t q = 0; q < 3 && k.get("color").size() == 3; q++) {
                double v = k.get("color").at(q).asNumber();
                CHECK(v >= 0 && v <= 255 && v == std::floor(v));
            }
            CHECK(k.get("refs").isArray());
            CHECK(k.has("notes") && k.get("notes").isString());
            // every class carries a support label (string or per channel) and, unless it is the
            // background / a catch-all convention class, at least one reference key
            CHECK(k.has("support"));
            if (k.has("support") && k.get("support").isString())
                CHECK(is_support_label(k.get("support").asString()));
            const std::string nm = k.get("name").asString();
            bool conv = k.get("support").isString() && k.get("support").asString() == "convention";
            if (k.get("support").isObject()) {
                conv = true;
                for (auto& ch : c.channels)
                    if (k.get("support").has(ch.name) && k.get("support").get(ch.name).asString() != "convention")
                        conv = false;
            }
            if (!conv) CHECK(k.get("refs").size() >= 1);
            if (!conv && k.get("refs").size() == 0) std::printf("  %s/%s: no refs\n", id.c_str(), nm.c_str());
            CHECK(k.has("enabled") && k.get("enabled").isBool());
        }
        // the embedded copy is the file in config/presets
        if (!srcDir.empty()) {
            std::string disk = read_file(srcDir + "/config/presets/" + id + ".json");
            CHECK(!disk.empty());
            Json d;
            CHECK(Json::parse(disk, d, &err) && d.dump(-1) == j.dump(-1));
        }
        // save / reload round trip keeps everything the pipeline uses
        TissueConfig back;
        CHECK(back.loadFromString(c.toJson(), &err));
        CHECK(back.presetName == c.presetName && back.modality == c.modality && back.region == c.region);
        CHECK(back.numChannels() == c.numChannels() && back.classes.size() == c.classes.size());
        for (size_t i = 0; i < c.classes.size() && i < back.classes.size(); i++) {
            const TissueClass &x = c.classes[i], &y = back.classes[i];
            CHECK(x.enabled == y.enabled && x.spatial == y.spatial && x.priority == y.priority);
            for (int k = 0; k < kNumChannels; k++) {
                CHECK(x.hasRange[k] == y.hasRange[k]);
                if (x.hasRange[k]) CHECK(x.lo[k] == y.lo[k] && x.hi[k] == y.hi[k]);
            }
        }
    }
    // aliases and errors
    TissueConfig a, b;
    std::string err;
    CHECK(load_preset("tissues_default", a, &err) && a.presetName == "mr_spine");
    CHECK(load_preset("ct", b, &err) && b.presetName == "ct_default" && b.isCT());
    CHECK(!load_preset("no_such_preset", b, &err) && err.find("known") != std::string::npos);
    // CT preset specifics
    TissueConfig ct;
    CHECK(load_preset("ct_default", ct, &err));
    CHECK(ct.channelIndex("HU") == 0 && ct.channelIndex("BONE") == 1);
    CHECK(std::fabs(ct_body_threshold(ct) - (-400.f)) < 1e-3f);
    const TissueClass* air = ct.byName("internal_air");
    CHECK(air && air->hasRange[0] && range_lo_open(air->lo[0]) && air->hi[0] == -500.f);
    const TissueClass* metal = ct.byName("metal");
    CHECK(metal && range_hi_open(metal->hi[0]) && metal->lo[0] == 2900.f);
    CHECK(ct.byName("muscle") && !ct.byName("muscle")->enabled);
}

static void test_legacy_v1(const std::string& srcDir) {
    if (srcDir.empty()) skip("no source dir");
    TissueConfig v1, sp;
    std::string err;
    CHECK(v1.load(srcDir + "/config/tissues_default.json", &err));
    CHECK(load_preset("mr_spine", sp, &err));
    CHECK(v1.presetName == "mr_spine" && v1.region == "spine" && v1.modality == "MR");
    CHECK(v1.numChannels() == 3 && v1.channelName(0) == "T2" && v1.channelName(1) == "T1" && v1.channelName(2) == "STIR");
    CHECK(v1.channels[2].accept.size() == 3 && v1.channels[2].accept[0] == "STIR");
    CHECK(v1.normMethod == sp.normMethod);
    // classes assigned only by the MRI bone detection (assigned_by mr_bone) are not in schema v1
    sp.classes.erase(std::remove_if(sp.classes.begin(), sp.classes.end(),
                                    [](const TissueClass& t) { return !t.assignedBy.empty(); }),
                     sp.classes.end());
    CHECK(v1.classes.size() == sp.classes.size());
    for (size_t i = 0; i < v1.classes.size() && i < sp.classes.size(); i++) {
        const TissueClass &x = v1.classes[i], &y = sp.classes[i];
        CHECK(x.id == y.id && x.name == y.name && x.priority == y.priority && x.spatial == y.spatial);
        CHECK(x.color[0] == y.color[0] && x.color[1] == y.color[1] && x.color[2] == y.color[2]);
        CHECK(x.allowSingleChannel == y.allowSingleChannel && x.enabled && y.enabled);
        for (int k = 0; k < kNumChannels; k++) {
            CHECK(x.hasRange[k] == y.hasRange[k]);
            if (x.hasRange[k]) CHECK(x.lo[k] == y.lo[k] && x.hi[k] == y.hi[k]);
        }
    }
    // normalization parameters are the same JSON object
    Json a, b;
    CHECK(Json::parse(v1.normJson, a, &err) && Json::parse(sp.normJson, b, &err));
    CHECK(a.dump(-1) == b.dump(-1));
    // v1 / v2 parse errors
    TissueConfig bad;
    CHECK(!bad.loadFromString("{\"channels\": [\"T2\"], \"classes\": [{\"id\": 1, \"name\": \"x\", \"ranges\": {\"Q\": [0, 1]}}]}", &err));
    CHECK(!bad.loadFromString("{\"channels\": [\"T2\"], \"classes\": [{\"id\": 1, \"name\": \"x\", \"ranges\": {\"T2\": [2, 1]}}]}", &err));
    CHECK(!bad.loadFromString("{\"channels\": [\"A\", \"B\", \"C\", \"D\", \"E\"], \"classes\": []}", &err));
    CHECK(bad.loadFromString("{\"channels\": [\"T2\"], \"classes\": [{\"id\": 1, \"name\": \"x\", \"ranges\": {\"T2\": [-5, null]}}]}", &err));
    CHECK(bad.classes.size() == 1 && bad.classes[0].lo[0] == -5.f && range_hi_open(bad.classes[0].hi[0]));
}

// ------------------------------------------------------------------ auto-selection / roles
static Stack mk_stack(const std::string& modality, const std::string& desc, double tr, double te, double ti,
                      const std::string& imageType = "ORIGINAL\\PRIMARY\\OTHER", int n = 40, int matrix = 256,
                      const std::string& bodyPart = "") {
    Stack s;
    s.modality = modality;
    s.seriesDescription = desc;
    s.tr = tr;
    s.te = te;
    s.ti = ti;
    s.imageType = imageType;
    s.rows = s.cols = matrix;
    s.nslices = n;
    s.bodyPart = bodyPart;
    s.orientation = "AX";
    s.pixelSpacingRow = s.pixelSpacingCol = 1.0;
    s.sliceSpacing = 3.0;
    // flags normally set by scan_directory (series.cpp / dicom_filter.cpp)
    s.derived = imageType.find("DERIVED") == 0;
    return s;
}

static void test_preset_autoselect() {
    struct Case { const char* mod; const char* bp; std::vector<std::string> desc; double fov; const char* want; };
    std::vector<Case> cases = {
        {"CT", "", {}, 0, "ct_default"},
        {"CT", "LSPINE", {"lumbar"}, 300, "ct_default"},
        {"MR", "LSPINE", {}, 0, "mr_spine"},
        {"MR", "CSPINE", {}, 0, "mr_spine_cervicothoracic"},
        {"MR", "TSPINE", {}, 0, "mr_spine_cervicothoracic"},
        {"MR", "SPINE", {}, 0, "mr_spine"},
        {"MR", "", {"Tsp Sag T1", "Tsp Sag STIR"}, 0, "mr_spine_cervicothoracic"},
        {"MR", "L-SPINE", {}, 0, "mr_spine"},
        {"MR", "BRAIN", {}, 0, "mr_brain"},
        {"MR", "HEAD", {}, 0, "mr_brain"},
        {"MR", "KNEE", {}, 0, "mr_joint"},
        {"MR", "SHOULDER", {}, 0, "mr_joint"},
        {"MR", "HIP", {}, 0, "mr_joint"},
        {"MR", "ABDOMEN", {}, 0, "mr_abdomen_pelvis"},
        {"MR", "PELVIS", {}, 0, "mr_abdomen_pelvis"},
        {"MR", "PROSTATE", {}, 0, "mr_abdomen_pelvis"},
        {"MR", "KNEE", {"brain"}, 0, "mr_joint"},                                  // body part wins
        {"MR", "", {"Sag T2 lumbar", "Sag T1"}, 0, "mr_spine"},
        {"MR", "", {"AX FLAIR brain", "T1 MPRAGE"}, 0, "mr_brain"},
        {"MR", "", {"PD FS knee sag"}, 0, "mr_joint"},
        {"MR", "", {"T2 HASTE liver", "T1 vibe liver", "DWI"}, 0, "mr_abdomen_pelvis"},
        {"MR", "", {"series 1"}, 150, "mr_joint"},
        {"MR", "", {"series 1"}, 400, "mr_abdomen_pelvis"},
        {"MR", "", {"series 1"}, 250, "mr_generic"},
        {"MR", "", {"hippocampus volumetry"}, 250, "mr_generic"},                // HIP only as a whole token
        {"MR", "UNKNOWN", {}, 0, "mr_generic"},
    };
    for (const auto& c : cases) {
        std::string why;
        std::string got = select_preset(c.mod, {}, c.bp, c.desc, c.fov, &why);
        if (got != c.want) std::printf("  %s bp=%s fov=%.0f -> %s (want %s): %s\n", c.mod, c.bp, c.fov, got.c_str(), c.want, why.c_str());
        CHECK(got == c.want);
        CHECK(!why.empty());
    }
    // study level: body part from the stacks, CT vs MR decision by voxel count
    std::vector<Stack> st = {mk_stack("MR", "Sag T2", 4000, 100, 0, "ORIGINAL\\PRIMARY\\OTHER", 20, 256, "LSPINE"),
                             mk_stack("MR", "3-Pl Loc", 1200, 80, 0, "ORIGINAL\\PRIMARY\\LOCALIZER", 3, 256, "LSPINE")};
    std::string why;
    CHECK(decide_study_modality(st, &why) == "MR");
    CHECK(select_preset_for_study(st, "MR", &why) == "mr_spine");
    st.push_back(mk_stack("CT", "AX HEAD", 0, 0, 0, "ORIGINAL\\PRIMARY\\AXIAL", 200, 512, "HEAD"));
    CHECK(decide_study_modality(st, &why) == "CT");
    CHECK(select_preset_for_study(st, "CT", &why) == "ct_default");
    // keyword table exposed for `dicomproc presets`
    auto tbl = preset_keyword_table();
    CHECK(tbl.size() == 5 && tbl[0].first == "mr_spine_cervicothoracic" && tbl[1].first == "mr_spine");
}

static void test_stack_roles() {
    struct Case { Stack s; StackRole want; bool excluded; };
    std::vector<Case> cases = {
        {mk_stack("MR", "Ax T1", 500, 10, 0), StackRole::T1, false},
        {mk_stack("MR", "AX T1 W/O CONTRAST", 500, 10, 0), StackRole::T1, false},
        {mk_stack("MR", "Ax T1 post gad", 500, 10, 0), StackRole::T1C, false},
        {mk_stack("MR", "Ax T1 FS", 600, 12, 0), StackRole::T1FS, false},
        {mk_stack("MR", "Sag T2", 4000, 100, 0), StackRole::T2, false},
        {mk_stack("MR", "Ax T2 fat sat", 4000, 90, 0), StackRole::T2FS, false},
        {mk_stack("MR", "Cor PD", 3000, 30, 0), StackRole::PD, false},
        {mk_stack("MR", "Sag PD FS", 3000, 35, 0), StackRole::PDFS, false},
        {mk_stack("MR", "Ax FLAIR", 9000, 120, 2500), StackRole::FLAIR, false},
        {mk_stack("MR", "Sag STIR", 4000, 50, 160), StackRole::STIR, false},
        {mk_stack("MR", "MPRAGE", 2300, 3, 900), StackRole::T1, false},
        {mk_stack("MR", "t2_tse_stir", 0, 0, 0), StackRole::STIR, false},
        {mk_stack("MR", "anat-T1w", 0, 0, 0), StackRole::T1, false},
        {mk_stack("MR", "Ax DWI b1000", 5000, 80, 0), StackRole::DWI, true},
        {mk_stack("MR", "Ax ADC", 5000, 80, 0, "DERIVED\\PRIMARY\\ADC"), StackRole::ADC, true},
        {mk_stack("MR", "TRACEW", 5000, 80, 0), StackRole::Trace, true},
        {mk_stack("MR", "3-Pl Loc fast", 1250, 80, 0), StackRole::Localizer, true},
        {mk_stack("MR", "survey", 10, 5, 0, "ORIGINAL\\PRIMARY\\LOCALIZER"), StackRole::Localizer, true},
        {mk_stack("MR", "ASSET cal", 150, 2, 0), StackRole::Calibration, true},
        {mk_stack("MR", "Sag T2 FSE ASSET", 4000, 100, 0), StackRole::T2, false},
        {mk_stack("MR", "AXIAL GRE", 476, 25, 0), StackRole::Other, false},
        {mk_stack("MR", "T1 GRE fl2d", 250, 4.8, 0), StackRole::T1, false},
        {mk_stack("MR", "t1_vibe_dixon_tra_in", 4, 2.5, 0), StackRole::T1, false},
        {mk_stack("MR", "t1_vibe_dixon_tra_opp", 4, 1.2, 0), StackRole::Other, false},
        {mk_stack("MR", "t1_vibe_dixon_tra_F", 4, 1.2, 0), StackRole::Other, false},
        {mk_stack("MR", "t1_vibe_dixon_tra_W", 4, 1.2, 0), StackRole::T1FS, false},
        {mk_stack("MR", "tfl_3d PD ref_tra", 800, 1.5, 0), StackRole::PD, false},
        {mk_stack("MR", "tfl_dyn_fast_tra", 36, 1.4, 0), StackRole::T1C, false},
        {mk_stack("MR", "AX_dynVIEWS pre", 4, 1.1, 0), StackRole::T1C, false},
        {mk_stack("CT", "AX HEAD", 0, 0, 0, "ORIGINAL\\PRIMARY\\AXIAL", 200, 512), StackRole::CT, false},
        {mk_stack("CT", "Scout", 0, 0, 0, "ORIGINAL\\PRIMARY\\LOCALIZER", 1, 512), StackRole::Localizer, true},
        {mk_stack("CT", "COR reformat", 0, 0, 0, "DERIVED\\SECONDARY\\REFORMATTED", 100, 512), StackRole::Secondary, true},
        {mk_stack("CT", "Dose Report", 0, 0, 0, "ORIGINAL\\PRIMARY\\OTHER", 1, 512), StackRole::CT, true},
    };
    for (auto& c : cases) {
        RoleInfo r = stack_role(c.s);
        if (r.role != c.want || r.excluded != c.excluded)
            std::printf("  \"%s\": got %s%s (want %s%s): %s\n", c.s.seriesDescription.c_str(), role_name(r.role),
                        r.excluded ? " excluded" : "", role_name(c.want), c.excluded ? " excluded" : "", r.reason.c_str());
        CHECK(r.role == c.want && r.excluded == c.excluded);
        CHECK(!r.reason.empty());
    }
    CHECK(role_from_name("t2fs") == StackRole::T2FS && role_from_name("nope") == StackRole::Unknown);
    // CT stack choice: ORIGINAL first, then slices x matrix, excluded stacks never
    std::vector<Stack> ct = {mk_stack("CT", "Scout", 0, 0, 0, "ORIGINAL\\PRIMARY\\LOCALIZER", 1, 512),
                             mk_stack("CT", "thin", 0, 0, 0, "ORIGINAL\\PRIMARY\\AXIAL", 31, 512),
                             mk_stack("CT", "big", 0, 0, 0, "ORIGINAL\\PRIMARY\\AXIAL", 214, 512),
                             mk_stack("CT", "mpr", 0, 0, 0, "DERIVED\\PRIMARY\\MPR", 300, 560),
                             mk_stack("CT", "sc", 0, 0, 0, "DERIVED\\SECONDARY", 400, 512)};
    for (size_t i = 0; i < ct.size(); i++) ct[i].id = (int)i;
    CHECK(choose_ct_stack(ct, nullptr) == 2);
}

// ------------------------------------------------------------------ signed ranges / classification
static const char* kSignedCfg = R"JSON({
  "version": 2, "id": "test_signed", "label": "signed", "modality": "CT", "region": "any",
  "description": "test", "channels": [{"name": "HU", "units": "HU", "display_range": [-1100, 3100], "accept": ["CT"]}],
  "normalization": {"method": "ct_hu"},
  "classes": [
    {"id": 0, "name": "background", "label": "bg", "color": [0, 0, 0], "priority": 0, "ranges": {}},
    {"id": 1, "name": "deep_air", "label": "a", "color": [1, 2, 3], "priority": 50, "ranges": {"HU": [-1000, -900]}},
    {"id": 2, "name": "below", "label": "b", "color": [1, 2, 3], "priority": 40, "ranges": {"HU": [null, -1001]}},
    {"id": 3, "name": "above", "label": "c", "color": [1, 2, 3], "priority": 30, "ranges": {"HU": [500, null]}},
    {"id": 4, "name": "mid", "label": "d", "color": [1, 2, 3], "priority": 20, "ranges": {"HU": [-899.5, 499]}},
    {"id": 5, "name": "off", "label": "e", "color": [1, 2, 3], "priority": 99, "enabled": false, "ranges": {"HU": [null, null]}}
  ]})JSON";

static void test_signed_ranges() {
    TissueConfig cfg;
    std::string err;
    CHECK(cfg.loadFromString(kSignedCfg, &err));
    if (!err.empty()) std::printf("  %s\n", err.c_str());
    const float vals[] = {-3000.f, -1001.f, -1000.f, -950.f, -900.f, -899.6f, -899.f, 0.f, 499.f, 500.f, 3000.f, NAN};
    const int want[] = {2, 2, 1, 1, 1, 0, 4, 4, 4, 3, 3, 0};
    const int nv = (int)(sizeof vals / sizeof vals[0]);
    MultiChannel mc;
    apply_channel_names(cfg, mc);
    CHECK(mc.name[0] == "HU" && mc.units[0] == "HU" && mc.modality == "CT");
    mc.has[0] = true;
    mc.norm[0].resize(nv, 4, 4, 0.f);
    mc.norm[0].ijk2lps = Mat4::identity();
    for (int k = 0; k < 4; k++)
        for (int j = 0; j < 4; j++)
            for (int i = 0; i < nv; i++) mc.norm[0].at(i, j, k) = vals[i];
    mc.ch[0] = mc.norm[0];
    for (int mode = 0; mode < 2; mode++) {
        if (mode && !ComputePolicy::instance().gpuAvailable()) { std::printf("  (no GPU: CPU only)\n"); break; }
        ComputePolicy::instance().setMode(mode ? GpuMode::ForceGpu : GpuMode::ForceCpu);
        LabelVolume lab;
        SegmentTiming t;
        SegmentOptions so = raw_seg(mode == 1);
        so.timing = &t;
        CHECK(classify(mc, cfg, lab, so, nullptr, &err));
        CHECK(t.usedGpu == (mode == 1));
        int bad = 0;
        for (int i = 0; i < nv; i++)
            if (lab.at(i, 2, 2) != want[i]) {
                std::printf("  %s: value %g -> label %d, want %d\n", mode ? "GPU" : "CPU", vals[i], lab.at(i, 2, 2), want[i]);
                bad++;
            }
        CHECK(bad == 0);
    }
    ComputePolicy::instance().setMode(GpuMode::Auto);
    classify_release_gpu_cache();

    // ranges are keyed by channel name: a MultiChannel with the slots swapped classifies the same
    TissueConfig two;
    CHECK(two.loadFromString(R"JSON({"version": 2, "id": "t2", "modality": "MR", "channels": ["T2", "T1"],
      "classes": [{"id": 0, "name": "background", "ranges": {}},
                  {"id": 1, "name": "x", "priority": 10, "ranges": {"T2": [-2, -1], "T1": [5, 6]}}]})JSON", &err));
    MultiChannel sw;
    sw.name[0] = "T1";
    sw.name[1] = "T2";
    for (int c = 0; c < 2; c++) {
        sw.has[c] = true;
        sw.norm[c].resize(4, 1, 1, 0.f);
        sw.norm[c].ijk2lps = Mat4::identity();
    }
    // voxel 0 matches (T2 -1.5, T1 5.5), voxel 1 has the values in the wrong slots
    sw.norm[1].data = {-1.5f, 5.5f, -1.5f, 0.f};
    sw.norm[0].data = {5.5f, -1.5f, 0.f, 5.5f};
    int map[kNumChannels];
    class_slot_map(two, sw, map);
    CHECK(map[0] == 1 && map[1] == 0);
    TissueClass inMc = class_in_mc_slots(two.classes[1], two, sw);
    CHECK(inMc.hasRange[1] && inMc.lo[1] == -2.f && inMc.hasRange[0] && inMc.lo[0] == 5.f);
    LabelVolume lab;
    ComputePolicy::instance().setMode(GpuMode::ForceCpu);
    CHECK(classify(sw, two, lab, raw_seg(false, 2), nullptr, &err));
    CHECK(lab.data.size() == 4 && lab.data[0] == 1 && lab.data[1] == 0 && lab.data[2] == 0 && lab.data[3] == 0);
    ComputePolicy::instance().setMode(GpuMode::Auto);
}

static void test_body_mask_negative() {
    const int n = 48;
    const float c = (n - 1) * 0.5f, R = 15.f;
    std::mt19937 rng(3);
    std::uniform_real_distribution<float> U(-1.f, 1.f);
    // MR-like data shifted to negative values: body -100 +- 5, background -500 +- 5
    MultiChannel mr;
    mr.name[0] = "T2";
    mr.has[0] = true;
    mr.ch[0].resize(n, n, n, 0.f);
    mr.ch[0].ijk2lps = Mat4::identity();
    long long inside = 0;
    for (int k = 0; k < n; k++)
        for (int j = 0; j < n; j++)
            for (int i = 0; i < n; i++) {
                bool in = (i - c) * (i - c) + (j - c) * (j - c) + (k - c) * (k - c) < R * R;
                inside += in;
                mr.ch[0].at(i, j, k) = (in ? -100.f : -500.f) + 5.f * U(rng);
            }
    LabelVolume body;
    std::string log;
    CHECK(compute_body_mask(mr, body, &log, nullptr));
    long long nb = 0, agree = 0;
    for (int k = 0; k < n; k++)
        for (int j = 0; j < n; j++)
            for (int i = 0; i < n; i++) {
                bool in = (i - c) * (i - c) + (j - c) * (j - c) + (k - c) * (k - c) < R * R;
                nb += body.at(i, j, k) != 0;
                agree += (body.at(i, j, k) != 0) == in;
            }
    std::printf("  MR negative data: body %lld voxels (sphere %lld), agreement %.3f\n", nb, inside, (double)agree / body.size());
    CHECK(nb > inside * 0.8 && nb < inside * 1.3);
    CHECK((double)agree / body.size() > 0.97);

    // CT: soft-tissue sphere with an internal air pocket in air; the pocket is inside the body,
    // a separate small blob outside is not (largest component).
    MultiChannel ct;
    ct.modality = "CT";
    ct.name[0] = "HU";
    ct.has[0] = true;
    ct.ch[0].resize(n, n, n, -1000.f);
    ct.ch[0].ijk2lps = Mat4::identity();
    for (int k = 0; k < n; k++)
        for (int j = 0; j < n; j++)
            for (int i = 0; i < n; i++) {
                float d2 = (i - c) * (i - c) + (j - c) * (j - c) + (k - c) * (k - c);
                float v = -1000.f + 3.f * U(rng);
                if (d2 < R * R) v = 40.f + 10.f * U(rng);
                if (d2 < 5.f * 5.f) v = -1000.f;                                 // internal air
                if ((i - 3) * (i - 3) + (j - 3) * (j - 3) + (k - 3) * (k - 3) < 4) v = 100.f;   // detached blob
                ct.ch[0].at(i, j, k) = v;
            }
    LabelVolume cb;
    CHECK(compute_body_mask(ct, cb, &log, nullptr, -400.f));
    int ic = (int)std::lround(c);
    CHECK(cb.at(ic, ic, ic) == 1);        // internal air filled
    CHECK(cb.at(3, 3, 3) == 0);           // detached blob dropped
    CHECK(cb.at(0, 0, n - 1) == 0);
    long long nct = 0;
    for (auto v : cb.data) nct += v != 0;
    std::printf("  CT body: %lld voxels (sphere %lld)\n", nct, inside);
    CHECK(nct > inside * 0.9 && nct < inside * 1.2);
}

// CPU/GPU parity of the range classifier with 4 signed channels, open ends and disabled classes.
static void test_classify_parity() {
    if (!ComputePolicy::instance().gpuAvailable()) skip("no CUDA device");
    std::mt19937 rng(11);
    std::uniform_real_distribution<float> U(-1500.f, 3000.f);
    std::ostringstream js;
    js << "{\"version\": 2, \"id\": \"parity\", \"modality\": \"CT\", \"channels\": [\"A\", \"B\", \"C\", \"D\"], "
          "\"normalization\": {\"method\": \"ct_hu\"}, \"classes\": [{\"id\": 0, \"name\": \"background\", \"ranges\": {}}";
    const char* names[4] = {"A", "B", "C", "D"};
    for (int id = 1; id <= 12; id++) {
        js << ", {\"id\": " << id << ", \"name\": \"c" << id << "\", \"priority\": " << (id * 7) % 13
           << ", \"enabled\": " << (id % 5 ? "true" : "false") << ", \"ranges\": {";
        bool first = true;
        for (int ch = 0; ch < 4; ch++) {
            if ((id + ch) % 3 == 0) continue;
            float a = U(rng), b = U(rng);
            if (a > b) std::swap(a, b);
            js << (first ? "" : ", ") << "\"" << names[ch] << "\": [";
            if ((id + ch) % 4 == 1) js << "null"; else js << a;
            js << ", ";
            if ((id + ch) % 5 == 2) js << "null"; else js << b;
            js << "]";
            first = false;
        }
        js << "}}";
    }
    js << "]}";
    TissueConfig cfg;
    std::string err;
    CHECK(cfg.loadFromString(js.str(), &err));
    if (!err.empty()) std::printf("  %s\n", err.c_str());
    MultiChannel mc;
    apply_channel_names(cfg, mc);
    const int n = 56;
    for (int c = 0; c < 4; c++) {
        mc.has[c] = true;
        mc.norm[c].resize(n, n, n, 0.f);
        mc.norm[c].ijk2lps = Mat4::identity();
        for (auto& x : mc.norm[c].data) x = U(rng);
        for (size_t i = (size_t)c; i < mc.norm[c].size(); i += 6 + c) mc.norm[c].data[i] = NAN;
    }
    TissueConfig spine;
    CHECK(load_preset("mr_spine", spine, &err));
    MultiChannel mcs;
    apply_channel_names(spine, mcs);
    std::uniform_real_distribution<float> V(-1.f, 9.f);
    for (int c = 0; c < 3; c++) {
        mcs.has[c] = true;
        mcs.norm[c].resize(n, n, n, 0.f);
        mcs.norm[c].ijk2lps = Mat4::identity();
        for (auto& x : mcs.norm[c].data) x = V(rng);
        for (size_t i = 0; i < mcs.norm[c].size(); i += 5 + c) mcs.norm[c].data[i] = NAN;
    }
    struct Run { const MultiChannel* mc; const TissueConfig* cfg; const char* what; };
    for (Run r : {Run{&mc, &cfg, "4-channel signed"}, Run{&mcs, &spine, "mr_spine"}})
        for (int morph = 0; morph < 2; morph++)
            for (int minp = 1; minp <= 3; minp++) {
                SegmentOptions so = raw_seg(false, minp);
                so.morphOpenRadius = morph;
                so.majorityRadius = morph;
                LabelVolume a, b;
                ComputePolicy::instance().setMode(GpuMode::ForceCpu);
                CHECK(classify(*r.mc, *r.cfg, a, so, nullptr, &err));
                ComputePolicy::instance().setMode(GpuMode::ForceGpu);
                so.useGpu = true;
                SegmentTiming t;
                so.timing = &t;
                CHECK(classify(*r.mc, *r.cfg, b, so, nullptr, &err));
                CHECK(t.usedGpu);
                size_t diff = 0, lab = 0;
                for (size_t i = 0; i < a.size(); i++) {
                    diff += a.data[i] != b.data[i];
                    lab += a.data[i] != 0;
                }
                auto h = label_histogram(a);
                if (r.cfg == &cfg) CHECK(h.size() > 5 && h[5] == 0 && h[10] == 0);   // disabled classes never assigned
                std::printf("  %s morph=%d minPresent=%d: %zu labelled, CPU/GPU differences %zu\n", r.what, morph, minp, lab, diff);
                CHECK(diff == 0);
            }
    ComputePolicy::instance().setMode(GpuMode::Auto);
    classify_release_gpu_cache();
}

// ------------------------------------------------------------------ synthetic CT DICOM phantom
static void put_el(std::string& o, uint16_t g, uint16_t e, const char* vr, const std::string& val) {
    auto w16 = [&](uint16_t v) { o.append((const char*)&v, 2); };
    w16(g);
    w16(e);
    o.append(vr, 2);
    std::string v = val;
    if (v.size() % 2) v.push_back(std::string(vr) == "UI" ? '\0' : ' ');
    bool longVr = std::string(vr) == "OW" || std::string(vr) == "OB";
    if (longVr) {
        w16(0);
        uint32_t l = (uint32_t)v.size();
        o.append((const char*)&l, 4);
    } else {
        w16((uint16_t)v.size());
    }
    o += v;
}
static std::string us_bytes(uint16_t v) { return std::string((const char*)&v, 2); }

struct PhantomSphere { const char* cls; float hu; float x, y, z, r; };
static const int kPx = 96, kPy = 96, kPz = 64;
static const float kBodyR = 40.f, kBodyRz = 28.f;
static std::vector<PhantomSphere> phantom_spheres() {
    std::vector<PhantomSphere> s;
    // the 400 HU sphere is not connected to cortical bone: the cancellous-bone connectivity rule of
    // ct_default re-classifies it as contrast-enhanced (vessel-like) tissue
    const char* cls[6] = {"fat", "fluid", "contrast_enhanced", "cortical_bone", "metal", "internal_air"};
    const float hu[6] = {-100.f, 0.f, 400.f, 1200.f, 4000.f, -1000.f};
    for (int i = 0; i < 6; i++) {
        float a = (float)(i * M_PI / 3.0);
        s.push_back({cls[i], hu[i], 48.f + 22.f * std::cos(a), 48.f + 22.f * std::sin(a), 32.f, 7.f});
    }
    return s;
}
static float phantom_hu(int i, int j, int k) {
    float dx = i - 48.f, dy = j - 48.f, dz = k - 32.f;
    float v = -1000.f;
    if (dx * dx / (kBodyR * kBodyR) + dy * dy / (kBodyR * kBodyR) + dz * dz / (kBodyRz * kBodyRz) < 1.f) v = 40.f;
    for (const auto& s : phantom_spheres()) {
        float ex = i - s.x, ey = j - s.y, ez = k - s.z;
        if (ex * ex + ey * ey + ez * ez < s.r * s.r) v = s.hu;
    }
    if (v > -900.f && v < 3000.f) v += (float)((i * 7 + j * 3 + k * 5) % 9 - 4);   // +-4 HU texture
    return v;
}

// Writes a 96x96x64 axial CT series (1 mm voxels, RescaleIntercept -1024) plus a localizer.
// mr = true: the same geometry as an MR "Ax T2" series (no localizer, no rescale tags).
static bool write_ct_phantom(const std::string& dir, bool mr = false) {
    dicom::plat::make_dirs(dir);
    auto one = [&](int seriesNo, int k, int cols, int rows, const char* desc, const char* imageType, bool loc) {
        std::string meta;
        put_el(meta, 0x0002, 0x0010, "UI", "1.2.840.10008.1.2.1");
        std::string o(128, '\0');
        o += "DICM";
        std::string g;
        uint32_t ml = (uint32_t)meta.size();
        put_el(g, 0x0002, 0x0000, "UL", std::string((const char*)&ml, 4));
        o += g + meta;
        put_el(o, 0x0008, 0x0008, "CS", imageType);
        put_el(o, 0x0008, 0x0016, "UI", mr ? "1.2.840.10008.5.1.4.1.1.4" : "1.2.840.10008.5.1.4.1.1.2");
        put_el(o, 0x0008, 0x0018, "UI", "1.2.3.9." + std::to_string(seriesNo) + "." + std::to_string(k));
        put_el(o, 0x0008, 0x0060, "CS", mr ? "MR" : "CT");
        put_el(o, 0x0008, 0x103E, "LO", desc);
        put_el(o, 0x0018, 0x0015, "CS", "ABDOMEN");
        put_el(o, 0x0018, 0x0050, "DS", "1");
        put_el(o, 0x0020, 0x000D, "UI", "1.2.3.9.100");
        put_el(o, 0x0020, 0x000E, "UI", "1.2.3.9." + std::to_string(seriesNo));
        put_el(o, 0x0020, 0x0011, "IS", std::to_string(seriesNo));
        put_el(o, 0x0020, 0x0013, "IS", std::to_string(k + 1));
        if (loc) {
            put_el(o, 0x0020, 0x0032, "DS", "0\\-20\\0");
            put_el(o, 0x0020, 0x0037, "DS", "1\\0\\0\\0\\0\\-1");
        } else {
            put_el(o, 0x0020, 0x0032, "DS", "0\\0\\" + std::to_string(k));
            put_el(o, 0x0020, 0x0037, "DS", "1\\0\\0\\0\\1\\0");
        }
        put_el(o, 0x0028, 0x0002, "US", us_bytes(1));
        put_el(o, 0x0028, 0x0004, "CS", "MONOCHROME2");
        put_el(o, 0x0028, 0x0010, "US", us_bytes((uint16_t)rows));
        put_el(o, 0x0028, 0x0011, "US", us_bytes((uint16_t)cols));
        put_el(o, 0x0028, 0x0030, "DS", "1\\1");
        put_el(o, 0x0028, 0x0100, "US", us_bytes(16));
        put_el(o, 0x0028, 0x0101, "US", us_bytes(16));
        put_el(o, 0x0028, 0x0102, "US", us_bytes(15));
        put_el(o, 0x0028, 0x0103, "US", us_bytes(0));
        if (!mr) {
            put_el(o, 0x0028, 0x1052, "DS", "-1024");
            put_el(o, 0x0028, 0x1053, "DS", "1");
        }
        std::string px((size_t)cols * rows * 2, '\0');
        for (int j = 0; j < rows; j++)
            for (int i = 0; i < cols; i++) {
                float hu = loc ? (j > rows / 4 && j < rows * 3 / 4 ? 40.f : -1000.f) : phantom_hu(i, j, k);
                uint16_t v = (uint16_t)std::lround(hu + 1024.f);
                std::memcpy(&px[((size_t)j * cols + i) * 2], &v, 2);
            }
        put_el(o, 0x7FE0, 0x0010, "OW", px);
        char name[64];
        std::snprintf(name, sizeof name, "/ct%d_%03d.dcm", seriesNo, k);
        std::ofstream f(dir + name, std::ios::binary);
        f.write(o.data(), (std::streamsize)o.size());
        return (bool)f;
    };
    if (!mr && !one(1, 0, 128, 96, "Topogram", "ORIGINAL\\PRIMARY\\LOCALIZER", true)) return false;
    for (int k = 0; k < kPz; k++)
        if (!one(2, k, kPx, kPy, mr ? "Ax T2 phantom" : "AX phantom", "ORIGINAL\\PRIMARY\\AXIAL", false)) return false;
    return true;
}

static void test_ct_phantom() {
    std::string dir = "ct_phantom_study", out = "ct_phantom_project";
    CHECK(write_ct_phantom(dir));
    ProjectOptions o;
    o.writeExports = false;
    o.mesh.maxTriangles = 20000;
    Project p;
    std::string err;
    bool ok = build_project(dir, out, o, p, &err);
    if (!ok) std::printf("  build failed: %s\n%s\n", err.c_str(), p.log.c_str());
    CHECK(ok);
    if (!ok) return;
    CHECK(p.modality == "CT" && p.mc.modality == "CT" && p.cfg.presetName == "ct_default");
    CHECK(p.mc.has[0] && p.mc.name[0] == "HU" && p.mc.units[0] == "HU");
    // derived CT bone channel (local half-maximum field, HU above the local threshold)
    CHECK(p.mc.has[1] && p.mc.name[1] == "BONE" && p.mc.units[1] == "HU" && p.ctBone.ran);
    CHECK(p.ctBone.method == "local_halfmax" && p.ctBone.params.noiseAdaptiveFloor);
    CHECK(p.mc.ch[1].size() == p.mc.ch[0].size() && p.mc.ch[1].data == p.mc.norm[1].data);
    CHECK(p.log.find("ct bone:") != std::string::npos);
    CHECK(p.mc.ch[0].nz == kPz && p.mc.ch[0].nx == kPx);   // the localizer was not used
    CHECK(p.norm.method == "ct_hu" && !p.norm.qcApplicable);
    // identity normalization: norm == raw HU
    size_t same = 0;
    for (size_t i = 0; i < p.mc.ch[0].size(); i++) same += p.mc.ch[0].data[i] == p.mc.norm[0].data[i];
    CHECK(same == p.mc.ch[0].size());
    CHECK(std::fabs(p.mc.norm[0].at(2, 2, 2) - (-1000.f)) < 1e-3f);
    // labels at sphere centres and volumes
    auto h = label_histogram(p.labels);
    const double vox = 1.0;   // mm3
    const double sphereMm3 = 4.0 / 3.0 * M_PI * 7.0 * 7.0 * 7.0;
    for (const auto& s : phantom_spheres()) {
        const TissueClass* c = p.cfg.byName(s.cls);
        CHECK(c != nullptr);
        if (!c) continue;
        int got = p.labels.at((int)std::lround(s.x), (int)std::lround(s.y), (int)std::lround(s.z));
        double v = (double)h[(size_t)c->id] * vox;
        std::printf("  %-16s centre label %d (want %d), volume %.0f mm3 (sphere %.0f)\n", s.cls, got, c->id, v, sphereMm3);
        CHECK(got == c->id);
        CHECK(v > 0.85 * sphereMm3 && v < 1.15 * sphereMm3);
    }
    const TissueClass* soft = p.cfg.byName("soft_tissue");
    CHECK(soft && p.labels.at(48, 48, 32) == soft->id && p.labels.at(48, 48, 10) == soft->id);
    CHECK(p.labels.at(2, 2, 32) == 0 && p.labels.at(48, 48, 1) == 0);   // outside air = background
    CHECK(h[(size_t)p.cfg.byName("lung")->id] == 0);                        // rims of a small air pocket: no lung
    CHECK(h[(size_t)p.cfg.byName("cancellous_bone")->id] == 0);             // no 150..700 HU region touches cortex
    CHECK(h[(size_t)p.cfg.byName("muscle")->id] == 0);                      // disabled
    CHECK(!p.meshes.empty());
    // composition report (dicomproc analyze): volumes agree with the label histogram, class HU
    // means inside the class ranges, bone fractions from the HU thresholds
    {
        CompositionReport r = analyze_project(p);
        CHECK(r.ct && r.modality == "CT" && r.preset == "ct_default" && std::fabs(r.voxelMm3 - 1.0) < 1e-6);
        CHECK(r.bodyCm3 > 0 && r.unclassifiedBodyCm3 >= 0 && r.unclassifiedBodyCm3 < 0.05 * r.bodyCm3);
        double sumPct = 0;
        for (const auto& c : r.classes) {
            CHECK(c.voxels == (long long)h[(size_t)c.id]);
            if (c.id != 0) sumPct += c.pctBody;
            const TissueClass* t = p.cfg.byId(c.id);
            if (t && c.id != 0 && c.voxels > 100 && !c.channels.empty() && t->hasRange[0])
                CHECK(c.channels[0].mean >= t->lo[0] && c.channels[0].mean <= t->hi[0] &&
                      c.channels[0].p5 <= c.channels[0].p50 && c.channels[0].p50 <= c.channels[0].p95);
        }
        CHECK(std::fabs(sumPct + 100.0 * r.unclassifiedBodyCm3 / r.bodyCm3 - 100.0) < 1.0);
        CHECK(r.ctCorticalLikeCm3 > 0 && r.ctCancellousLikeCm3 > 0);
        CHECK(r.ctCorticalFractionOfBone > 0 && r.ctCorticalFractionOfBone < 1);
        CHECK(r.noiseSigma >= 0);
        Json j = composition_json(r);
        CHECK(j.get("classes").size() == r.classes.size() && j.has("ct_bone"));
        std::string txt = composition_text(r);
        CHECK(txt.find("cortical") != std::string::npos);
    }
    // manifest + reload: channel names, units, files
    Json j;
    CHECK(Json::parse(read_file(out + "/project.json"), j, &err));
    CHECK(j.get("modality").asString() == "CT" && j.get("preset").asString() == "ct_default");
    CHECK(j.get("channel_order").size() == 2 && j.get("channel_order").at(0).asString() == "HU");
    CHECK(j.get("channel_units").at(0).asString() == "HU");
    CHECK(exists(out + "/ch_HU.nii.gz") && exists(out + "/norm_HU.nii.gz") && !exists(out + "/ch_T2.nii.gz"));
    CHECK(exists(out + "/ch_BONE.nii.gz") && exists(out + "/norm_BONE.nii.gz"));
    {
        Json b = j.get("bone").get("ct");
        CHECK(b.get("method").asString() == "local_halfmax" && b.get("computed").asBool(false));
        CHECK(b.get("params").get("noise_floor").asBool(false) && b.has("floor_used_hu") && b.has("seconds"));
        bool fieldListed = false;
        for (const Json& f : j.get("fields").items())
            fieldListed |= f.get("name").asString() == "BONE" && f.get("file").asString() == "ch_BONE.nii.gz";
        CHECK(fieldListed);
    }
    Project q;
    CHECK(load_project(out, q, true, &err));
    CHECK(q.mc.modality == "CT" && q.mc.name[0] == "HU" && q.mc.units[0] == "HU" && q.mc.has[0] && q.mc.has[1]);
    CHECK(q.cfg.presetName == "ct_default" && q.labels.data == p.labels.data);
    CHECK(q.mc.norm[0].data.size() == p.mc.norm[0].data.size());
    // re-classify after reload is identical (same CPU/GPU policy)
    LabelVolume again;
    CHECK(classify(q.mc, q.cfg, again, o.seg, nullptr, &err));
    size_t diff = 0;
    for (size_t i = 0; i < again.size(); i++) diff += again.data[i] != p.labels.data[i];
    CHECK(diff == 0);
    // forcing a stack by channel name; unknown names and a modality mismatch are errors
    ProjectOptions f = o;
    f.writeMeshes = false;
    f.stackByName = {{"HU", 1}};
    Project r;
    CHECK(build_project(dir, out + "_forced", f, r, &err));
    CHECK(r.mc.ch[0].nz == kPz);
    CHECK(r.log.find("forced by --stack HU=1") != std::string::npos);
    // --ct-bone off: no BONE channel, the bone classes fall back to their HU ranges
    {
        ProjectOptions g = f;
        g.stackByName.clear();
        g.ctBone.method = "off";
        Project s;
        CHECK(build_project(dir, out + "_nobone", g, s, &err));
        CHECK(!s.mc.has[1] && !s.ctBone.ran && !exists(out + "_nobone/ch_BONE.nii.gz"));
        CHECK(s.labels.at(64 - 16, 48, 32) == p.labels.at(64 - 16, 48, 32));
        // global method with a level: field = HU - level
        g.ctBone.method = "global";
        g.ctBone.levelHu = 300;
        CHECK(build_project(dir, out + "_global", g, s, &err));
        CHECK(s.mc.has[1] && s.ctBone.method == "global");
        CHECK(std::fabs(s.mc.norm[1].at(48, 48, 32) - (s.mc.norm[0].at(48, 48, 32) - 300.f)) < 1e-3f);
        // invalid method
        g.ctBone.method = "bogus";
        CHECK(!build_project(dir, out + "_bad", g, s, &err));
    }
    f.stackByName = {{"T2", 1}};
    CHECK(!build_project(dir, out + "_bad", f, r, &err));
    f.stackByName.clear();
    f.preset = "mr_spine";
    f.modality = "ct";
    CHECK(!build_project(dir, out + "_bad", f, r, &err));
}

// Legacy project (no channel_order / modality / preset keys in project.json) still loads.
static void test_legacy_project() {
    std::string dir = "mr_phantom_study", out = "legacy_naming_project";
    CHECK(write_ct_phantom(dir, true));
    // MR project (T2 only) with the legacy preset
    ProjectOptions o;
    o.writeExports = false;
    o.writeMeshes = false;
    o.preset = "mr_spine";
    o.pre.biasCorrect = false;
    o.pre.denoise = false;
    Project p;
    std::string err;
    bool ok = build_project(dir, out, o, p, &err);
    if (!ok) std::printf("  build failed: %s\n", err.c_str());
    CHECK(ok);
    if (!ok) return;
    CHECK(p.mc.modality == "MR" && p.mc.name[0] == "T2" && p.mc.has[0] && !p.mc.has[1]);
    CHECK(exists(out + "/ch_T2.nii.gz") && exists(out + "/norm_T2.nii.gz"));
    // strip the v2 keys
    Json j;
    CHECK(Json::parse(read_file(out + "/project.json"), j, &err));
    Json k = Json::object();
    for (const auto& m : j.members())
        if (m.first != "channel_order" && m.first != "channel_units" && m.first != "modality" && m.first != "preset" &&
            m.first != "channels")
            k.set(m.first, m.second);
    {
        std::ofstream f(out + "/project.json");
        f << k.dump(2);
    }
    Project q;
    CHECK(load_project(out, q, false, &err));
    if (!err.empty()) std::printf("  %s\n", err.c_str());
    CHECK(q.mc.modality == "MR" && q.mc.name[0] == "T2" && q.mc.name[1] == "T1" && q.mc.name[2] == "STIR");
    CHECK(q.mc.has[0] && !q.mc.has[1] && !q.mc.has[2]);
    CHECK(q.labels.data == p.labels.data);
}

// ------------------------------------------------------------------ real data
static std::map<int, long long> baseline_counts(const std::string& path) {
    std::map<int, long long> r;
    std::ifstream f(path);
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream ss(line);
        int id;
        std::string name;
        long long vox;
        if (ss >> id >> name >> vox) r[id] = vox;
    }
    return r;
}

// Lumbar MRI regression: class voxel counts identical to the baseline. bone = false: the MRI
// bone detection is switched off (--mr-bone-classes off --mr-bone-field off) and the counts are
// those of the original program; bone = true: preset defaults (marrow / cortex override).
static void test_lumbar_baseline(const std::string& dicomDir, const std::string& baseline, bool gpu,
                                 bool bone = false) {
    if (!exists(dicomDir)) skip("no study at " + dicomDir);
    // DV_WRITE_BASELINE=1 (re)writes the baseline file from this build instead of comparing
    const char* wb = std::getenv("DV_WRITE_BASELINE");
    const bool write = wb && std::string(wb) == "1";
    if (!write && !exists(baseline)) skip("no baseline " + baseline);
    if (gpu && !ComputePolicy::instance().gpuAvailable()) skip("no CUDA device for the GPU baseline");
    std::map<int, long long> want = write ? std::map<int, long long>() : baseline_counts(baseline);
    if (!write) CHECK(want.size() >= 10);
    ProjectOptions o;
    o.writeExports = false;
    o.writeMeshes = false;
    o.mesh.maxTriangles = 400000;
    if (!bone) o.mrBone.classes = o.mrBone.field = 0;
    if (!gpu) {
        ComputePolicy::instance().setMode(GpuMode::ForceCpu);
        o.pre.useGpu = o.seg.useGpu = o.mesh.useGpu = false;
    }
    Project p;
    std::string err;
    std::string out = std::string("lumbar_baseline_") + (gpu ? "gpu" : "cpu") + (bone ? "_bone" : "");
    bool ok = build_project(dicomDir, out, o, p, &err);
    if (!ok) std::printf("  build failed: %s\n", err.c_str());
    CHECK(ok);
    if (!ok) return;
    CHECK(p.cfg.presetName == "mr_spine" && p.mc.modality == "MR");
    if (!bone) CHECK(!p.mrBone.ran && !exists(out + "/field_BONE.nii.gz") && !exists(out + "/bone_mask.nii.gz"));
    if (bone) {
        CHECK(p.mrBone.ran && exists(out + "/field_BONE.nii.gz") && exists(out + "/bone_mask.nii.gz"));
        std::printf("  mr bone: marrow space %.1f cm3, cortex %.1f cm3, envelope %.1f cm3\n", p.mrBone.marrowSpaceMm3 / 1000,
                    p.mrBone.cortexMm3 / 1000, p.mrBone.envelopeMm3 / 1000);
        CHECK(p.mrBone.envelopeMm3 > 100e3 && p.mrBone.envelopeMm3 < 400e3);
    }
    std::map<int, long long> got;
    for (auto& s : p.stats) got[s.id] = s.voxels;
    if (write) {
        std::ofstream f(baseline);
        f << " ID NAME                 VOXELS         CM3\n";
        for (auto& s : p.stats) {
            char line[160];
            const TissueClass* c = p.cfg.byId(s.id);
            std::snprintf(line, sizeof line, "%3d %-20s %8lld %11.2f\n", s.id, c ? c->name.c_str() : "?",
                          (long long)s.voxels, s.volumeMm3 / 1000.0);
            f << line;
        }
        std::printf("  wrote %s\n", baseline.c_str());
        ComputePolicy::instance().setMode(GpuMode::Auto);
        return;
    }
    // The baselines were recorded with gcc on Linux x86-64 and must match exactly there. Other
    // compilers / math libraries (Apple clang + libm, other OpenMP runtimes) round a few
    // floating-point operations differently, which moves a handful of voxels between classes:
    // allow max(25 voxels, 1e-4 x class size) per class on those builds.
#if defined(__linux__) && defined(__GNUC__) && !defined(__clang__)
    const bool exact = true;
#else
    const bool exact = false;
#endif
    int bad = 0;
    for (auto& kv : want) {
        long long g = got.count(kv.first) ? got[kv.first] : 0;
        const TissueClass* c = p.cfg.byId(kv.first);
        long long tol = exact ? 0 : std::max(25LL, (long long)(1e-4 * (double)kv.second));
        bool ok = std::llabs(g - kv.second) <= tol;
        std::printf("  %3d %-20s %12lld  baseline %12lld%s\n", kv.first, c ? c->name.c_str() : "?", g, kv.second,
                    g == kv.second ? "" : ok ? "  (within tolerance)" : "  DIFFERENT");
        bad += !ok;
    }
    for (auto& kv : got)
        if (!want.count(kv.first) && kv.second) { std::printf("  extra class %d: %lld\n", kv.first, kv.second); bad++; }
    CHECK(bad == 0);
    ComputePolicy::instance().setMode(GpuMode::Auto);
}

static void test_real_ct(const std::string& dicomDir, const std::string& forced) {
    if (!exists(dicomDir)) skip("no study at " + dicomDir);
    ProjectOptions o;
    o.writeExports = false;
    o.writeMeshes = false;
    if (!forced.empty()) {
        size_t eq = forced.find('=');
        o.stackByName = {{forced.substr(0, eq), std::atoi(forced.c_str() + eq + 1)}};
    }
    Project p;
    std::string err;
    std::string out = forced.empty() ? "real_ct_auto" : "real_ct_forced";
    bool ok = build_project(dicomDir, out, o, p, &err);
    if (!ok) std::printf("  build failed: %s\n", err.c_str());
    CHECK(ok);
    if (!ok) return;
    CHECK(p.modality == "CT" && p.mc.modality == "CT" && p.cfg.presetName == "ct_default");
    CHECK(p.mc.has[0] && p.mc.name[0] == "HU" && p.mc.units[0] == "HU");
    // the chosen stack is never a localizer / secondary capture
    CHECK(p.log.find("forced by") != std::string::npos || p.log.find("best CT stack") != std::string::npos);
    std::map<std::string, long long> n;
    for (auto& s : p.stats)
        if (const TissueClass* c = p.cfg.byId(s.id)) n[c->name] = s.voxels;
    for (auto& kv : n) std::printf("  %-16s %lld\n", kv.first.c_str(), kv.second);
    CHECK(n["soft_tissue"] > 1000);
    CHECK(n["cortical_bone"] + n["cancellous_bone"] > 1000);
    CHECK(n["muscle"] == 0);   // disabled in ct_default
    // HU sanity: outside air about -1000, bone mean high
    for (auto& s : p.stats) {
        const TissueClass* c = p.cfg.byId(s.id);
        if (c && c->name == "cortical_bone") CHECK(s.mean[0] > 700 && s.mean[0] < 3000);
        if (c && c->name == "soft_tissue") CHECK(s.mean[0] > -29 && s.mean[0] < 150);
    }
    Project q;
    CHECK(load_project(out, q, false, &err));
    CHECK(q.mc.modality == "CT" && q.mc.name[0] == "HU" && q.labels.data == p.labels.data);
}

// ------------------------------------------------------------------ preset schema (phase 4/5)
static const char* kSchemaBase = R"JSON({
  "version": 2, "id": "t", "label": "t", "modality": "CT", "region": "any", "description": "t",
  "channels": [{"name": "HU", "units": "HU", "display_range": [-1100, 3100], "accept": ["CT"]}],
  "normalization": {"method": "ct_hu"},
  %EXTRA%
  "classes": [
    {"id": 0, "name": "background", "label": "bg", "color": [0, 0, 0], "priority": 0, "ranges": {}},
    {"id": 1, "name": "air", "label": "a", "color": [1, 2, 3], "priority": 45, "ranges": {"HU": [null, -500]}},
    {"id": 2, "name": "lung", "label": "l", "color": [1, 2, 3], "priority": 50, "ranges": {"HU": [-950, -500]},
     "support": "direct" %CONN%},
    {"id": 3, "name": "soft", "label": "s", "color": [1, 2, 3], "priority": 60, "ranges": {"HU": [-499, 150]},
     "support": {"HU": "local_calibration"}}
  ]})JSON";

static std::string schema_cfg(const std::string& extra, const std::string& conn = "") {
    std::string t = kSchemaBase;
    t.replace(t.find("%EXTRA%"), 7, extra);
    t.replace(t.find("%CONN%"), 6, conn);
    return t;
}

static void test_preset_schema() {
    std::string err;
    TissueConfig c;
    const std::string ok = schema_cfg(R"("segment": {"morphOpenRadius": 0, "majorityRadius": 2, "minComponentMm3": 3,
        "componentFrac": 0, "minPresentChannels": 1},
      "window_presets": [{"name": "lung", "center": -600, "width": 1500, "support": "convention", "refs": ["X"]},
                         {"name": "bone", "center": 400, "width": 1800}],
      "display": {"gray_channel": "HU", "window": "lung"},)",
                                      R"(, "connectivity": {"with": ["air"], "min_component_mm3": 50,
        "min_class_mm3": 20, "min_fraction": 0.5, "fallback": "air"})");
    CHECK(c.loadFromString(ok, &err));
    if (!err.empty()) std::printf("  %s\n", err.c_str());
    CHECK(c.segment.morphOpenRadius == 0 && c.segment.majorityRadius == 2 && c.segment.minComponentMm3 == 3);
    CHECK(c.segment.minPresentChannels == 1 && c.segment.componentFrac == 0);
    CHECK(c.windows.size() == 2 && c.window("LUNG") && c.window("lung")->center == -600 && !c.window("none"));
    CHECK(c.display.grayChannel == "HU" && c.display.window == "lung");
    const TissueClass* lung = c.byName("lung");
    CHECK(lung && lung->connectivity.enabled && lung->connectivity.with.size() == 1 &&
          lung->connectivity.fallback == "air" && lung->connectivity.minFraction == 0.5);
    CHECK(class_support(c, *lung, 0) == "direct" && class_support(c, *c.byName("soft"), 0) == "local_calibration");
    CHECK(is_support_label("derived") && is_support_label("convention") && !is_support_label("guess"));
    {
        TissueClass t;
        uint16_t rq = 0, fb = 0;
        t.spatial = "inside_spinal_column";
        CHECK(hint_bits_for(t, rq, fb) && rq == HB_COLUMN && fb == 0);
        t.spatial = "outside_spinal_column";
        CHECK(hint_bits_for(t, rq, fb) && rq == 0 && fb == (HB_COLUMN | HB_CANAL));
        t.spatial = "inside_canal_any";
        t.name = "spinal_cord";
        CHECK(hint_bits_for(t, rq, fb) && rq == HB_CANAL && fb == 0);   // no conus split
    }
    // round trip keeps the new blocks
    TissueConfig back;
    CHECK(back.loadFromString(c.toJson(), &err));
    CHECK(back.segment.majorityRadius == 2 && back.windows.size() == 2 && back.display.window == "lung");
    CHECK(back.byName("lung")->connectivity.enabled && class_support(back, *back.byName("soft"), 0) == "local_calibration");
    // parse errors
    const char* bad[][2] = {
        {R"("segment": {"majorityRadius": 9},)", ""},
        {R"("segment": {"minPresentChannels": 0},)", ""},
        {R"("window_presets": [{"name": "w", "center": 0, "width": 0}],)", ""},
        {R"("window_presets": [{"name": "w", "center": 0, "width": 10}, {"name": "w", "center": 1, "width": 10}],)", ""},
        {R"("window_presets": [{"name": "w", "center": 0, "width": 10, "support": "hearsay"}],)", ""},
        {R"("display": {"gray_channel": "T2"},)", ""},
        {R"("display": {"window": "missing"},)", ""},
        {"", R"(, "connectivity": {"with": ["nope"]})"},
        {"", R"(, "connectivity": {"with": ["air"], "fallback": "nope"})"},
    };
    for (auto& b : bad) {
        TissueConfig x;
        std::string e;
        bool r = x.loadFromString(schema_cfg(b[0], b[1]), &e);
        if (r) std::printf("  accepted bad config: %s %s\n", b[0], b[1]);
        CHECK(!r && !e.empty());
    }
    {
        std::string t = ok;
        t.replace(t.find("\"support\": \"direct\""), 19, "\"support\": \"maybe\"");
        TissueConfig x;
        CHECK(!x.loadFromString(t, &err));
    }

    // resolve_segment_options: caller value >= 0 wins, then the preset, then the built-in default
    SegmentOptions so;
    std::string src;
    SegmentOptions r = resolve_segment_options(so, c, &src);
    CHECK(r.morphOpenRadius == 0 && r.majorityRadius == 2 && r.minComponentMm3 == 3 && r.minPresentChannels == 1);
    CHECK(!src.empty());
    so.majorityRadius = 0;
    so.minComponentMm3 = 10;
    r = resolve_segment_options(so, c, nullptr);
    CHECK(r.majorityRadius == 0 && r.minComponentMm3 == 10 && r.morphOpenRadius == 0);
    TissueConfig plain;
    CHECK(plain.loadFromString(schema_cfg(""), &err));
    r = resolve_segment_options(SegmentOptions(), plain, nullptr);
    CHECK(r.morphOpenRadius == kDefaultMorphOpenRadius && r.majorityRadius == kDefaultMajorityRadius);
    CHECK(r.minComponentMm3 == kDefaultMinComponentMm3 && r.componentFrac == kDefaultComponentFrac);
    CHECK(r.minPresentChannels == kDefaultMinPresentChannels);

    // connectivity rule: a large lung region connected to air keeps the label; a small isolated
    // lung-range rim becomes the fallback class (air)
    MultiChannel mc;
    mc.modality = "CT";
    mc.name[0] = "HU";
    mc.has[0] = true;
    const int n = 40;
    mc.ch[0].resize(n, n, n, 40.f);
    mc.ch[0].ijk2lps = Mat4::identity();   // 1 mm voxels
    for (int k = 2; k < 30; k++)
        for (int j = 2; j < 30; j++)
            for (int i = 2; i < 20; i++) mc.ch[0].at(i, j, k) = -800.f;   // 28*28*18 = 14112 mm3 lung
    for (int k = 33; k < 36; k++)
        for (int j = 33; j < 36; j++)
            for (int i = 33; i < 36; i++) mc.ch[0].at(i, j, k) = -700.f;  // 27 mm3 isolated rim
    mc.norm[0] = mc.ch[0];
    LabelVolume lab;
    lab.resize(n, n, n, 0);
    lab.ijk2lps = mc.ch[0].ijk2lps;
    for (size_t i = 0; i < lab.size(); i++) {
        float v = mc.norm[0].data[i];
        lab.data[i] = v <= -500 ? 2 : 3;
    }
    std::string log;
    size_t moved = apply_connectivity_rules(mc, c, lab, nullptr, false, false, 1, &log, nullptr);
    std::printf("  connectivity: %zu voxels re-classified\n  %s", moved, log.c_str());
    CHECK(moved == 27);
    CHECK(lab.at(10, 10, 10) == 2 && lab.at(34, 34, 34) == 1);
    // the same rule rejects the big region once min_component_mm3 exceeds it
    TissueConfig strict = c;
    for (auto& t : strict.classes)
        if (t.name == "lung") t.connectivity.minComponentMm3 = 20000;
    for (size_t i = 0; i < lab.size(); i++) lab.data[i] = mc.norm[0].data[i] <= -500 ? 2 : 3;
    moved = apply_connectivity_rules(mc, strict, lab, nullptr, false, false, 1, nullptr, nullptr);
    CHECK(moved == 14112 + 27 && lab.at(10, 10, 10) == 1);
}

// Muscle finder retry: a muscle-dominated field of view (shoulder-like) where the fat mode is weak.
static void test_muscle_dominated() {
    TissueConfig cfg;
    std::string err;
    CHECK(load_preset("mr_joint", cfg, &err));
    const int n = 64;
    MultiChannel mc;
    apply_channel_names(cfg, mc);
    int t1 = mc.index("T1");
    CHECK(t1 >= 0);
    if (t1 < 0) return;
    std::mt19937 rng(5);
    std::normal_distribution<float> G(0.f, 1.f);
    mc.has[t1] = true;
    mc.ch[t1].resize(n, n, n, 0.f);
    mc.ch[t1].ijk2lps = Mat4::identity();
    const float c = (n - 1) * 0.5f;
    for (int k = 0; k < n; k++)
        for (int j = 0; j < n; j++)
            for (int i = 0; i < n; i++) {
                float r = std::sqrt((i - c) * (i - c) + (j - c) * (j - c));
                float v = 5.f + 2.f * std::fabs(G(rng));                 // air
                if (r < 28) v = 1000.f + 40.f * G(rng);                   // muscle (most of the body)
                if (r >= 25 && r < 28 && i < c) v = 3000.f + 120.f * G(rng);   // thin subcutaneous fat arc
                mc.ch[t1].at(i, j, k) = v;
            }
    NormalizationReport rep;
    bool ok = normalize_channels(mc, cfg, rep, &err);
    CHECK(ok);
    std::printf("  muscle-dominated: fallback %d, warnings %zu, ref %.1f\n", rep.fallback ? 1 : 0, rep.qcWarnings.size(),
                ok ? mc.norm[t1].at(32, 32, 32) : 0.f);
    CHECK(!rep.fallback);
    bool weak = false;
    for (auto& w : rep.qcWarnings) weak = weak || w.find("weak fat mode") != std::string::npos;
    CHECK(weak);
    CHECK(std::fabs(mc.norm[t1].at(32, 32, 32) - 1.f) < 0.2f);   // muscle = 1.0
}

// CT stacks: SECONDARY image type on a CT image SOP stays usable; a 2-slice stack is only a fallback.
static void test_ct_stack_rules() {
    Stack sec = mk_stack("CT", "Body 3.0", 0, 0, 0, "DERIVED\\SECONDARY\\AXIAL", 120, 512);
    sec.sopClassUID = "1.2.840.10008.5.1.4.1.1.2";
    std::string why;
    CHECK(!ct_stack_excluded(sec, &why));
    Stack ref = mk_stack("CT", "COR reformat", 0, 0, 0, "DERIVED\\SECONDARY\\REFORMATTED", 120, 512);
    ref.sopClassUID = "1.2.840.10008.5.1.4.1.1.2";
    CHECK(ct_stack_excluded(ref, &why));
    std::vector<Stack> st = {mk_stack("CT", "Scout", 0, 0, 0, "ORIGINAL\\PRIMARY\\LOCALIZER", 1, 512),
                             mk_stack("CT", "two", 0, 0, 0, "ORIGINAL\\PRIMARY\\AXIAL", 2, 512)};
    for (size_t i = 0; i < st.size(); i++) st[i].id = (int)i;
    CHECK(choose_ct_stack(st, nullptr) < 0);
    std::string log;
    CHECK(choose_small_ct_stack(st, &log) == 1 && log.find("WARNING") != std::string::npos);
}

// Real-data expectations (tests/data_expectations.json): build the study with automatic preset and
// stack selection and check the preset, the chosen stacks, the MR QC result, class volumes and (CT)
// that every class mean lies inside its HU range with an SD of at most 0.6 x the range width (values
// confined to the range give at most 0.5 x; speckle removal moves a few out-of-range voxels in).
static void test_data_study(const std::string& alias, const std::string& expFile, const std::string& testdata,
                            const std::string& local) {
    std::string txt = read_file(expFile), err;
    Json all;
    CHECK(!txt.empty() && Json::parse(txt, all, &err));
    if (g_fail) return;
    const Json& e = all.get("studies").get(alias);
    CHECK(e.isObject());
    if (!e.isObject()) return;
    const std::string dir = (e.get("location").asString() == "local" ? local : testdata) + "/" + alias;
    if (!exists(dir)) skip("no study at " + dir);
    ProjectOptions o;
    o.writeExports = false;
    o.writeMeshes = false;
    Project p;
    pu::Timer tm;
    bool ok = build_project(dir, "data_" + alias, o, p, &err);
    if (!ok) std::printf("  build failed: %s\n", err.c_str());
    CHECK(ok);
    if (!ok) return;
    std::printf("  %s: preset %s, built in %.1f s\n", alias.c_str(), p.cfg.presetName.c_str(), tm.sec());
    CHECK(p.cfg.presetName == e.get("preset").asString());
    // chosen stack per channel ("stack N ..." in the channel source description)
    const Json& st = e.get("stacks");
    for (const auto& kv : st.members()) {
        int slot = p.mc.index(kv.first);
        int got = -1;
        if (slot >= 0 && p.mc.has[slot]) std::sscanf(p.mc.source[slot].c_str(), "stack %d", &got);
        if (got != (int)kv.second.asNumber())
            std::printf("  channel %s: stack %d, expected %d\n", kv.first.c_str(), got, (int)kv.second.asNumber());
        CHECK(got == (int)kv.second.asNumber());
    }
    if (e.has("qc_pass")) {
        if (p.norm.qcPass != e.get("qc_pass").asBool()) std::printf("  QC pass %d, expected %d\n", p.norm.qcPass ? 1 : 0, e.get("qc_pass").asBool() ? 1 : 0);
        CHECK(p.norm.qcPass == e.get("qc_pass").asBool());
    }
    std::map<std::string, const ClassStats*> byName;
    for (auto& s : p.stats)
        if (const TissueClass* c = p.cfg.byId(s.id)) byName[c->name] = &s;
    for (const auto& kv : e.get("classes").members()) {
        auto it = byName.find(kv.first);
        double cm3 = it == byName.end() ? 0.0 : it->second->volumeMm3 / 1000.0;
        double lo = kv.second.get("min_cm3").asNumber(0), hi = kv.second.get("max_cm3").asNumber(1e30);
        bool in = cm3 >= lo && cm3 <= hi;
        std::printf("  %-20s %10.1f cm3  [%g, %g]%s\n", kv.first.c_str(), cm3, lo, hi, in ? "" : "  <-- outside");
        CHECK(in);
    }
    // bone processing: CT bone volume of the BONE field, MRI marrow space of the bone detection
    if (e.has("ct_bone_cm3")) {
        double v = p.ctBone.ran ? p.ctBone.boneMm3 / 1000.0 : 0.0;
        double lo = e.get("ct_bone_cm3").get("min_cm3").asNumber(0), hi = e.get("ct_bone_cm3").get("max_cm3").asNumber(1e30);
        std::printf("  %-20s %10.1f cm3  [%g, %g]%s\n", "ct bone (BONE > 0)", v, lo, hi, v >= lo && v <= hi ? "" : "  <-- outside");
        CHECK(p.ctBone.ran && v >= lo && v <= hi);
    }
    if (e.has("mr_marrow_space_cm3")) {
        double v = p.mrBone.ran ? p.mrBone.marrowSpaceMm3 / 1000.0 : 0.0;
        double lo = e.get("mr_marrow_space_cm3").get("min_cm3").asNumber(0);
        double hi = e.get("mr_marrow_space_cm3").get("max_cm3").asNumber(1e30);
        std::printf("  %-20s %10.1f cm3  [%g, %g]%s%s\n", "mr marrow space", v, lo, hi, v >= lo && v <= hi ? "" : "  <-- outside",
                    p.mrBone.skipped.empty() ? "" : ("  (" + p.mrBone.skipped + ")").c_str());
        CHECK(v >= lo && v <= hi);
    }
    if (e.get("ct_means_in_range").asBool(false)) {
        int hu = p.mc.index("HU");
        CHECK(hu >= 0);
        int map[kNumChannels];
        class_slot_map(p.cfg, p.mc, map);
        int k = -1;
        for (int q = 0; q < kNumChannels; q++)
            if (map[q] == hu) k = q;
        for (auto& s : p.stats) {
            const TissueClass* c = p.cfg.byId(s.id);
            if (!c || s.id == 0 || s.voxels < 100 || hu < 0 || k < 0 || !c->hasRange[k]) continue;
            double lo = c->lo[k], hi = c->hi[k];
            bool ok2 = s.mean[hu] >= lo && s.mean[hu] <= hi;
            if (!range_lo_open(lo) && !range_hi_open(hi)) ok2 = ok2 && s.sd[hu] <= 0.6 * (hi - lo);
            if (!ok2) std::printf("  %s: mean %.1f sd %.1f outside [%g, %g]\n", c->name.c_str(), s.mean[hu], s.sd[hu], lo, hi);
            CHECK(ok2);
        }
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: test_presets <case> [args]\n");
        return 2;
    }
    std::string c = argv[1];
    std::string a1 = argc > 2 ? argv[2] : "", a2 = argc > 3 ? argv[3] : "";
    if (c == "presets_parse") test_presets_parse(a1);
    else if (c == "legacy_v1") test_legacy_v1(a1);
    else if (c == "preset_autoselect") test_preset_autoselect();
    else if (c == "stack_roles") test_stack_roles();
    else if (c == "signed_ranges") test_signed_ranges();
    else if (c == "body_mask_negative") test_body_mask_negative();
    else if (c == "classify_parity") test_classify_parity();
    else if (c == "ct_phantom") test_ct_phantom();
    else if (c == "legacy_project") test_legacy_project();
    else if (c == "lumbar_gpu") test_lumbar_baseline(a1, a2, true);
    else if (c == "lumbar_cpu") test_lumbar_baseline(a1, a2, false);
    else if (c == "lumbar_bone_gpu") test_lumbar_baseline(a1, a2, true, true);
    else if (c == "lumbar_bone_cpu") test_lumbar_baseline(a1, a2, false, true);
    else if (c == "real_ct") test_real_ct(a1, a2);
    else if (c == "preset_schema") test_preset_schema();
    else if (c == "muscle_dominated") test_muscle_dominated();
    else if (c == "ct_stack_rules") test_ct_stack_rules();
    else if (c == "data_study") test_data_study(a1, a2, argc > 4 ? argv[4] : "", argc > 5 ? argv[5] : "");
    else {
        std::printf("unknown case %s\n", c.c_str());
        return 2;
    }
    std::printf("%s: %s\n", c.c_str(), g_fail ? "FAIL" : "ok");
    return g_fail ? 1 : 0;
}
