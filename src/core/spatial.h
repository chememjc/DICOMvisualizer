// spatial.h - anatomical hint masks (canal, discs, vertebral bodies, spine) derived from
// intensity + geometry. Internal to the processing pipeline.
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "segment.h"
#include "tissue.h"

namespace dicom {

// Hint bits stored per voxel on the reference grid.
enum HintBit : uint16_t {
    HB_BODY = 1,
    HB_CANAL = 2,
    HB_CANAL_BELOW_CONUS = 4,
    HB_DISC = 8,
    HB_VERTEBRA = 16,
    HB_SPINE = 32,
    HB_ANT_VB = 64,
    HB_SPINE_REGION = 128,
    HB_ARCH = 256,           // posterior arch: pedicles, laminae, facets, spinous process (behind/around the canal)
    HB_COLUMN = 512,         // spinal column band in front of the canal (vertebral bodies + discs, any level)
      // vertebrae + discs + canal + posterior elements, dilated ~8 mm
    // MRI bone detection (MultiChannel::bone, bone_pipeline.h); never set when it did not run
    HB_BONE = 1024,          // bone envelope (marrow space + cortex)
    HB_MARROW = 2048,        // marrow space
    HB_CORTEX = 4096,        // cortex (bone envelope minus marrow space)
    HB_NEAR_BONE = 8192,     // within mr_bone.adjacent_mm of the bone envelope (including it)
};
constexpr uint16_t kBoneHintBits = HB_BONE | HB_MARROW | HB_CORTEX | HB_NEAR_BONE;

struct SpatialMasks {
    std::vector<uint16_t> bits;     // per voxel HintBit union (grid of the reference channel)
    int nx = 0, ny = 0, nz = 0;
    bool canalFound = false;
    double conusZ = 0;             // LPS z (mm) of the estimated conus tip (canal below it = cauda equina)
    int discCount = 0, vertebraCount = 0;
    double canalLengthMm = 0;
    std::vector<double> vertebraZ;    // LPS z (mm) of vertebral body centres, ascending (inferior first)
    std::vector<double> discLevelZ;   // LPS z of the discs between consecutive bodies, ascending
    std::string signature;         // config ranges used (for cache invalidation)
    std::string baseSignature;     // signature without the bone bits
    std::string log;
};

// Returns the cached masks of mc (recomputing if absent or computed with different
// CSF/disc/marrow ranges). Requires normalized channels and mc.body.
std::shared_ptr<SpatialMasks> get_spatial_masks(const MultiChannel& mc, const TissueConfig& cfg,
                                                std::string* log, ThreadPool* pool = nullptr);

// True if the config needs the spine anatomy masks (region "spine" or any enabled class with a
// spine hint); otherwise only the body bit is computed.
bool cfg_uses_spine_hints(const TissueConfig& cfg);

// Map a TissueClass::spatial string to required / forbidden hint bits ("outside_body",
// "inside_body", the spine hints and the bone hints "inside_bone", "outside_bone", "inside_marrow",
// "inside_bone_cortex", "adjacent_to_bone" (within mr_bone.adjacent_mm of the MRI bone envelope)). "inside_canal_any" = the canal without the conus split;
// "inside_spinal_column" / "outside_spinal_column" = the band in front of the canal (HB_COLUMN). Unknown hints return false (unconstrained). For the spinal cord (name "spinal_cord") the canal hint
// additionally forbids HB_CANAL_BELOW_CONUS.
bool hint_bits_for(const TissueClass& c, uint16_t& required, uint16_t& forbidden);

}  // namespace dicom
