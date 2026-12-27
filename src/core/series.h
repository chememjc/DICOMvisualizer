// series.h - study scanning, series/stack grouping and stack loading.
#pragma once
#include <cstddef>
#include <map>
#include <string>
#include <vector>

#include "cpu_affinity.h"
#include "dicom.h"
#include "vec.h"
#include "volume.h"

namespace dicom {

// Descriptive / acquisition parameters shared by all slices of a stack. Technical values
// only: patient identifying attributes (names, IDs, dates, institution, physicians,
// operators, station, accession) are never stored here.
struct SeriesInfo {
    std::string seriesUID, studyUID, frameOfReferenceUID;
    int seriesNumber = 0;
    std::string seriesDescription, protocolName, modality, manufacturer;
    std::string sequenceName, scanningSequence, sequenceVariant, imageType, bodyPart;
    double tr = 0, te = 0, ti = 0, flipAngle = 0, fieldStrength = 0;
    int echoTrainLength = 0;

    // ---- added in the DICOM robustness phase
    std::string sopClassUID, transferSyntaxUID, photometric, manufacturerModel;
    std::string convolutionKernel, contrastAgent, rescaleType, frameType;
    double kvp = 0;
    double windowCenter = 0, windowWidth = 0;
    bool hasWindow = false;
    double gantryTiltTag = 0;  // (0018,1120) as recorded (degrees)
    int bitsAllocated = 0, bitsStored = 0, highBit = 0, pixelRepresentation = 0, samplesPerPixel = 1;
    bool hasPixelPadding = false, hasPixelPaddingRange = false;
    double pixelPaddingValue = 0, pixelPaddingRangeLimit = 0;  // stored-value units
};

struct SliceRef {
    std::string path;
    int frame = -1;       // frame index inside a multi-frame file, -1 for single-frame files
    Vec3 ipp;             // ImagePositionPatient (LPS mm)
    double pos = 0;       // projection of ipp on the stack normal
    int instance = 0;
    // ---- added
    double slope = 1, intercept = 0;  // rescale of this slice / frame
    int acquisition = 0;              // AcquisitionNumber (or FrameAcquisitionNumber)
};

// A geometrically consistent set of slices (one orientation, one matrix size,
// one spacing), i.e. a loadable 3D volume.
//
// nslices is the number of slices of the LOADED volume. It equals slices.size() unless the
// source spacing was irregular (irregular == true): then the source slices (slices,
// sourcePositions) are resampled along the normal to sliceSpacing in load_stack.
struct Stack : SeriesInfo {
    int id = 0;                 // global index after sorting (0-based)
    int stackInSeries = 0;      // 0-based index among stacks of the same series
    int stacksInSeries = 1;
    int rows = 0, cols = 0, nslices = 0;
    double pixelSpacingRow = 1;  // PixelSpacing[0]: distance between rows (along j)
    double pixelSpacingCol = 1;  // PixelSpacing[1]: distance between columns (along i)
    double sliceThickness = 0;   // DICOM SliceThickness
    double sliceSpacing = 0;     // distance between slice centres along the normal (mm)
    double spacingBetweenSlicesTag = 0;  // (0018,0088) if present
    Vec3 rowDir, colDir, normal; // direction cosines (LPS); normal = rowDir x colDir
    std::string orientation;     // SAG / COR / AX / OBL
    // voxel (i=col, j=row, k=slice) -> LPS mm. Column 2 is the actual slice step vector,
    // so it is not parallel to the normal for gantry-tilted (sheared) stacks.
    Mat4 ijk2lps;
    bool multiframe = false;
    std::vector<SliceRef> slices;  // source slices sorted along the normal

    // ---- pixel values
    double rescaleSlope = 1, rescaleIntercept = 0;
    bool rescaleVaries = false;    // slope/intercept differ between slices / frames
    // ---- classification (see classify_stack)
    bool localizer = false;        // ImageType LOCALIZER, scout-like description or single slice
    bool secondary = false;        // secondary capture / screen save / dose report
    bool derived = false;          // ImageType DERIVED
    bool doseReport = false;
    bool noGeometry = false;       // no IPP/IOP in the files: synthetic 1 mm geometry
    std::string acquisitionType;   // ORIGINAL, DERIVED, LOCALIZER, SECONDARY or UNKNOWN
    std::string classifyReason;    // why the stack is a localizer / secondary
    // ---- geometry
    bool tilted = false;           // slice positions drift in-plane (gantry tilt / shear)
    double tiltDeg = 0;            // angle between slice step vector and normal
    double maxShearMm = 0;         // largest in-plane IPP drift from the first slice
    bool irregular = false;        // source step deviates > 1% from the median
    double sourceStepMin = 0, sourceStepMax = 0, sourceStepMedian = 0;
    std::vector<double> sourcePositions;  // source slice positions along the normal (mm)
    int duplicatesRemoved = 0;     // slices dropped because another one had the same position
    // ---- codec
    std::string codec;             // native, jpeg-lossless, rle, jpeg-baseline, gdcm, unsupported
    bool decodable = true;
    std::string decodeError;       // e.g. "transfer syntax J2K (...) requires GDCM"
    std::vector<std::string> warnings;

