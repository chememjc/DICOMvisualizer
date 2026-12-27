// series.cpp - scanning, filtering and stack building.
#include "series.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <mutex>

#include "codec.h"
#include "dicom_filter.h"

namespace fs = std::filesystem;

namespace dicom {

std::string orientation_label(const Vec3& n) {
    double ax = std::fabs(n.x), ay = std::fabs(n.y), az = std::fabs(n.z);
    double m = std::max(ax, std::max(ay, az));
    if (m < 0.9) return "OBL";
    if (m == ax) return "SAG";
    if (m == ay) return "COR";
    return "AX";
}

std::string sanitize_name(const std::string& s) {
    std::string r;
    bool lastSep = true;
    for (unsigned char c : s) {
        if (std::isalnum(c) && c < 128) {
            r += (char)c;
            lastSep = false;
        } else if (!lastSep) {
            r += '_';
            lastSep = true;
        }
    }
    while (!r.empty() && r.back() == '_') r.pop_back();
    return r;
}

std::string Stack::fileBase() const {
    std::string d = sanitize_name(seriesDescription);
    if (d.empty()) d = sanitize_name(protocolName);
    if (d.empty()) d = "series";
    char b[32];
    std::snprintf(b, sizeof b, "s%03d_", seriesNumber);
    std::string base = std::string(b) + d;
    if (stacksInSeries > 1) base += "_st" + std::to_string(stackInSeries + 1) + "_" + orientation;
    return base;
}

std::string Stack::flags() const {
    std::string f;
    auto add = [&](bool on, const char* n) {
        if (!on) return;
        if (!f.empty()) f += ',';
        f += n;
    };
    add(localizer, "LOC");
    add(secondary, "SEC");
    add(derived, "DER");
    add(multiframe, "MF");
    add(tilted, "TILT");
    add(irregular, "IRR");
    add(hasPixelPadding, "PAD");
    add(noGeometry, "NOGEO");
    add(duplicatesRemoved > 0, "DUP");
    return f;
}

std::vector<std::string> list_files_recursive(const std::string& dir) {
    std::vector<std::string> files;
    std::error_code ec;
    fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (it->is_regular_file(e2)) files.push_back(it->path().generic_string());
    }
    std::sort(files.begin(), files.end());
    return files;
}

