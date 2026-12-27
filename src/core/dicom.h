// dicom.h - own DICOM Part-10 parser (explicit/implicit VR, BE, deflated).
#pragma once
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <string>
#include <utility>
#include <vector>

namespace dicom {

typedef uint32_t Tag;
constexpr Tag MKTAG(unsigned g, unsigned e) { return (Tag(g) << 16) | Tag(e); }

// Frequently used tags.
namespace dcm {
constexpr Tag TransferSyntaxUID = MKTAG(0x0002, 0x0010);
constexpr Tag ImageType = MKTAG(0x0008, 0x0008);
constexpr Tag SOPClassUID = MKTAG(0x0008, 0x0016);
constexpr Tag SOPInstanceUID = MKTAG(0x0008, 0x0018);
constexpr Tag StudyDate = MKTAG(0x0008, 0x0020);
constexpr Tag Modality = MKTAG(0x0008, 0x0060);
constexpr Tag Manufacturer = MKTAG(0x0008, 0x0070);
constexpr Tag StudyDescription = MKTAG(0x0008, 0x1030);
constexpr Tag SeriesDescription = MKTAG(0x0008, 0x103E);
constexpr Tag PatientName = MKTAG(0x0010, 0x0010);
constexpr Tag PatientID = MKTAG(0x0010, 0x0020);
constexpr Tag PatientBirthDate = MKTAG(0x0010, 0x0030);
constexpr Tag ScanningSequence = MKTAG(0x0018, 0x0020);
constexpr Tag SequenceVariant = MKTAG(0x0018, 0x0021);
constexpr Tag SequenceName = MKTAG(0x0018, 0x0024);
constexpr Tag SliceThickness = MKTAG(0x0018, 0x0050);
constexpr Tag RepetitionTime = MKTAG(0x0018, 0x0080);
constexpr Tag EchoTime = MKTAG(0x0018, 0x0081);
constexpr Tag InversionTime = MKTAG(0x0018, 0x0082);
constexpr Tag MagneticFieldStrength = MKTAG(0x0018, 0x0087);
constexpr Tag SpacingBetweenSlices = MKTAG(0x0018, 0x0088);
constexpr Tag EchoTrainLength = MKTAG(0x0018, 0x0091);
constexpr Tag ProtocolName = MKTAG(0x0018, 0x1030);
constexpr Tag FlipAngle = MKTAG(0x0018, 0x1314);
constexpr Tag StudyInstanceUID = MKTAG(0x0020, 0x000D);
constexpr Tag SeriesInstanceUID = MKTAG(0x0020, 0x000E);
constexpr Tag SeriesNumber = MKTAG(0x0020, 0x0011);
constexpr Tag AcquisitionNumber = MKTAG(0x0020, 0x0012);
constexpr Tag InstanceNumber = MKTAG(0x0020, 0x0013);
constexpr Tag ImagePositionPatient = MKTAG(0x0020, 0x0032);
constexpr Tag ImageOrientationPatient = MKTAG(0x0020, 0x0037);
constexpr Tag FrameOfReferenceUID = MKTAG(0x0020, 0x0052);
constexpr Tag SamplesPerPixel = MKTAG(0x0028, 0x0002);
constexpr Tag PhotometricInterpretation = MKTAG(0x0028, 0x0004);
constexpr Tag PlanarConfiguration = MKTAG(0x0028, 0x0006);
constexpr Tag NumberOfFrames = MKTAG(0x0028, 0x0008);
constexpr Tag Rows = MKTAG(0x0028, 0x0010);
constexpr Tag Columns = MKTAG(0x0028, 0x0011);
constexpr Tag PixelSpacing = MKTAG(0x0028, 0x0030);
constexpr Tag BitsAllocated = MKTAG(0x0028, 0x0100);
constexpr Tag BitsStored = MKTAG(0x0028, 0x0101);
constexpr Tag HighBit = MKTAG(0x0028, 0x0102);
constexpr Tag PixelRepresentation = MKTAG(0x0028, 0x0103);
constexpr Tag RescaleIntercept = MKTAG(0x0028, 0x1052);
constexpr Tag RescaleSlope = MKTAG(0x0028, 0x1053);
constexpr Tag PixelMeasuresSequence = MKTAG(0x0028, 0x9110);
constexpr Tag PlanePositionSequence = MKTAG(0x0020, 0x9113);
constexpr Tag PlaneOrientationSequence = MKTAG(0x0020, 0x9116);
constexpr Tag SharedFunctionalGroupsSequence = MKTAG(0x5200, 0x9229);
constexpr Tag PerFrameFunctionalGroupsSequence = MKTAG(0x5200, 0x9230);
constexpr Tag PixelData = MKTAG(0x7FE0, 0x0010);
// Added for multi-frame, CT and pixel-value handling.
constexpr Tag MediaStorageSOPClassUID = MKTAG(0x0002, 0x0002);
constexpr Tag ManufacturerModelName = MKTAG(0x0008, 0x1090);
constexpr Tag FrameType = MKTAG(0x0008, 0x9007);
constexpr Tag ContrastBolusAgent = MKTAG(0x0018, 0x0010);
constexpr Tag BodyPartExamined = MKTAG(0x0018, 0x0015);
constexpr Tag KVP = MKTAG(0x0018, 0x0060);
constexpr Tag EchoNumbers = MKTAG(0x0018, 0x0086);
constexpr Tag GantryDetectorTilt = MKTAG(0x0018, 0x1120);
constexpr Tag ImagerPixelSpacing = MKTAG(0x0018, 0x1164);
constexpr Tag ConvolutionKernel = MKTAG(0x0018, 0x1210);
constexpr Tag InversionTimes = MKTAG(0x0018, 0x9079);
constexpr Tag EffectiveEchoTime = MKTAG(0x0018, 0x9082);
constexpr Tag MRTimingAndRelatedParametersSequence = MKTAG(0x0018, 0x9112);
constexpr Tag MREchoSequence = MKTAG(0x0018, 0x9114);
constexpr Tag MRModifierSequence = MKTAG(0x0018, 0x9115);
constexpr Tag MRImageFrameTypeSequence = MKTAG(0x0018, 0x9226);
constexpr Tag CTAcquisitionDetailsSequence = MKTAG(0x0018, 0x9304);
constexpr Tag CTReconstructionSequence = MKTAG(0x0018, 0x9314);
constexpr Tag CTXRayDetailsSequence = MKTAG(0x0018, 0x9325);
constexpr Tag CTImageFrameTypeSequence = MKTAG(0x0018, 0x9329);
constexpr Tag TemporalPositionIdentifier = MKTAG(0x0020, 0x0100);
constexpr Tag StackID = MKTAG(0x0020, 0x9056);
constexpr Tag InStackPositionNumber = MKTAG(0x0020, 0x9057);
constexpr Tag FrameContentSequence = MKTAG(0x0020, 0x9111);
constexpr Tag TemporalPositionIndex = MKTAG(0x0020, 0x9128);
constexpr Tag FrameAcquisitionNumber = MKTAG(0x0020, 0x9156);
constexpr Tag DimensionIndexValues = MKTAG(0x0020, 0x9157);
constexpr Tag PixelPaddingValue = MKTAG(0x0028, 0x0120);
constexpr Tag PixelPaddingRangeLimit = MKTAG(0x0028, 0x0121);
constexpr Tag WindowCenter = MKTAG(0x0028, 0x1050);
constexpr Tag WindowWidth = MKTAG(0x0028, 0x1051);
constexpr Tag RescaleType = MKTAG(0x0028, 0x1054);
constexpr Tag RedPaletteDescriptor = MKTAG(0x0028, 0x1101);
constexpr Tag GreenPaletteDescriptor = MKTAG(0x0028, 0x1102);
constexpr Tag BluePaletteDescriptor = MKTAG(0x0028, 0x1103);
constexpr Tag RedPaletteData = MKTAG(0x0028, 0x1201);
constexpr Tag GreenPaletteData = MKTAG(0x0028, 0x1202);
constexpr Tag BluePaletteData = MKTAG(0x0028, 0x1203);
constexpr Tag FrameVOILUTSequence = MKTAG(0x0028, 0x9132);
constexpr Tag PixelValueTransformationSequence = MKTAG(0x0028, 0x9145);
constexpr Tag DirectoryRecordSequence = MKTAG(0x0004, 0x1220);
constexpr Tag ExtendedOffsetTable = MKTAG(0x7FE0, 0x0001);
constexpr Tag ExtendedOffsetTableLengths = MKTAG(0x7FE0, 0x0002);
}  // namespace dcm

// Well-known transfer syntax UIDs.
namespace ts {
extern const char* const ImplicitLE;
extern const char* const ExplicitLE;
extern const char* const DeflatedExplicitLE;
extern const char* const ExplicitBE;
extern const char* const JPEGLosslessSV1;  // 1.2.840.10008.1.2.4.70
extern const char* const JPEGLossless;     // 1.2.840.10008.1.2.4.57
extern const char* const RLELossless;      // 1.2.840.10008.1.2.5
extern const char* const JPEGBaseline;     // 1.2.840.10008.1.2.4.50 (8 bit)
extern const char* const JPEGExtended;     // 1.2.840.10008.1.2.4.51 (12 bit)
extern const char* const JPEGLSLossless;   // 1.2.840.10008.1.2.4.80
extern const char* const JPEGLSNearLossless;  // 1.2.840.10008.1.2.4.81
extern const char* const JPEG2000Lossless; // 1.2.840.10008.1.2.4.90
extern const char* const JPEG2000;         // 1.2.840.10008.1.2.4.91
}  // namespace ts

// Short human readable name of a transfer syntax ("ExplLE", "JPEG-LL", "RLE", "J2K", ...).
// Unknown UIDs are returned unchanged.
std::string transfer_syntax_name(const std::string& uid);

struct DicomDataset;

struct DicomElement {
    Tag tag = 0;
    std::string vr;                  // two letters (from file, or dictionary for implicit)
    std::vector<uint8_t> raw;        // value bytes (empty for sequences)
    std::vector<DicomDataset> items; // sequence items (VR SQ)
    bool isSequence = false;
    bool undefinedLength = false;
    bool bigEndian = false;          // byte order of numeric binary values in raw
};

struct DicomDataset {
    std::vector<DicomElement> elems;  // sorted by tag
    bool bigEndian = false;

