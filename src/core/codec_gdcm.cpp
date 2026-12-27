// codec_gdcm.cpp - GDCM based decoding (JPEG 2000, JPEG-LS, 12-bit extended JPEG and any
// other syntax without a built-in decoder; also used to cross-check the built-in decoders).
#include <gdcmImage.h>
#include <gdcmImageReader.h>
#include <gdcmPhotometricInterpretation.h>
#include <gdcmPixelFormat.h>
#include <gdcmTrace.h>

#include <cstring>
#include <string>

#include "codec.h"
#include "codec_internal.h"

namespace dicom {

bool gdcm_decode_samples(const std::string& path, GdcmSamples& o, std::string* err) {
    // GDCM prints warnings (and some errors) to stderr; failures are reported through err.
    static const bool quiet = [] {
        gdcm::Trace::SetDebug(false);
        gdcm::Trace::SetWarning(false);
        gdcm::Trace::SetError(false);
        return true;
    }();
    (void)quiet;
    // GDCM asserts (aborts the process) while reading sub-byte BitsAllocated (1-bit
    // bitmaps), so check the header with the built-in parser first.
    {
        DicomFile h;
        if (h.load(path, true)) {
            int ba = h.intval(dcm::BitsAllocated, 16);
            if (ba <= 0 || ba % 8 != 0) {
                if (err) *err = "unsupported BitsAllocated " + std::to_string(ba);
                return false;
            }
        }
    }
    gdcm::ImageReader reader;
    reader.SetFileName(path.c_str());
    if (!reader.Read()) {
        if (err) *err = "GDCM failed to read the file";
        return false;
    }
    const gdcm::Image& img = reader.GetImage();
    o.cols = (int)img.GetDimension(0);
    o.rows = (int)img.GetDimension(1);
    o.frames = img.GetNumberOfDimensions() > 2 ? (int)img.GetDimension(2) : 1;
    if (o.frames < 1) o.frames = 1;
    gdcm::PixelFormat pf = img.GetPixelFormat();
    o.spp = (int)pf.GetSamplesPerPixel();
    const char* pis = gdcm::PhotometricInterpretation::GetPIString(img.GetPhotometricInterpretation());
    o.photometric = pis ? pis : "";
    while (!o.photometric.empty() && o.photometric.back() == ' ') o.photometric.pop_back();
    o.slope = img.GetSlope();
    o.intercept = img.GetIntercept();
    std::vector<char> buf(img.GetBufferLength());
    if (!img.GetBuffer(buf.data())) {
        if (err) *err = "GDCM failed to decode pixel data";
        return false;
    }
    size_t npix = (size_t)o.rows * o.cols * o.frames;
    size_t nsamp = npix * o.spp;
    gdcm::PixelFormat::ScalarType st = pf.GetScalarType();
    size_t bps;
    switch (st) {
        case gdcm::PixelFormat::UINT8:
        case gdcm::PixelFormat::INT8: bps = 1; break;
        case gdcm::PixelFormat::UINT16:
        case gdcm::PixelFormat::INT16: bps = 2; break;
        case gdcm::PixelFormat::UINT32:
        case gdcm::PixelFormat::INT32:
        case gdcm::PixelFormat::FLOAT32: bps = 4; break;
        case gdcm::PixelFormat::FLOAT64: bps = 8; break;
        default:
            if (err) *err = "GDCM: unsupported pixel format";
            return false;
    }
    if (buf.size() < nsamp * bps) {
        if (err) *err = "GDCM buffer shorter than expected";
        return false;
    }
    o.isFloat = (st == gdcm::PixelFormat::FLOAT32 || st == gdcm::PixelFormat::FLOAT64);
    bool planar = img.GetPlanarConfiguration() == 1 && o.spp > 1;
    o.v.assign(nsamp, 0.f);
    const char* b = buf.data();
    size_t framePix = (size_t)o.rows * o.cols;
    for (size_t k = 0; k < nsamp; k++) {
        double v = 0;
        switch (st) {
            case gdcm::PixelFormat::UINT8: v = (uint8_t)b[k]; break;
            case gdcm::PixelFormat::INT8: v = (int8_t)b[k]; break;
            case gdcm::PixelFormat::UINT16: { uint16_t t; std::memcpy(&t, b + 2 * k, 2); v = t; break; }
            case gdcm::PixelFormat::INT16: { int16_t t; std::memcpy(&t, b + 2 * k, 2); v = t; break; }
            case gdcm::PixelFormat::UINT32: { uint32_t t; std::memcpy(&t, b + 4 * k, 4); v = t; break; }
            case gdcm::PixelFormat::INT32: { int32_t t; std::memcpy(&t, b + 4 * k, 4); v = t; break; }
            case gdcm::PixelFormat::FLOAT32: { float t; std::memcpy(&t, b + 4 * k, 4); v = t; break; }
            default: { double t; std::memcpy(&t, b + 8 * k, 8); v = t; break; }
        }
        size_t dst = k;
        if (planar) {
            // planar per frame: [frame][sample][pixel] -> interleaved [frame][pixel][sample]
            size_t fsz = framePix * o.spp;
            size_t fr = k / fsz, rem = k % fsz;
            size_t s = rem / framePix, p = rem % framePix;
            dst = fr * fsz + p * o.spp + s;
        }
        o.v[dst] = (float)v;
    }
    return true;
}

}  // namespace dicom