namespace {

struct Rec {
    SliceRef s;
    SeriesInfo info;
    Vec3 rowDir, colDir;
    int rows = 0, cols = 0;
    double psr = 1, psc = 1, thick = 0, sbs = 0;
    bool multiframe = false;
    bool noGeometry = false;
    std::string groupKey;  // enhanced: stack ID / temporal position; no-geometry marker
    std::string path;
};

double first_num(const DicomElement* e, double def = 0) {
    if (!e) return def;
    std::vector<double> v = dicom_element_numbers(*e);
    return v.empty() ? def : v[0];
}

// Stored-value padding (US/SS VR depends on PixelRepresentation; implicit files use US).
bool read_padding(const DicomDataset& f, Tag t, int pixrep, double& v) {
    const DicomElement* e = f.find(t);
    if (!e || e->raw.size() < 2) return false;
    std::vector<double> n = dicom_element_numbers(*e);
    if (n.empty()) {
        if (e->raw.size() != 2) return false;
        n.push_back(e->bigEndian ? ((e->raw[0] << 8) | e->raw[1]) : ((e->raw[1] << 8) | e->raw[0]));
    }
    v = n[0];
    if (e->vr != "SS" && pixrep == 1 && v > 32767) v -= 65536;
    if (e->vr == "SS" && pixrep == 0 && v < 0) v += 65536;
    return true;
}

void fill_info(const DicomFile& f, SeriesInfo& si) {
    auto N = [&](Tag t) { return first_num(f.findDeep(t)); };
    auto S = [&](Tag t) {
        const DicomElement* e = f.findDeep(t);
        return e ? dicom_element_string(*e) : std::string();
    };
    si.seriesUID = f.str(dcm::SeriesInstanceUID);
    si.studyUID = f.str(dcm::StudyInstanceUID);
    si.frameOfReferenceUID = f.str(dcm::FrameOfReferenceUID);
    si.seriesNumber = f.intval(dcm::SeriesNumber, 0);
    si.seriesDescription = f.str(dcm::SeriesDescription);
    si.protocolName = f.str(dcm::ProtocolName);
    si.modality = f.str(dcm::Modality);
    si.manufacturer = f.str(dcm::Manufacturer);
    si.manufacturerModel = f.str(dcm::ManufacturerModelName);
    si.sequenceName = S(dcm::SequenceName);
    si.scanningSequence = S(dcm::ScanningSequence);
    si.sequenceVariant = S(dcm::SequenceVariant);
    si.imageType = f.str(dcm::ImageType);
    si.bodyPart = f.str(dcm::BodyPartExamined);
    si.tr = N(dcm::RepetitionTime);
    si.te = N(dcm::EchoTime);
    if (si.te == 0) si.te = N(dcm::EffectiveEchoTime);
    si.ti = N(dcm::InversionTime);
    if (si.ti == 0) si.ti = N(dcm::InversionTimes);
    si.flipAngle = N(dcm::FlipAngle);
    si.fieldStrength = N(dcm::MagneticFieldStrength);
    si.echoTrainLength = (int)N(dcm::EchoTrainLength);
    // technical additions
    si.sopClassUID = f.str(dcm::SOPClassUID);
    if (si.sopClassUID.empty()) si.sopClassUID = f.str(dcm::MediaStorageSOPClassUID);
    si.transferSyntaxUID = f.transferSyntax();
    si.photometric = f.str(dcm::PhotometricInterpretation);
    si.convolutionKernel = S(dcm::ConvolutionKernel);
    si.contrastAgent = f.str(dcm::ContrastBolusAgent);
    si.rescaleType = S(dcm::RescaleType);
    si.kvp = N(dcm::KVP);
    si.gantryTiltTag = N(dcm::GantryDetectorTilt);
    const DicomElement* wc = f.findDeep(dcm::WindowCenter);
    const DicomElement* ww = f.findDeep(dcm::WindowWidth);
    if (wc && ww) {
        si.windowCenter = first_num(wc);
        si.windowWidth = first_num(ww);
        si.hasWindow = si.windowWidth > 0;
    }
    si.samplesPerPixel = f.intval(dcm::SamplesPerPixel, 1);
    si.bitsAllocated = f.intval(dcm::BitsAllocated, 16);
    si.bitsStored = f.intval(dcm::BitsStored, si.bitsAllocated);
    si.highBit = f.intval(dcm::HighBit, si.bitsStored - 1);
    si.pixelRepresentation = f.intval(dcm::PixelRepresentation, 0);
    si.hasPixelPadding = read_padding(f, dcm::PixelPaddingValue, si.pixelRepresentation, si.pixelPaddingValue);
    si.hasPixelPaddingRange =
        si.hasPixelPadding && read_padding(f, dcm::PixelPaddingRangeLimit, si.pixelRepresentation, si.pixelPaddingRangeLimit);
}

const DicomDataset* fg_item(const DicomDataset* grp, Tag seq) { return grp ? grp->seqItem(seq, 0) : nullptr; }

int frame_count(const DicomFile& f) {
    std::string nf = f.str(dcm::NumberOfFrames);
    return nf.empty() ? 1 : std::max(1, (int)std::atof(nf.c_str()));
}

void pixel_spacing_of(const DicomDataset& f, double& psr, double& psc) {
    std::vector<double> ps = f.nums(dcm::PixelSpacing);
    if (ps.size() < 2) ps = f.nums(dcm::ImagerPixelSpacing);
    if (ps.size() >= 2 && ps[0] > 0 && ps[1] > 0) {
        psr = ps[0];
        psc = ps[1];
    }
}

// Extract slice records from a header-only DicomFile.
void extract_recs(const DicomFile& f, std::vector<Rec>& out, std::string& warn) {
    int rows = f.intval(dcm::Rows), cols = f.intval(dcm::Columns);
    if (rows <= 0 || cols <= 0) return;
    SeriesInfo si;
    fill_info(f, si);
    int nframes = frame_count(f);
    int inst = f.intval(dcm::InstanceNumber, 0);
    int acq = f.intval(dcm::AcquisitionNumber, 0);
    double topSlope = f.num(dcm::RescaleSlope, 0, 1.0), topInter = f.num(dcm::RescaleIntercept, 0, 0.0);
    if (topSlope == 0) topSlope = 1;
    std::vector<double> topIpp = f.nums(dcm::ImagePositionPatient);
    std::vector<double> topIop = f.nums(dcm::ImageOrientationPatient);
    const DicomElement* perFrame = f.find(dcm::PerFrameFunctionalGroupsSequence);
    const DicomDataset* shared = f.seqItem(dcm::SharedFunctionalGroupsSequence, 0);

    if (perFrame && !perFrame->items.empty()) {
        // ---- enhanced / functional-group multi-frame
        size_t nf = perFrame->items.size();
        if ((int)nf != nframes) {
            warn = "per-frame functional groups (" + std::to_string(nf) + ") differ from NumberOfFrames (" +
                   std::to_string(nframes) + "); using the smaller count";
            nf = std::min(nf, (size_t)nframes);
        }
        for (size_t i = 0; i < nf; i++) {
            const DicomDataset& pf = perFrame->items[i];
            auto item = [&](Tag seq) -> const DicomDataset* {
                if (const DicomDataset* a = fg_item(&pf, seq)) return a;
                return fg_item(shared, seq);
            };
            auto lookup = [&](Tag seq, Tag t) {
                std::vector<double> v;
                if (const DicomDataset* a = fg_item(&pf, seq)) v = a->nums(t);
                if (v.empty())
                    if (const DicomDataset* b = fg_item(shared, seq)) v = b->nums(t);
                return v;
            };
            std::vector<double> ipp = lookup(dcm::PlanePositionSequence, dcm::ImagePositionPatient);
            std::vector<double> iop = lookup(dcm::PlaneOrientationSequence, dcm::ImageOrientationPatient);
            if (ipp.size() < 3) ipp = topIpp;
            if (iop.size() < 6) iop = topIop;
            Rec r;
            r.info = si;
            r.path = f.path();
            r.s.path = f.path();
            r.s.frame = (int)i;
            r.s.instance = inst;
            r.s.acquisition = acq;
            r.rows = rows;
            r.cols = cols;
            r.multiframe = true;
            if (ipp.size() < 3 || iop.size() < 6) {
                r.noGeometry = true;
                r.s.ipp = Vec3(0, 0, (double)i);
                r.rowDir = Vec3(1, 0, 0);
                r.colDir = Vec3(0, 1, 0);
            } else {
                r.s.ipp = Vec3(ipp[0], ipp[1], ipp[2]);
                r.rowDir = Vec3(iop[0], iop[1], iop[2]);
                r.colDir = Vec3(iop[3], iop[4], iop[5]);
            }
            std::vector<double> ps = lookup(dcm::PixelMeasuresSequence, dcm::PixelSpacing);
            if (ps.size() >= 2 && ps[0] > 0 && ps[1] > 0) {
                r.psr = ps[0];
                r.psc = ps[1];
            } else {
                pixel_spacing_of(f, r.psr, r.psc);
            }
            std::vector<double> th = lookup(dcm::PixelMeasuresSequence, dcm::SliceThickness);
            std::vector<double> sb = lookup(dcm::PixelMeasuresSequence, dcm::SpacingBetweenSlices);
            r.thick = th.empty() ? f.num(dcm::SliceThickness, 0, 0) : th[0];
            r.sbs = sb.empty() ? f.num(dcm::SpacingBetweenSlices, 0, 0) : sb[0];
            // rescale: per frame, shared, top level
            std::vector<double> sl = lookup(dcm::PixelValueTransformationSequence, dcm::RescaleSlope);
            std::vector<double> ic = lookup(dcm::PixelValueTransformationSequence, dcm::RescaleIntercept);
            r.s.slope = sl.empty() ? topSlope : (sl[0] == 0 ? 1.0 : sl[0]);
            r.s.intercept = ic.empty() ? topInter : ic[0];
            if (const DicomDataset* pv = item(dcm::PixelValueTransformationSequence)) {
                std::string rt = pv->str(dcm::RescaleType);
                if (!rt.empty()) r.info.rescaleType = rt;
            }
            // frame content: stack / temporal position / acquisition
            std::string stackId;
            int temporal = 0;
            if (const DicomDataset* fc = fg_item(&pf, dcm::FrameContentSequence)) {
                stackId = fc->str(dcm::StackID);
                temporal = fc->intval(dcm::TemporalPositionIndex, 0);
                if (fc->has(dcm::FrameAcquisitionNumber)) r.s.acquisition = fc->intval(dcm::FrameAcquisitionNumber, acq);
            }
            r.groupKey = "stack=" + stackId + "/t=" + std::to_string(temporal);
            // frame type (MR / CT image frame type)
            const DicomDataset* ft = item(dcm::MRImageFrameTypeSequence);
            if (!ft) ft = item(dcm::CTImageFrameTypeSequence);
            if (ft) {
                std::string t = ft->str(dcm::FrameType);
                if (!t.empty()) r.info.frameType = t;
            }
            // MR timing per frame
            if (const DicomDataset* e = item(dcm::MREchoSequence)) {
                double te = e->num(dcm::EffectiveEchoTime, 0, 0);
                if (te > 0) r.info.te = te;
            }
            if (const DicomDataset* t = item(dcm::MRTimingAndRelatedParametersSequence)) {
                double tr = t->num(dcm::RepetitionTime, 0, 0);
                if (tr > 0) r.info.tr = tr;
            }
            if (const DicomDataset* m = item(dcm::MRModifierSequence)) {
                double ti = m->num(dcm::InversionTimes, 0, 0);
                if (ti > 0) r.info.ti = ti;
            }
            if (const DicomDataset* v = item(dcm::FrameVOILUTSequence)) {
                if (v->has(dcm::WindowCenter) && v->has(dcm::WindowWidth)) {
                    r.info.windowCenter = v->num(dcm::WindowCenter, 0, 0);
                    r.info.windowWidth = v->num(dcm::WindowWidth, 0, 0);
                    r.info.hasWindow = r.info.windowWidth > 0;
                }
            }
            if (r.noGeometry) r.groupKey += "/nogeo";
            out.push_back(std::move(r));
        }
        return;
    }

    bool haveGeo = topIpp.size() >= 3 && topIop.size() >= 6;
    double psr = 1, psc = 1;
    pixel_spacing_of(f, psr, psc);
    double thick = f.num(dcm::SliceThickness, 0, 0), sbs = f.num(dcm::SpacingBetweenSlices, 0, 0);
    Vec3 rd = haveGeo ? Vec3(topIop[0], topIop[1], topIop[2]) : Vec3(1, 0, 0);
    Vec3 cd = haveGeo ? Vec3(topIop[3], topIop[4], topIop[5]) : Vec3(0, 1, 0);
    Vec3 ipp0 = haveGeo ? Vec3(topIpp[0], topIpp[1], topIpp[2]) : Vec3(0, 0, 0);
    auto base = [&](int frame) {
        Rec r;
        r.info = si;
        r.path = f.path();
        r.s.path = f.path();
        r.s.frame = frame;
        r.s.instance = inst;
        r.s.acquisition = acq;
        r.s.slope = topSlope;
        r.s.intercept = topInter;
        r.rowDir = rd;
        r.colDir = cd;
        r.rows = rows;
        r.cols = cols;
        r.psr = psr;
        r.psc = psc;
        r.thick = thick;
        r.sbs = sbs;
        r.noGeometry = !haveGeo;
        if (!haveGeo) r.groupKey = nframes > 1 ? "nogeo/" + f.path() : "nogeo";  // a multi-frame file is one volume
        return r;
    };
    if (nframes > 1) {
        // ---- generic multi-frame without functional groups: frames stacked along the normal
        double step = sbs > 0 ? sbs : (thick > 0 ? thick : 1.0);
        Vec3 n = rd.normalized().cross(cd.normalized()).normalized();
        char b[160];
        if (haveGeo)
            std::snprintf(b, sizeof b, "multi-frame file without per-frame geometry: %d frames assumed contiguous at %.3g mm",
                          nframes, step);
        else
            std::snprintf(b, sizeof b, "multi-frame file without geometry: %d frames stacked at 1 mm (synthetic)", nframes);
        warn = b;
        if (!haveGeo) step = 1.0;
        for (int i = 0; i < nframes; i++) {
            Rec r = base(i);
            r.multiframe = true;
            r.s.ipp = ipp0 + n * (step * i);
            out.push_back(std::move(r));
        }
        return;
    }
    Rec r = base(-1);
    r.s.ipp = ipp0;
    out.push_back(std::move(r));
}

bool same_geometry_group(const Rec& a, const Rec& b) {
    if (a.noGeometry != b.noGeometry || a.groupKey != b.groupKey) return false;
    if (a.rows != b.rows || a.cols != b.cols) return false;
    if (std::fabs(a.psr - b.psr) > 1e-4 || std::fabs(a.psc - b.psc) > 1e-4) return false;
    for (int i = 0; i < 3; i++)
        if (std::fabs(a.rowDir[i] - b.rowDir[i]) > 1e-3 || std::fabs(a.colDir[i] - b.colDir[i]) > 1e-3)
            return false;
    if (std::fabs(a.thick - b.thick) > 1e-3) return false;
    if (a.info.imageType != b.info.imageType || a.info.frameType != b.info.frameType) return false;
    if (std::fabs(a.info.te - b.info.te) > 1e-3) return false;
    if (std::fabs(a.info.ti - b.info.ti) > 1e-3) return false;
    if (a.info.samplesPerPixel != b.info.samplesPerPixel) return false;
    return true;
}

double median_of(std::vector<double> v) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    size_t n = v.size();
    return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

Stack make_stack(const std::vector<const Rec*>& blk, const Vec3& normal, bool noGeo) {
    Stack st;
    const Rec* first = blk[0];
    const Rec* minInst = blk[0];
    for (const Rec* r : blk)
        if (r->s.instance < minInst->s.instance) minInst = r;
    static_cast<SeriesInfo&>(st) = minInst->info;
    st.rows = first->rows;
    st.cols = first->cols;
    st.pixelSpacingRow = first->psr;
    st.pixelSpacingCol = first->psc;
    st.sliceThickness = first->thick;
    st.spacingBetweenSlicesTag = first->sbs;
    st.rowDir = first->rowDir.normalized();
    st.colDir = first->colDir.normalized();
    st.normal = normal;
    st.orientation = orientation_label(normal);
    st.multiframe = first->multiframe;
    st.noGeometry = noGeo;
    st.rescaleSlope = first->s.slope;
    st.rescaleIntercept = first->s.intercept;
    std::string ts0 = first->info.transferSyntaxUID;
    bool mixedTs = false;
    for (const Rec* r : blk) {
        SliceRef s = r->s;
        s.pos = s.ipp.dot(normal);
        st.slices.push_back(s);
        if (std::fabs(s.slope - st.rescaleSlope) > 1e-9 * std::max(1.0, std::fabs(st.rescaleSlope)) ||
            std::fabs(s.intercept - st.rescaleIntercept) > 1e-9 * std::max(1.0, std::fabs(st.rescaleIntercept)))
            st.rescaleVaries = true;
        if (r->info.transferSyntaxUID != ts0) mixedTs = true;
    }
    if (mixedTs) st.warnings.push_back("slices use different transfer syntaxes");
    if (st.rescaleVaries) st.warnings.push_back("rescale slope/intercept vary between slices (applied per slice)");
    size_t n = blk.size();
    Vec3 zvec;
    st.nslices = (int)n;
    if (n > 1) {
        const Vec3 ip0 = st.slices.front().ipp, ipN = st.slices.back().ipp;
        double ext = st.slices.back().pos - st.slices.front().pos;
        std::vector<double> steps;
        for (size_t i = 1; i < n; i++) steps.push_back(st.slices[i].pos - st.slices[i - 1].pos);
        double med = median_of(steps);
        double mn = *std::min_element(steps.begin(), steps.end());
        double mx = *std::max_element(steps.begin(), steps.end());
        st.sourceStepMin = mn;
        st.sourceStepMax = mx;
        st.sourceStepMedian = med;
        double dev = std::max(std::fabs(mx - med), std::fabs(mn - med));
        // in-plane drift of the slice origins (gantry tilt / shear)
        double shear = 0;
        for (const auto& s : st.slices) {
            Vec3 rel = s.ipp - ip0;
            Vec3 perp = rel - normal * rel.dot(normal);
            shear = std::max(shear, perp.norm());
        }
        st.maxShearMm = shear;
        Vec3 dir = (ipN - ip0) / ext;  // normal component 1
        if (shear > 0.05) {
            st.tilted = true;
            Vec3 perp = dir - normal * dir.dot(normal);
            st.tiltDeg = std::atan2(perp.norm(), dir.dot(normal)) * 180.0 / M_PI;
            double resid = 0;
            for (const auto& s : st.slices)
                resid = std::max(resid, (s.ipp - (ip0 + dir * (s.pos - st.slices.front().pos))).norm());
            char b[160];
            std::snprintf(b, sizeof b, "gantry tilt / shear: %.2f deg (in-plane drift %.2f mm), represented by a sheared affine",
                          st.tiltDeg, shear);
            st.warnings.push_back(b);
            if (resid > 0.05) {
                std::snprintf(b, sizeof b, "slice origins are not collinear (max deviation %.3f mm)", resid);
                st.warnings.push_back(b);
            }
        }
        if (med > 0 && dev > 0.01 * med) {
            st.irregular = true;
            double target = (mn >= 0.5 * med) ? mn : med;
            int nOut = (int)std::floor(ext / target + 1e-6) + 1;
            st.nslices = std::max(2, nOut);
            zvec = dir * target;
            st.sliceSpacing = target;
            for (const auto& s : st.slices) st.sourcePositions.push_back(s.pos);
            char b[200];
            std::snprintf(b, sizeof b,
                          "irregular slice spacing (steps %.3f..%.3f mm, median %.3f): resampled to %.3f mm (%d slices from %zu)",
                          mn, mx, med, target, st.nslices, n);
            st.warnings.push_back(b);
        } else {
            zvec = (ipN - ip0) / (double)(n - 1);
            st.sliceSpacing = zvec.dot(normal);
        }
    } else {
        double d = first->sbs > 0 ? first->sbs : (first->thick > 0 ? first->thick : 1.0);
        zvec = normal * d;
        st.sliceSpacing = d;
    }
    Mat4 m;
    m.setCol(0, st.rowDir * st.pixelSpacingCol);
    m.setCol(1, st.colDir * st.pixelSpacingRow);
    m.setCol(2, zvec);
    m.setCol(3, st.slices.front().ipp);
    st.ijk2lps = m;
    if (noGeo) st.warnings.push_back("no ImagePositionPatient/ImageOrientationPatient: synthetic geometry");
    return st;
}

// Positions closer than this along the normal are "the same position".
const double kSamePos = 1e-3;

void split_cluster(std::vector<Rec*>& c, std::vector<Stack>& out) {
    if (c[0]->noGeometry) {
        // synthetic geometry: order by instance / frame, 1 slice per mm along z
        std::stable_sort(c.begin(), c.end(), [](const Rec* a, const Rec* b) {
            if (a->s.instance != b->s.instance) return a->s.instance < b->s.instance;
            if (a->path != b->path) return a->path < b->path;
            return a->s.frame < b->s.frame;
        });
        std::vector<const Rec*> blk;
        for (size_t i = 0; i < c.size(); i++) {
            c[i]->s.ipp = Vec3(0, 0, (double)i);
            blk.push_back(c[i]);
        }
        out.push_back(make_stack(blk, Vec3(0, 0, 1), true));
        return;
    }
    Vec3 normal = c[0]->rowDir.normalized().cross(c[0]->colDir.normalized()).normalized();
    std::stable_sort(c.begin(), c.end(), [&](const Rec* a, const Rec* b) {
        return a->s.ipp.dot(normal) < b->s.ipp.dot(normal);
    });
    // bins of identical positions
    std::vector<std::vector<Rec*>> bins;
    for (size_t i = 0; i < c.size();) {
        size_t j = i;
        double p = c[i]->s.ipp.dot(normal);
        while (j < c.size() && std::fabs(c[j]->s.ipp.dot(normal) - p) < kSamePos) j++;
        bins.emplace_back(c.begin() + i, c.begin() + j);
        i = j;
    }
    size_t dupBins = 0;
    for (auto& b : bins)
        if (b.size() > 1) dupBins++;
    std::vector<std::vector<const Rec*>> layers;
    int removed = 0;
    if (dupBins > 0 && dupBins * 2 >= bins.size()) {
        // systematic repeats (several acquisitions / time points / stations with one
        // orientation): the n-th occurrence of a position goes to the n-th layer. Within a
        // position, order by the in-plane origin (separates FOV stations) then instance.
        Vec3 rd = c[0]->rowDir.normalized(), cd = c[0]->colDir.normalized();
        for (auto& b : bins)
            std::stable_sort(b.begin(), b.end(), [&](const Rec* x, const Rec* y) {
                double xr = std::round(x->s.ipp.dot(rd)), yr = std::round(y->s.ipp.dot(rd));
                if (xr != yr) return xr < yr;
                double xc = std::round(x->s.ipp.dot(cd)), yc = std::round(y->s.ipp.dot(cd));
                if (xc != yc) return xc < yc;
                return false;
            });
        for (auto& b : bins)
            for (size_t k = 0; k < b.size(); k++) {
                if (layers.size() <= k) layers.emplace_back();
                layers[k].push_back(b[k]);
            }
    } else {
        // sporadic duplicates: keep one per position (latest acquisition, then highest instance)
        layers.emplace_back();
        for (auto& b : bins) {
            const Rec* keep = b[0];
            for (const Rec* r : b)
                if (r->s.acquisition > keep->s.acquisition ||
                    (r->s.acquisition == keep->s.acquisition && r->s.instance > keep->s.instance))
                    keep = r;
            removed += (int)b.size() - 1;
            layers[0].push_back(keep);
        }
    }
    for (auto& layer : layers) {
        // split only at large gaps: step > 3x the global median AND > 3x the local median
        std::vector<double> steps;
        for (size_t i = 1; i < layer.size(); i++)
            steps.push_back(layer[i]->s.ipp.dot(normal) - layer[i - 1]->s.ipp.dot(normal));
        double gmed = median_of(steps);
        std::vector<const Rec*> blk;
        auto flush = [&]() {
            if (blk.empty()) return;
            Stack st = make_stack(blk, normal, false);
            if (removed > 0) {
                st.duplicatesRemoved = removed;
                st.warnings.push_back(std::to_string(removed) +
                                      " slice(s) with a duplicated position dropped (kept the latest acquisition)");
                removed = 0;
            }
            out.push_back(std::move(st));
            blk.clear();
        };
        for (size_t i = 0; i < layer.size(); i++) {
            if (i > 0) {
                double d = steps[i - 1];
                std::vector<double> loc;
                for (size_t k = (i >= 6 ? i - 6 : 0); k < std::min(steps.size(), i + 5); k++)
                    if (k != i - 1) loc.push_back(steps[k]);
                double lmed = loc.empty() ? gmed : median_of(loc);
                if (gmed > 0 && d > 3.0 * gmed && d > 3.0 * lmed) flush();
            }
            blk.push_back(layer[i]);
        }
        flush();
    }
}

void split_series(std::vector<Rec*>& recs, std::vector<Stack>& out) {
    std::stable_sort(recs.begin(), recs.end(), [](const Rec* a, const Rec* b) {
        if (a->s.instance != b->s.instance) return a->s.instance < b->s.instance;
        if (a->path != b->path) return a->path < b->path;
        return a->s.frame < b->s.frame;
    });
    std::vector<std::vector<Rec*>> clusters;
    for (Rec* r : recs) {
        bool placed = false;
        for (auto& c : clusters)
            if (same_geometry_group(*c[0], *r)) {
                c.push_back(r);
                placed = true;
                break;
            }
        if (!placed) clusters.push_back({r});
    }
    for (auto& c : clusters) split_cluster(c, out);
}

int min_instance(const Stack& s) {
    int m = s.slices.empty() ? 0 : s.slices[0].instance;
    for (const auto& x : s.slices) m = std::min(m, x.instance);
    return m;
}

enum FileKind { FK_NONE = 0, FK_EXT, FK_NOTDICOM, FK_DICOMDIR, FK_NONIMAGE, FK_IMAGE, FK_NOGEO_IMAGE };

}  // namespace