    const DicomElement* find(Tag t) const;
    bool has(Tag t) const { return find(t) != nullptr; }
    // Text value, trimmed (trailing space/NUL removed). Numeric VRs are formatted
    // and joined with a backslash.
    std::string str(Tag t, const std::string& def = std::string()) const;
    std::vector<std::string> strs(Tag t) const;  // split on backslash
    // Numeric values (binary US/SS/UL/SL/FL/FD or text DS/IS).
    std::vector<double> nums(Tag t) const;
    double num(Tag t, size_t idx = 0, double def = 0.0) const;
    int intval(Tag t, int def = 0) const;
    // Item idx of a sequence element, or nullptr.
    const DicomDataset* seqItem(Tag t, size_t idx = 0) const;
    // Depth-first search for tag in this dataset then in nested sequences.
    const DicomElement* findDeep(Tag t) const;
};

// Decode helpers usable on any element.
std::string dicom_element_string(const DicomElement& e);
std::vector<double> dicom_element_numbers(const DicomElement& e);

// Dictionary.
struct DicomDictEntry {
    Tag tag;
    const char* vr;
    const char* name;
};
const DicomDictEntry* dicom_dict_lookup(Tag t);
std::string dicom_tag_name(Tag t);
std::string dicom_tag_string(Tag t);  // "(gggg,eeee)"
// True for patient / institution identifying tags (names, IDs, dates, addresses,
// physicians, operators, station, accession, study ID, device serial number).
bool dicom_is_phi_tag(Tag t);
// Element level check: dicom_is_phi_tag, any PN/DA/DT value, and every private tag value.
bool dicom_is_phi_element(const DicomElement& e);

class DicomFile : public DicomDataset {
public:
    // Load a file. If stopBeforePixels, parsing stops at (7FE0,0010) and only the
    // header is read from disk (fast scan). Returns false on error (see error()).
    bool load(const std::string& path, bool stopBeforePixels = false);
    // Parse from memory (the buffer is copied).
    bool loadMemory(const uint8_t* data, size_t n, bool stopBeforePixels = false);
    // Cheap check: 'DICM' preamble, or a plausible first data element (group 0002/0008/
    // 0010/0018/0020/0028, explicit VR letters or a sane implicit length).
    static bool looksLikeDicom(const std::string& path);

