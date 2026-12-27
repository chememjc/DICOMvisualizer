// jpeg_lossless.cpp - ITU-T T.81 lossless JPEG decoder (SOF3).
#include "jpeg_lossless.h"

#include <cstring>

namespace dicom {
namespace {

const int LUTBITS = 10;

struct HuffTable {
    bool defined = false;
    uint16_t lut[1 << LUTBITS];  // (len << 8) | sym, 0 = not in table
    int maxcode[18];
    int mincode[18];
    int valptr[18];
    uint8_t vals[256];
    int nvals = 0;

    bool build(const uint8_t* bits /*[1..16]*/, const uint8_t* v, int n) {
        std::memset(lut, 0, sizeof lut);
        nvals = n;
        std::memcpy(vals, v, n);
        int code = 0, k = 0;
        for (int l = 1; l <= 16; l++) {
            mincode[l] = code;
            valptr[l] = k;
            for (int i = 0; i < bits[l]; i++) {
                if (l <= LUTBITS) {
                    int first = code << (LUTBITS - l);
                    int cnt = 1 << (LUTBITS - l);
                    if (first + cnt > (1 << LUTBITS) || k >= n) return false;
                    for (int j = 0; j < cnt; j++) lut[first + j] = (uint16_t)((l << 8) | v[k]);
                }
                code++;
                k++;
            }
            if (code > (1 << l)) return false;
            maxcode[l] = bits[l] ? code - 1 : -1;
            code <<= 1;
        }
        maxcode[17] = 0x7FFFFFFF;
        defined = true;
        return true;
    }
};

struct BitReader {
    const uint8_t* p;
    const uint8_t* end;
    uint64_t acc = 0;
    int nb = 0;
    int pad = 0;  // virtual zero bytes appended after data end / marker
    bool marker = false;

    void reset(const uint8_t* start) {
        p = start;
        acc = 0;
        nb = 0;
        pad = 0;
        marker = false;
    }
    inline void refill() {
        while (nb <= 56) {
            uint32_t byte = 0;
            if (!marker && p < end) {
                byte = *p;
                if (byte == 0xFF) {
                    if (p + 1 < end && p[1] == 0x00) {
                        p += 2;
                    } else {
                        marker = true;
                        byte = 0;
                        pad++;
                    }
                } else {
                    p++;
                }
            } else {
                pad++;
            }
            acc = (acc << 8) | byte;
            nb += 8;
        }
    }
    bool underrun() const { return pad * 8 > nb; }
};

struct Component {
    int id = 0, h = 1, v = 1, tq = 0;
};

struct Decoder {
    const uint8_t* d;
    size_t n;
    HuffTable tables[4];
    Component comp[4];
    int ncomp = 0, w = 0, h = 0, prec = 0;
    int ri = 0;
    bool sofSeen = false;
    int scansDone = 0;
    bool done[4] = {false, false, false, false};
    std::string err;
    uint16_t* out = nullptr;

    bool fail(const char* m) {
        err = m;
        return false;
    }

