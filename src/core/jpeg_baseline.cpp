// jpeg_baseline.cpp - stb_image based baseline JPEG decoder (static, JPEG only).
#include "jpeg_baseline.h"

#include <cstring>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include "stb/stb_image.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace dicom {

// Rename the three frame components to 'R','G','B' (in SOF and every SOS) so that
// stb_image skips its YCbCr to RGB transform. Returns false if the stream is not a
// plain three-component frame (then it is decoded unchanged).
static bool mark_components_rgb(std::vector<uint8_t>& s) {
    size_t i = 2;
    uint8_t ids[3] = {0, 0, 0};
    bool haveSof = false, patched = false;
    while (i + 4 <= s.size()) {
        if (s[i] != 0xFF) return false;
        uint8_t m = s[i + 1];
        if (m == 0xFF) { i++; continue; }
        if (m == 0xD8 || (m >= 0xD0 && m <= 0xD7) || m == 0x01) { i += 2; continue; }
        if (m == 0xD9) break;
        size_t len = ((size_t)s[i + 2] << 8) | s[i + 3];
        if (len < 2 || i + 2 + len > s.size()) return false;
        if (m == 0xC0 || m == 0xC1 || m == 0xC2) {
            if (len < 8 + 9 || s[i + 9] != 3) return false;
            for (int k = 0; k < 3; k++) {
                ids[k] = s[i + 10 + 3 * k];
                s[i + 10 + 3 * k] = (uint8_t)"RGB"[k];
            }
            haveSof = true;
        } else if (m == 0xDA) {
            if (!haveSof || len < 3) return false;
            int ns = s[i + 4];
            if (len < (size_t)(6 + 2 * ns)) return false;
            for (int k = 0; k < ns; k++) {
                uint8_t& c = s[i + 5 + 2 * k];
                for (int q = 0; q < 3; q++)
                    if (c == ids[q]) { c = (uint8_t)"RGB"[q]; break; }
            }
            patched = true;
            // skip the entropy-coded segment up to the next marker
            i += 2 + len;
            while (i + 1 < s.size() && !(s[i] == 0xFF && s[i + 1] != 0x00 && !(s[i + 1] >= 0xD0 && s[i + 1] <= 0xD7)))
                i++;
            continue;
        }
        i += 2 + len;
    }
    return patched;
}

bool jpeg_baseline_decode_luma(const uint8_t* data, size_t n, std::vector<uint8_t>& out, int& w, int& h,
                               int& comps, std::string* err, bool rgbComponents) {
    w = h = comps = 0;
    if (!data || n < 4 || n > 0x7FFFFFFF) {
        if (err) *err = "JPEG baseline: empty or oversized codestream";
        return false;
    }
    // Reject SOF1 with 12-bit precision early with a clear message (stb only does 8 bit).
    for (size_t i = 2; i + 4 < n; i++) {
        if (data[i] != 0xFF) continue;
        uint8_t m = data[i + 1];
        if (m == 0xC0 || m == 0xC1 || m == 0xC2) {
            if (data[i + 4] != 8) {
                if (err) *err = "JPEG: only 8-bit precision is supported by the built-in baseline decoder";
                return false;
            }
            break;
        }
        if (m == 0xC3) {
            if (err) *err = "JPEG: lossless codestream in a baseline transfer syntax";
            return false;
        }
        if (m >= 0xD0 && m <= 0xD9) continue;
        if (m == 0x00 || m == 0xFF) continue;
        if (i + 3 < n) i += 1 + (((size_t)data[i + 2] << 8) | data[i + 3]);
    }
    std::vector<uint8_t> patched;
    if (rgbComponents) {
        patched.assign(data, data + n);
        if (mark_components_rgb(patched)) data = patched.data();
    }
    int x = 0, y = 0, c = 0;
    unsigned char* px = stbi_load_from_memory(data, (int)n, &x, &y, &c, 1);
    if (!px) {
        if (err) *err = std::string("JPEG baseline decode failed: ") + stbi_failure_reason();
        return false;
    }
    w = x;
    h = y;
    comps = c;
    out.assign(px, px + (size_t)x * y);
    stbi_image_free(px);
    return true;
}

}  // namespace dicom
