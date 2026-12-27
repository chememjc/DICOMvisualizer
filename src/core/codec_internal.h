// codec_internal.h - helpers shared by codec.cpp and codec_gdcm.cpp (not a public API).
#pragma once
#include <string>
#include <vector>

namespace dicom {

// Decoded samples from GDCM (no rescale): samples interleaved by pixel, frames
// consecutive. photometric is the interpretation of the decoded buffer.
struct GdcmSamples {
    int rows = 0, cols = 0, frames = 1, spp = 1;
    bool isFloat = false;
    std::string photometric;
    double slope = 1.0, intercept = 0.0;  // GDCM's view of the rescale
    std::vector<float> v;
};
bool gdcm_decode_samples(const std::string& path, GdcmSamples& out, std::string* err);

}  // namespace dicom
