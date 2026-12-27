// dicom.cpp - DICOM Part-10 parser.
#include "dicom.h"

#include <zlib.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ostream>
#include <sstream>
#include <unordered_map>

namespace dicom {

namespace ts {
const char* const ImplicitLE = "1.2.840.10008.1.2";
const char* const ExplicitLE = "1.2.840.10008.1.2.1";
const char* const DeflatedExplicitLE = "1.2.840.10008.1.2.1.99";
const char* const ExplicitBE = "1.2.840.10008.1.2.2";
const char* const JPEGLosslessSV1 = "1.2.840.10008.1.2.4.70";
const char* const JPEGLossless = "1.2.840.10008.1.2.4.57";
const char* const RLELossless = "1.2.840.10008.1.2.5";
const char* const JPEGBaseline = "1.2.840.10008.1.2.4.50";
const char* const JPEGExtended = "1.2.840.10008.1.2.4.51";
const char* const JPEGLSLossless = "1.2.840.10008.1.2.4.80";
const char* const JPEGLSNearLossless = "1.2.840.10008.1.2.4.81";
const char* const JPEG2000Lossless = "1.2.840.10008.1.2.4.90";
const char* const JPEG2000 = "1.2.840.10008.1.2.4.91";
}  // namespace ts

std::string transfer_syntax_name(const std::string& uid) {
    static const struct {
        const char* uid;
        const char* name;
    } names[] = {
        {"1.2.840.10008.1.2", "ImplLE"},
        {"1.2.840.10008.1.2.1", "ExplLE"},
        {"1.2.840.10008.1.2.1.99", "Deflate"},
        {"1.2.840.10008.1.2.2", "ExplBE"},
        {"1.2.840.10008.1.2.4.50", "JPEG-Base"},
        {"1.2.840.10008.1.2.4.51", "JPEG-Ext"},
        {"1.2.840.10008.1.2.4.57", "JPEG-LL"},
        {"1.2.840.10008.1.2.4.70", "JPEG-LL-SV1"},
        {"1.2.840.10008.1.2.4.80", "JPEG-LS"},
        {"1.2.840.10008.1.2.4.81", "JPEG-LS-NL"},
        {"1.2.840.10008.1.2.4.90", "J2K-LL"},
        {"1.2.840.10008.1.2.4.91", "J2K"},
        {"1.2.840.10008.1.2.4.92", "J2K-MC-LL"},
        {"1.2.840.10008.1.2.4.93", "J2K-MC"},
        {"1.2.840.10008.1.2.4.201", "HTJ2K-LL"},
        {"1.2.840.10008.1.2.4.202", "HTJ2K-RPCL"},
        {"1.2.840.10008.1.2.4.203", "HTJ2K"},
        {"1.2.840.10008.1.2.4.100", "MPEG2"},
        {"1.2.840.10008.1.2.4.102", "MPEG4"},
        {"1.2.840.10008.1.2.4.110", "MPEG4"},
        {"1.2.840.10008.1.2.5", "RLE"},
    };
    for (const auto& n : names)
        if (uid == n.uid) return n.name;
    return uid;
}

// ------------------------------------------------------------------ dictionary
static const DicomDictEntry kDict[] = {
#include "dicom_dict.inc"
};

const DicomDictEntry* dicom_dict_lookup(Tag t) {
    static const std::unordered_map<Tag, const DicomDictEntry*> map = [] {
        std::unordered_map<Tag, const DicomDictEntry*> m;
        for (const auto& e : kDict) m[e.tag] = &e;
        return m;
    }();
    auto it = map.find(t);
    return it == map.end() ? nullptr : it->second;
}

std::string dicom_tag_name(Tag t) {
    const DicomDictEntry* e = dicom_dict_lookup(t);
    if (e) return e->name;
    unsigned g = t >> 16, el = t & 0xFFFF;
    if (g & 1) return (el <= 0xFF && el >= 0x10) ? "PrivateCreator" : "PrivateTag";
    if (el == 0) return "GroupLength";
    return "UnknownTag";
}

std::string dicom_tag_string(Tag t) {
    char b[16];
    std::snprintf(b, sizeof b, "(%04X,%04X)", (unsigned)(t >> 16), (unsigned)(t & 0xFFFF));
    return b;
}

bool dicom_is_phi_tag(Tag t) {
    unsigned g = t >> 16;
    if (g == 0x0010) {
        switch (t) {
            case MKTAG(0x0010, 0x0040):  // sex
            case MKTAG(0x0010, 0x1010):  // age
            case MKTAG(0x0010, 0x1020):  // size
            case MKTAG(0x0010, 0x1030):  // weight
                return false;
            default:
                return true;
        }
    }
    if (g == 0x0032 || g == 0x0038) return true;  // study/visit (requesting physician, admission)
    switch (t) {
        case MKTAG(0x0008, 0x0012):  // instance creation date
        case MKTAG(0x0008, 0x0020):  // study date
        case MKTAG(0x0008, 0x0021):  // series date
        case MKTAG(0x0008, 0x0022):  // acquisition date
        case MKTAG(0x0008, 0x0023):  // content date
        case MKTAG(0x0008, 0x002A):  // acquisition date time
        case MKTAG(0x0008, 0x0050):  // accession
        case MKTAG(0x0008, 0x0080):  // institution
        case MKTAG(0x0008, 0x0081):  // institution address
        case MKTAG(0x0008, 0x0090):  // referring physician
        case MKTAG(0x0008, 0x0092):  // referring physician address
        case MKTAG(0x0008, 0x0094):  // referring physician phone
        case MKTAG(0x0008, 0x1010):  // station
        case MKTAG(0x0008, 0x1040):  // department
        case MKTAG(0x0008, 0x1048):  // physicians of record
        case MKTAG(0x0008, 0x1050):  // performing physician
        case MKTAG(0x0008, 0x1060):  // reading physician
        case MKTAG(0x0008, 0x1070):  // operators
        case MKTAG(0x0008, 0x1080):  // admitting diagnoses
        case MKTAG(0x0018, 0x1000):  // device serial number
        case MKTAG(0x0018, 0x1012):  // date of secondary capture
        case MKTAG(0x0020, 0x0010):  // study ID
        case MKTAG(0x0002, 0x0016):  // source application entity title
        case MKTAG(0x0008, 0x0054):  // retrieve AE title
        case MKTAG(0x0008, 0x0082):  // institution code sequence
        case MKTAG(0x0020, 0x4000):  // image comments (free text)
        case MKTAG(0x0040, 0x0001):  // scheduled station AE title
        case MKTAG(0x0040, 0x0002):  // scheduled procedure step start date
        case MKTAG(0x0040, 0x0009):  // scheduled procedure step ID
        case MKTAG(0x0040, 0x0010):  // scheduled station name
        case MKTAG(0x0040, 0x0011):  // scheduled procedure step location
        case MKTAG(0x0040, 0x0241):  // performed station AE title
        case MKTAG(0x0040, 0x0242):  // performed station name
        case MKTAG(0x0040, 0x0243):  // performed location
        case MKTAG(0x0040, 0x0280):  // comments on performed procedure step
        case MKTAG(0x0040, 0x0006):  // scheduled performing physician
        case MKTAG(0x0040, 0x0244):  // performed procedure step start date
        case MKTAG(0x0040, 0x0250):  // performed procedure step end date
        case MKTAG(0x0040, 0x0253):  // performed procedure step ID
        case MKTAG(0x0040, 0x1001):  // requested procedure ID
        case MKTAG(0x0040, 0x2016):  // placer order number
        case MKTAG(0x0040, 0x2017):  // filler order number
        case MKTAG(0x0040, 0xA123):  // person name
        case MKTAG(0x0040, 0xA160):  // text value (SR / KO content)
        case MKTAG(0x0040, 0xA027):  // verifying organization
        case MKTAG(0x0070, 0x0082):  // presentation creation date
        case MKTAG(0x0070, 0x0084):  // content creator name
            return true;
        default:
            return false;
    }
}

bool dicom_is_phi_element(const DicomElement& e) {
    if (dicom_is_phi_tag(e.tag)) return true;
    if ((e.tag >> 16) & 1) return true;  // private tags may hold anything
    // names, dates and free text (comments, report text) may identify the patient
    if (e.vr == "PN" || e.vr == "DA" || e.vr == "DT" || e.vr == "LT" || e.vr == "UT") return true;
    const DicomDictEntry* d = dicom_dict_lookup(e.tag);
    if (d) {
        std::string vr = d->vr;
        if (vr == "PN" || vr == "DA" || vr == "DT" || vr == "LT" || vr == "UT") return true;
    } else if (e.vr == "UN") {
        return true;  // implicit VR element unknown to the dictionary: content unknown
    }
    return false;
}

// ------------------------------------------------------------------ value decode
static int binary_vr_size(const std::string& vr) {
    if (vr == "US" || vr == "SS") return 2;
    if (vr == "UL" || vr == "SL" || vr == "FL") return 4;
    if (vr == "FD") return 8;
    return 0;
}

static uint16_t ld16(const uint8_t* p, bool be) {
    return be ? uint16_t((p[0] << 8) | p[1]) : uint16_t((p[1] << 8) | p[0]);
}
static uint32_t ld32(const uint8_t* p, bool be) {
    return be ? (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]
              : (uint32_t(p[3]) << 24) | (uint32_t(p[2]) << 16) | (uint32_t(p[1]) << 8) | p[0];
}
static uint64_t ld64(const uint8_t* p, bool be) {
    uint64_t a = ld32(p, be), b = ld32(p + 4, be);
    return be ? (a << 32) | b : (b << 32) | a;
}

std::vector<double> dicom_element_numbers(const DicomElement& e) {
    std::vector<double> r;
    int sz = binary_vr_size(e.vr);
    if (sz) {
        size_t n = e.raw.size() / sz;
        r.reserve(n);
        const uint8_t* p = e.raw.data();
        for (size_t i = 0; i < n; i++, p += sz) {
            if (e.vr == "US") r.push_back(ld16(p, e.bigEndian));
            else if (e.vr == "SS") r.push_back((int16_t)ld16(p, e.bigEndian));
            else if (e.vr == "UL") r.push_back(ld32(p, e.bigEndian));
            else if (e.vr == "SL") r.push_back((int32_t)ld32(p, e.bigEndian));
            else if (e.vr == "FL") {
                uint32_t u = ld32(p, e.bigEndian);
                float f;
                std::memcpy(&f, &u, 4);
                r.push_back(f);
            } else {
                uint64_t u = ld64(p, e.bigEndian);
                double d;
                std::memcpy(&d, &u, 8);
                r.push_back(d);
            }
        }
        return r;
    }
    if (e.vr == "DS" || e.vr == "IS") {
        std::string s(e.raw.begin(), e.raw.end());
        size_t pos = 0;
        while (pos <= s.size()) {
            size_t q = s.find('\\', pos);
            if (q == std::string::npos) q = s.size();
            std::string tok = s.substr(pos, q - pos);
            size_t a = tok.find_first_not_of(" \t\r\n");
            size_t b = tok.find_last_not_of(" \t\r\n");
            if (a != std::string::npos) {
                tok = tok.substr(a, b - a + 1);
                // strip trailing NUL
                while (!tok.empty() && tok.back() == '\0') tok.pop_back();
                char* endp = nullptr;
                double v = std::strtod(tok.c_str(), &endp);
                if (endp != tok.c_str()) r.push_back(v);
            }
            pos = q + 1;
        }
    }
    return r;
}

static std::string fmt_num(double v, bool integral) {
    char b[64];
    if (integral) std::snprintf(b, sizeof b, "%lld", (long long)v);
    else std::snprintf(b, sizeof b, "%.10g", v);
    return b;
}

std::string dicom_element_string(const DicomElement& e) {
    if (e.isSequence) return std::string();
    int sz = binary_vr_size(e.vr);
    if (sz) {
        std::vector<double> v = dicom_element_numbers(e);
        bool integral = !(e.vr == "FL" || e.vr == "FD");
        std::string s;
        for (size_t i = 0; i < v.size(); i++) {
            if (i) s += '\\';
            s += fmt_num(v[i], integral);
        }
        return s;
    }
    if (e.vr == "OB" || e.vr == "OW" || e.vr == "OF" || e.vr == "OD" || e.vr == "OL" || e.vr == "AT")
        return std::string();
    std::string s(e.raw.begin(), e.raw.end());
    while (!s.empty() && (s.back() == ' ' || s.back() == '\0')) s.pop_back();
    if (e.vr != "LT" && e.vr != "ST" && e.vr != "UT") {
        size_t a = s.find_first_not_of(' ');
        s = (a == std::string::npos) ? std::string() : s.substr(a);
    }
    return s;
}

const DicomElement* DicomDataset::find(Tag t) const {
    auto it = std::lower_bound(elems.begin(), elems.end(), t,
                               [](const DicomElement& e, Tag v) { return e.tag < v; });
    if (it != elems.end() && it->tag == t) return &*it;
    return nullptr;
}

std::string DicomDataset::str(Tag t, const std::string& def) const {
    const DicomElement* e = find(t);
    return e ? dicom_element_string(*e) : def;
}

std::vector<std::string> DicomDataset::strs(Tag t) const {
    std::vector<std::string> r;
    std::string s = str(t);
    if (s.empty() && !find(t)) return r;
    size_t pos = 0;
    for (;;) {
        size_t q = s.find('\\', pos);
        if (q == std::string::npos) { r.push_back(s.substr(pos)); break; }
        r.push_back(s.substr(pos, q - pos));
        pos = q + 1;
    }
    return r;
}

std::vector<double> DicomDataset::nums(Tag t) const {
    const DicomElement* e = find(t);
    return e ? dicom_element_numbers(*e) : std::vector<double>();
}

double DicomDataset::num(Tag t, size_t idx, double def) const {
    std::vector<double> v = nums(t);
    return idx < v.size() ? v[idx] : def;
}

int DicomDataset::intval(Tag t, int def) const {
    std::vector<double> v = nums(t);
    return v.empty() ? def : (int)v[0];
}

const DicomDataset* DicomDataset::seqItem(Tag t, size_t idx) const {
    const DicomElement* e = find(t);
    if (!e || !e->isSequence || idx >= e->items.size()) return nullptr;
    return &e->items[idx];
}

const DicomElement* DicomDataset::findDeep(Tag t) const {
    if (const DicomElement* e = find(t)) return e;
    for (const auto& el : elems)
        if (el.isSequence)
            for (const auto& it : el.items)
                if (const DicomElement* r = it.findDeep(t)) return r;
    return nullptr;
}

// ------------------------------------------------------------------ parser
namespace {

struct Trunc {};
struct Bad {
    std::string msg;
};

const uint32_t UNDEF = 0xFFFFFFFFu;

bool is_long_vr(const std::string& vr) {
    return vr == "OB" || vr == "OD" || vr == "OF" || vr == "OL" || vr == "OV" || vr == "OW" ||
           vr == "SQ" || vr == "UN" || vr == "UC" || vr == "UR" || vr == "UT" || vr == "SV" ||
           vr == "UV";
}

struct Parser {
    const uint8_t* b = nullptr;
    size_t n = 0;
    bool partial = false;
    bool stop = false;
    bool stopped = false;
    bool pixFound = false, pixEnc = false;
    size_t pixOff = 0, pixLen = 0;
    std::vector<std::pair<size_t, size_t>> frags;
    std::vector<uint32_t> bot;

