// cmd_figure.cpp - dicomproc figure: multi-panel figure of a project (CPU renderer) from a
// layout JSON written by the viewer's figure builder (File > Export view > Figure) or from
// compact options. See src/core/figure.h for the layout format.
#include <cctype>
#include <cstdio>
#include <set>

#include "cli_project.h"
#include "cli_util.h"
#include "figure.h"
#include "proc_common.h"
#include "window_presets.h"

static std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

static int run_figure(const std::vector<std::string>& args, const GlobalOpts& g) {
    (void)g;
    const std::set<std::string> valued = {"--layout", "--out", "--rows", "--cols", "--panels", "--titles", "--size", "--gap", "--margin",
                                          "--title", "--legend", "--font", "--channel", "--wl", "--window-preset", "--tf",
                                          "--quality", "--alpha", "--format", "--save-layout"};
    Args a(args, valued);
    if (a.positional().size() != 1 || !a.has("--out") || (!a.has("--layout") && !a.has("--panels"))) {
        std::fprintf(stderr, "usage: dicomproc figure <prjdir> --layout LAYOUT.json --out FILE   (or --panels ...; see dicomproc help figure)\n");
        return 2;
    }
    std::set<std::string> known = valued;
    for (const char* f : {"--no-gpu", "--force-gpu", "--no-edits", "--no-labels", "--raw", "--transparent", "--no-orient", "--no-scalebar",
                          "--no-volumes"})
        known.insert(f);
    auto unk = a.unknown(known);
    if (!unk.empty()) {
        std::fprintf(stderr, "error: unknown option %s\n", unk[0].c_str());
        return 2;
    }
    std::string err;
    dicom::FigureSpec spec;
    if (a.has("--layout") && !dicom::load_figure_spec(a.get("--layout"), spec, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    // compact options override / extend the layout (same keys as the viewer's export.figure)
    std::vector<std::pair<std::string, std::string>> kv;
    const char* keys[][2] = {{"--rows", "rows"},   {"--cols", "cols"},     {"--panels", "panels"}, {"--titles", "titles"},
                             {"--size", "size"},   {"--gap", "gap"},       {"--margin", "margin"}, {"--title", "title"},
                             {"--legend", "legend"}, {"--font", "font"}};
    for (auto& k : keys)
        if (a.has(k[0])) kv.push_back({k[1], a.get(k[0])});
    if (a.flag("--transparent")) kv.push_back({"transparent", "1"});
    if (a.flag("--no-orient")) kv.push_back({"orient", "0"});
    if (a.flag("--no-scalebar")) kv.push_back({"scalebar", "0"});
    if (a.flag("--no-volumes")) kv.push_back({"volumes", "0"});
    if (!kv.empty() && !dicom::figure_spec_from_kv(kv, spec, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 2;
    }
    if (spec.panels.empty()) {
        std::fprintf(stderr, "error: the layout has no panels\n");
        return 2;
    }
    apply_gpu_flags(a);
    dicom::Project p;
    if (!cliproj::load(a.positional()[0], p, false, a.flag("--no-edits"), &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    // display channel: --channel NAME (default: the first channel); normalized unless --raw
    int ch = -1;
    for (int c = 0; c < dicom::kNumChannels; c++) {
        if (!p.mc.has[c]) continue;
        if (a.has("--channel")) {
            if (lower(p.mc.name[c]) == lower(a.get("--channel"))) { ch = c; break; }
        } else if (ch < 0) ch = c;
    }
    if (a.has("--channel") && ch < 0) {
        std::fprintf(stderr, "error: no channel '%s' in the project\n", a.get("--channel").c_str());
        return 2;
    }
    dicom::FigureCpuInput in;
    if (ch >= 0) {
        const dicom::VolumeF& v = a.flag("--raw") || p.mc.norm[ch].empty() ? p.mc.ch[ch] : p.mc.norm[ch];
        if (!v.empty()) in.gray = &v;
    }
    in.ct = p.mc.modality == "CT";
    if (!a.flag("--no-labels") && !p.labels.empty()) {
        in.labels = &p.labels;
        in.cfg = &p.cfg;
    }
    if (!in.gray && !in.labels) {
        std::fprintf(stderr, "error: the project has neither image channels nor labels\n");
        return 1;
    }
    if (a.has("--wl")) {
        std::vector<double> d;
        if (!cliutil::parse_list(a.get("--wl"), d) || d.size() != 2 || d[1] <= 0) {
            std::fprintf(stderr, "error: --wl center,width\n");
            return 2;
        }
        in.wc = d[0];
        in.ww = d[1];
    } else if (a.has("--window-preset")) {
        const dicom::WindowPreset* wp = dicom::find_window_preset(dicom::window_presets_for(p.mc.modality, nullptr), a.get("--window-preset"));
        if (!wp) {
            std::fprintf(stderr, "error: unknown window preset '%s' (CT projects: %s)\n", a.get("--window-preset").c_str(),
                         dicom::window_preset_names(dicom::ct_window_presets()).c_str());
            return 2;
        }
        in.wc = wp->center;
        in.ww = wp->width;
    }
    if (a.has("--tf")) in.tf = a.get("--tf");
    double d;
    if (a.has("--quality") && (!cliutil::parse_double(a.get("--quality"), d) || d <= 0 || d > 8)) {
        std::fprintf(stderr, "error: --quality 0..8\n");
        return 2;
    }
    if (a.has("--quality")) in.quality = d;
    if (a.has("--alpha")) {
        if (!cliutil::parse_double(a.get("--alpha"), d) || d < 0 || d > 1) {
            std::fprintf(stderr, "error: --alpha 0..1\n");
            return 2;
        }
        in.labelAlpha = (float)d;
    }
    dicom::Image img;
    dicom::Json info;
    if (!dicom::render_figure_cpu(in, spec, img, &info, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    dicom::ImageWriteOptions wo;
    if (a.has("--format")) {
        std::string f = lower(a.get("--format"));
        if (f == "png") wo.format = dicom::ImageFileFormat::PNG;
        else if (f == "jpg" || f == "jpeg") wo.format = dicom::ImageFileFormat::JPEG;
        else if (f == "tif" || f == "tiff") wo.format = dicom::ImageFileFormat::TIFF;
        else {
            std::fprintf(stderr, "error: --format png|jpg|tiff\n");
            return 2;
        }
    }
    wo.description = "dicomproc figure (" + std::to_string(spec.panels.size()) + " panels)";
    std::string out = a.get("--out");
    if (!dicom::write_image(out, img, wo, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    if (a.has("--save-layout") && !dicom::save_figure_spec(a.get("--save-layout"), spec, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    // sidecar: figure geometry (no patient data)
    dicom::Json side = dicom::Json::object();
    side.set("tool", "dicomproc figure");
    side.set("layout", dicom::figure_spec_to_json(spec));
    side.set("render", info);
    side.set("channel", ch >= 0 ? p.mc.name[ch] : std::string());
    side.set("modality", p.mc.modality);
    if (!cliutil::write_text(out + ".json", side.dump(2) + "\n")) {
        std::fprintf(stderr, "error: cannot write %s.json\n", out.c_str());
        return 1;
    }
    std::printf("wrote %s (%dx%d, %zu panel(s), %d legend entries)\n", out.c_str(), img.w, img.h, spec.panels.size(),
                info.has("legend_entries") ? info["legend_entries"].asInt() : 0);
    return 0;
}

static CommandRegistrar reg_figure({"figure", "multi-panel figure of a project (layout JSON from the viewer or options)",
    "usage: dicomproc figure <prjdir> --layout LAYOUT.json --out FILE.png|jpg|tiff [options]\n"
    "       dicomproc figure <prjdir> --panels 3d,axial,coronal,sagittal [--rows R --cols C] --out FILE [options]\n"
    "  layout overrides: --rows R --cols C --panels a,b,.. --titles A,B,.. --size WxH (per panel) --gap PX --margin PX\n"
    "                    --title TEXT --legend right|bottom|overlay|none --font S --transparent --no-orient --no-scalebar\n"
    "                    --no-volumes (legend without volumes)\n"
    "  data: --channel NAME (default: first) [--raw] --wl C,W | --window-preset NAME  --no-labels  --alpha A (label overlay)\n"
    "        --tf NAME (3-D panels: label, ct_bone, ct_soft_tissue, ct_skin, ct_mip, mr_generic, mr_mip)  --quality Q\n"
    "        --no-edits (ignore labels_edit.nii.gz)\n"
    "  --format png|jpg|tiff  output format (default from the extension of --out)\n"
    "  --no-gpu / --force-gpu  CPU or CUDA paths of the core library\n"
    "  --save-layout FILE  write the effective layout JSON (loadable by the viewer: figure.layout load FILE)\n"
    "  Writes FILE and FILE.json (layout and panel geometry).\n"
    "  Panel types: 3d, axial, coronal, sagittal, oblique (see src/core/figure.h for the JSON format).\n",
    run_figure});
