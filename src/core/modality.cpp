// modality.cpp - study modality, MR stack roles, CT stack ranking, preset auto-selection.
#include "modality.h"

#include "dicom_filter.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <type_traits>

namespace dicom {

namespace {

std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
std::string upper(std::string s) {
    for (auto& c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}
bool has_sub(const std::string& d, std::initializer_list<const char*> kws) {
    for (const char* k : kws)
        if (d.find(k) != std::string::npos) return true;
    return false;
}
// Alphanumeric tokens of a lower-case string.
std::vector<std::string> tokens(const std::string& s) {
    std::vector<std::string> t;
    std::string cur;
    for (char c : s) {
        if (std::isalnum((unsigned char)c)) cur += c;
        else if (!cur.empty()) { t.push_back(cur); cur.clear(); }
    }
    if (!cur.empty()) t.push_back(cur);
    return t;
}
bool has_tok(const std::vector<std::string>& t, std::initializer_list<const char*> kws) {
    for (const auto& x : t)
        for (const char* k : kws)
            if (x == k) return true;
    return false;
}

// ContrastBolusAgent (0018,0010) is used when SeriesInfo provides it (member detected at
// compile time so this file works with and without that field).
template <class T, class = void>
struct HasBolus : std::false_type {};
template <class T>
struct HasBolus<T, decltype((void)std::declval<const T&>().contrastBolusAgent, void())> : std::true_type {};
template <class T>
std::string bolus_of(const T& s, std::true_type) { return s.contrastBolusAgent; }
template <class T>
std::string bolus_of(const T&, std::false_type) { return std::string(); }

std::string desc_of(const Stack& s) { return lower(s.seriesDescription + " " + s.protocolName); }
bool timing_missing(const Stack& s) { return s.tr <= 0 && s.te <= 0 && s.ti <= 0; }

// Keyword groups (lower-case). The T1/T2/STIR lists are those of the original lumbar viewer.
bool kw_stir(const std::string& d) { return has_sub(d, {"stir", "tirm"}); }
bool kw_t1(const std::string& d) {
    return !kw_stir(d) && !has_sub(d, {"flair", "t2"}) &&
           has_sub(d, {"t1", "mprage", "mp-rage", "spgr", "bravo", "fspgr", "tfe", "vibe", "lava"});
}
bool kw_t2(const std::string& d) {
    return !kw_stir(d) && !kw_t1(d) && has_sub(d, {"t2", "cube", "space", "vista", "flair", "fse", "tse"});
}
bool kw_flair(const std::string& d) { return has_sub(d, {"flair"}); }
bool kw_pd(const std::string& d, const std::vector<std::string>& t) {
    return has_sub(d, {"proton dens", "pdw", "pd_", "_pd", "pd-", "-pd"}) || has_tok(t, {"pd", "pdfs", "pdfse", "pdtse"});
}
bool kw_fatsat(const std::string& d, const std::vector<std::string>& t) {
    return has_sub(d, {"fat sat", "fat-sat", "fatsat", "fat_sat", "fat sup", "fat-sup", "fatsup", "fat_sup", "spair",
                       "spir", "chess", "fs+", "+fs", "_fs", "fs_", "-fs", "water"}) ||
           has_tok(t, {"fs", "fsat", "fsc", "pdfs", "t2fs", "t1fs"});
}
bool kw_contrast(const Stack& s, const std::string& d, const std::vector<std::string>& t) {
    if (!bolus_of(s, HasBolus<Stack>{}).empty()) return true;
    // explicit "without contrast" / pre-contrast wording wins over the contrast keywords
    if (has_sub(d, {"w/o", "without", "pre contrast", "precontrast", "pre-contrast", "non contrast", "noncontrast",
                    "non-contrast", "pre gad", "pregad", "pre-gad", "pre_gad", "no contrast"}) ||
        has_tok(t, {"pre", "wo"}))
        return false;
    return has_sub(d, {"+c", "c+", "+gd", "gd+", "postcon", "post con", "post-con", "post_con", "postgad", "post gad",
                       "post-gad", "contrast"}) ||
           has_tok(t, {"post", "gad", "gado", "gd", "ce", "mdc", "postc"});
}

RoleInfo excluded(StackRole r, const std::string& why) {
    RoleInfo i;
    i.role = r;
    i.excluded = true;
    i.reason = why;
    return i;
}

}  // namespace

const char* role_name(StackRole r) {
    switch (r) {
        case StackRole::T1: return "T1";
        case StackRole::T1C: return "T1C";
        case StackRole::T1FS: return "T1FS";
        case StackRole::T2: return "T2";
        case StackRole::T2FS: return "T2FS";
        case StackRole::PD: return "PD";
        case StackRole::PDFS: return "PDFS";
        case StackRole::FLAIR: return "FLAIR";
        case StackRole::STIR: return "STIR";
        case StackRole::Other: return "OTHER";
        case StackRole::CT: return "CT";
        case StackRole::DWI: return "DWI";
        case StackRole::ADC: return "ADC";
        case StackRole::Trace: return "TRACE";
        case StackRole::Localizer: return "LOCALIZER";
        case StackRole::Calibration: return "CALIBRATION";
        case StackRole::Secondary: return "SECONDARY";
        default: return "UNKNOWN";
    }
}

StackRole role_from_name(const std::string& s) {
    std::string u = upper(s);
    for (int r = (int)StackRole::T1; r <= (int)StackRole::Secondary; r++)
        if (u == role_name((StackRole)r)) return (StackRole)r;
    return StackRole::Unknown;
}

bool is_ct_stack(const Stack& s) { return upper(s.modality) == "CT"; }
bool is_mr_stack(const Stack& s) {
    std::string m = upper(s.modality);
    return m.empty() || m == "MR";
}

bool ct_stack_excluded(const Stack& s, std::string* why) {
    std::string it = upper(s.imageType), d = desc_of(s);
    auto say = [&](const char* w) { if (why) *why = w; return true; };
    if (it.find("LOCALIZER") != std::string::npos) return say("ImageType LOCALIZER");
    if (has_sub(d, {"scout", "topogram", "localizer", "surview", "scanogram"})) return say("localizer description");
    if (it.find("SECONDARY") != std::string::npos) {
        // ImageType DERIVED\SECONDARY is also written by scanners and archives for ordinary
        // reconstructed axial series (e.g. re-exported or PET/CT attenuation series). Such a stack
        // is usable when it is stored as a CT Image (not a secondary capture), has real geometry,
        // is not a reformat/projection and scan classification did not flag it as secondary.
        bool reformat = false;
        for (const char* k : {"REFORMATTED", "REFORMAT", "MPR", "MIP", "MINIP", "PROJECTION IMAGE", "CURVED", "VOLUME"})
            if (image_type_has(s.imageType, k)) reformat = true;
        std::string sop = sop_class_name(s.sopClassUID);
        bool volumetric = !s.sopClassUID.empty() && (sop == "CT" || sop == "EnhCT") && !s.secondary && !s.noGeometry &&
                          !reformat && s.nslices >= 8;
        if (!volumetric) return say("ImageType SECONDARY (secondary capture / reformat)");
    }
    if (has_sub(d, {"dose", "screen save", "screensave", "report", "summary", "patient protocol"}))
        return say("dose report / screen capture description");
    if (s.nslices < 8 || s.rows < 64 || s.cols < 64) return say("too small (fewer than 8 slices or matrix below 64)");
    if (why) why->clear();
    return false;
}

RoleInfo stack_role(const Stack& s) {
    std::string d = desc_of(s);
    std::vector<std::string> t = tokens(d);
    std::string it = upper(s.imageType);
    if (is_ct_stack(s)) {
        std::string why;
        if (ct_stack_excluded(s, &why)) {
            StackRole r = it.find("LOCALIZER") != std::string::npos ? StackRole::Localizer
                          : it.find("SECONDARY") != std::string::npos ? StackRole::Secondary : StackRole::CT;
            return excluded(r, why);
        }
        RoleInfo i;
        i.role = StackRole::CT;
        i.reason = "CT image stack (" + (s.imageType.empty() ? std::string("no ImageType") : s.imageType) + ")";
        return i;
    }
    if (!is_mr_stack(s)) return excluded(StackRole::Other, "modality " + s.modality + " is neither MR nor CT");
    // ---- exclusions
    if (it.find("LOCALIZER") != std::string::npos) return excluded(StackRole::Localizer, "ImageType LOCALIZER");
    if (has_sub(d, {"localizer", "localiser", "scout", "survey", "3-pl", "3pl", "tri-pilot", "tripilot", "aahead",
                    "plane loc"}) ||
        has_tok(t, {"loc", "locator", "pilot"}))
        return excluded(StackRole::Localizer, "localizer/scout description");
    if (has_sub(d, {"calib", "asset cal", "coil sens", "senseref", "sense ref", "refscan", "ref scan", "prescan"}) ||
        has_tok(t, {"cal", "pure"}))
        return excluded(StackRole::Calibration, "calibration scan description");
    if (it.find("ADC") != std::string::npos || has_sub(d, {"apparent diff"}) || has_tok(t, {"adc", "eadc", "fa"}))
        return excluded(StackRole::ADC, "ADC / diffusion map");
    if (it.find("TRACE") != std::string::npos || has_sub(d, {"trace"}))
        return excluded(StackRole::Trace, "diffusion trace image");
    if (it.find("DIFFUSION") != std::string::npos || has_sub(d, {"dwi", "diffusion", "diff", "dti", "tensor"}))
        return excluded(StackRole::DWI, "diffusion-weighted series");

    RoleInfo i;
    char b[256];
    const std::string shown = s.seriesDescription.empty() ? s.protocolName : s.seriesDescription;
    const bool missing = timing_missing(s);
    const bool fs = kw_fatsat(d, t);
    const bool con = kw_contrast(s, d, t);
    // Dixon / IDEAL outputs: in-phase = conventional T1 (kept), water = fat-suppressed T1 (T1FS),
    // fat-only and opposed-phase images are not channel roles.
    const bool dixon = has_sub(d, {"dixon", "ideal"});
    const bool dixonIn = dixon && (has_tok(t, {"in", "ip", "inphase"}) || has_sub(d, {"in phase", "in-phase"}));
    const bool dixonWater = dixon && !dixonIn && has_tok(t, {"w", "water", "wat"});
    bool dixonOther = dixon && !dixonIn && !dixonWater &&
                      (has_tok(t, {"fat", "f", "opp", "op", "outphase", "oop"}) ||
                       has_sub(d, {"out phase", "opp phase", "out-phase", "opposed"}));
    const bool dynamic = has_sub(d, {"dyn", "dce", "twist", "tricks", "disco", "perfusion", "views"}) ||
                         has_tok(t, {"perf"});
    // Proton-density reference scans of perfusion / DCE protocols (low flip-angle GRE, e.g. "tfl_3d PD ref").
    const bool pdRef = has_sub(d, {"pd ref", "pd_ref", "pdref", "pd-ref", "proton dens"}) && s.tr > 0 && s.tr < 1000 &&
                       s.te > 0 && s.te < 10;
    // ---- inversion recovery
    if ((s.ti >= 100 && s.ti <= 250) || kw_stir(d)) {
        i.role = StackRole::STIR;
        if (missing) std::snprintf(b, sizeof b, "no TR/TE/TI tags, series description \"%s\" matches STIR keywords", shown.c_str());
        else std::snprintf(b, sizeof b, "inversion recovery TI %.0f ms (100-250 ms) / STIR keyword", s.ti);
        i.reason = b;
        return i;
    }
    enum Fam { NONE, T1F, T2F, PDF, FLAIRF, OTHERF } fam = NONE;
    if (s.ti > 250) {
        if (s.ti >= 1500 && (s.te > 60 || s.te <= 0)) fam = FLAIRF;
        else if (s.te > 0 && s.te < 30) fam = T1F;   // IR-prepared T1 (MPRAGE, T1-FLAIR)
        else if (kw_flair(d) && s.te > 60) fam = FLAIRF;
        else fam = OTHERF;
        std::snprintf(b, sizeof b, "inversion recovery TI %.0f ms, TE %.1f ms", s.ti, s.te);
    } else if (missing) {
        if (kw_flair(d) && !kw_t1(d)) fam = FLAIRF;
        else if (kw_t1(d)) fam = T1F;
        else if (kw_pd(d, t)) fam = PDF;
        else if (kw_t2(d)) fam = T2F;
        std::snprintf(b, sizeof b, "no TR/TE/TI tags, series description \"%s\" matches %s keywords", shown.c_str(),
                      fam == T1F ? "T1" : fam == T2F ? "T2" : fam == PDF ? "PD" : fam == FLAIRF ? "FLAIR" : "no");
    } else if (s.tr > 0 && s.tr < 1000 && s.te >= 15 && s.te < 30 && !kw_t1(d) &&
               (has_sub(d, {"gre", "t2*", "t2star", "swi", "swan", "hemo", "medic", "merge", "fl2d", "ffe", "fe2d"}) ||
                has_tok(t, {"ge", "fe", "gradient"}))) {
        fam = OTHERF;   // T2*-weighted gradient echo (hemosiderin / susceptibility), not a T1 channel
        std::snprintf(b, sizeof b, "gradient echo TR %.0f ms, TE %.1f ms >= 15 without T1 keywords: T2*-weighted", s.tr, s.te);
    } else if (s.tr > 0 && s.tr < 1000 && s.te < 30) {
        fam = T1F;
        std::snprintf(b, sizeof b, "TR %.0f ms < 1000 and TE %.1f ms < 30, not IR", s.tr, s.te);
    } else if (s.te > 60) {
        fam = kw_flair(d) ? FLAIRF : T2F;
        std::snprintf(b, sizeof b, "TE %.1f ms > 60, not IR", s.te);
    } else if (s.tr >= 1000 && s.te < 60) {
        fam = PDF;
        std::snprintf(b, sizeof b, "TR %.0f ms >= 1000 and TE %.1f ms < 60, not IR", s.tr, s.te);
    } else if (s.tr <= 0) {
        if (kw_t1(d)) fam = T1F;
        else if (kw_pd(d, t)) fam = PDF;
        else if (kw_t2(d)) fam = T2F;
        std::snprintf(b, sizeof b, "no TR tag, TE %.1f ms; description keywords", s.te);
    } else {
        fam = OTHERF;
        std::snprintf(b, sizeof b, "TR %.0f ms, TE %.1f ms: neither T1, T2 nor PD weighted", s.tr, s.te);
    }
    i.reason = b;
    if (dixonOther && fam != NONE) {
        i.role = StackRole::Other;
        i.reason += "; Dixon fat-only / opposed-phase image";
        return i;
    }
    if (pdRef) {
        i.role = StackRole::PD;
        i.reason += "; proton-density reference gradient echo (description)";
        return i;
    }
    if (dixonWater && fam == T1F && !con) {
        i.role = StackRole::T1FS;
        i.reason += "; Dixon water image (fat suppressed)";
        return i;
    }
    if (dixonIn && fam == T1F) i.reason += "; Dixon in-phase image";
    switch (fam) {
        case T1F:
            i.role = con ? StackRole::T1C : (fs ? StackRole::T1FS : StackRole::T1);
            if (con) i.reason += "; post-contrast";
            else if (dynamic) {
                // DCE series (any phase): often fat suppressed, low SNR and contrast-timed; kept out of the
                // plain T1 slot so a spin-echo / anatomical T1 is chosen as the reference
                i.role = StackRole::T1C;
                i.reason += "; dynamic contrast series";
            }
            else if (fs) i.reason += "; fat suppressed";
            break;
        case T2F:
            i.role = fs ? StackRole::T2FS : StackRole::T2;
            if (fs) i.reason += "; fat suppressed";
            break;
        case PDF:
            i.role = fs ? StackRole::PDFS : StackRole::PD;
            if (fs) i.reason += "; fat suppressed";
            break;
        case FLAIRF: i.role = StackRole::FLAIR; break;
        case OTHERF: i.role = StackRole::Other; break;
        default: i.role = StackRole::Unknown; break;
    }
    return i;
}

std::string decide_study_modality(const std::vector<Stack>& stacks, std::string* why) {
    double ct = 0, mr = 0;
    for (const auto& s : stacks) {
        double v = (double)s.rows * s.cols * s.nslices;
        if (is_ct_stack(s)) ct += v;
        else if (is_mr_stack(s)) mr += v;
    }
    std::string m = (ct > mr) ? "CT" : "MR";
    if (why) {
        char b[160];
        std::snprintf(b, sizeof b, "CT image voxels %.3g, MR image voxels %.3g -> %s", ct, mr, m.c_str());
        *why = b;
    }
    return m;
}

int choose_ct_stack(const std::vector<Stack>& stacks, std::string* log) {
    // One ranking for the whole program: ct_rank_score (series.h, docs/dicom_support.md) --
    // voxel count and physical coverage, ORIGINAL over DERIVED, axial preferred, thick-slice,
    // irregular-spacing and tilt penalties; ties go to the smallest voxel volume.
    int best = -1;
    double bestScore = 0;
    for (size_t i = 0; i < stacks.size(); i++) {
        const Stack& s = stacks[i];
        if (!is_ct_stack(s)) continue;
        std::string why;
        bool excluded = ct_stack_excluded(s, &why);
        if (!excluded && (s.localizer || s.secondary || s.doseReport || !s.decodable || s.nslices < 2)) {
            excluded = true;
            why = s.localizer ? "localizer" : s.secondary ? "secondary capture" : s.doseReport ? "dose report"
                : !s.decodable ? "not decodable" : "single slice";
        }
        if (excluded) {
            if (log) {
                char b[300];
                std::snprintf(b, sizeof b, "  CT stack %d (series %d \"%s\" %dx%dx%d) skipped: %s\n", s.id, s.seriesNumber,
                              s.seriesDescription.c_str(), s.cols, s.rows, s.nslices, why.c_str());
                *log += b;
            }
            continue;
        }
        double sc = ct_rank_score(s);
        if (best >= 0) {
            const Stack& b = stacks[(size_t)best];
            if (std::fabs(sc - bestScore) <= 1e-9) {
                double va = s.pixelSpacingCol * s.pixelSpacingRow * s.sliceSpacing;
                double vb = b.pixelSpacingCol * b.pixelSpacingRow * b.sliceSpacing;
                if (!(va < vb - 1e-12)) continue;
            } else if (sc < bestScore) {
                continue;
            }
        }
        best = (int)i;
        bestScore = sc;
    }
    if (log && best >= 0) {
        char b[200];
        std::snprintf(b, sizeof b, "  CT stack %d chosen (rank score %.2f)\n", stacks[(size_t)best].id, bestScore);
        *log += b;
    }
    return best;
}

int choose_small_ct_stack(const std::vector<Stack>& stacks, std::string* log) {
    int best = -1;
    double bestScore = 0;
    for (size_t i = 0; i < stacks.size(); i++) {
        const Stack& s = stacks[i];
        if (!is_ct_stack(s) || s.localizer || s.secondary || s.doseReport || !s.decodable || s.nslices < 2) continue;
        if (s.rows < 64 || s.cols < 64) continue;
        Stack big = s;
        big.nslices = std::max(8, s.nslices);   // test every other exclusion rule
        if (ct_stack_excluded(big, nullptr)) continue;
        double sc = ct_rank_score(s);
        if (best < 0 || sc > bestScore + 1e-9) { best = (int)i; bestScore = sc; }
    }
    if (log && best >= 0) {
        char b[200];
        std::snprintf(b, sizeof b, "  WARNING: no CT stack with >= 8 slices; using the small stack %d (%d slices)\n",
                      stacks[(size_t)best].id, stacks[(size_t)best].nslices);
        *log += b;
    }
    return best;
}

// ------------------------------------------------------------------ preset auto-selection
namespace {
struct KwRule {
    const char* preset;
    std::vector<const char*> keys;   // upper case; matched as token, or as substring if >= 5 chars
};
const std::vector<KwRule>& mr_rules() {
    static const std::vector<KwRule> r = {
        // cervical / thoracic first: "SPINE" alone (and lumbar keywords) select the lumbar preset
        {"mr_spine_cervicothoracic", {"CSPINE", "TSPINE", "C-SPINE", "T-SPINE", "CSP", "TSP", "CERVICAL", "THORACIC",
                                      "CTSPINE", "WSPINE"}},
        {"mr_spine", {"LSPINE", "SPINE", "L-SPINE", "LUMBAR", "SACRUM", "COCCYX", "MYELO", "LSP"}},
        {"mr_brain", {"BRAIN", "HEAD", "NEURO", "CEREBR", "IAC", "PITUITARY", "SELLA", "SKULL"}},
        {"mr_joint", {"KNEE", "SHOULDER", "HIP", "ANKLE", "WRIST", "ELBOW", "EXTREMITY", "EXTREM", "JOINT", "FOOT",
                      "HAND", "FINGER", "THUMB", "TOE", "FOREARM", "THIGH", "MSK", "ARTHRO"}},
        {"mr_abdomen_pelvis", {"ABDOMEN", "ABD", "PELVIS", "PELVIC", "PROSTATE", "LIVER", "KIDNEY", "RENAL", "PANCREAS",
                               "MRCP", "UTERUS", "RECTUM", "BLADDER", "ENTEROGRAPHY", "ADRENAL"}},
    };
    return r;
}
bool kw_match(const std::string& textUpper, const std::vector<std::string>& toks, const char* k) {
    std::string kk = k;
    for (const auto& t : toks)
        if (t == kk) return true;
    return kk.size() >= 5 && textUpper.find(kk) != std::string::npos;
}
std::vector<std::string> utokens(const std::string& s) {
    std::vector<std::string> t;
    std::string cur;
    for (char c : s) {
        if (std::isalnum((unsigned char)c) || c == '-') cur += (char)std::toupper((unsigned char)c);
        else if (!cur.empty()) { t.push_back(cur); cur.clear(); }
    }
    if (!cur.empty()) t.push_back(cur);
    // also split hyphenated tokens
    std::vector<std::string> extra;
    for (auto& x : t)
        if (x.find('-') != std::string::npos)
            for (auto& y : tokens(lower(x))) extra.push_back(upper(y));
    t.insert(t.end(), extra.begin(), extra.end());
    return t;
}
}  // namespace

std::vector<std::pair<std::string, std::vector<std::string>>> preset_keyword_table() {
    std::vector<std::pair<std::string, std::vector<std::string>>> t;
    for (const auto& r : mr_rules()) t.push_back({r.preset, std::vector<std::string>(r.keys.begin(), r.keys.end())});
    return t;
}

std::string select_preset(const std::string& modality, const std::vector<const Stack*>& stacks,
                          const std::string& bodyPart, const std::vector<std::string>& descriptions, double fovMm,
                          std::string* why) {
    auto say = [&](const std::string& w) { if (why) *why = w; };
    if (upper(modality) == "CT") {
        say("CT study -> ct_default");
        return "ct_default";
    }
    (void)stacks;
    const auto& rules = mr_rules();
    std::string bp = upper(bodyPart);
    if (!bp.empty()) {
        std::vector<std::string> tk = utokens(bp);
        for (const auto& r : rules)
            for (const char* k : r.keys)
                if (kw_match(bp, tk, k)) {
                    say("BodyPartExamined \"" + bodyPart + "\" matches " + k + " -> " + r.preset);
                    return r.preset;
                }
    }
    std::map<std::string, int> score;
    std::map<std::string, std::string> firstKey;
    for (const auto& d : descriptions) {
        std::string du = upper(d);
        std::vector<std::string> tk = utokens(du);
        for (const auto& r : rules)
            for (const char* k : r.keys)
                if (kw_match(du, tk, k)) {
                    score[r.preset]++;
                    if (!firstKey.count(r.preset)) firstKey[r.preset] = k;
                    break;
                }
    }
    std::string best;
    int bs = 0;
    for (const auto& r : rules)
        if (score[r.preset] > bs) { bs = score[r.preset]; best = r.preset; }
    if (!best.empty()) {
        say("series descriptions match " + firstKey[best] + " (" + std::to_string(bs) + " series) -> " + best);
        return best;
    }
    char b[160];
    if (fovMm > 0 && fovMm <= 180) {
        std::snprintf(b, sizeof b, "no body-part keyword; field of view %.0f mm <= 180 mm -> mr_joint", fovMm);
        say(b);
        return "mr_joint";
    }
    if (fovMm >= 350) {
        std::snprintf(b, sizeof b, "no body-part keyword; field of view %.0f mm >= 350 mm -> mr_abdomen_pelvis", fovMm);
        say(b);
        return "mr_abdomen_pelvis";
    }
    std::snprintf(b, sizeof b, "no body-part keyword (field of view %.0f mm) -> mr_generic", fovMm);
    say(b);
    return "mr_generic";
}

std::string select_preset_for_study(const std::vector<Stack>& stacks, const std::string& modality, std::string* why) {
    bool ct = upper(modality) == "CT";
    std::vector<const Stack*> use;
    std::map<std::string, double> bpVox;
    std::vector<std::string> descs;
    const Stack* largest = nullptr;
    for (const auto& s : stacks) {
        if (ct ? !is_ct_stack(s) : !is_mr_stack(s)) continue;
        RoleInfo ri = stack_role(s);
        if (ri.excluded) continue;
        use.push_back(&s);
        double v = (double)s.rows * s.cols * s.nslices;
        if (!s.bodyPart.empty()) bpVox[upper(s.bodyPart)] += v;
        std::string d = s.seriesDescription + " " + s.protocolName;
        if (d.size() > 1) descs.push_back(d);
        if (!largest || v > (double)largest->rows * largest->cols * largest->nslices) largest = &s;
    }
    std::string bp;
    double bv = -1;
    for (auto& kv : bpVox)
        if (kv.second > bv) { bv = kv.second; bp = kv.first; }
    double fov = 0;
    if (largest) fov = std::max(largest->cols * largest->pixelSpacingCol, largest->rows * largest->pixelSpacingRow);
    return select_preset(modality, use, bp, descs, fov, why);
}

}  // namespace dicom