    const std::string& path() const { return path_; }
    const std::string& error() const { return err_; }
    std::string transferSyntax() const;
    bool explicitVR() const { return explicit_; }
    bool isEncapsulated() const { return encapsulated_; }
    bool hasPixelData() const { return pixelFound_; }
    // True if a (7FE0,0010) element was seen, also when loaded header-only.
    bool hasPixelTag() const { return pixelFound_ || pixelTagSeen_; }
    // Cheap check on the first bytes of a file (see looksLikeDicom).
    static bool looksLikeDicomBuffer(const uint8_t* h, size_t n, uint64_t fileSize);

    // Native (uncompressed) pixel data: pointer into internal buffer and byte length.
    const uint8_t* pixelData(size_t& len) const;
    // Encapsulated fragments (basic offset table item excluded).
    std::vector<std::pair<const uint8_t*, size_t>> fragments() const;
    const std::vector<uint32_t>& basicOffsetTable() const { return bot_; }

    // Dump all elements (recursing into sequences). PHI values masked as "***"
    // unless showPhi.
    void dumpTags(std::ostream& os, bool showPhi) const;

private:
    bool parseBuffer(std::vector<uint8_t>&& buf, bool stop, bool partial, int& status);
    std::string path_, err_;
    bool explicit_ = true;
    bool encapsulated_ = false;
    bool pixelFound_ = false;
    bool pixelTagSeen_ = false;
    size_t pixOff_ = 0, pixLen_ = 0;
    std::vector<std::pair<size_t, size_t>> frags_;  // (offset,len) into buf_
    std::vector<uint32_t> bot_;
    std::vector<uint8_t> buf_;
};

void dicom_dump_dataset(std::ostream& os, const DicomDataset& ds, bool showPhi, int indent = 0);

}  // namespace dicom