    void need(size_t pos, size_t len, size_t end) const {
        if (pos + len > end || pos + len < pos) {
            if (end == n && partial) throw Trunc();
            throw Bad{"truncated data"};
        }
    }

    size_t parseFragments(size_t pos, size_t end, bool be, std::vector<std::pair<size_t, size_t>>& fr,
                          std::vector<uint32_t>& bt) {
        bool first = true;
        for (;;) {
            need(pos, 8, end);
            unsigned g = ld16(b + pos, be), e = ld16(b + pos + 2, be);
            uint32_t len = ld32(b + pos + 4, be);
            pos += 8;
            if (g == 0xFFFE && e == 0xE0DD) break;
            if (g != 0xFFFE || e != 0xE000) throw Bad{"bad fragment item"};
            need(pos, len, end);
            if (first) {
                for (size_t i = 0; i + 4 <= len; i += 4) bt.push_back(ld32(b + pos + i, be));
            } else {
                fr.push_back({pos, len});
            }
            first = false;
            pos += len;
        }
        return pos;
    }

    size_t parseItems(size_t pos, size_t end, bool expl, bool be, DicomElement& el, uint32_t len,
                      int depth) {
        size_t seqEnd = end;
        if (len != UNDEF) {
            need(pos, len, end);
            seqEnd = pos + len;
        }
        for (;;) {
            if (len != UNDEF && pos >= seqEnd) break;
            if (len == UNDEF && pos >= end) {
                if (partial) throw Trunc();
                break;
            }
            need(pos, 8, seqEnd);
            unsigned g = ld16(b + pos, be), e = ld16(b + pos + 2, be);
            uint32_t ilen = ld32(b + pos + 4, be);
            pos += 8;
            if (g == 0xFFFE && e == 0xE0DD) break;
            if (g != 0xFFFE || e != 0xE000) throw Bad{"bad sequence item tag"};
            DicomDataset sub;
            sub.bigEndian = be;
            if (ilen == UNDEF) {
                pos = parseDataset(pos, seqEnd, expl, be, sub, depth + 1, true, false);
            } else {
                need(pos, ilen, seqEnd);
                parseDataset(pos, pos + ilen, expl, be, sub, depth + 1, false, false);
                pos += ilen;
            }
            el.items.push_back(std::move(sub));
        }
        return pos;
    }

