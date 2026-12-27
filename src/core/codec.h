// codec.h - pixel data decoding entry points.
#pragma once
#include <string>
#include <vector>

#include "dicom.h"

namespace dicom {

// Decode all frames of a (fully loaded, i.e. not stopBeforePixels) DICOM file into
// float. Output layout: out[(f*rows + r)*cols + c]. Handles native 8/16/32 bit
// (signed/unsigned, BitsStored sign extension, BE), JPEG lossless (own decoder), RLE
// lossless (own decoder), baseline 8-bit JPEG (stb_image) and, if built with GDCM, any
// other transfer syntax via GDCM. Color data (RGB, YBR_*, PALETTE COLOR) is reduced to
// luminance. If applyRescale, RescaleSlope/Intercept are applied (top level, or the
// shared functional group of enhanced multi-frame objects).
bool decode_pixels(const DicomFile& f, std::vector<float>& out, int& rows, int& cols, int& frames,
                   std::string* err, bool applyRescale = true);

// Force decoding through GDCM (reads the file itself). Used for cross-checking.
// Returns false with an error message if built without GDCM.
bool decode_pixels_gdcm(const std::string& path, std::vector<float>& out, int& rows, int& cols,
                        int& frames, std::string* err, bool applyRescale = true);

// True if the transfer syntax is handled by the built-in decoders (no GDCM needed).
bool codec_is_builtin_syntax(const std::string& transferSyntaxUID);
// True if this build can decode the syntax (built-in, or any syntax when built with GDCM).
// Otherwise *why receives "transfer syntax <name> (<uid>) requires GDCM".
bool codec_can_decode(const std::string& transferSyntaxUID, std::string* why = nullptr);
// Name of the decoder used for a syntax: "native", "jpeg-lossless", "rle", "jpeg-baseline",
// "gdcm" or "unsupported".
std::string codec_name(const std::string& transferSyntaxUID);
// True if GDCM support was compiled in.
bool codec_have_gdcm();

// Image pixel module of a dataset.
struct PixelLayout {
    int rows = 0, cols = 0, frames = 1;
    int samplesPerPixel = 1;
    int bitsAllocated = 16, bitsStored = 16, highBit = 15;
    int pixelRepresentation = 0;  // 0 unsigned, 1 two's complement
    int planarConfiguration = 0;
    std::string photometric;      // MONOCHROME1/2, RGB, YBR_FULL, YBR_FULL_422, PALETTE COLOR, ...
    std::string transferSyntax;
    bool isColor() const;
};
bool read_pixel_layout(const DicomFile& f, PixelLayout& L, std::string* err);

// Decode the stored values of frame `frame` (0-based): sign-extended from BitsStored,
// no rescale, color reduced to luminance (*warn gets a note for color input). out has
// rows*cols values. Frames of encapsulated data are located through the Extended Offset
// Table, the Basic Offset Table, one-fragment-per-frame, or JPEG SOI markers.
bool decode_frame_stored(const DicomFile& f, int frame, std::vector<float>& out, std::string* err,
                         std::string* warn = nullptr);
// Same for all frames (out has frames*rows*cols values). Decodes through GDCM when the
// syntax is not built in (needs f.path()).
bool decode_all_stored(const DicomFile& f, std::vector<float>& out, int& frames, std::string* err,
                       std::string* warn = nullptr);

// Locate the compressed codestream of one frame of an encapsulated file. data/n point into
// the file buffer, or into scratch if fragments had to be joined.
bool frame_codestream(const DicomFile& f, int frame, int nframes, std::vector<uint8_t>& scratch,
                      const uint8_t*& data, size_t& n, std::string* err);

// Luminance (ITU-R BT.601 weights) of an RGB triple.
inline float rgb_luminance(float r, float g, float b) { return 0.299f * r + 0.587f * g + 0.114f * b; }

}  // namespace dicom
