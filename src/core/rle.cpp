// rle.cpp - DICOM RLE Lossless decoder.
#include "rle.h"

#include <cstring>

namespace dicom {

static uint32_t le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

bool rle_decode_segment(const uint8_t* src, size_t n, uint8_t* dst, size_t want) {
    size_t i = 0, o = 0;
    while (o < want && i < n) {
        int8_t h = (int8_t)src[i++];
        if (h >= 0) {
            size_t cnt = (size_t)h + 1;
            if (i + cnt > n) cnt = n - i;  // truncated literal run: copy what is there
            if (o + cnt > want) cnt = want - o;
            std::memcpy(dst + o, src + i, cnt);
            o += cnt;
            i += (size_t)h + 1;
        } else if (h != -128) {
            size_t cnt = (size_t)(1 - h);
            if (i >= n) break;
            uint8_t v = src[i++];
            if (o + cnt > want) cnt = want - o;
            std::memset(dst + o, v, cnt);
            o += cnt;
        }
        // -128: no operation
    }
    if (o < want) {
        std::memset(dst + o, 0, want - o);
        return false;
    }
    return true;
}

bool rle_decode_frame(const uint8_t* data, size_t n, int rows, int cols, int spp, int bitsAllocated,
                      std::vector<uint8_t>& out, std::string* err) {
    auto fail = [&](const char* m) {
        if (err) *err = std::string("RLE: ") + m;
        return false;
    };
    if (bitsAllocated != 8 && bitsAllocated != 16 && bitsAllocated != 32) return fail("unsupported BitsAllocated");
    if (spp != 1 && spp != 3) return fail("unsupported SamplesPerPixel");
    if (rows <= 0 || cols <= 0) return fail("bad image size");
    if (n < 64) return fail("frame shorter than the 64-byte header");
    int bytes = bitsAllocated / 8;
    uint32_t nseg = le32(data);
    if (nseg != (uint32_t)(spp * bytes)) return fail("segment count does not match SamplesPerPixel x bytes");
    if (nseg > 15) return fail("too many segments");
    uint32_t off[16];
    for (uint32_t s = 0; s < nseg; s++) off[s] = le32(data + 4 + 4 * s);
    size_t npix = (size_t)rows * cols;
    out.assign(npix * spp * bytes, 0);
    std::vector<uint8_t> seg(npix);
    bool ok = true;
    for (uint32_t s = 0; s < nseg; s++) {
        size_t beg = off[s];
        size_t end = (s + 1 < nseg) ? off[s + 1] : n;
        if (beg < 64 || beg > n || end > n || end < beg) return fail("bad segment offset");
        if (!rle_decode_segment(data + beg, end - beg, seg.data(), npix)) ok = false;
        // segment order: sample 0 MSB..LSB, sample 1 MSB..LSB, ...
        int sample = (int)s / bytes;
        int byteFromMsb = (int)s % bytes;
        int leByte = bytes - 1 - byteFromMsb;
        uint8_t* o = out.data() + (size_t)sample * bytes + leByte;
        size_t stride = (size_t)spp * bytes;
        for (size_t p = 0; p < npix; p++) o[p * stride] = seg[p];
    }
    if (!ok) return fail("segment shorter than the image (corrupt data)");
    return true;
}

}  // namespace dicom
