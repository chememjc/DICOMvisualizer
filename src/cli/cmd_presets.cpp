// cmd_presets.cpp - dicomproc presets: list the tissue presets or print one in detail.
#include <cstdio>

#include "json.h"
#include "modality.h"
#include "proc_common.h"

namespace {
std::string fmt_range_end(float v) {
    if (dicom::range_lo_open(v) || dicom::range_hi_open(v)) return "open";
    char b[32];
    std::snprintf(b, sizeof b, "%g", v);
    return b;
}

// "KEY1, KEY2" from a refs JSON array (strings or {key: ...} objects).
std::string ref_keys(const std::string& json) {
    dicom::Json j;
    std::string out;
    if (!dicom::Json::parse(json.empty() ? "[]" : json, j) || !j.isArray()) return out;
    for (const auto& r : j.items()) {
        std::string k = r.isString() ? r.asString() : r.get("key").asString(r.dump(-1));
        out += (out.empty() ? "" : ", ") + k;
    }
    return out;
}

void print_list() {
    std::printf("%-24s %-3s %-15s %-26s %s\n", "ID", "MOD", "REGION", "STATUS", "LABEL");
    for (const auto& id : dicom::list_presets()) {
        dicom::TissueConfig c;
        std::string err;
        if (!dicom::load_preset(id, c, &err)) {
            std::printf("%-24s (error: %s)\n", id.c_str(), err.c_str());
            continue;
        }
        std::printf("%-24s %-3s %-15s %-26s %s\n", id.c_str(), c.modality.c_str(), c.region.c_str(),
                    c.status.empty() ? "-" : c.status.c_str(), c.label.c_str());
    }
    std::printf("\nAuto-selection: CT studies -> ct_default. MR studies: BodyPartExamined keywords, then series\n"
                "descriptions (most matching series), then the field of view (<= 180 mm -> mr_joint,\n"
                ">= 350 mm -> mr_abdomen_pelvis), otherwise mr_generic. Keywords (whole token, or substring\n"
                "when >= 5 characters), checked in this order:\n");
    for (const auto& r : dicom::preset_keyword_table()) {
        std::printf("  %-24s", r.first.c_str());
        size_t col = 26;
        for (size_t i = 0; i < r.second.size(); i++) {
            const std::string& k = r.second[i];
            if (col + k.size() + 2 > 100) {
                std::printf("\n  %-24s", "");
                col = 26;
            }
            std::printf(" %s", k.c_str());
            col += k.size() + 1;
        }
        std::printf("\n");
    }
    std::printf("\nUse 'dicomproc presets NAME' for channels, classes, ranges and references.\n");
}

void print_one(const dicom::TissueConfig& c, bool json) {
    if (json) {
        std::printf("%s\n", c.toJson().c_str());
        return;
    }
    std::printf("preset %s -- %s\n", c.presetName.c_str(), c.label.c_str());
    std::printf("modality %s, region %s%s%s\n", c.modality.c_str(), c.region.c_str(), c.status.empty() ? "" : ", status ",
                c.status.c_str());
    if (!c.description.empty()) std::printf("%s\n", c.description.c_str());
    std::printf("\nchannels:\n");
    for (const auto& ch : c.channels) {
        std::string acc;
        for (const auto& a : ch.accept) acc += (acc.empty() ? "" : ",") + a;
        std::printf("  %-6s units %-16s display [%g, %g]  accepts [%s]\n", ch.name.c_str(),
                    ch.units.empty() ? "-" : ch.units.c_str(), ch.displayLo, ch.displayHi, acc.c_str());
        if (!ch.notes.empty()) std::printf("         %s\n", ch.notes.c_str());
    }
    std::string nj = c.normJson.empty() ? "{}" : c.normJson;
    for (size_t i = 0; (i = nj.find('\n', i)) != std::string::npos; i += 3) nj.replace(i, 1, "\n  ");
    std::printf("\nnormalization: %s\n  %s\n", c.normMethod.c_str(), nj.c_str());
    {
        const dicom::SegmentDefaults& d = c.segment;
        auto iv = [](int v, int def) { return std::to_string(v >= 0 ? v : def) + (v >= 0 ? "" : " (built-in)"); };
        auto dv = [](double v, double def) {
            char b[48];
            std::snprintf(b, sizeof b, "%g%s", v >= 0 ? v : def, v >= 0 ? "" : " (built-in)");
            return std::string(b);
        };
        std::printf("\nsegment defaults (override: --morph, --majority, --min-component, --component-frac, --min-channels):\n");
        std::printf("  morphOpenRadius %s, majorityRadius %s, minComponentMm3 %s, componentFrac %s, minPresentChannels %s\n",
                    iv(d.morphOpenRadius, dicom::kDefaultMorphOpenRadius).c_str(),
                    iv(d.majorityRadius, dicom::kDefaultMajorityRadius).c_str(),
                    dv(d.minComponentMm3, dicom::kDefaultMinComponentMm3).c_str(),
                    dv(d.componentFrac, dicom::kDefaultComponentFrac).c_str(),
                    iv(d.minPresentChannels, dicom::kDefaultMinPresentChannels).c_str());
    }
    if (!c.display.grayChannel.empty() || !c.display.window.empty())
        std::printf("display: gray channel %s, window %s\n", c.display.grayChannel.empty() ? "(first)" : c.display.grayChannel.c_str(),
                    c.display.window.empty() ? "auto" : c.display.window.c_str());
    std::printf("\nclasses (ranges with their support: direct | derived | convention | local_calibration):\n");
    for (const auto& t : c.classes) {
        std::printf("  %3d %-20s %-24s prio %3d  color #%02x%02x%02x%s\n", t.id, t.name.c_str(), t.label.c_str(), t.priority,
                    t.color[0], t.color[1], t.color[2], t.enabled ? "" : "  (disabled)");
        std::string rs;
        for (int k = 0; k < c.numChannels(); k++) {
            if (!t.hasRange[k]) continue;
            rs += "  " + c.channels[(size_t)k].name + " [" + fmt_range_end(t.lo[k]) + ", " + fmt_range_end(t.hi[k]) + "]";
            std::string sp = dicom::class_support(c, t, k);
            if (!sp.empty()) rs += " (" + sp + ")";
        }
        if (!rs.empty()) std::printf("       ranges:%s\n", rs.c_str());
        if (!t.spatial.empty()) std::printf("       spatial: %s\n", t.spatial.c_str());
        if (t.connectivity.enabled) {
            const dicom::ConnectivityRule& r = t.connectivity;
            std::string w;
            for (auto& x : r.with) w += (w.empty() ? "" : "+") + x;
            std::printf("       connectivity: components of %s%s%s kept if volume >= %g mm3, class volume >= %g mm3, "
                        "class fraction >= %g, %s volume >= %g mm3; else re-classified (fallback %s)\n",
                        t.name.c_str(), w.empty() ? "" : "+", w.c_str(), r.minComponentMm3, r.minClassMm3, r.minFraction,
                        w.empty() ? "with-class" : w.c_str(), r.requireWithMm3, r.fallback.empty() ? "none" : r.fallback.c_str());
        }
        if (!t.notes.empty()) std::printf("       notes: %s\n", t.notes.c_str());
        std::string keys = ref_keys(t.refsJson);
        if (!keys.empty()) std::printf("       refs: %s\n", keys.c_str());
    }
    if (!c.windows.empty()) {
        std::printf("\nwindow presets (center / width, %s):\n", c.channels.empty() ? "" : c.channels[0].units.c_str());
        for (const auto& w : c.windows) {
            std::printf("  %-24s %7g / %-7g %-18s %s\n", w.name.c_str(), w.center, w.width,
                        w.support.empty() ? "-" : w.support.c_str(), ref_keys(w.refsJson).c_str());
        }
    }
    dicom::Json refs;
    if (dicom::Json::parse(c.refsJson.empty() ? "[]" : c.refsJson, refs) && refs.isArray() && refs.size()) {
        std::printf("\nreferences (docs/references.md):\n");
        for (const auto& r : refs.items()) {
            if (r.isObject()) {
                std::string doi = r.get("doi").asString(""), pmid = r.get("pmid").asString("");
                std::printf("  [%s] %s%s%s%s%s\n", r.get("key").asString("?").c_str(), r.get("citation").asString("").c_str(),
                            doi.empty() ? "" : " DOI ", doi.c_str(), pmid.empty() ? "" : " PMID ", pmid.c_str());
            } else {
                std::printf("  %s\n", r.dump(-1).c_str());
            }
        }
    }
}
}  // namespace

