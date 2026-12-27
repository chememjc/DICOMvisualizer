// cmd_info.cpp - dicomproc info <file|dir> [--show-phi] [--tags]
#include <cstdio>
#include <iostream>

#include "codec.h"
#include "commands.h"
#include "dicom_filter.h"
#include "series.h"

namespace {

const char* kPhiWarning =
    "WARNING: --show-phi: this output contains patient identifying information. Do not store or share it.\n";

std::string printable(const std::string& s) {
    std::string r;
    for (unsigned char c : s) r += (c >= 32 && c < 127) ? (char)c : '?';
    return r;
}

std::string base_name(const std::string& p) {
    size_t i = p.find_last_of("/\\");
    return i == std::string::npos ? p : p.substr(i + 1);
}

void print_key(const dicom::DicomFile& f, dicom::Tag t, bool phi) {
    const dicom::DicomElement* e = f.find(t);
    if (!e) return;
    if (!phi && dicom::dicom_is_phi_element(*e)) return;  // identifiers are not even masked-listed
    std::printf("  %s %-32s %s\n", dicom::dicom_tag_string(t).c_str(), dicom::dicom_tag_name(t).c_str(),
                printable(f.str(t)).c_str());
}

int info_file(const std::string& path, bool phi, bool tags) {
    dicom::DicomFile f;
    if (!f.load(path, false)) {
        std::fprintf(stderr, "error: cannot parse %s: %s\n", base_name(path).c_str(), f.error().c_str());
        return 1;
    }
    if (phi) std::printf("%s", kPhiWarning);
    std::string tsu = f.transferSyntax();
    std::printf("file: %s\ntransfer syntax: %s (%s, %s VR%s), decoder: %s\n", base_name(path).c_str(), tsu.c_str(),
                dicom::transfer_syntax_name(tsu).c_str(), f.explicitVR() ? "explicit" : "implicit",
                f.isEncapsulated() ? ", encapsulated" : "", dicom::codec_name(tsu).c_str());
    std::printf("SOP class: %s\n", dicom::sop_class_name(f.str(dicom::dcm::SOPClassUID)).c_str());
    if (tags) {
        f.dumpTags(std::cout, phi);
        return 0;
    }
    static const dicom::Tag keys[] = {
        dicom::dcm::PatientName, dicom::dcm::PatientID, dicom::dcm::PatientBirthDate, dicom::dcm::StudyDate,
        dicom::MKTAG(0x0008, 0x0080), dicom::dcm::StudyDescription, dicom::dcm::Modality, dicom::dcm::Manufacturer,
        dicom::dcm::ManufacturerModelName, dicom::dcm::SeriesDescription, dicom::dcm::SeriesNumber,
        dicom::dcm::InstanceNumber, dicom::dcm::ImageType, dicom::dcm::ProtocolName, dicom::dcm::ScanningSequence,
        dicom::dcm::SequenceVariant, dicom::dcm::SequenceName, dicom::dcm::RepetitionTime, dicom::dcm::EchoTime,
        dicom::dcm::InversionTime, dicom::dcm::FlipAngle, dicom::dcm::EchoTrainLength,
        dicom::dcm::MagneticFieldStrength, dicom::dcm::KVP, dicom::dcm::ConvolutionKernel,
        dicom::dcm::GantryDetectorTilt, dicom::dcm::SliceThickness, dicom::dcm::SpacingBetweenSlices,
        dicom::dcm::ImagePositionPatient, dicom::dcm::ImageOrientationPatient, dicom::dcm::Rows, dicom::dcm::Columns,
        dicom::dcm::PixelSpacing, dicom::dcm::BitsAllocated, dicom::dcm::BitsStored, dicom::dcm::HighBit,
        dicom::dcm::PixelRepresentation, dicom::dcm::PhotometricInterpretation, dicom::dcm::NumberOfFrames,
        dicom::dcm::PixelPaddingValue, dicom::dcm::PixelPaddingRangeLimit, dicom::dcm::RescaleIntercept,
        dicom::dcm::RescaleSlope, dicom::dcm::RescaleType, dicom::dcm::WindowCenter, dicom::dcm::WindowWidth};
    for (dicom::Tag t : keys) print_key(f, t, phi);
    return 0;
}

void print_stack(const dicom::Stack& s) {
    std::string desc = s.seriesDescription.empty() ? s.protocolName : s.seriesDescription;
    std::printf("  [%s] series %d \"%s\" %s %s, %d rows x %d cols x %d slices (%zu source)\n",
                s.id >= 0 ? std::to_string(s.id).c_str() : "-", s.seriesNumber, printable(desc).c_str(),
                s.modality.c_str(), s.orientation.c_str(), s.rows, s.cols, s.nslices, s.slices.size());
    std::printf("      SOP %s, %s, flags %s, acquisition %s%s%s\n", dicom::sop_class_name(s.sopClassUID).c_str(),
                printable(s.imageType).c_str(), s.flags().empty() ? "-" : s.flags().c_str(),
                s.acquisitionType.c_str(), s.classifyReason.empty() ? "" : " -- ", s.classifyReason.c_str());
    std::printf("      spacing %.4g x %.4g mm, slice step %.4g mm, thickness %.4g mm", s.pixelSpacingRow,
                s.pixelSpacingCol, s.sliceSpacing, s.sliceThickness);
    if (s.irregular)
        std::printf("; IRREGULAR source steps %.4g..%.4g (median %.4g) resampled", s.sourceStepMin, s.sourceStepMax,
                    s.sourceStepMedian);
    std::printf("\n      tilt: %s", s.tilted ? "" : "none");
    if (s.tilted) std::printf("%.2f deg (in-plane drift %.2f mm, sheared affine)", s.tiltDeg, s.maxShearMm);
    if (s.gantryTiltTag != 0) std::printf(", GantryDetectorTilt tag %.2f", s.gantryTiltTag);
    std::printf("\n      pixels: %s, %d/%d bits (high %d), %s, %d sample(s); codec %s (%s)\n", s.photometric.c_str(),
                s.bitsStored, s.bitsAllocated, s.highBit, s.pixelRepresentation ? "signed" : "unsigned",
                s.samplesPerPixel, s.codec.c_str(), dicom::transfer_syntax_name(s.transferSyntaxUID).c_str());
    std::printf("      rescale: slope %.6g intercept %.6g%s%s%s\n", s.rescaleSlope, s.rescaleIntercept,
                s.rescaleVaries ? " (varies per slice)" : "", s.rescaleType.empty() ? "" : ", type ",
                printable(s.rescaleType).c_str());
    std::printf("      padding: ");
    if (s.hasPixelPadding) {
        std::printf("PixelPaddingValue %.0f", s.pixelPaddingValue);
        if (s.hasPixelPaddingRange) std::printf(" .. RangeLimit %.0f", s.pixelPaddingRangeLimit);
    } else {
        std::printf("no PixelPaddingValue");
    }
    if (s.is_ct()) std::printf("; padding and HU <= -2000 -> -1024 HU");
    else if (s.hasPixelPadding) std::printf("; padding -> 0");
    std::printf("\n");
    if (s.is_ct())
        std::printf("      CT: kVp %.4g, kernel %s, window %s, contrast %s, body part %s\n", s.kvp,
                    s.convolutionKernel.empty() ? "-" : printable(s.convolutionKernel).c_str(),
                    s.hasWindow ? (std::to_string((int)s.windowCenter) + "/" + std::to_string((int)s.windowWidth)).c_str()
                                : "-",
                    s.contrastAgent.empty() ? "-" : printable(s.contrastAgent).c_str(),
                    s.bodyPart.empty() ? "-" : printable(s.bodyPart).c_str());
    if (s.is_mr())
        std::printf("      MR: TR %.4g TE %.4g TI %.4g ms, flip %.3g, %.3g T, seq %s %s/%s\n", s.tr, s.te, s.ti, s.flipAngle,
                    s.fieldStrength, printable(s.sequenceName).c_str(), printable(s.scanningSequence).c_str(),
                    printable(s.sequenceVariant).c_str());
    std::printf("      scanner: %s %s\n", printable(s.manufacturer).c_str(), printable(s.manufacturerModel).c_str());
    if (!s.decodable) std::printf("      NOT DECODABLE: %s\n", s.decodeError.c_str());
    for (const auto& w : s.warnings) std::printf("      note: %s\n", w.c_str());
}

}  // namespace

