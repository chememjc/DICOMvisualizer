// jpeg_lossless.h - ITU-T T.81 lossless JPEG (SOF3, process 14) decoder.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dicom {

// Decode a lossless JPEG codestream (SOI..EOI, concatenated fragments already
// joined). Output samples are interleaved by pixel: out[(y*w + x)*comps + c],
// already shifted left by the point transform. Supports precision 2-16, 1 or 3
// components (interleaved or one scan per component), predictors 1-7, restart
// intervals. Returns false and fills *err on failure.
bool jpeg_lossless_decode(const uint8_t* data, size_t n, std::vector<uint16_t>& out, int& w, int& h,
                          int& comps, int& prec, std::string* err);

}  // namespace dicom