    template <int PRED>
    bool decodeScan(BitReader& br, const int* ci, const HuffTable* const* ht, int ns, int pt) {
        const int S = ncomp;
        const int P = prec - pt;
        const int def = 1 << (P - 1);
        const size_t W = (size_t)w;
        long mcu = 0;       // MCUs decoded in the whole scan
        long intStart = 0;  // MCU index at which the current interval began
        int yStart = 0;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++, mcu++) {
                if (ri && mcu != 0 && (mcu % ri) == 0) {
                    if (br.underrun()) return fail("truncated entropy data");
                    // restart: find RSTn marker
                    const uint8_t* q = br.p;
                    const uint8_t* e = br.end;
                    while (q + 1 < e) {
                        if (q[0] == 0xFF && q[1] >= 0xD0 && q[1] <= 0xD7) break;
                        if (q[0] == 0xFF && q[1] != 0x00 && q[1] != 0xFF) return fail("missing restart marker");
                        q++;
                    }
                    if (q + 1 >= e) return fail("missing restart marker");
                    br.reset(q + 2);
                    intStart = mcu;
                    yStart = y;
                }
                for (int i = 0; i < ns; i++) {
                    if (br.nb < 32) br.refill();
                    const HuffTable& t = *ht[i];
                    unsigned e = t.lut[(br.acc >> (br.nb - LUTBITS)) & ((1u << LUTBITS) - 1)];
                    int sym;
                    if (e) {
                        br.nb -= (int)(e >> 8);
                        sym = (int)(e & 0xFF);
                    } else {
                        int l = LUTBITS + 1;
                        int code = 0;
                        for (; l <= 16; l++) {
                            code = (int)((br.acc >> (br.nb - l)) & ((1u << l) - 1));
                            if (code <= t.maxcode[l]) break;
                        }
                        if (l > 16) return fail("invalid Huffman code");
                        br.nb -= l;
                        sym = t.vals[t.valptr[l] + code - t.mincode[l]];
                    }
                    int diff;
                    if (sym == 0) {
                        diff = 0;
                    } else if (sym == 16) {
                        diff = 32768;
                    } else if (sym > 16) {
                        return fail("invalid SSSS");
                    } else {
                        int v = (int)((br.acc >> (br.nb - sym)) & ((1u << sym) - 1));
                        br.nb -= sym;
                        if (v < (1 << (sym - 1))) v -= (1 << sym) - 1;
                        diff = v;
                    }
                    uint16_t* cur = out + ((size_t)y * W + (size_t)x) * S + ci[i];
                    int pred;
                    if (mcu == intStart) {
                        pred = def;
                    } else if (y == yStart) {
                        pred = cur[-S];
                    } else if (x == 0) {
                        pred = cur[-(long)(W * S)];
                    } else {
                        int Ra = cur[-S];
                        int Rb = cur[-(long)(W * S)];
                        int Rc = cur[-(long)(W * S) - S];
                        if (PRED == 1) pred = Ra;
                        else if (PRED == 2) pred = Rb;
                        else if (PRED == 3) pred = Rc;
                        else if (PRED == 4) pred = Ra + Rb - Rc;
                        else if (PRED == 5) pred = Ra + ((Rb - Rc) >> 1);
                        else if (PRED == 6) pred = Rb + ((Ra - Rc) >> 1);
                        else pred = (Ra + Rb) >> 1;
                    }
                    *cur = (uint16_t)((pred + diff) & 0xFFFF);
                }
            }
        }
        if (br.underrun()) return fail("truncated entropy data");
        return true;
    }