bool scan_directory(const std::string& dir, ScanResult& res, std::string* err, ThreadPool* pool) {
    std::error_code ec;
    if (!fs::exists(dir, ec)) {
        if (err) *err = "directory not found: " + dir;
        return false;
    }
    std::vector<std::string> files = list_files_recursive(dir);
    return scan_files(files, res, err, pool);
}

bool scan_files(const std::vector<std::string>& files, ScanResult& res, std::string* err, ThreadPool* pool) {
    auto t0 = std::chrono::steady_clock::now();
    res = ScanResult();
    if (!pool) pool = &global_pool();
    res.filesSeen = files.size();
    std::vector<std::vector<Rec>> perFile(files.size());
    std::vector<char> kind(files.size(), FK_NONE);
    std::vector<std::string> warns(files.size()), sopName(files.size());
    pool->parallel_for(
        0, (int64_t)files.size(),
        [&](int64_t i) {
            const std::string& p = files[i];
            if (is_dicomdir_name(p)) { kind[i] = FK_DICOMDIR; return; }
            if (skip_by_extension(p)) { kind[i] = FK_EXT; return; }
            if (!DicomFile::looksLikeDicom(p)) { kind[i] = FK_NOTDICOM; return; }
            DicomFile f;
            if (!f.load(p, true)) { kind[i] = FK_NOTDICOM; return; }
            std::string sop = f.str(dcm::SOPClassUID);
            if (sop.empty()) sop = f.str(dcm::MediaStorageSOPClassUID);
            if (sop == "1.2.840.10008.1.3.10" || f.has(dcm::DirectoryRecordSequence)) { kind[i] = FK_DICOMDIR; return; }
            std::string nm;
            if (sop_is_non_image(sop, &nm)) {
                kind[i] = FK_NONIMAGE;
                sopName[i] = nm;
                return;
            }
            if (f.intval(dcm::Rows) <= 0 || f.intval(dcm::Columns) <= 0 || !f.hasPixelTag()) {
                kind[i] = FK_NONIMAGE;
                sopName[i] = "no-pixel-data";
                return;
            }
            extract_recs(f, perFile[i], warns[i]);
            kind[i] = perFile[i].empty() ? FK_NONIMAGE : FK_IMAGE;
            if (kind[i] == FK_NONIMAGE) sopName[i] = "unusable";
        },
        4);
    std::vector<Rec> recs;
    for (size_t i = 0; i < files.size(); i++) {
        switch (kind[i]) {
            case FK_EXT: res.extensionSkipped++; res.skipped++; break;
            case FK_NOTDICOM: res.nonDicomFiles++; res.skipped++; break;
            case FK_DICOMDIR: res.dicomdirFiles++; res.dicomFiles++; res.skipped++; break;
            case FK_NONIMAGE:
                res.nonImageFiles++;
                res.dicomFiles++;
                res.skipped++;
                res.skippedSopClasses[sopName[i]]++;
                break;
            case FK_IMAGE: res.dicomFiles++; res.imageFiles++; break;
            default: res.skipped++; break;
        }
        if (!warns[i].empty()) res.warnings.push_back(warns[i]);
        for (auto& r : perFile[i]) recs.push_back(std::move(r));
    }
    // group by series UID
    std::map<std::string, std::vector<Rec*>> bySeries;
    for (auto& r : recs) {
        std::string key = r.info.seriesUID;
        if (key.empty()) key = "noseries_" + std::to_string(r.info.seriesNumber);
        bySeries[key].push_back(&r);
    }
    std::vector<Stack> all;
    for (auto& kv : bySeries) {
        std::vector<Stack> st;
        split_series(kv.second, st);
        std::sort(st.begin(), st.end(), [](const Stack& a, const Stack& b) { return min_instance(a) < min_instance(b); });
        for (size_t i = 0; i < st.size(); i++) {
            st[i].stackInSeries = (int)i;
            st[i].stacksInSeries = (int)st.size();
            if (st[i].seriesUID.empty()) st[i].seriesUID = kv.first;
            all.push_back(std::move(st[i]));
        }
    }
    std::stable_sort(all.begin(), all.end(), [](const Stack& a, const Stack& b) {
        if (a.seriesNumber != b.seriesNumber) return a.seriesNumber < b.seriesNumber;
        if (a.seriesUID != b.seriesUID) return a.seriesUID < b.seriesUID;
        return a.stackInSeries < b.stackInSeries;
    });
    std::map<std::string, double> modalityVoxels;
    for (Stack& s : all) {
        classify_stack(s);
        s.codec = codec_name(s.transferSyntaxUID);
        std::string why;
        if (!codec_can_decode(s.transferSyntaxUID, &why)) {
            s.decodable = false;
            s.decodeError = why;
            s.id = -1;
            char b[64];
            std::snprintf(b, sizeof b, "series %d: ", s.seriesNumber);
            res.warnings.push_back(b + why + "; stack skipped");
            res.unsupported.push_back(std::move(s));
            continue;
        }
        if (s.samplesPerPixel > 1 || s.photometric == "PALETTE COLOR")
            s.warnings.push_back("color image (" + s.photometric + ") converted to luminance");
        s.id = (int)res.stacks.size();
        res.modalityCounts[s.modality.empty() ? "?" : s.modality]++;
        if (!s.localizer && !s.secondary)
            modalityVoxels[s.modality] += (double)s.rows * s.cols * std::max(1, s.nslices);
        res.stacks.push_back(std::move(s));
    }
    double best = -1;
    for (auto& kv : modalityVoxels)
        if (kv.second > best) {
            best = kv.second;
            res.studyModality = kv.first;
        }
    if (res.studyModality.empty() && !res.stacks.empty()) res.studyModality = res.stacks[0].modality;
    res.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    (void)err;
    return true;
}

}  // namespace dicom
