// tissue.h - tissue class configuration (channels, ranges, colors, priorities) and presets.
// Interface contract shared by the processing pipeline, the CLI and the viewer.
// JSON schema: docs/config_schema.md (schema v2; schema v1 files such as
// config/tissues_default.json still load).
#pragma once
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace dicom {

// Number of named channel slots. Every per-channel array in the pipeline has this size;
// the names, units and display ranges of the slots come from the tissue config
// (TissueConfig::channels) and are copied into MultiChannel::name/units.
constexpr int kNumChannels = 4;

// Open range ends are stored as +-kOpenRange (JSON null).
constexpr float kOpenRange = 1e30f;
inline bool range_lo_open(float lo) { return lo <= -kOpenRange; }
inline bool range_hi_open(float hi) { return hi >= kOpenRange; }

// One channel slot of a config.
struct ChannelSpec {
    std::string name;                 // e.g. "T2", "HU" (case-insensitive match everywhere)
    std::string units;                // e.g. "x muscle", "HU"
    float displayLo = 0.f, displayHi = 8.f;   // default range of editors/histograms (value axis)
    std::vector<std::string> accept;  // source roles accepted for this slot, in priority order
    std::string notes;
};

// Built-in defaults for a channel known only by name (schema v1 "channels": ["T2", ...]).
ChannelSpec default_channel_spec(const std::string& name);

// Optional connected-region rule of a class (JSON "connectivity"), applied after the voxel-wise
// range classification: the voxels of the class and of the "with" classes form a union mask;
// a 6-connected component of that union keeps the class only if
//   union volume >= minComponentMm3, class volume in the component >= minClassMm3,
//   class fraction of the component >= minFraction and
//   volume of the "with" classes (requireWithMm3 > 0) >= requireWithMm3.
// Otherwise the voxels of this class in the component are re-classified as if the class did not
// exist (next matching enabled class by priority); voxels that then match no class get the
// "fallback" class (0 = unlabelled when empty). Used e.g. for CT lung (large air regions only)
// and CT cancellous bone (connected to cortical bone). For a class with a mesh_field range, voxels
// that match its other ranges but fail the field range (the partial-volume layer outside the
// half-maximum surface) also connect the union (they count in no volume).
struct ConnectivityRule {
    bool enabled = false;
    std::vector<std::string> with;   // other class names forming the union
    double minComponentMm3 = 0;
    double minClassMm3 = 0;
    double minFraction = 0;
    double requireWithMm3 = 0;
    std::string fallback;            // class name
};

struct TissueClass {
    int id = 0;                 // stable integer, also the label value (0..254)
    std::string name;           // machine name, e.g. "csf"
    std::string label;          // display name, e.g. "CSF"
    uint8_t color[3] = {200, 200, 200};
    float opacity = 1.0f;       // 0..1
    bool visible = true;
    bool enabled = true;        // false: the class is never assigned by the classifier
    int priority = 0;           // higher wins when several classes match a voxel
    // Ranges per config channel slot (index = position in TissueConfig::channels).
    // hasRange false = channel unconstrained. Values are signed; an open end is +-kOpenRange.
    bool hasRange[kNumChannels] = {false, false, false, false};
    float lo[kNumChannels] = {0, 0, 0, 0};
    float hi[kNumChannels] = {0, 0, 0, 0};
    // Optional (JSON key "allow_single_channel"): the class may match with a single channel having
    // data (e.g. T2 outside the T1/STIR slab); only meaningful for classes with a restrictive spatial hint.
    bool allowSingleChannel = false;
    std::string spatial;        // optional spatial hint, e.g. "inside_canal" (may be empty)
    std::string notes;
    std::string refsJson = "[]";  // literature references (raw JSON array)
    // Evidence level of the ranges (JSON "support"): a string for all channels or an object
    // {channel: label}; labels: direct | derived | convention | local_calibration.
    std::string supportJson;      // raw JSON ("" = not stated)
    ConnectivityRule connectivity;
    // Field meshing (JSON "mesh_field", "mesh_iso", "mesh_dilate"): when meshField names a field
    // volume of the project (field_<NAME>.nii.gz, e.g. the MRI bone envelope field) or a channel
    // (e.g. the CT BONE half-maximum field), the class mesh is the iso-surface of that field
    // instead of the smoothed label mask, restricted to the class region dilated by meshDilate
    // voxels (docs/config_schema.md). meshIso NaN = default (0.5 for a field volume, 0 for a
    // channel).
    std::string meshField;
    float meshIso = NAN;
    int meshDilate = 2;
    // JSON "assigned_by": "mr_bone" = the range classifier never assigns the class; only the MRI
    // bone detection does (the cortex class of the MR presets, see bone_pipeline.h). "" = ranges.
    std::string assignedBy;
    // JSON "field_band_mm" (> 0, with mesh_field): the range on the mesh_field channel applies only
    // within this distance of the exterior of the class region. After the range classification,
    // voxels matching the class ranges on every other channel (and not carrying a higher-priority
    // label) that lie deeper than field_band_mm inside the filled union of the class, its
    // connectivity "with" classes, the classes meshed from the same field and those candidates get
    // the class. CT cancellous bone: the outer
    // boundary follows the half-maximum surface (BONE >= 0) while trabecular bone below the local
    // threshold inside the bone stays cancellous. 0 = the field range applies everywhere.
    double fieldBandMm = 0;
    // JSON "field_fallback" (class name, with mesh_field): voxels that match the class ranges on
    // every channel except mesh_field, fail the mesh_field range and lie within
    // max(field_band_mm, 2 x the coarsest spacing) of the class, its connectivity "with" classes or another class
    // meshed from the same field get this class
    // instead of the next matching one (CT: the partial-volume layer outside the half-maximum
    // bone surface becomes soft tissue, not contrast-enhanced tissue).
    std::string fieldFallback;
    // JSON "post_filter" (default true): false = the voxels the range classification (and the
    // connectivity rules) gave this class are restored after the opening, the majority filter and
    // the small-component removal, so a thin layer one or two voxels thick (knee cartilage on the
    // bone surface, restricted by its spatial hint) is not eroded into the neighbouring classes.
    // Not applied while the class's bone spatial hint is ignored (no usable MRI bone detection).
    bool postFilter = true;
};

// Post-classification defaults of a preset (JSON "segment"); a negative value = not set (the
// built-in default of SegmentOptions applies). Command-line flags override these.
struct SegmentDefaults {
    int morphOpenRadius = -1;
    int majorityRadius = -1;
    double minComponentMm3 = -1;
    double componentFrac = -1;
    int minPresentChannels = -1;
};

// A display window (JSON "window_presets" entry): center / width in channel units (HU for CT).
struct WindowPreset {
    std::string name;
    std::string label;
    double center = 0, width = 1;
    std::string support;          // direct | derived | convention | local_calibration
    std::string refsJson = "[]";  // reference keys (raw JSON array)
    std::string refs;             // the same keys, comma separated (menus, tooltips)
    std::string notes;
};

// Display defaults (JSON "display"): gray channel shown first and its window (a window preset
// name, or "auto" = percentile window).
struct DisplayDefaults {
    std::string grayChannel;
    std::string window;
};

struct TissueConfig {
    int version = 2;
    std::string presetName;     // JSON "id", e.g. "mr_spine" (empty for an ad-hoc config)
    std::string label;          // display name of the preset
    std::string modality = "MR";  // "MR" | "CT"
    std::string region;         // "spine", "brain", "joint", "abdomen_pelvis", "generic", "any"
    std::string description;
    std::string status;         // e.g. "provisional" (empty = not stated)
    std::vector<ChannelSpec> channels;        // at most kNumChannels
    std::string normMethod = "muscle_ratio";  // normalization method name
    std::string normJson;                     // raw JSON text of the "normalization" object
    std::string refsJson = "[]";              // preset-level references (raw JSON array)
    std::vector<TissueClass> classes;         // sorted by id
    SegmentDefaults segment;                  // post-classification defaults ("segment")
    std::vector<WindowPreset> windows;        // display windows ("window_presets")
    DisplayDefaults display;                  // display defaults ("display")
    // Bone processing blocks (raw JSON objects, "" = absent; parsed by bone_pipeline.h):
    // "ct_bone" (CT local half-maximum bone field) and "mr_bone" (MRI marrow / cortex detection).
    std::string ctBoneJson;
    std::string mrBoneJson;

    bool load(const std::string& path, std::string* err = nullptr);
    bool save(const std::string& path, std::string* err = nullptr) const;
    bool loadFromString(const std::string& json, std::string* err = nullptr);
    std::string toJson() const;

    const TissueClass* byId(int id) const;
    TissueClass* byId(int id);
    const TissueClass* byName(const std::string& name) const;
    TissueClass* byName(const std::string& name);

    int numChannels() const { return (int)channels.size(); }
    int channelIndex(const std::string& name) const;   // case-insensitive, -1 if absent
    std::string channelName(int slot) const;            // "" if out of range
    bool isCT() const { return modality == "CT"; }
    const WindowPreset* window(const std::string& name) const;   // case-insensitive, nullptr if absent
};

// Valid evidence labels of "support" values.
bool is_support_label(const std::string& s);
// Support label of class c for config channel slot k ("" if not stated).
std::string class_support(const TissueConfig& cfg, const TissueClass& c, int slot);

// Default config: $DV_TISSUE_CONFIG if set, otherwise the "mr_spine" preset (the lumbar spine
// MRI config the program started from; identical to config/tissues_default.json).
bool load_default_tissue_config(TissueConfig& cfg, std::string* err = nullptr);

// ---- presets (config/presets/*.json, all compiled into the binary as a fallback)
// Ids of the known presets (embedded ones first, in a stable order).
std::vector<std::string> list_presets();
// Load a preset by id ("mr_spine"), legacy alias ("tissues_default", "default") or by file path
// (anything containing '/' or ending in ".json"). Search order for ids: $DV_PRESET_DIR,
// <exe_dir>/../config/presets, <source>/config/presets, then the embedded copy.
bool load_preset(const std::string& nameOrPath, TissueConfig& cfg, std::string* err = nullptr);
// Raw embedded JSON text of a preset id (nullptr if not embedded).
const char* embedded_preset_json(const std::string& id);

}  // namespace dicom