    size_t parseDataset(size_t pos, size_t end, bool expl, bool be, DicomDataset& ds, int depth,
                        bool undef, bool metaOnly) {
        ds.bigEndian = be;
        for (;;) {
            if (pos >= end) {
                if (undef && partial) throw Trunc();
                break;
            }
            need(pos, 4, end);
            unsigned g = ld16(b + pos, be), e = ld16(b + pos + 2, be);
            if (metaOnly && g != 0x0002) break;
            Tag tag = MKTAG(g, e);
            if (g == 0xFFFE) {
                need(pos, 8, end);
                if (e == 0xE00D) {
                    pos += 8;
                    if (undef) break;
                    continue;
                }
                if (e == 0xE0DD) break;
                throw Bad{"unexpected item tag in dataset"};
            }
            if (depth == 0 && tag == dcm::PixelData && stop) {
                stopped = true;
                break;
            }
            std::string vr;
            uint32_t len;
            size_t hdr;
            need(pos, 8, end);
            if (expl) {
                vr.assign((const char*)b + pos + 4, 2);
                if (!(vr[0] >= 'A' && vr[0] <= 'Z' && vr[1] >= 'A' && vr[1] <= 'Z'))
                    throw Bad{"invalid VR at offset " + std::to_string(pos)};
                if (is_long_vr(vr)) {
                    need(pos, 12, end);
                    len = ld32(b + pos + 8, be);
                    hdr = 12;
                } else {
                    len = ld16(b + pos + 6, be);
                    hdr = 8;
                }
            } else {
                len = ld32(b + pos + 4, be);
                hdr = 8;
                const DicomDictEntry* d = dicom_dict_lookup(tag);
                vr = d ? d->vr : "UN";
                if (!d && (g & 1) == 0 && e == 0) vr = "UL";
            }
            pos += hdr;
            DicomElement el;
            el.tag = tag;
            el.bigEndian = be;
            el.undefinedLength = (len == UNDEF);
            bool isSQ = (vr == "SQ");
            if (!isSQ && vr == "UN" && len == UNDEF) isSQ = true;
            if (!isSQ && vr == "UN" && len != UNDEF && len >= 8 && pos + 8 <= end && !expl) {
                if (ld16(b + pos, be) == 0xFFFE && ld16(b + pos + 2, be) == 0xE000) isSQ = true;
            }
            if (isSQ) {
                el.isSequence = true;
                el.vr = "SQ";
                bool itemExpl = expl, itemBe = be;
                if (vr == "UN") {  // undefined-length UN holds implicit VR LE content
                    itemExpl = false;
                    itemBe = false;
                }
                pos = parseItems(pos, end, itemExpl, itemBe, el, len, depth);
            } else if (len == UNDEF) {
                std::vector<std::pair<size_t, size_t>> fr;
                std::vector<uint32_t> bt;
                pos = parseFragments(pos, end, be, fr, bt);
                el.vr = vr;
                if (depth == 0 && tag == dcm::PixelData) {
                    pixFound = true;
                    pixEnc = true;
                    frags = std::move(fr);
                    bot = std::move(bt);
                } else {
                    for (auto& f : fr) el.raw.insert(el.raw.end(), b + f.first, b + f.first + f.second);
                }
            } else {
                need(pos, len, end);
                el.vr = vr;
                if (depth == 0 && tag == dcm::PixelData) {
                    pixFound = true;
                    pixEnc = false;
                    pixOff = pos;
                    pixLen = len;
                } else {
                    el.raw.assign(b + pos, b + pos + len);
                }
                pos += len;
            }
            ds.elems.push_back(std::move(el));
        }
        std::stable_sort(ds.elems.begin(), ds.elems.end(),
                         [](const DicomElement& a, const DicomElement& c) { return a.tag < c.tag; });
        return pos;
    }
};

// Inflate raw deflate data. If partial, an incomplete stream is accepted.
bool inflate_raw(const uint8_t* in, size_t n, bool partial, std::vector<uint8_t>& out) {
    z_stream zs;
    std::memset(&zs, 0, sizeof zs);
    if (inflateInit2(&zs, -15) != Z_OK) return false;
    zs.next_in = const_cast<uint8_t*>(in);
    zs.avail_in = (uInt)n;
    out.clear();
    size_t cap = n * 4 + 65536;
    out.resize(cap);
    size_t used = 0;
    int rc = Z_OK;
    for (;;) {
        if (used == out.size()) out.resize(out.size() * 2);
        zs.next_out = out.data() + used;
        zs.avail_out = (uInt)(out.size() - used);
        rc = inflate(&zs, Z_NO_FLUSH);
        used = out.size() - zs.avail_out;
        if (rc == Z_STREAM_END) break;
        if (rc == Z_BUF_ERROR && zs.avail_out == 0) continue;
        if (rc == Z_OK && zs.avail_out == 0) continue;
        if (rc == Z_OK || rc == Z_BUF_ERROR) {
            if (zs.avail_in == 0) break;
            continue;
        }
        break;
    }
    inflateEnd(&zs);
    out.resize(used);
    if (rc == Z_STREAM_END) return true;
    return partial && (rc == Z_OK || rc == Z_BUF_ERROR);
}

}  // namespace

static bool valid_vr(const uint8_t* p);

// status: 0 ok, 1 bad (err_ set), 2 truncated
bool DicomFile::parseBuffer(std::vector<uint8_t>&& buf, bool stop, bool partial, int& status) {
    elems.clear();
    buf_ = std::move(buf);
    pixelFound_ = encapsulated_ = pixelTagSeen_ = false;
    pixOff_ = pixLen_ = 0;
    frags_.clear();
    bot_.clear();
    status = 1;
    try {
        size_t pos = 0;
        if (buf_.size() >= 132 && std::memcmp(buf_.data() + 128, "DICM", 4) == 0) pos = 132;
        if (buf_.size() < pos + 8) {
            if (partial) throw Trunc();
            throw Bad{"file too small"};
        }
        Parser P;
        P.b = buf_.data();
        P.n = buf_.size();
        P.partial = partial;
        P.stop = stop;
        std::string tsuid;
        bool expl = true, be = false;
        unsigned g0 = ld16(buf_.data() + pos, false);
        if (g0 == 0x0002) {
            pos = P.parseDataset(pos, buf_.size(), true, false, *this, 0, false, true);
            tsuid = str(dcm::TransferSyntaxUID);
            if (tsuid == ts::ImplicitLE) expl = false;
            else if (tsuid == ts::ExplicitBE) be = true;
        } else {
            // No meta header: guess encoding.
            if (g0 == 0x0800) be = true;  // 0x0008 stored big endian
            const uint8_t* p = buf_.data() + pos;
            bool alpha = (p[4] >= 'A' && p[4] <= 'Z' && p[5] >= 'A' && p[5] <= 'Z');
            expl = alpha;
            if (!be && g0 != 0x0008 && g0 != 0x0010 && g0 != 0x0018 && g0 != 0x0020 && g0 != 0x0028)
                throw Bad{"not a DICOM file"};
        }
        bool deflated = (tsuid == ts::DeflatedExplicitLE);
        explicit_ = expl;
        if (deflated) {
            std::vector<uint8_t> inf;
            if (!inflate_raw(buf_.data() + pos, buf_.size() - pos, partial, inf))
                throw Bad{"inflate failed"};
            buf_ = std::move(inf);
            pos = 0;
            P.b = buf_.data();
            P.n = buf_.size();
        }
        // Some writers declare an explicit VR syntax but store the data set in implicit VR
        // (and vice versa): trust the bytes of the first element.
        if (pos + 8 <= P.n && !be) {
            const uint8_t* q = P.b + pos;
            bool vrLetters = q[4] >= 'A' && q[4] <= 'Z' && q[5] >= 'A' && q[5] <= 'Z';
            if (expl && !vrLetters) expl = false;
            else if (!expl && vrLetters && valid_vr(q + 4) && ld16(q, false) == 0x0008) expl = true;
        }
        explicit_ = expl;
        P.parseDataset(pos, P.n, expl, be, *this, 0, false, false);
        pixelFound_ = P.pixFound;
        pixelTagSeen_ = P.pixFound || P.stopped;
        encapsulated_ = P.pixEnc;
        pixOff_ = P.pixOff;
        pixLen_ = P.pixLen;
        frags_ = std::move(P.frags);
        bot_ = std::move(P.bot);
        bigEndian = be;
        std::stable_sort(elems.begin(), elems.end(),
                         [](const DicomElement& a, const DicomElement& c) { return a.tag < c.tag; });
        status = 0;
        return true;
    } catch (const Trunc&) {
        status = 2;
        err_ = "truncated";
        return false;
    } catch (const Bad& b) {
        status = 1;
        err_ = b.msg;
        return false;
    }
}

bool DicomFile::load(const std::string& path, bool stop) {
    path_ = path;
    err_.clear();
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        err_ = "cannot open file";
        return false;
    }
    std::fseek(f, 0, SEEK_END);
    long fsz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (fsz < 0) fsz = 0;
    size_t total = (size_t)fsz;
    size_t want = stop ? std::min<size_t>(total, 65536) : total;
    for (;;) {
        std::vector<uint8_t> buf(want);
        std::fseek(f, 0, SEEK_SET);
        size_t got = want ? std::fread(buf.data(), 1, want, f) : 0;
        buf.resize(got);
        bool partial = got < total;
        int status = 1;
        bool ok = parseBuffer(std::move(buf), stop, partial, status);
        if (ok) {
            std::fclose(f);
            if (!pixelFound_ || stop) {
                std::vector<uint8_t>().swap(buf_);
            }
            return true;
        }
        if (status == 2 && partial) {
            want = std::min<size_t>(total, want * 4);
            continue;
        }
        std::fclose(f);
        if (status == 2) err_ = "truncated file";
        return false;
    }
}

