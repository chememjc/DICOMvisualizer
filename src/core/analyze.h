// analyze.h - tissue composition report of a project (dicomproc analyze).
#pragma once
#include <string>
#include <vector>

#include "json.h"
#include "project.h"

namespace dicom {

struct ChannelSummary {
    std::string channel;          // channel name
    long long n = 0;              // finite values
    double mean = 0, sd = 0;
    double p5 = 0, p25 = 0, p50 = 0, p75 = 0, p95 = 0;
};

struct ClassComposition {
    int id = 0;
    std::string name, label;
    long long voxels = 0;
    double volumeCm3 = 0;
    double pctBody = 0;            // percent of the body-mask volume (inside-body voxels of the class)
    long long insideBodyVoxels = 0;
    std::vector<ChannelSummary> channels;
};

struct CompositionReport {
    std::string modality, preset;
    double voxelMm3 = 0;
    int dims[3] = {0, 0, 0};
    double bodyCm3 = 0;
    double unclassifiedBodyCm3 = 0;   // label 0 inside the body mask
    std::vector<ClassComposition> classes;
    // CT only (HU channel inside the body mask)
    bool ct = false;
    double ctCorticalLikeCm3 = 0;     // HU > 700
    double ctCancellousLikeCm3 = 0;   // 150 <= HU <= 700
    double ctCorticalLikePctBody = 0, ctCancellousLikePctBody = 0;
    double ctCorticalFractionOfBone = 0;   // (> 700) / (>= 150)
    double noiseSigma = 0;            // robust noise estimate (MAD of the 6-neighbour residual), first channel
    double noiseSdFat = 0;            // CT: HU SD inside the fat class (homogeneous tissue), 0 if absent
    // MR: normalization / QC
    NormalizationReport norm;
    // MR, muscle reference: median of each fat-suppressed channel (STIR / PDFS / T2FS) over the
    // fat-like body voxels (T1 >= 2 x muscle); > 1.5 means incomplete fat suppression
    std::vector<std::pair<std::string, double>> fatSuppressedFatMedian;
    std::vector<std::string> warnings;   // analysis warnings (in addition to the normalization QC)
};

// Percentiles are computed from up to maxSamplesPerClass values per class and channel (stride
// sampling); means/SDs use every voxel.
CompositionReport analyze_project(const Project& prj, size_t maxSamplesPerClass = 400000);
Json composition_json(const CompositionReport& r);
std::string composition_text(const CompositionReport& r);

}  // namespace dicom