static int run_presets(const std::vector<std::string>& args, const GlobalOpts&) {
    Args a(args, {});
    if (a.positional().size() > 1) {
        std::fprintf(stderr, "usage: dicomproc presets [NAME|PATH] [--json]\n");
        return 2;
    }
    if (a.positional().empty()) {
        print_list();
        return 0;
    }
    dicom::TissueConfig c;
    std::string err;
    if (!dicom::load_preset(a.positional()[0], c, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    print_one(c, a.flag("--json"));
    return 0;
}

static CommandRegistrar reg_presets({"presets", "list tissue presets, or print one (channels, classes, ranges, refs)",
    "usage: dicomproc presets [NAME|PATH] [--json]\n\n"
    "Without NAME: lists the presets (embedded in the binary; files in config/presets or $DV_PRESET_DIR\n"
    "take precedence) and the keyword table used for automatic preset selection.\n"
    "With NAME (preset id, legacy alias such as tissues_default, or a JSON file path): prints the\n"
    "channels (units, display range, accepted source roles), normalization, and every class with its\n"
    "ranges (open = no limit) with their support label (direct, derived, convention, local_calibration),\n"
    "spatial hint, connectivity rule, notes and reference keys, the segment and display defaults, the\n"
    "window presets (CT) and the full reference list (docs/references.md). --json prints the parsed config\n"
    "as schema v2 JSON.\n", run_presets});