bool DicomFile::loadMemory(const uint8_t* data, size_t n, bool stop) {
    path_.clear();
    err_.clear();
    int status = 1;
    std::vector<uint8_t> buf(data, data + n);
    bool ok = parseBuffer(std::move(buf), stop, false, status);
    if (ok && (!pixelFound_ || stop)) std::vector<uint8_t>().swap(buf_);
    return ok;
}

static bool valid_vr(const uint8_t* p) {
    static const char* const vrs[] = {"AE", "AS", "AT", "CS", "DA", "DS", "DT", "FD", "FL", "IS", "LO",
                                      "LT", "OB", "OD", "OF", "OL", "OV", "OW", "PN", "SH", "SL", "SQ",
                                      "SS", "ST", "SV", "TM", "UC", "UI", "UL", "UN", "UR", "US", "UT", "UV"};
    for (const char* v : vrs)
        if (p[0] == (uint8_t)v[0] && p[1] == (uint8_t)v[1]) return true;
    return false;
}

static bool plausible_first_group(unsigned g) {
    return g == 0x0002 || g == 0x0008 || g == 0x0010 || g == 0x0018 || g == 0x0020 || g == 0x0028;
}

bool DicomFile::looksLikeDicomBuffer(const uint8_t* h, size_t got, uint64_t fileSize) {
    if (got >= 132 && std::memcmp(h + 128, "DICM", 4) == 0) return true;
    if (got < 8) return false;
    // No preamble: the first element must be a plausible standard tag in group 0002/0008/
    // 0010/0018/0020/0028 (little or big endian), followed either by valid explicit VR
    // letters or by a sane implicit-VR length; the following element (when it lies in the
    // bytes read) must belong to the same or a higher group.
    for (int be = 0; be < 2; be++) {
        unsigned g = ld16(h, be != 0), e = ld16(h + 2, be != 0);
        if (!plausible_first_group(g) || e >= 0x1000) continue;
        if (g == 0x0002 && be) continue;  // the file meta group is always little endian
        size_t next;
        if (valid_vr(h + 4)) {
            bool lng = is_long_vr(std::string((const char*)h + 4, 2));
            if (lng) {
                if (got < 12) return true;
                uint32_t len = ld32(h + 8, be != 0);
                if (len != UNDEF && len > fileSize) continue;
                next = (len == UNDEF) ? 0 : 12 + (size_t)len;
            } else {
                next = 8 + (size_t)ld16(h + 6, be != 0);
            }
        } else {
            if (be) continue;  // implicit VR is always little endian
            uint32_t len = ld32(h + 4, false);
            if (len != UNDEF && (len > fileSize || (len & 1))) continue;
            next = (len == UNDEF) ? 0 : 8 + (size_t)len;
        }
        if (next && next + 4 <= got) {
            unsigned g2 = ld16(h + next, be != 0), e2 = ld16(h + next + 2, be != 0);
            if (g2 < g || (g2 == g && e2 <= e)) continue;
            if (g2 > 0x7FE0) continue;
        }
        return true;
    }
    return false;
}

