// modality.h - study modality decision, MR stack role detection (T1/T2/PD/FLAIR/STIR/...),
// CT stack ranking and preset auto-selection. Works on the Stack/SeriesInfo fields only.
#pragma once
#include <string>
#include <utility>
#include <vector>

#include "series.h"

namespace dicom {

// Contrast role of an MR stack (or "CT" for CT image stacks). Excluded roles are never used as
// a channel source by the automatic selection (they can still be forced with --stack NAME=ID).
enum class StackRole {
    Unknown = 0,  // MR stack whose contrast could not be determined
    T1, T1C, T1FS, T2, T2FS, PD, PDFS, FLAIR, STIR,
    Other,        // recognised but not a channel role (e.g. T2* GRE, Dixon fat/in/opp images)
    CT,
    // excluded
    DWI, ADC, Trace, Localizer, Calibration, Secondary,
};

struct RoleInfo {
    StackRole role = StackRole::Unknown;
    bool excluded = false;
    std::string reason;   // human-readable explanation (for build logs)
};

const char* role_name(StackRole r);            // "T1", "T2FS", "LOCALIZER", ...
StackRole role_from_name(const std::string& s);  // case-insensitive; Unknown if not a role name

// Role of a stack from its modality, ImageType, TR/TE/TI and description keywords.
RoleInfo stack_role(const Stack& s);

// True for CT / MR image stacks (modality tag; an empty modality counts as MR).
bool is_ct_stack(const Stack& s);
bool is_mr_stack(const Stack& s);

// Study modality: "CT" if CT image stacks dominate by voxel count, else "MR".
std::string decide_study_modality(const std::vector<Stack>& stacks, std::string* why = nullptr);

// CT stack exclusion (LOCALIZER, SECONDARY captures, dose reports, tiny stacks).
bool ct_stack_excluded(const Stack& s, std::string* why = nullptr);
// Best CT stack index (into stacks) or -1 among the non-excluded CT stacks: ImageType ORIGINAL
// before DERIVED, then slices x matrix area, then axial, then the smallest voxel volume, then
// the lower stack id.
int choose_ct_stack(const std::vector<Stack>& stacks, std::string* log = nullptr);
// Fallback when choose_ct_stack finds nothing: the best CT stack that is excluded only for its
// size (2-7 slices, e.g. a short enhanced multi-frame test object), else -1. build_project
// forces it for the CT channel and logs a warning.
int choose_small_ct_stack(const std::vector<Stack>& stacks, std::string* log = nullptr);

// Preset auto-selection (keyword table in docs/config_schema.md):
//   any CT -> ct_default; MR: BodyPartExamined keywords first, then series descriptions,
//   then the field of view (<= 180 mm -> mr_joint, >= 350 mm -> mr_abdomen_pelvis), else mr_generic.
// stacks: the image stacks considered for the study (excluded roles are ignored).
std::string select_preset(const std::string& modality, const std::vector<const Stack*>& stacks,
                          const std::string& bodyPart, const std::vector<std::string>& descriptions,
                          double fovMm, std::string* why = nullptr);
// The MR keyword table used by select_preset, in priority order: (preset id, keywords).
// Keywords are upper case; they match a whole token, or any substring when >= 5 characters.
std::vector<std::pair<std::string, std::vector<std::string>>> preset_keyword_table();
// Convenience: gathers bodyPart/descriptions/FOV from the stacks of the given modality.
std::string select_preset_for_study(const std::vector<Stack>& stacks, const std::string& modality,
                                    std::string* why = nullptr);

}  // namespace dicom
