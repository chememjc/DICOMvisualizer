// rle.h - DICOM RLE Lossless (1.2.840.10008.1.2.5) frame decoder (PS3.5 Annex G).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dicom {

// Decode one RLE frame (64-byte header with up to 15 segment offsets, PackBits segments).
// bitsAllocated is 8, 16 or 32; samplesPerPixel is 1 or 3. The result is a native
// little-endian buffer with samples interleaved by pixel (planar configuration 0):
// out[((y*cols + x)*spp + s)*bytes + b]. Returns false and fills *err on malformed input.
bool rle_decode_frame(const uint8_t* data, size_t n, int rows, int cols, int samplesPerPixel,
                      int bitsAllocated, std::vector<uint8_t>& out, std::string* err);

// PackBits-decode one segment into exactly `want` bytes (exposed for tests).
bool rle_decode_segment(const uint8_t* src, size_t n, uint8_t* dst, size_t want);

}  // namespace dicom