bool DicomFile::looksLikeDicom(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    uint8_t h[256];
    size_t got = std::fread(h, 1, sizeof h, f);
    uint64_t fsz = got;
    if (got == sizeof h && std::fseek(f, 0, SEEK_END) == 0) {
        long e = std::ftell(f);
        if (e > 0) fsz = (uint64_t)e;
    }
    std::fclose(f);
    return looksLikeDicomBuffer(h, got, fsz);
}

std::string DicomFile::transferSyntax() const {
    std::string t = str(dcm::TransferSyntaxUID);
    if (t.empty()) {
        if (!explicit_) return ts::ImplicitLE;
        return bigEndian ? ts::ExplicitBE : ts::ExplicitLE;
    }
    return t;
}

const uint8_t* DicomFile::pixelData(size_t& len) const {
    len = 0;
    if (!pixelFound_ || encapsulated_ || buf_.empty()) return nullptr;
    len = pixLen_;
    return buf_.data() + pixOff_;
}

std::vector<std::pair<const uint8_t*, size_t>> DicomFile::fragments() const {
    std::vector<std::pair<const uint8_t*, size_t>> r;
    if (!pixelFound_ || !encapsulated_ || buf_.empty()) return r;
    for (const auto& f : frags_) r.push_back({buf_.data() + f.first, f.second});
    return r;
}

