// cli_project.h - project helpers shared by dicomproc export / isolate / figure:
// loading a project with its label edit layer, tissue lists, isolation and 3D model
// export options (the same options as the viewer's export.model command).
#pragma once
#include <string>
#include <vector>

#include "commands.h"
#include "model_export.h"
#include "project.h"
#include "project_tools.h"

namespace cliproj {

// load_project + labels_edit.nii.gz (unless noEdits). Prints a note when edits were applied.
bool load(const std::string& dir, dicom::Project& p, bool meshes, bool noEdits, std::string* err);

// "a,b,c" tissue names (or ids) -> ids; "all" = every class except background.
bool parse_tissues(const dicom::TissueConfig& cfg, const std::string& spec, std::vector<int>& ids, std::string* err);

// "x0,y0,z0,x1,y1,z1" (LPS mm) -> box corners.
bool parse_roi(const std::string& s, dicom::Vec3& lo, dicom::Vec3& hi);

// Isolation options: --seed X,Y,Z [--classes a,b] [--split MM] [--connectivity 6|18|26]
// [--roi x0,y0,z0,x1,y1,z1] [--islands MM3] [--fill-holes]. Returns false (err) on bad values.
bool parse_isolation(const Args& a, const dicom::TissueConfig& cfg, dicom::IsolationRequest& rq, std::string* err);

// Runs the isolation and meshes the result (label id isoId, name "isolated").
bool isolate_mesh(const dicom::LabelVolume& labels, const dicom::IsolationRequest& rq, int isoId,
                  dicom::IsolationOutput& out, dicom::Mesh& mesh, std::string* err);

// Valued / flag option names of the model export options.
const std::vector<std::string>& model_valued_options();   // --format --units --frame --orient --tissues --smooth --decimate --roi --name
const std::vector<std::string>& model_flag_options();     // --full --merge --visible --no-sidecar

// Model export options (format from --format or the extension of out):
//   --format glb|gltf|obj|stl|ply|3mf  --units mm|m  --frame ras|lps  --orient scanner|facing
//   --tissues a,b|all  --visible  --full  --smooth N  --decimate F  --roi x0,..,z1  --merge  --no-sidecar
// extra: additional meshes (isolated structure); onlyExtra: export only those.
int export_model(const Args& a, const dicom::Project& p, const std::string& out, const std::vector<dicom::Mesh>& extra,
                 bool onlyExtra);

// Usage text of the model export options (for help texts).
const char* model_options_help();

}  // namespace cliproj