    bool parse(std::vector<uint16_t>& outv) {
        const uint8_t* p = d;
        const uint8_t* end = d + n;
        // find SOI
        while (p + 1 < end && !(p[0] == 0xFF && p[1] == 0xD8)) p++;
        if (p + 1 >= end) return fail("no SOI marker");
        p += 2;
        for (;;) {
            // next marker
            while (p < end && *p != 0xFF) p++;
            while (p < end && *p == 0xFF) p++;
            if (p >= end) return fail("unexpected end of data (no EOI)");
            int m = *p++;
            if (m == 0x00) continue;
            if (m == 0xD9) break;  // EOI
            if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) continue;
            if (p + 2 > end) return fail("truncated marker");
            int len = (p[0] << 8) | p[1];
            if (len < 2 || p + len > end) return fail("bad marker length");
            const uint8_t* s = p + 2;
            const uint8_t* se = p + len;
            if (m == 0xC3) {
                if (sofSeen) return fail("multiple SOF");
                if (se - s < 6) return fail("bad SOF");
                prec = s[0];
                h = (s[1] << 8) | s[2];
                w = (s[3] << 8) | s[4];
                ncomp = s[5];
                if (prec < 2 || prec > 16) return fail("unsupported precision");
                if (h == 0) return fail("zero height (DNL) unsupported");
                if (w == 0) return fail("zero width");
                if (ncomp < 1 || ncomp > 4) return fail("unsupported component count");
                if (se - s < 6 + 3 * ncomp) return fail("bad SOF length");
                for (int i = 0; i < ncomp; i++) {
                    comp[i].id = s[6 + 3 * i];
                    comp[i].h = s[7 + 3 * i] >> 4;
                    comp[i].v = s[7 + 3 * i] & 15;
                    comp[i].tq = s[8 + 3 * i];
                    if (comp[i].h != 1 || comp[i].v != 1) return fail("subsampled components unsupported");
                }
                if ((size_t)w * h * ncomp > ((size_t)1 << 31)) return fail("image too large");
                outv.assign((size_t)w * h * ncomp, 0);
                out = outv.data();
                sofSeen = true;
            } else if ((m >= 0xC0 && m <= 0xCF) && m != 0xC4 && m != 0xC8 && m != 0xCC) {
                return fail("not a lossless (SOF3) JPEG");
            } else if (m == 0xC4) {
                while (s < se) {
                    if (se - s < 17) return fail("bad DHT");
                    int tc = s[0] >> 4, th = s[0] & 15;
                    uint8_t bits[17];
                    bits[0] = 0;
                    int total = 0;
                    for (int i = 1; i <= 16; i++) {
                        bits[i] = s[i];
                        total += bits[i];
                    }
                    s += 17;
                    if (total > 256 || se - s < total) return fail("bad DHT counts");
                    if (tc == 0 && th < 4) {
                        if (!tables[th].build(bits, s, total)) return fail("bad Huffman table");
                    }
                    s += total;
                }
            } else if (m == 0xDD) {
                if (se - s < 2) return fail("bad DRI");
                ri = (s[0] << 8) | s[1];
            } else if (m == 0xDA) {
                if (!sofSeen) return fail("SOS before SOF");
                if (se - s < 1) return fail("bad SOS");
                int ns = s[0];
                if (ns < 1 || ns > 4 || se - s < 1 + 2 * ns + 3) return fail("bad SOS");
                int ci[4];
                const HuffTable* ht[4];
                for (int i = 0; i < ns; i++) {
                    int cs = s[1 + 2 * i];
                    int td = s[2 + 2 * i] >> 4;
                    int idx = -1;
                    for (int c = 0; c < ncomp; c++)
                        if (comp[c].id == cs) idx = c;
                    if (idx < 0) return fail("SOS references unknown component");
                    if (td > 3 || !tables[td].defined) return fail("SOS references undefined Huffman table");
                    ci[i] = idx;
                    ht[i] = &tables[td];
                }
                int pred = s[1 + 2 * ns];
                int pt = s[3 + 2 * ns] & 15;
                if (pred < 1 || pred > 7) return fail("unsupported predictor");
                if (pt >= prec) return fail("bad point transform");
                if (ns != ncomp && ns != 1) return fail("unsupported scan structure");
                for (int i = 0; i < ns; i++) {
                    if (done[ci[i]]) return fail("component decoded twice");
                    done[ci[i]] = true;
                }
                BitReader br;
                br.end = end;
                br.reset(se);
                bool ok = false;
                switch (pred) {
                    case 1: ok = decodeScan<1>(br, ci, ht, ns, pt); break;
                    case 2: ok = decodeScan<2>(br, ci, ht, ns, pt); break;
                    case 3: ok = decodeScan<3>(br, ci, ht, ns, pt); break;
                    case 4: ok = decodeScan<4>(br, ci, ht, ns, pt); break;
                    case 5: ok = decodeScan<5>(br, ci, ht, ns, pt); break;
                    case 6: ok = decodeScan<6>(br, ci, ht, ns, pt); break;
                    default: ok = decodeScan<7>(br, ci, ht, ns, pt); break;
                }
                if (!ok) return false;
                if (pt) {
                    size_t total = (size_t)w * h;
                    for (int i = 0; i < ns; i++) {
                        uint16_t* q = out + ci[i];
                        for (size_t k = 0; k < total; k++) q[k * ncomp] = (uint16_t)(q[k * ncomp] << pt);
                    }
                }
                scansDone++;
                p = br.p;
                continue;
            }
            p += len;
        }
        if (!sofSeen) return fail("no SOF3 frame");
        for (int c = 0; c < ncomp; c++)
            if (!done[c]) return fail("missing scan for a component");
        return true;
    }
};

}  // namespace

bool jpeg_lossless_decode(const uint8_t* data, size_t n, std::vector<uint16_t>& out, int& w, int& h,
                          int& comps, int& prec, std::string* err) {
    Decoder D;
    D.d = data;
    D.n = n;
    bool ok = D.parse(out);
    if (!ok) {
        if (err) *err = "jpeg lossless: " + D.err;
        return false;
    }
    w = D.w;
    h = D.h;
    comps = D.ncomp;
    prec = D.prec;
    return true;
}

}  // namespace dicom
