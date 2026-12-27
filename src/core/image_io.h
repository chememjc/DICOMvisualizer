// image_io.h - raster image container and PNG / JPEG / TIFF writers and readers.
//
// Pixel formats: Gray8, Gray16, RGB8, RGBA8 (straight, i.e. non-premultiplied alpha).
// Rows are stored top to bottom, pixels left to right, channels interleaved.
//
// Writers
//   PNG   own encoder on top of zlib (all four formats, 16-bit big-endian samples as the
//         PNG spec requires, adaptive per-row filters). Optional pHYs chunk (pixels per
//         metre, derived from the mm pixel size) and tEXt "Description" chunk.
//   JPEG  stb_image_write (baseline, quality 1..100). Gray8 and RGB8 directly; RGBA8 is
//         flattened onto ImageWriteOptions::flatten (default black); Gray16 is reduced to
//         8 bits (value >> 8).
//   TIFF  baseline little-endian, one IFD: Gray8, Gray16 (BlackIsZero), RGB8, RGBA8
//         (ExtraSamples = 2, unassociated alpha). Compression 1 (none) or 8 (zlib
//         "Adobe Deflate", with horizontal-differencing predictor 2). Strips of about
//         64 KiB. XResolution / YResolution / ResolutionUnit: with a pixel size in mm the
//         unit is centimetre (3) and the resolution is 10 / mm-per-pixel pixels per cm;
//         without one 72 dpi (unit 2). ImageDescription (270) and Software (305) tags carry
//         caller-supplied, non-identifying text.
// Readers (used for verification): PNG and JPEG via stb_image (8 and 16 bit), TIFF via an
// own minimal reader (both byte orders, compression 1/8/32946, predictor 1/2, chunky).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace dicom {

enum class PixelFormat { Gray8, Gray16, RGB8, RGBA8 };

int pixel_format_channels(PixelFormat f);
const char* pixel_format_name(PixelFormat f);

struct Image {
    int w = 0, h = 0;
    PixelFormat format = PixelFormat::RGBA8;
    std::vector<uint8_t> data8;    // 8-bit formats: w*h*channels bytes
    std::vector<uint16_t> data16;  // Gray16: w*h samples (host order)

    Image() {}
    Image(int w_, int h_, PixelFormat f) { allocate(w_, h_, f); }
    // Allocate and zero (transparent black for RGBA8).
    void allocate(int w_, int h_, PixelFormat f);
    int channels() const { return pixel_format_channels(format); }
    bool is16() const { return format == PixelFormat::Gray16; }
    bool valid() const;
    uint8_t* px(int x, int y) { return &data8[((size_t)y * w + x) * channels()]; }
    const uint8_t* px(int x, int y) const { return &data8[((size_t)y * w + x) * channels()]; }
    // Fill an RGBA8 image with one colour.
    void fill(const uint8_t rgba[4]);
};

// Conversions. to_rgba8 expands gray (Gray16 >> 8) and adds alpha 255; flatten_rgba
// composites RGBA8 over an opaque colour and returns RGB8.
Image to_rgba8(const Image& in);
Image flatten_rgba(const Image& in, const uint8_t bg[3]);
Image to_gray8(const Image& in);  // luminance (Rec. 601) for colour inputs

enum class ImageFileFormat { Auto, PNG, JPEG, TIFF };
enum class TiffCompression { None = 1, Deflate = 8 };

struct ImageWriteOptions {
    ImageFileFormat format = ImageFileFormat::Auto;  // Auto: from the file extension
    int jpegQuality = 92;
    int pngLevel = 6;                                 // zlib level 0..9
    TiffCompression tiffCompression = TiffCompression::Deflate;
    double pixelSizeMmX = 0, pixelSizeMmY = 0;        // > 0: physical scale stored in the file
    std::string description;                          // non-identifying text (TIFF 270, PNG tEXt)
    std::string software = "dicomviewer";            // TIFF 305 / PNG tEXt Software
    uint8_t flatten[3] = {0, 0, 0};                   // JPEG background for RGBA input
};

// Physical / descriptive metadata found when reading.
struct ImageMeta {
    double pixelSizeMmX = 0, pixelSizeMmY = 0;  // 0 if absent
    std::string description, software;
    int bitsPerSample = 0, samplesPerPixel = 0;
    int compression = 0;                        // TIFF compression tag value
};

ImageFileFormat image_format_from_path(const std::string& path);

bool write_image(const std::string& path, const Image& img, const ImageWriteOptions& opt,
                 std::string* err = nullptr);
bool write_png_image(const std::string& path, const Image& img, const ImageWriteOptions& opt,
                     std::string* err = nullptr);
bool write_jpeg_image(const std::string& path, const Image& img, const ImageWriteOptions& opt,
                      std::string* err = nullptr);
bool write_tiff_image(const std::string& path, const Image& img, const ImageWriteOptions& opt,
                      std::string* err = nullptr);
// Encode into memory (used by tests and by callers that embed images).
bool encode_png(const Image& img, const ImageWriteOptions& opt, std::vector<uint8_t>& out,
                std::string* err = nullptr);
bool encode_tiff(const Image& img, const ImageWriteOptions& opt, std::vector<uint8_t>& out,
                 std::string* err = nullptr);

// Readers. The format is detected from the file content. PNG/JPEG are returned in their
// stored channel count (16-bit PNG gray -> Gray16; 16-bit colour PNG -> 8 bit).
bool read_image(const std::string& path, Image& out, ImageMeta* meta = nullptr,
                std::string* err = nullptr);
bool decode_tiff(const uint8_t* data, size_t size, Image& out, ImageMeta* meta = nullptr,
                 std::string* err = nullptr);

}  // namespace dicom
