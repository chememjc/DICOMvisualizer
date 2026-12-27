// dicom_filter.h - file / SOP class filtering and stack classification for scanning.
#pragma once
#include <string>

namespace dicom {

struct Stack;

// SOP classes without a pixel volume to show: structured reports (incl. dose SR), key
// objects, presentation states, RT objects, raw data / registration / segmentation,
// encapsulated documents (PDF, CDA), waveforms, MR spectroscopy, media storage directory.
// name receives a short label ("SR", "KO", "PR", "RT", "RAW", "PDF", "WAVEFORM", ...).
bool sop_is_non_image(const std::string& sopClassUID, std::string* name = nullptr);
// Secondary capture family (1.2.840.10008.5.1.4.1.1.7 and .7.x).
bool sop_is_secondary_capture(const std::string& sopClassUID);
// Short label of an image SOP class ("CT", "EnhCT", "MR", "EnhMR", "SC", ...).
std::string sop_class_name(const std::string& sopClassUID);

// File name is DICOMDIR (any case).
bool is_dicomdir_name(const std::string& path);
// Extension that never holds DICOM (jpg, png, html, js, jar, exe, pdf, ...): skipped
// without opening the file. Files without extension or with .dcm/.ima/... are kept.
bool skip_by_extension(const std::string& path);

// Upper-case copy.
std::string upper_ascii(std::string s);
// True if the backslash separated ImageType contains the value (case-insensitive).
bool image_type_has(const std::string& imageType, const char* value);
// Description looks like a localizer / scout (LOC*, SCOUT, SURVEY, TOPOGRAM, 3-PL, ...).
bool description_is_localizer(const std::string& desc);
// Description names a dose page or protocol screen (DOSE REPORT, DOSE INFO, ...).
bool description_is_dose(const std::string& desc);

// Fill localizer / secondary / derived / doseReport / acquisitionType / classifyReason.
void classify_stack(Stack& s);

}  // namespace dicom