static int run_info(const std::vector<std::string>& args, const GlobalOpts&) {
    Args a(args, {});
    if (a.positional().size() != 1) {
        std::fprintf(stderr, "usage: dicomproc info <file|dir> [--show-phi] [--tags]\n");
        return 2;
    }
    bool phi = a.flag("--show-phi") || a.flag("--phi"), tags = a.flag("--tags");
    const std::string& p = a.positional()[0];
    if (!dicom::DicomFile::looksLikeDicom(p)) {
        dicom::ScanResult res;
        std::string err;
        if (!dicom::scan_directory(p, res, &err)) {
            std::fprintf(stderr, "error: %s\n", err.c_str());
            return 1;
        }
        if (res.stacks.empty() && res.unsupported.empty()) {
            std::fprintf(stderr, "no DICOM images found\n");
            return 1;
        }
        if (phi) std::printf("%s", kPhiWarning);
        std::printf("directory scan: %zu files, %zu DICOM, %zu image files, %zu stacks (%zu not decodable)\n",
                    res.filesSeen, res.dicomFiles, res.imageFiles, res.stacks.size(), res.unsupported.size());
        std::printf("skipped: %zu non-DICOM, %zu by extension, %zu DICOMDIR, %zu non-image\n", res.nonDicomFiles,
                    res.extensionSkipped, res.dicomdirFiles, res.nonImageFiles);
        for (const auto& kv : res.skippedSopClasses) std::printf("  skipped SOP class %s: %zu\n", kv.first.c_str(), kv.second);
        std::printf("study modality: %s (", res.studyModality.c_str());
        bool first = true;
        for (const auto& kv : res.modalityCounts) {
            std::printf("%s%s %zu", first ? "" : ", ", kv.first.c_str(), kv.second);
            first = false;
        }
        std::printf(" stacks)\n");
        const dicom::Stack* s0 = !res.stacks.empty() ? &res.stacks[0] : &res.unsupported[0];
        if (phi) {
            dicom::DicomFile f;
            if (f.load(s0->slices[0].path, true)) {
                std::printf("study identifiers (first image):\n");
                static const dicom::Tag keys[] = {dicom::dcm::PatientName, dicom::dcm::PatientID,
                                                dicom::dcm::PatientBirthDate, dicom::dcm::StudyDate,
                                                dicom::MKTAG(0x0008, 0x0050), dicom::MKTAG(0x0008, 0x0080)};
                for (dicom::Tag t : keys) print_key(f, t, true);
            }
        }
        std::printf("stacks:\n");
        for (const auto& s : res.stacks) print_stack(s);
        if (!res.unsupported.empty()) {
            std::printf("not decodable by this build (skipped):\n");
            for (const auto& s : res.unsupported) print_stack(s);
        }
        std::vector<int> rank = dicom::rank_stacks_for_ct(res);
        if (!rank.empty()) {
            std::printf("CT ranking (best first):\n");
            for (size_t i = 0; i < rank.size(); i++) {
                const dicom::Stack& s = res.stacks[(size_t)rank[i]];
                std::printf("  %zu. stack %d (series %d, %s %s, %d slices, score %.2f)\n", i + 1, s.id, s.seriesNumber,
                            s.orientation.c_str(), s.derived ? "derived" : "original", s.nslices, dicom::ct_rank_score(s));
            }
        }
        if (!res.warnings.empty()) {
            std::printf("scan notes:\n");
            for (const auto& w : res.warnings) std::printf("  %s\n", w.c_str());
        }
        if (tags) {
            std::printf("\nfirst file tags:\n");
            return info_file(s0->slices[0].path, phi, true);
        }
        return 0;
    }
    return info_file(p, phi, tags);
}

static CommandRegistrar reg_info({"info", "show DICOM header information for a file or a study directory",
                                  "usage: dicomproc info <file|dir> [--show-phi] [--tags]\n\n"
                                  "For a file: transfer syntax, decoder and key header fields (every tag with --tags).\n"
                                  "For a directory: scan summary, per-stack detail (rescale, padding, tilt,\n"
                                  "irregular spacing, codec, CT/MR parameters, warnings) and the CT stack ranking.\n"
                                  "Patient identifying values (names, IDs, dates, institution, physicians,\n"
                                  "accession, ...) are never printed unless --show-phi is given; then they go to\n"
                                  "stdout only, preceded by a warning line. --phi is an alias of --show-phi.\n",
                                  run_info});
