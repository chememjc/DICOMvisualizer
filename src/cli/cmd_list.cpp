// cmd_list.cpp - dicomproc list <dir>
#include <cstdio>
#include <string>

#include "commands.h"
#include "series.h"

namespace {

std::string printable(const std::string& s, size_t maxLen) {
    std::string r;
    for (unsigned char c : s) r += (c >= 32 && c < 127) ? (char)c : '?';
    if (r.size() > maxLen) r = r.substr(0, maxLen);
    return r;
}

std::string params_of(const dicom::Stack& s) {
    char b[96];
    if (s.is_ct()) {
        std::string k = s.convolutionKernel.empty() ? "-" : printable(s.convolutionKernel, 12);
        if (s.hasWindow)
            std::snprintf(b, sizeof b, "k=%s W%.0f/%.0f", k.c_str(), s.windowCenter, s.windowWidth);
        else
            std::snprintf(b, sizeof b, "k=%s", k.c_str());
        return b;
    }
    if (s.is_mr()) {
        char tr[16], te[16], ti[16];
        std::snprintf(tr, sizeof tr, s.tr > 0 ? "%.0f" : "-", s.tr);
        std::snprintf(te, sizeof te, s.te > 0 ? "%.1f" : "-", s.te);
        std::snprintf(ti, sizeof ti, s.ti > 0 ? "%.0f" : "-", s.ti);
        std::snprintf(b, sizeof b, "TR/TE/TI %s/%s/%s", tr, te, ti);
        return b;
    }
    return "-";
}

void print_row(const dicom::Stack& s) {
    char dims[48], sp[48], id[16];
    std::snprintf(dims, sizeof dims, "%dx%dx%d", s.rows, s.cols, s.nslices);
    std::snprintf(sp, sizeof sp, "%.3gx%.3gx%.3g", s.pixelSpacingRow, s.pixelSpacingCol, s.sliceSpacing);
    if (s.id >= 0) std::snprintf(id, sizeof id, "%d", s.id);
    else std::snprintf(id, sizeof id, "-");
    std::string desc = s.seriesDescription.empty() ? s.protocolName : s.seriesDescription;
    std::string fl = s.flags();
    std::printf("%3s %5d %-3s %-4s %-13s %-17s %-18s %-11s %-22s %s\n", id, s.seriesNumber,
                s.modality.empty() ? "?" : printable(s.modality, 3).c_str(), s.orientation.c_str(), dims, sp,
                fl.empty() ? "-" : fl.c_str(), dicom::transfer_syntax_name(s.transferSyntaxUID).substr(0, 11).c_str(),
                params_of(s).c_str(), printable(desc, 40).c_str());
}

}  // namespace

static int run_list(const std::vector<std::string>& args, const GlobalOpts& g) {
    Args a(args, {});
    if (a.positional().size() != 1) {
        std::fprintf(stderr, "usage: dicomproc list <dir>\n");
        return 2;
    }
    dicom::ScanResult res;
    std::string err;
    if (!dicom::scan_directory(a.positional()[0], res, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    std::printf("%3s %5s %-3s %-4s %-13s %-17s %-18s %-11s %-22s %s\n", "ID", "SER", "MOD", "ORI", "ROWSxCOLSxSL",
                "SPACING(mm)", "FLAGS", "SYNTAX", "PARAMS", "DESCRIPTION");
    for (const auto& s : res.stacks) print_row(s);
    if (!res.unsupported.empty()) {
        std::printf("\nskipped stacks (cannot be decoded by this build):\n");
        for (const auto& s : res.unsupported) {
            print_row(s);
            std::printf("      -> %s\n", s.decodeError.c_str());
        }
    }
    std::vector<int> rank = dicom::rank_stacks_for_ct(res);
    std::printf("\n%zu stacks; %zu files seen, %zu DICOM, %zu with image geometry, %zu skipped (%.2f s)\n",
                res.stacks.size(), res.filesSeen, res.dicomFiles, res.imageFiles, res.skipped, res.seconds);
    std::printf("skipped: %zu non-DICOM, %zu by extension, %zu DICOMDIR, %zu non-image", res.nonDicomFiles,
                res.extensionSkipped, res.dicomdirFiles, res.nonImageFiles);
    if (!res.skippedSopClasses.empty()) {
        std::printf(" (");
        bool first = true;
        for (const auto& kv : res.skippedSopClasses) {
            std::printf("%s%s %zu", first ? "" : ", ", kv.first.c_str(), kv.second);
            first = false;
        }
        std::printf(")");
    }
    std::printf("\nstudy modality: %s", res.studyModality.empty() ? "-" : res.studyModality.c_str());
    if (!rank.empty()) {
        std::printf("; CT ranking:");
        for (size_t i = 0; i < rank.size() && i < 8; i++) std::printf(" %d", rank[i]);
        if (rank.size() > 8) std::printf(" ...");
    }
    std::printf("\nflags: LOC localizer, SEC secondary capture/dose, DER derived, MF multi-frame, TILT gantry tilt,\n"
                "       IRR irregular spacing (resampled), PAD pixel padding, NOGEO no geometry, DUP duplicates dropped\n");
    if (g.verbose)
        for (const auto& w : res.warnings) std::fprintf(stderr, "warning: %s\n", w.c_str());
    return 0;
}

static CommandRegistrar reg_list({"list", "list the stacks (volumes) found in a DICOM directory",
                                  "usage: dicomproc list <dir>\n\n"
                                  "Scans <dir> recursively (non-DICOM files, DICOMDIR and non-image objects such as\n"
                                  "SR/PR/KO/RT/PDF are skipped), groups images by series and splits each series into\n"
                                  "geometrically consistent stacks.\n"
                                  "Columns: global stack id, series number, modality, plane (SAG/COR/AX/OBL),\n"
                                  "rows x cols x slices, voxel spacing (row x col x slice), flags, transfer syntax,\n"
                                  "CT kernel and window or MR TR/TE/TI (ms), description.\n"
                                  "Stacks that need GDCM in a build without it are listed separately.\n"
                                  "No patient identifying values are printed.\n",
                                  run_list});
