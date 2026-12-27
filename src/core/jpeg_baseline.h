// jpeg_baseline.h - baseline (8-bit DCT, process 1) JPEG decoding via the vendored stb_image.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dicom {

// Decode a baseline JPEG codestream to 8-bit luminance (grayscale images unchanged;
// YCbCr/RGB images reduced to luma by stb_image). comps receives the number of
// components in the codestream. Returns false and fills *err on failure (also for
// 12-bit extended JPEG, which stb_image does not support).
// rgbComponents: the DICOM PhotometricInterpretation is RGB, so three-component data is
// taken as R,G,B without a YCbCr transform whatever the JFIF / Adobe markers say (as
// PS3.5 8.2.1 requires); otherwise stb_image decides from the markers.
bool jpeg_baseline_decode_luma(const uint8_t* data, size_t n, std::vector<uint8_t>& out, int& w, int& h,
                               int& comps, std::string* err, bool rgbComponents = false);

}  // namespace dicom
