// window_presets.cpp - CT window preset table (see window_presets.h).
#include "window_presets.h"

#include <cctype>

namespace dicom {

const std::vector<WindowPreset>& ct_window_presets() {
    // name, label, center, width, refs, support -- docs/research/threshold_sources.json ct_windows
    auto mk = [](const char* name, const char* label, double c, double w, const char* refs, const char* sup) {
        WindowPreset p;
        p.name = name;
        p.label = label;
        p.center = c;
        p.width = w;
        p.refs = refs;
        p.support = sup;
        std::string j = "[";
        std::string r = refs;
        size_t a = 0;
        while (!r.empty() && a <= r.size()) {
            size_t b = r.find(',', a);
            if (b == std::string::npos) b = r.size();
            if (j.size() > 1) j += ",";
            j += "\"" + r.substr(a, b - a) + "\"";
            a = b + 1;
        }
        p.refsJson = j + "]";
        return p;
    };
    static const std::vector<WindowPreset> t = {
        mk("soft_tissue", "Soft tissue (abdomen)", 40, 400, "WEBB2020", "convention"),
        mk("mediastinum", "Mediastinum", 50, 350, "RADIOPAEDIA_WINDOWING,WEBB2020", "convention"),
        mk("liver", "Liver", 60, 150, "RADIOPAEDIA_WINDOWING", "convention"),
        mk("lung", "Lung", -600, 1500, "RADIOPAEDIA_WINDOWING,WEBB2020", "convention"),
        mk("bone", "Bone", 400, 1800, "RADIOPAEDIA_WINDOWING", "convention"),
        mk("brain", "Brain", 40, 80, "RADIOPAEDIA_WINDOWING,LEV1999", "convention"),
        mk("subdural", "Subdural", 50, 130, "RADIOPAEDIA_WINDOWING", "convention"),
        mk("stroke", "Stroke", 32, 8, "LEV1999", "direct"),
        mk("temporal_bone", "Temporal bone", 600, 2800, "RADIOPAEDIA_WINDOWING", "convention"),
        mk("metal", "Metal (extended)", 1000, 4000, "COOLENS2003", "local_calibration"),
        mk("full", "Full range", 1000, 4096, "", "local_calibration"),
    };
    return t;
}

std::vector<WindowPreset> window_presets_for(const std::string& modality, const TissueConfig* cfg) {
    // Presets from the tissue configuration ("window_presets") come first; the built-in CT
    // table is the fallback for configurations without them.
    if (cfg && !cfg->windows.empty()) return cfg->windows;
    std::string m;
    for (char c : modality) m += (char)std::toupper((unsigned char)c);
    if (m == "CT") return ct_window_presets();
    return {};
}

static std::string norm_name(const std::string& s) {
    std::string r;
    for (char c : s) {
        char l = (char)std::tolower((unsigned char)c);
        if (l == '-' || l == ' ') l = '_';
        r += l;
    }
    return r;
}

const WindowPreset* find_window_preset(const std::vector<WindowPreset>& v, const std::string& name) {
    std::string n = norm_name(name);
    for (auto& p : v)
        if (norm_name(p.name) == n || norm_name(p.label) == n) return &p;
    return nullptr;
}

std::string window_preset_names(const std::vector<WindowPreset>& v) {
    std::string s;
    for (auto& p : v) s += (s.empty() ? "" : ",") + p.name;
    return s;
}

}  // namespace dicom
