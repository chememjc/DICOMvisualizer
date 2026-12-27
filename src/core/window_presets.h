// window_presets.h - CT display window presets (center / width in HU) with literature
// references, shared by the viewer (View > Window preset, window.preset) and the CLI
// (dicomproc render --window-preset). Values and reference keys come from
// docs/research/threshold_sources.json ("ct_windows"); the keys resolve in
// docs/research/threshold_sources.md.
//
// window_presets_for() is the single place where presets are chosen for a study: today it
// returns the built-in table for CT and nothing for MR. When tissue configurations gain
// their own window presets, that function is the one to extend (config entries first,
// built-in table as the fallback).
#pragma once
#include <string>
#include <vector>

#include "tissue.h"

namespace dicom {

// WindowPreset (name, label, center, width, support, refs, notes) is defined in tissue.h so
// configuration presets and the built-in table share one type.
// The built-in CT table (ordered for menus).
const std::vector<WindowPreset>& ct_window_presets();
// Presets for a study of the given modality ("CT" / "MR"); cfg may be null. MR has none.
std::vector<WindowPreset> window_presets_for(const std::string& modality, const TissueConfig* cfg);
// Case-insensitive lookup by name (also accepts the label and "-" for "_"). nullptr if absent.
const WindowPreset* find_window_preset(const std::vector<WindowPreset>& v, const std::string& name);
// Comma separated list of names (for usage / error text).
std::string window_preset_names(const std::vector<WindowPreset>& v);

}  // namespace dicom
