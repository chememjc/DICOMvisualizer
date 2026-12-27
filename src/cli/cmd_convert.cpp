// cmd_convert.cpp - dicomproc convert <dir> --out <outdir> [...]
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <set>
#include <sstream>

#include "commands.h"
#include "series.h"
#include "volume.h"

namespace fs = std::filesystem;

static std::string num(double v) {
    char b[48];
    std::snprintf(b, sizeof b, "%.10g", v);
    return b;
}

static std::string mat_json(const dicom::Mat4& m) {
    std::string s = "[";
    for (int i = 0; i < 4; i++) {
        s += i ? ", [" : "[";
        for (int j = 0; j < 4; j++) s += (j ? ", " : "") + num(m.m[i][j]);
        s += "]";
    }
    return s + "]";
}

static std::string vec_json(const dicom::Vec3& v) { return "[" + num(v.x) + ", " + num(v.y) + ", " + num(v.z) + "]"; }

static std::vector<int> parse_ints(const std::string& s) {
    std::vector<int> r;
    std::stringstream ss(s);
    std::string t;
    while (std::getline(ss, t, ','))
        if (!t.empty()) r.push_back(std::atoi(t.c_str()));
    return r;
}

static int run_convert(const std::vector<std::string>& args, const GlobalOpts& g) {
    Args a(args, {"--out", "--stack", "--series", "--format", "--dtype"});
    std::set<std::string> known = {"--out", "--stack", "--series", "--format", "--dtype"};
    auto unk = a.unknown(known);
    if (!unk.empty() || a.positional().size() != 1 || !a.has("--out")) {
        for (auto& u : unk) std::fprintf(stderr, "unknown option %s\n", u.c_str());
        std::fprintf(stderr, "usage: dicomproc convert <dir> --out <outdir> [--stack ID[,ID..]] [--series N[,N..]] "
                             "[--format nii.gz|nii|nrrd] [--dtype auto|float32|int16]\n");
        return 2;
    }
    std::string format = a.get("--format", "nii.gz");
    if (format != "nii.gz" && format != "nii" && format != "nrrd") {
        std::fprintf(stderr, "error: unknown format '%s'\n", format.c_str());
        return 2;
    }
    std::string dtype = a.get("--dtype", "auto");
    if (dtype != "auto" && dtype != "float32" && dtype != "int16") {
        std::fprintf(stderr, "error: unknown dtype '%s'\n", dtype.c_str());
        return 2;
    }
    std::vector<int> wantStack = parse_ints(a.get("--stack")), wantSeries = parse_ints(a.get("--series"));
    dicom::ScanResult res;
    std::string err;
    if (!dicom::scan_directory(a.positional()[0], res, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    std::error_code ec;
    fs::create_directories(a.get("--out"), ec);
    if (ec) {
        std::fprintf(stderr, "error: cannot create %s\n", a.get("--out").c_str());
        return 1;
    }
    int done = 0;
    for (const auto& s : res.stacks) {
        if (!wantStack.empty() && std::find(wantStack.begin(), wantStack.end(), s.id) == wantStack.end()) continue;
        if (!wantSeries.empty() && std::find(wantSeries.begin(), wantSeries.end(), s.seriesNumber) == wantSeries.end())
            continue;
        auto t0 = std::chrono::steady_clock::now();
        dicom::Volume<float> vol;
        if (!dicom::load_stack(s, vol, &err)) {
            std::fprintf(stderr, "error: stack %d: %s\n", s.id, err.c_str());
            return 1;
        }
        bool asInt = false;
        if (dtype == "int16") asInt = true;
        else if (dtype == "auto") {
            asInt = true;
            for (float v : vol.data)
                if (v != std::floor(v) || v < -32768.f || v > 32767.f) { asInt = false; break; }
        }
        std::string base = s.fileBase();
        std::string path = (fs::path(a.get("--out")) / (base + "." + format)).generic_string();
        bool ok;
        if (asInt) {
            dicom::Volume<int16_t> iv(vol.nx, vol.ny, vol.nz);
            iv.ijk2lps = vol.ijk2lps;
            for (size_t i = 0; i < vol.data.size(); i++) {
                float v = std::floor(vol.data[i] + 0.5f);
                iv.data[i] = (int16_t)std::max(-32768.f, std::min(32767.f, v));
            }
            ok = dicom::write_volume(path, iv, &err);
        } else {
            ok = dicom::write_volume(path, vol, &err);
        }
        if (!ok) {
            std::fprintf(stderr, "error: %s\n", err.c_str());
            return 1;
        }
        float mn = vol.data.empty() ? 0 : vol.data[0], mx = mn;
        for (float v : vol.data) { mn = std::min(mn, v); mx = std::max(mx, v); }
        std::string jpath = (fs::path(a.get("--out")) / (base + ".json")).generic_string();
        FILE* jf = std::fopen(jpath.c_str(), "wb");
        if (!jf) {
            std::fprintf(stderr, "error: cannot write %s\n", jpath.c_str());
            return 1;
        }
        std::string js = "{\n";
        js += "  \"volume_file\": \"" + json_escape(base + "." + format) + "\",\n";
        js += "  \"stack_id\": " + std::to_string(s.id) + ",\n";
        js += "  \"series_number\": " + std::to_string(s.seriesNumber) + ",\n";
        js += "  \"series_description\": \"" + json_escape(s.seriesDescription) + "\",\n";
        js += "  \"series_uid\": \"" + json_escape(s.seriesUID) + "\",\n";
        js += "  \"stack_in_series\": " + std::to_string(s.stackInSeries) + ",\n";
        js += "  \"stacks_in_series\": " + std::to_string(s.stacksInSeries) + ",\n";
        js += "  \"modality\": \"" + json_escape(s.modality) + "\",\n";
        js += "  \"manufacturer\": \"" + json_escape(s.manufacturer) + "\",\n";
        js += "  \"protocol_name\": \"" + json_escape(s.protocolName) + "\",\n";
        js += "  \"sequence_name\": \"" + json_escape(s.sequenceName) + "\",\n";
        js += "  \"scanning_sequence\": \"" + json_escape(s.scanningSequence) + "\",\n";
        js += "  \"sequence_variant\": \"" + json_escape(s.sequenceVariant) + "\",\n";
        js += "  \"image_type\": \"" + json_escape(s.imageType) + "\",\n";
        js += "  \"tr_ms\": " + num(s.tr) + ",\n  \"te_ms\": " + num(s.te) + ",\n  \"ti_ms\": " + num(s.ti) + ",\n";
        js += "  \"flip_angle_deg\": " + num(s.flipAngle) + ",\n";
        js += "  \"echo_train_length\": " + std::to_string(s.echoTrainLength) + ",\n";
        js += "  \"field_strength_t\": " + num(s.fieldStrength) + ",\n";
        js += "  \"orientation\": \"" + s.orientation + "\",\n";
        js += "  \"dims\": [" + std::to_string(vol.nx) + ", " + std::to_string(vol.ny) + ", " + std::to_string(vol.nz) + "],\n";
        js += "  \"voxel_size_mm\": " + vec_json(vol.spacing()) + ",\n";
        js += "  \"pixel_spacing_row_col_mm\": [" + num(s.pixelSpacingRow) + ", " + num(s.pixelSpacingCol) + "],\n";
        js += "  \"slice_thickness_mm\": " + num(s.sliceThickness) + ",\n";
        js += "  \"slice_spacing_mm\": " + num(s.sliceSpacing) + ",\n";
        js += "  \"spacing_between_slices_tag_mm\": " + num(s.spacingBetweenSlicesTag) + ",\n";
        js += "  \"row_direction_lps\": " + vec_json(s.rowDir) + ",\n";
        js += "  \"column_direction_lps\": " + vec_json(s.colDir) + ",\n";
        js += "  \"slice_normal_lps\": " + vec_json(s.normal) + ",\n";
        js += "  \"affine_ijk_to_lps\": " + mat_json(vol.ijk2lps) + ",\n";
        js += "  \"affine_ijk_to_ras\": " + mat_json(dicom::lps_to_ras(vol.ijk2lps)) + ",\n";
        js += "  \"num_source_slices\": " + std::to_string(s.nslices) + ",\n";
        js += "  \"stored_dtype\": \"" + std::string(asInt ? "int16" : "float32") + "\",\n";
        js += "  \"intensity_min\": " + num(mn) + ",\n  \"intensity_max\": " + num(mx) + "\n}\n";
        std::fwrite(js.data(), 1, js.size(), jf);
        std::fclose(jf);
        double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("%-48s %4dx%4dx%4d %s  %.2fs\n", (base + "." + format).c_str(), vol.nx, vol.ny, vol.nz,
                    asInt ? "int16  " : "float32", dt);
        done++;
        (void)g;
    }
    if (done == 0) {
        std::fprintf(stderr, "no stacks matched\n");
        return 1;
    }
    std::printf("wrote %d volume(s) to %s\n", done, a.get("--out").c_str());
    return 0;
}

static CommandRegistrar reg_convert({"convert", "convert DICOM stacks to NIfTI / NRRD volumes with JSON sidecars",
    "usage: dicomproc convert <dir> --out <outdir> [--stack ID[,ID..]] [--series N[,N..]]\n"
    "                       [--format nii.gz|nii|nrrd] [--dtype auto|float32|int16]\n\n"
    "Exports every stack by default (ids as shown by 'dicomproc list'). Files are named\n"
    "like s003_3D_Sag_T2_Cube_v4.nii.gz (series number, sanitized description, stack id)\n"
    "and each gets a .json sidecar with acquisition parameters and the 4x4 affine\n"
    "(LPS and RAS). Default dtype 'auto' stores int16 when all values are integers in\n"
    "range, else float32. NIfTI files carry qform and sform in RAS; NRRD uses\n"
    "space left-posterior-superior.\n",
    run_convert});