    Vec3 spacing() const { return Vec3(pixelSpacingCol, pixelSpacingRow, sliceSpacing); }
    // e.g. "s003_3D_Sag_T2_Cube_v4" (series number + sanitized description); series that
    // split into several stacks get "_st<N>_<ORI>" appended. No extension.
    std::string fileBase() const;

    bool is_ct() const { return modality == "CT"; }
    bool is_mr() const { return modality == "MR"; }
    bool is_localizer() const { return localizer; }
    bool is_secondary() const { return secondary; }
    bool is_derived() const { return derived; }
    // Comma separated flag list: LOC,SEC,DER,MF,TILT,IRR,PAD,NOGEO,DUP (empty if none).
    std::string flags() const;
};

struct ScanResult {
    std::vector<Stack> stacks;
    size_t filesSeen = 0;    // regular files visited
    size_t dicomFiles = 0;   // parsed as DICOM
    size_t imageFiles = 0;   // DICOM files that carry image geometry
    size_t skipped = 0;      // non-DICOM / unusable files
    double seconds = 0;
    std::vector<std::string> warnings;

    // ---- added
    size_t nonDicomFiles = 0;     // failed the cheap DICOM check or the parse
    size_t extensionSkipped = 0;  // known non-DICOM extensions (jpg, html, jar, ...), not opened
    size_t dicomdirFiles = 0;     // DICOMDIR / media directory files
    size_t nonImageFiles = 0;     // SR, PR, KO, RT, raw data, PDF, waveform, no pixel data
    std::map<std::string, size_t> skippedSopClasses;  // short SOP class name -> files
    // Stacks that cannot be decoded by this build (e.g. JPEG 2000 without GDCM). They
    // are not in `stacks` (so nothing tries to load them); id is -1.
    std::vector<Stack> unsupported;
    // Dominant modality by voxel count among non-localizer, non-secondary stacks.
    std::string studyModality;
    std::map<std::string, size_t> modalityCounts;  // modality -> number of stacks
};

// Scan a directory recursively (headers only, parallel), group by SeriesInstanceUID
// and split each series into stacks. pool may be null (global pool).
bool scan_directory(const std::string& dir, ScanResult& res, std::string* err = nullptr,
                    ThreadPool* pool = nullptr);
bool scan_files(const std::vector<std::string>& files, ScanResult& res, std::string* err = nullptr,
                ThreadPool* pool = nullptr);

struct LoadOptions {
    size_t maxVoxels = 0;      // 0 = unlimited; otherwise block-average to stay below
    bool applyPadding = true;  // padding -> -1024 HU (CT) / 0 (MR); CT <= -2000 HU -> -1024
    bool wantPadMask = false;  // fill LoadReport::padMask
};
struct LoadReport {
    size_t padVoxels = 0;       // source pixels replaced as padding
    int blockInPlane = 1, blockSlice = 1;  // block-average factors used
    bool resampled = false;     // irregular spacing resampled along the normal
    std::vector<std::string> warnings;
    LabelVolume padMask;        // 1 = padding (majority of the block), when wantPadMask
};

// Decode all slices of a stack (parallel) into a float volume: rescale applied per
// slice/frame, padding handled, irregular spacing resampled, optional block averaging.
bool load_stack(const Stack& s, Volume<float>& vol, std::string* err = nullptr,
                ThreadPool* pool = nullptr);
bool load_stack(const Stack& s, Volume<float>& vol, const LoadOptions& opt, LoadReport* rep,
                std::string* err = nullptr, ThreadPool* pool = nullptr);

// Block-average factors (in-plane f, slice g) so that ceil(cols/f)*ceil(rows/f)*ceil(n/g)
// <= maxVoxels, increasing the factor of the finer axis first (keeps voxels near cubic).
void choose_block_factors(int cols, int rows, int nslices, double inPlaneMm, double sliceMm, size_t maxVoxels,
                          int& fInPlane, int& fSlice);
// Voxel budget from available memory (Linux /proc/meminfo MemAvailable, macOS
// hw.memsize / 2): bytes / (4 * 8 working copies), clamped to [32M, 2G]; 512M if unknown.
size_t suggest_max_voxels();

// Stack ids suitable as the primary CT volume, best first. Excludes non-CT, localizer,
// secondary capture and dose stacks and stacks with fewer than 2 slices.
std::vector<int> rank_stacks_for_ct(const ScanResult& res);
// The score used by rank_stacks_for_ct (higher is better; documented in docs/dicom_support.md).
double ct_rank_score(const Stack& s);

// Plane label from a unit normal in LPS: "SAG", "COR", "AX", or "OBL" if the
// dominant axis component is below 0.9.
std::string orientation_label(const Vec3& normal);
// ASCII file-name-safe version of s (non [A-Za-z0-9] runs collapse to '_').
std::string sanitize_name(const std::string& s);
// Recursively list regular files below dir (sorted).
std::vector<std::string> list_files_recursive(const std::string& dir);

}  // namespace dicom
