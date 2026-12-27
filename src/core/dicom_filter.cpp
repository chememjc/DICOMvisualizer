// dicom_filter.cpp - SOP class filtering, localizer / secondary classification, CT ranking.
#include "dicom_filter.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "series.h"

namespace dicom {

static bool uid_in_family(const std::string& uid, const char* root) {
    // root itself or root + ".x"
    size_t n = std::strlen(root);
    return uid.compare(0, n, root) == 0 && (uid.size() == n || uid[n] == '.');
}

bool sop_is_non_image(const std::string& uid, std::string* name) {
    static const struct {
        const char* root;
        const char* name;
    } families[] = {
        {"1.2.840.10008.5.1.4.1.1.88.59", "KO"},
        {"1.2.840.10008.5.1.4.1.1.88.67", "DOSE-SR"},
        {"1.2.840.10008.5.1.4.1.1.88", "SR"},
        {"1.2.840.10008.5.1.4.1.1.11", "PR"},
        {"1.2.840.10008.5.1.4.1.1.481", "RT"},
        {"1.2.840.10008.5.1.4.1.1.66", "RAW"},
        {"1.2.840.10008.5.1.4.1.1.104.1", "PDF"},
        {"1.2.840.10008.5.1.4.1.1.104", "DOC"},
        {"1.2.840.10008.5.1.4.1.1.9", "WAVEFORM"},
        {"1.2.840.10008.5.1.4.1.1.4.2", "MRS"},
        {"1.2.840.10008.5.1.4.1.1.68", "SURFACE"},
        {"1.2.840.10008.5.1.4.1.1.78", "MEASUREMENT"},
        {"1.2.840.10008.5.1.4.1.1.90", "ASSESSMENT"},
        {"1.2.840.10008.5.1.4.1.1.131", "DISPLAY"},
        {"1.2.840.10008.5.1.4.1.1.200", "PROTOCOL"},
        {"1.2.840.10008.5.1.4.38", "HANGING"},
        {"1.2.840.10008.5.1.4.39", "PALETTE"},
        {"1.2.840.10008.5.1.4.43", "IMPLANT"},
        {"1.2.840.10008.5.1.4.44", "IMPLANT"},
        {"1.2.840.10008.5.1.4.45", "IMPLANT"},
        {"1.2.840.10008.1.3.10", "DICOMDIR"},
    };
    for (const auto& f : families)
        if (uid_in_family(uid, f.root)) {
            if (name) *name = f.name;
            return true;
        }
    return false;
}

bool sop_is_secondary_capture(const std::string& uid) { return uid_in_family(uid, "1.2.840.10008.5.1.4.1.1.7"); }

std::string sop_class_name(const std::string& uid) {
    static const struct {
        const char* uid;
        const char* name;
    } names[] = {
        {"1.2.840.10008.5.1.4.1.1.2", "CT"},         {"1.2.840.10008.5.1.4.1.1.2.1", "EnhCT"},
        {"1.2.840.10008.5.1.4.1.1.2.2", "LegacyCT"}, {"1.2.840.10008.5.1.4.1.1.4", "MR"},
        {"1.2.840.10008.5.1.4.1.1.4.1", "EnhMR"},    {"1.2.840.10008.5.1.4.1.1.4.3", "EnhMRColor"},
        {"1.2.840.10008.5.1.4.1.1.4.4", "LegacyMR"}, {"1.2.840.10008.5.1.4.1.1.7", "SC"},
        {"1.2.840.10008.5.1.4.1.1.7.1", "SC-1bit"},  {"1.2.840.10008.5.1.4.1.1.7.2", "SC-byte"},
        {"1.2.840.10008.5.1.4.1.1.7.3", "SC-word"},  {"1.2.840.10008.5.1.4.1.1.7.4", "SC-color"},
        {"1.2.840.10008.5.1.4.1.1.128", "PET"},      {"1.2.840.10008.5.1.4.1.1.128.1", "LegacyPET"},
        {"1.2.840.10008.5.1.4.1.1.130", "EnhPET"},   {"1.2.840.10008.5.1.4.1.1.20", "NM"},
        {"1.2.840.10008.5.1.4.1.1.1", "CR"},         {"1.2.840.10008.5.1.4.1.1.1.1", "DX"},
        {"1.2.840.10008.5.1.4.1.1.6.1", "US"},       {"1.2.840.10008.5.1.4.1.1.3.1", "US-MF"},
        {"1.2.840.10008.5.1.4.1.1.12.1", "XA"},      {"1.2.840.10008.5.1.4.1.1.12.2", "XRF"},
    };
    for (const auto& n : names)
        if (uid == n.uid) return n.name;
    std::string nm;
    if (sop_is_non_image(uid, &nm)) return nm;
    return uid.empty() ? "unknown" : uid;
}

static std::string base_name(const std::string& path) {
    size_t p = path.find_last_of("/\\");
    return p == std::string::npos ? path : path.substr(p + 1);
}

std::string upper_ascii(std::string s) {
    for (char& c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}

bool is_dicomdir_name(const std::string& path) { return upper_ascii(base_name(path)) == "DICOMDIR"; }

bool skip_by_extension(const std::string& path) {
    std::string b = base_name(path);
    size_t dot = b.rfind('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 == b.size()) return false;
    std::string ext = upper_ascii(b.substr(dot + 1));
    static const char* const skip[] = {
        "JPG", "JPEG", "PNG", "GIF", "BMP", "TIF", "TIFF", "ICO", "SVG", "HTM", "HTML", "XHTML", "CSS", "JS",
        "JSON", "XML", "XSL", "XSD", "TXT", "INI", "INF", "LOG", "PDF", "DOC", "DOCX", "RTF", "JAR", "CLASS",
        "EXE", "DLL", "SO", "DYLIB", "SYS", "CAB", "ZIP", "GZ", "BZ2", "7Z", "RAR", "MSI", "BAT", "CMD", "SH",
        "PY", "MANIFEST", "MF", "PROPERTIES", "TTF", "OTF", "WOFF", "WOFF2", "EOT", "SWF", "MP4", "AVI", "WMV",
        "MOV", "MP3", "WAV", "CHM", "HLP", "LNK", "URL", "PLIST", "NIB", "STRINGS", "ICNS", "LIC", "CER",
        "CRT", "PEM", "TLS", "DPP", "DPS", "DPF", "AAR", "CLS", "BACK", "OCX", "RES", "PAK"};
    for (const char* s : skip)
        if (ext == s) return true;
    return false;
}

bool image_type_has(const std::string& imageType, const char* value) {
    std::string it = upper_ascii(imageType), v = upper_ascii(value);
    size_t pos = 0;
    for (;;) {
        size_t q = it.find('\\', pos);
        std::string tok = it.substr(pos, q == std::string::npos ? std::string::npos : q - pos);
        while (!tok.empty() && tok.back() == ' ') tok.pop_back();
        while (!tok.empty() && tok.front() == ' ') tok.erase(tok.begin());
        if (tok == v) return true;
        if (q == std::string::npos) return false;
        pos = q + 1;
    }
}

static std::vector<std::string> tokens(const std::string& s) {
    std::vector<std::string> t;
    std::string cur;
    for (char c : upper_ascii(s)) {
        if (std::isalnum((unsigned char)c)) cur += c;
        else if (!cur.empty()) { t.push_back(cur); cur.clear(); }
    }
    if (!cur.empty()) t.push_back(cur);
    return t;
}

bool description_is_localizer(const std::string& desc) {
    std::string u = upper_ascii(desc);
    for (const char* k : {"SCOUT", "SURVEY", "TOPOGRAM", "3-PL", "3PL", "TRIPILOT", "TRI-PILOT", "LOCALIZER",
                          "LOCALISER", "SCANOGRAM", "SURVIEW"})
        if (u.find(k) != std::string::npos) return true;
    for (const std::string& t : tokens(desc)) {
        if (t == "LOC" || t == "LOCS" || t == "LOCATOR" || t == "PILOT") return true;
        // "AAHScout", "LOCFAST"
        if (t.compare(0, 3, "LOC") == 0 && t.size() <= 8 && t != "LOCAL" && t != "LOCALE" && t != "LOCATION")
            return true;
    }
    return false;
}

bool description_is_dose(const std::string& desc) {
    std::string u = upper_ascii(desc);
    for (const char* k : {"DOSE REPORT", "DOSE INFO", "DOSE SUMMARY", "DOSE RECORD", "RADIATION DOSE", "PATIENT PROTOCOL",
                          "EXAM PROTOCOL", "DOSEREPORT"})
        if (u.find(k) != std::string::npos) return true;
    return false;
}

// CT / MR / PET image storage (classic, enhanced, legacy converted).
static bool cross_sectional_sop(const std::string& uid) {
    static const char* const c[] = {"1.2.840.10008.5.1.4.1.1.2", "1.2.840.10008.5.1.4.1.1.2.1", "1.2.840.10008.5.1.4.1.1.2.2",
                                    "1.2.840.10008.5.1.4.1.1.4", "1.2.840.10008.5.1.4.1.1.4.1", "1.2.840.10008.5.1.4.1.1.4.4",
                                    "1.2.840.10008.5.1.4.1.1.128", "1.2.840.10008.5.1.4.1.1.128.1", "1.2.840.10008.5.1.4.1.1.130"};
    for (const char* x : c)
        if (uid == x) return true;
    return false;
}

void classify_stack(Stack& s) {
    std::string desc = s.seriesDescription.empty() ? s.protocolName : s.seriesDescription;
    std::string reason;
    s.derived = image_type_has(s.imageType, "DERIVED");
    // localizer
    bool loc = false;
    if (image_type_has(s.imageType, "LOCALIZER") || image_type_has(s.frameType, "LOCALIZER")) {
        loc = true;
        reason = "ImageType LOCALIZER";
    } else if (description_is_localizer(desc)) {
        loc = true;
        reason = "description looks like a localizer";
    } else if (s.nslices <= 1) {
        loc = true;
        reason = "single-slice stack";
    }
    // secondary capture / screen save / dose page
    bool sec = false;
    s.doseReport = description_is_dose(desc);
    std::string itU = upper_ascii(s.imageType);
    bool reformat = false;
    for (const char* k : {"REFORMATTED", "REFORMAT", "MPR", "AVERAGE", "MIP", "MINIP", "MAXIMUM", "MINIMUM", "CURVED",
                          "VOLUME", "PROJECTION IMAGE"})
        if (image_type_has(s.imageType, k)) reformat = true;
    if (sop_is_secondary_capture(s.sopClassUID)) {
        sec = true;
        if (reason.empty() || !loc) reason = "secondary capture SOP class";
    } else if (itU.find("SCREEN SAVE") != std::string::npos || image_type_has(s.imageType, "SAVE")) {
        sec = true;
        if (!loc) reason = "screen save";
    } else if (image_type_has(s.imageType, "SECONDARY") && !reformat && (s.noGeometry || !cross_sectional_sop(s.sopClassUID))) {
        sec = true;
        if (!loc) reason = "ImageType SECONDARY";
    }
    if (s.doseReport) {
        sec = true;
        reason = "dose report";
    }
    s.localizer = loc;
    s.secondary = sec;
    if (loc) s.acquisitionType = "LOCALIZER";
    else if (sec) s.acquisitionType = "SECONDARY";
    else if (s.derived) s.acquisitionType = "DERIVED";
    else if (image_type_has(s.imageType, "ORIGINAL")) s.acquisitionType = "ORIGINAL";
    else s.acquisitionType = "UNKNOWN";
    s.classifyReason = reason;
}

// ------------------------------------------------------------------ CT ranking
double ct_rank_score(const Stack& s) {
    double inPlane = std::max(1e-3, std::min(s.pixelSpacingCol, s.pixelSpacingRow));
    double sp = std::max(1e-3, s.sliceSpacing);
    double voxels = (double)s.rows * s.cols * std::max(1, s.nslices);
    // physical coverage in cm^3 (field of view x extent along the normal)
    double cover = (s.cols * s.pixelSpacingCol) * (s.rows * s.pixelSpacingRow) * (std::max(1, s.nslices) * sp) / 1000.0;
    double score = std::log2(std::max(1.0, voxels)) + std::log2(std::max(1.0, cover));
    if (!s.derived) score += 3.0;               // prefer ORIGINAL over DERIVED
    if (s.orientation == "AX") score += 1.0;    // prefer axial
    double ratio = sp / inPlane;
    if (ratio > 2.0) score -= 2.0 * std::log2(ratio / 2.0);  // thick slices
    if (s.irregular) score -= 0.5;
    if (s.tilted) score -= 0.25;
    return score;
}

std::vector<int> rank_stacks_for_ct(const ScanResult& res) {
    std::vector<const Stack*> c;
    for (const Stack& s : res.stacks) {
        if (!s.is_ct() || s.localizer || s.secondary || s.doseReport || !s.decodable || s.nslices < 2) continue;
        c.push_back(&s);
    }
    std::stable_sort(c.begin(), c.end(), [](const Stack* a, const Stack* b) {
        double sa = ct_rank_score(*a), sb = ct_rank_score(*b);
        if (std::fabs(sa - sb) > 1e-9) return sa > sb;
        double va = a->pixelSpacingCol * a->pixelSpacingRow * a->sliceSpacing;
        double vb = b->pixelSpacingCol * b->pixelSpacingRow * b->sliceSpacing;
        if (std::fabs(va - vb) > 1e-12) return va < vb;  // then smallest voxel volume
        return a->id < b->id;
    });
    std::vector<int> ids;
    for (const Stack* s : c) ids.push_back(s->id);
    return ids;
}

}  // namespace dicom