// ------------------------------------------------------------------ dump
static void dump_ds(std::ostream& os, const DicomDataset& ds, bool showPhi, int indent) {
    std::string pad(indent * 2, ' ');
    for (const auto& e : ds.elems) {
        std::string name = dicom_tag_name(e.tag);
        std::string val;
        if (e.isSequence) {
            val = "<" + std::to_string(e.items.size()) + " items>";
        } else if (!showPhi && dicom_is_phi_element(e)) {
            val = "***";
        } else if (e.tag == dcm::PixelData) {
            val = "<pixel data>";
        } else {
            bool bin = (e.vr == "OB" || e.vr == "OW" || e.vr == "OF" || e.vr == "OD" ||
                        e.vr == "OL" || e.vr == "AT" || e.vr == "UN");
            if (bin && e.vr != "UN") {
                val = "<" + std::to_string(e.raw.size()) + " bytes>";
            } else {
                val = dicom_element_string(e);
                bool printable = true;
                for (unsigned char c : val)
                    if (c < 32 || c > 126) { printable = false; break; }
                if (!printable) val = "<" + std::to_string(e.raw.size()) + " bytes>";
                if (val.size() > 80) val = val.substr(0, 77) + "...";
            }
        }
        char head[96];
        std::snprintf(head, sizeof head, "%s%s %-2s %-38s [%u] ", pad.c_str(),
                      dicom_tag_string(e.tag).c_str(), e.vr.c_str(), name.c_str(),
                      (unsigned)(e.isSequence ? e.items.size() : e.raw.size()));
        os << head << val << "\n";
        if (e.isSequence) {
            for (size_t i = 0; i < e.items.size(); i++) {
                os << pad << "  > item #" << i << "\n";
                dump_ds(os, e.items[i], showPhi, indent + 2);
            }
        }
    }
}

void dicom_dump_dataset(std::ostream& os, const DicomDataset& ds, bool showPhi, int indent) {
    dump_ds(os, ds, showPhi, indent);
}

void DicomFile::dumpTags(std::ostream& os, bool showPhi) const {
    dump_ds(os, *this, showPhi, 0);
    if (pixelFound_) {
        os << dicom_tag_string(dcm::PixelData) << " PixelData ";
        if (encapsulated_)
            os << "<encapsulated, " << frags_.size() << " fragments>\n";
        else
            os << "<native, " << pixLen_ << " bytes>\n";
    }
}

}  // namespace dicom
