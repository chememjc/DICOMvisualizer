// app.h - dicomview application state shared by all viewer modules.
#pragma once
#include <GL/glew.h>
#include <GLFW/glfw3.h>

#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "figure.h"
#include "isolate.h"
#include "mesh.h"
#include "model_export.h"
#include "modality.h"
#include "project.h"
#include "segment.h"
#include "series.h"
#include "tissue.h"
#include "vec.h"
#include "vjson.h"
#include "volume.h"
#include "volume_render.h"
#include "window_presets.h"

namespace mv {

using dicom::Mat4;
using dicom::Vec3;

// ------------------------------------------------------------------ prefs
struct PrefVals {
    float bg[3] = {0.07f, 0.08f, 0.10f};
    float lightKey = 0.85f, lightFill = 0.35f, ambient = 0.22f, shininess = 40.f, specular = 0.35f;
    float keyDir[3] = {-0.4f, 0.6f, 0.7f};    // view space, direction toward the light
    float fillDir[3] = {0.7f, -0.3f, 0.4f};
    float rotStep = 5.f, transStep = 2.f;     // degrees, mm
    float fineFactor = 0.2f, coarseFactor = 5.f;
    float mouseRotSens = 1.f, mousePanSens = 1.f, zoomSens = 1.f;
    bool invertRotate = false, invertPan = false, invertZoom = false;
    std::string screenshotDir;                // empty = ~/dicomview_screenshots
    std::string defaultSliceMode = "gray";
    float winCenter = 0.f, winWidth = 0.f;    // 0/0 = automatic per channel
    float slabMm = 10.f, ghostAlpha = 0.15f, blendAlpha = 0.5f;
    bool hiddenDark = false;                  // hidden tissues in label slice: dark instead of transparent
    float meshSmoothSigma = 0.7f;
    int meshSmoothIters = 10;
    float meshDecimate = 1.0f;
    int meshDownsample = 1;
    int maxDisplayTris = 3000000;
    int meshMaxTris = 400000;                 // per-tissue cap for re-meshing / project saves (0 = off)
    bool exportFull = false;                  // export.mesh re-extracts full-resolution meshes
    bool maskBody = true;                     // gray/blend cap only inside the body mask (labels != 0)
    int autoApplyMs = 700;
    float fovDeg = 40.f;
    float insetMm = 0.f;                      // 0 = fit whole model
    bool showLegend = true, showHud = true, showAxes = true;
    // MRI bone display (docs/mri_bone.md): every toggle is independent
    bool boneOutline = false;                 // (b) outline of the bone classes on slices
    float boneOutlineColor[3] = {1.0f, 0.86f, 0.25f};
    float boneOutlineWidth = 2.f;             // screen pixels
    std::string boneOutlineClasses;           // comma separated name patterns; empty = default set
    bool boneEdge = false;                    // (d) edge-enhanced gray display
    float boneEdgeStrength = 1.f;             // 0..2
    bool boneClasses = true;                  // (a) marrow / cortex classes enabled in the tissue config
    bool boneField = false;                   // (c) smooth bone field mesh
    // volume rendering defaults
    float volQuality = 1.f;                   // step = 0.5 / quality voxels
    float volOpacity = 1.f;
    std::map<std::string, std::string> keys;  // action id -> "KP_8" / "Ctrl+O" / "H,F1"
    std::map<std::string, std::array<int, 3>> tissueColors;
};
struct Prefs : PrefVals {
    Prefs();
    void defaults();
};

struct PrefEntry {
    enum Kind { F, I, B, C3, S, E } kind;
    const char* name;
    void* p;
    float lo, hi;
    const char* doc;
    const char* opts;  // for E: "a|b|c"
};
std::vector<PrefEntry> pref_entries(Prefs& p);
bool pref_set(Prefs& p, const std::string& name, const std::vector<std::string>& vals, std::string* err);
std::string pref_get(Prefs& p, const std::string& name, bool* found = nullptr);
JV prefs_to_json(Prefs& p);
void prefs_from_json(Prefs& p, const JV& j);
std::string prefs_default_path();
bool prefs_save(Prefs& p, const std::string& path, std::string* err);
bool prefs_load(Prefs& p, const std::string& path, std::string* err);
std::vector<std::array<int, 3>> contrasting_palette(int n, const float bg[3]);

// Key bindings. Every action runs a registry command line.
struct KeyAction {
    const char* id;
    const char* label;
    const char* command;
    const char* defKeys;
    bool scalable;   // Shift = fine, Ctrl = coarse (tokens @rot/@trans)
};
const std::vector<KeyAction>& key_actions();
int key_from_name(const std::string& n);
std::string key_name(int key);
struct KeySpec { int key = 0; int mods = 0; };
std::vector<KeySpec> parse_key_specs(const std::string& s);
std::string format_key_spec(int key, int mods);

// ------------------------------------------------------------------ camera / plane
struct Camera {
    Vec3 target;
    double dist = 400;
    Vec3 right{1, 0, 0}, up{0, 0, 1}, back{0, -1, 0};
    bool ortho = false;
    std::string viewName = "anterior";
};

enum ClipMode { CLIP_OFF = 0, CLIP_ABOVE, CLIP_BELOW, CLIP_SLAB, CLIP_GHOST };
enum SliceMode { SL_GRAY = 0, SL_LABEL, SL_BLEND };
enum BaseOri { BASE_AXIAL = 0, BASE_CORONAL, BASE_SAGITTAL };

struct PlaneState {
    Vec3 c, u{1, 0, 0}, v{0, -1, 0}, n{0, 0, -1};
    BaseOri base = BASE_AXIAL;
    ClipMode clip = CLIP_OFF;
    bool ghostKeepAbove = true;
    float slabMm = 10.f;
    float rotStep = 5.f, transStep = 2.f;
    int capMode = 1;           // 0 off, 1 auto (cap when clipping), 2 on
    SliceMode slice = SL_GRAY;
    std::string channel;       // gray source name
    float blend = 0.5f;
};
void base_frame(BaseOri b, Vec3& u, Vec3& v, Vec3& n);
const char* clip_name(ClipMode m);
const char* slice_name(SliceMode m);
const char* base_name(BaseOri b);

// ------------------------------------------------------------------ model data
struct GpuMesh {
    GLuint vao = 0, vbo = 0, ebo = 0;
    int nIdx = 0;
    int label = 0;
    std::string name;
    Vec3 bmin, bmax, centroid;
    size_t fullTris = 0, dispTris = 0;
};

struct GrayEntry {
    std::string name;            // "T2", "nT2", "volume", ...
    const dicom::VolumeF* vol = nullptr;
    float wc = 0, ww = 0;        // current window (0/0 = not computed)
    bool autoWL = true;
    float lo = 0, hi = 1, vmax = 1;   // robust range and max
    float vmin = 0;              // min(0, smallest finite value): texture offset for signed data (CT HU)
    std::string units;           // e.g. "HU", "x muscle" (empty for raw / unknown)
    std::string preset;          // window preset name of the current window ("" = manual / auto)
    bool statsDone = false;
};

struct VolTex {
    GLuint id = 0;
    int dims[3] = {0, 0, 0};     // original voxel dims
    Mat4 w2t;                    // world -> texture coords
    std::string key;
    float vmax = 1.f;
    float vmin = 0.f;            // texel 0 = vmin, texel 65535 = vmax (signed data stays exact)
};

struct Probe {
    bool valid = false;
    Vec3 world, ijk;
    bool inVol = false;
    double value = 0;
    std::string channel;
    std::string units;
    int label = -1;
    std::string labelName;
    std::string text;
};

struct Job {
    std::thread th;
    std::atomic<bool> done{false};
    std::atomic<bool> running{false};
    std::string name;
    std::mutex m;
    std::string status;          // latest status line (guarded by m)
    std::string log;             // accumulated log (guarded by m)
    std::function<void()> finish;  // main thread, after worker returns
    bool failed = false;
    std::string err;
    std::chrono::steady_clock::time_point t0;
    void say(const std::string& s) {
        std::lock_guard<std::mutex> l(m);
        status = s;
        log += s + "\n";
    }
};

struct HistCache {
    int ch = -1, cls = -1, version = -1;
    float lo = 0.f, hi = 1.f;    // value axis of data (signed; channel display range)
    std::vector<double> data;
    bool pending = false;
    std::future<std::vector<double>> fut;
};

struct Dialogs {
    bool open = false, series = false, saveAs = false, exportMesh = false;
    bool exportModel = false, exportView = false, isolate = false, volume = false;
    std::string browsePath, browseSel, saveName;
    int saveKind = 0;            // 0 mesh, 1 slice, 2 config, 3 config load
};

struct UiState {
    bool legend = true, inset = false, bbox = false, help = false, hud = true, axes = true;
    bool meshes = true, tissues = false, prefs = false, console = false;
    bool showJob = true;
    bool prefsSettings = false;
    bool autoApply = false;
};

struct ShotReq {
    std::string path;
    int w = 0, h = 0;
    int delay = 0;
    bool active = false;
};

struct SceneJob;

// ------------------------------------------------------------------ display / volume rendering
enum DisplayMode { DISP_MESH = 0, DISP_VOLUME, DISP_HYBRID };
const char* display_name(DisplayMode m);

struct VolumeView {
    DisplayMode display = DISP_MESH;
    std::string mode = "label";      // label | intensity | mip
    std::string tf = "window";       // window | preset name (volume_render.h) | TF JSON file
    float quality = 1.f;             // step = 0.5 / quality voxels
    float resScale = 1.f;            // fraction of the viewport resolution for the ray marcher
    float opacity = 1.f;             // global opacity factor
    bool jitter = true, shading = true, maskHidden = true;
    bool forceCpu = false;           // --cpu-volume / volume.cpu 1
    // runtime (GPU)
    bool gpuOk = false;
    std::string gpuErr;
    std::string path;                // "gpu" | "cpu" | "" (nothing drawn last frame)
    dicom::TransferFunction tfCur;   // resolved TF (intensity / MIP)
    std::string tfKey, tfErr, camKey;
    double tfRangeLo = 0, tfRangeHi = 1;
    GLuint prog = 0, compProg = 0, tfTex = 0;
    GLuint sceneFbo = 0, sceneColor = 0, sceneDepth = 0, copyFbo = 0, depthCopy = 0;
    int sceneW = 0, sceneH = 0;
    GLuint volFbo = 0, volColor = 0;
    int volW = 0, volH = 0;
    // runtime (CPU fallback)
    GLuint cpuTex = 0;
    std::string cpuKey, cpuDataKey;
    int cpuW = 0, cpuH = 0;
    bool cpuLow = false;
    double lastChange = 0;
    std::shared_ptr<dicom::VolumeF> cpuScalar;
    std::shared_ptr<dicom::LabelVolume> cpuLabels;
    double lastMs = 0;
    long renders = 0;
    int frame = 0;
};

// ------------------------------------------------------------------ isolation / ROI / editing
struct RoiState {
    bool active = false;
    Vec3 lo, hi;                     // axis-aligned box, LPS mm
};
struct IsoState {
    bool pickMode = false;           // clicks in 3D / on the inset set the seed
    std::string classes = "auto";    // auto (class at the seed) | all | comma list of names
    int connectivity = 26;
    float splitMm = 0.f;
    bool active = false;
    int id = 0;                      // temporary class id
    std::string name = "isolated";
    Vec3 seedWorld;
    int seedIjk[3] = {0, 0, 0};
    std::vector<int> classIds;       // classes used for the last isolation
    std::vector<uint32_t> idx;       // voxel indices of the structure
    size_t voxels = 0;
    double mm3 = 0;
    bool splitApplied = false, seedMoved = false;
    int cores = 0;
    std::string msg;
};
struct PaintState {
    int mode = 0;                    // 0 off, 1 paint, 2 erase
    float radiusMm = 3.f;
    bool disc = true;                // disc in the plane (else sphere)
    std::string cls;                 // target class name
    dicom::LabelEdits edits;
    bool stroking = false;
    std::vector<int> touched;        // classes changed by the current stroke
    long strokes = 0;
    std::string file;                // edits file of the project (after save / load)
    bool loaded = false;
    dicom::LabelVolume strokeBefore; // effective labels before the current stroke
    Vec3 lastDab;
    bool lastDabValid = false;
};
struct LabelSubUpload {               // pending partial label texture upload (voxel box, inclusive)
    bool pending = false;
    int lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
};
struct BoneFieldState {
    bool active = false;
    int id = 0;                      // temporary class id of the mesh
    std::string source;              // "file:<name>" or "labels"
    double iso = 0.5;
    size_t triangles = 0;
};
struct ExportReport {
    std::string kind, path, text;    // last export: "model" | "view" | "figure"
    std::vector<std::string> files;
    int width = 0, height = 0, tiles = 0;
    bool ok = false;
    std::vector<dicom::MeshReport> items;
    int legendEntries = 0, bits = 8, panels = 0;
};
// Export dialog state (File > Export 3D model / Export view)
struct ModelExportUi {
    std::string path = "export/model.glb";
    int format = 0;                  // glb gltf obj stl ply 3mf
    int units = 0, frame = 0, orient = 0;
    bool visibleOnly = true, isolatedOnly = false, full = false, roi = false, mergeStl = false;
    int smooth = 0;
    float decimate = 1.f;
    std::vector<std::string> tissues;  // explicit selection (empty = visible)
};
struct ViewExportUi {
    std::string path = "export/view.png";
    int what = 0;                    // 0 current view, 1 high resolution, 2 plane image, 3 figure
    int w = 3840, h = 2160;
    int format = 0;                  // png jpg tiff
    bool transparent = false, legend = true, scalebar = false, orient = true, cube = true, volumes = true;
    int corner = 1;                  // tl tr bl br
    float fontScale = 1.f;
    std::string title;
    int rows = 2, cols = 2;
    std::vector<std::string> panels = {"3d", "axial", "coronal", "sagittal"};
    std::vector<std::string> titles;
    std::string layoutPath = "export/figure_layout.json";
    GLuint previewTex = 0;
    int previewW = 0, previewH = 0;
};

struct App {
    // window / gl
    GLFWwindow* win = nullptr;
    bool headless = false, verbose = false, noGpu = false;
    int fbW = 1280, fbH = 800;
    int winW = 0, winH = 0;          // window size in screen coordinates (HiDPI: framebuffer = window x scale)
    float fbScale = 1.f;             // framebuffer pixels per screen coordinate (2 on a Retina display)
    float fontDensity = 1.f;         // rasterizer density of the ImGui font atlas (follows fbScale)
    int reqW = 0, reqH = 0;          // window.size request, applied by the main loop
    GLuint tgtFbo = 0, tgtColor = 0, tgtDepth = 0;
    std::string glRenderer, glVersion;
    long frames = 0;
    int maxTex3D = 512;
    bool quit = false;
    int errors = 0, commandsRun = 0;

    // state
    Prefs prefs;
    std::string prefsPath;
    bool prefsEnabled = true;
    Camera cam;
    PlaneState pl;
    UiState ui;
    Dialogs dlg;
    dicom::Project prj;
    bool hasProject = false;      // channels/labels/config loaded from a project or build
    std::string sourcePath, sourceKind;  // dicom|project|volume|mesh|stack
    std::string cacheDir;
    bool cacheDirExplicit = false;   // --cache given: used for every DICOM study opened
    dicom::VolumeF singleVol;       // single-volume mode
    std::vector<GrayEntry> grays;
    int grayCur = -1;
    bool hasLabels = false;
    int labelVersion = 0;
    int maskVersion = -1;
    bool maskUsable = false;
    std::vector<dicom::ClassStats> stats;
    dicom::TissueConfig cfgApplied;
    bool segDirty = false;
    std::chrono::steady_clock::time_point lastEdit;
    bool applyAgain = false;
    Vec3 bmin, bmax, sceneCenter;
    double sceneRadius = 100;
    bool haveBounds = false;
    std::vector<Vec3> volCorners;  // 8 corners of the reference volume (LPS)
    std::vector<GpuMesh> gm;
    size_t totalFullTris = 0, totalDispTris = 0;
    bool lutDirty = true;
    int selTissue = -1;
    // Defaults of the current preset (range editor: default ranges, per-class reset); loaded
    // lazily by preset_defaults() and cached by preset name.
    dicom::TissueConfig presetDefaults;
    std::string presetDefaultsName;
    bool presetDefaultsLoaded = false, presetDefaultsOk = false;
    // Presets offered by the tissue panel's preset switcher: {id, label, modality}.
    std::vector<std::array<std::string, 3>> presetList;

    // gl resources
    GLuint progMesh = 0, progMeshRoi = 0, progCap = 0, progLine = 0;
    GLuint lineVao = 0, lineVbo = 0, quadVao = 0, quadVbo = 0;
    GLuint lutTex = 0;
    VolTex grayTex, labTex;
    GLuint insetFbo = 0, insetTex = 0, insetDepth = 0;
    int insetRes = 512;
    int viewW = 1, viewH = 1;

    // input state
    bool dragActive = false;
    int dragButton = -1;
    bool dragCtrl = false;
    double lastMx = 0, lastMy = 0;
    std::string rebinding;                       // action id being rebound
    std::deque<std::pair<int, int>> keyEvents;   // (glfw key, mods)
    bool pickReq = false;
    int pickX = 0, pickY = 0;
    Probe probe;

    // commands
    std::deque<std::string> cmdq;
    int blockFrames = 0;
    bool blockJobs = false;
    std::deque<std::string> logLines;
    std::vector<std::string> history;
    ShotReq shot;
    std::string stateFileEnv;

    // jobs
    Job job;
    HistCache hist[2 * dicom::kNumChannels];   // [ch] whole volume, [kNumChannels+ch] current class
    int histVersionAll = 0;
    // dicom flow
    dicom::ScanResult scan;
    bool scanned = false;
    std::vector<std::pair<std::string, int>> pick;   // forced stacks by channel name (series.pick / --stack)
    dicom::ProjectOptions popt;
    std::string buildDir;
    std::string pendingMsg;       // one-shot message popup text
    float jobProgress = -1.f;
    bool autoBuild = false, forceRebuild = false, pickSeries = false;
    int stackOnly = -1;
    // preset/modality the scanned study would be built with (series picker columns)
    std::string scanModality, scanPreset, scanWhy;
    std::vector<std::string> scanChannels;
    bool scanThenLoad = false;
    int hoverInset = 0;
    float insetCursor[2] = {0, 0};
    float insetRect[4] = {0, 0, 0, 0};   // screen rectangle of the plane image (x, y, w, h)

    // display modes, tools, exports
    std::string glslHeader = "#version 330 core\n";
    VolumeView vol;
    RoiState roi;
    IsoState iso;
    PaintState paint;
    BoneFieldState field;
    dicom::LabelVolume labBase;       // labels before edits / isolation overlay (valid when haveBase)
    bool haveBase = false;
    std::vector<dicom::Mesh> tempMeshes;  // isolated structure / bone field meshes (not saved)
    int pickPurpose = 0;              // 0 camera recenter, 1 isolation seed
    ExportReport lastExport;
    ModelExportUi mexp;
    ViewExportUi vexp;
    bool renderingExport = false;     // offscreen export pass (no UI, no picking)
    Mat4 projOverride;                // tile projection (export) when useProjOverride
    bool useProjOverride = false;
    int maxRenderbuffer = 4096, maxViewport[2] = {4096, 4096};
    int exportMaxTile = 0;            // > 0: tile size limit for high-resolution exports (tests)
    GLuint boneSetTex = 0;
    std::string boneSetKey;
    std::set<int> remeshPending;      // classes waiting for a re-mesh after label edits
    LabelSubUpload labSub;
    std::string lastCleanup;
    dicom::FigureSpec figSpec;        // figure builder layout
};

// ------------------------------------------------------------------ common helpers
void log(App& a, const std::string& s);
std::string fmt(const char* f, ...);
std::string lower(const std::string& s);
bool parse_bool(const std::string& s, bool cur, bool* ok = nullptr);
bool parse_double(const std::string& s, double& v);

// ------------------------------------------------------------------ commands (cmds.cpp)
struct CmdResult {
    bool ok = true;
    std::string msg;
};
typedef CmdResult (*CmdFn)(App&, const std::vector<std::string>&);
struct CmdDef {
    const char* name;
    const char* args;
    const char* doc;
    CmdFn fn;
};
const std::vector<CmdDef>& command_table();
std::vector<std::string> tokenize(const std::string& line);
CmdResult run_command(App& a, const std::string& line, int modsScale = 0);
void queue_command(App& a, const std::string& line);
void process_queue(App& a);
void handle_key(App& a, int key, int mods, bool repeat = false);
std::string command_help_text();
JV state_json(App& a);

// ------------------------------------------------------------------ navigation (nav.cpp)
Mat4 view_matrix(const Camera& c);
Mat4 proj_matrix(const App& a, double aspect, double& nearP, double& farP);
void cam_view(App& a, const std::string& name);
bool cam_view_ok(const std::string& name);
void cam_reset(App& a);
void cam_fit(App& a);
void cam_arcball(App& a, double x0, double y0, double x1, double y1);
void cam_pan_px(App& a, double dx, double dy);
void cam_zoom(App& a, double f);
void cam_rotate(App& a, const std::string& what, double deg);
void plane_reset(App& a, bool recenter);
void plane_rotate(App& a, int axis, double deg);
void plane_arcball(App& a, double x0, double y0, double x1, double y1);
void plane_translate(App& a, int axis, double mm);
void plane_angles(const App& a, double& tiltU, double& tiltV, double& roll);
double plane_dist(const App& a, const Vec3& p);

// ------------------------------------------------------------------ model (model.cpp)
void rebuild_bounds(App& a);
void rebuild_grays(App& a);
GrayEntry* cur_gray(App& a);
int gray_index(App& a, const std::string& name);
void ensure_gray_stats(GrayEntry& g);
void model_clear(App& a);
void adopt_project(App& a, dicom::Project&& p, const std::string& kind);
void adopt_volume(App& a, dicom::VolumeF&& v);
void adopt_meshes(App& a, std::vector<dicom::Mesh>&& m);
void upload_all_meshes(App& a);
void upload_one_mesh(App& a, const dicom::Mesh& m);
void probe_world(App& a, const Vec3& w);
bool open_path(App& a, const std::string& path, std::string* err);
bool start_remesh(App& a, bool forceAll, std::string* err);
bool start_build(App& a, std::string* err);
bool start_scan(App& a, const std::string& dir, std::string* err);
void poll_jobs(App& a);
void tick_auto_apply(App& a);
bool job_busy(App& a);
void mark_seg_dirty(App& a);
void refresh_seg_dirty(App& a);
bool project_save(App& a, std::string* err);
bool export_meshes(App& a, const std::string& path, const std::vector<std::string>& names, std::string* err, bool full = false);
bool export_slice(App& a, const std::string& path, std::string* err);
void tissue_defaults(App& a);
// Default project cache of a DICOM study directory: <parent>/dicomview_cache/<study name>.
std::string default_cache_dir(const std::string& study);
// Working directory as the user typed it: $PWD when it names the same directory as getcwd()
// (so a study opened through a symlink alias never shows the link target), else getcwd().
std::string logical_cwd();
// Default configuration of the current preset (nullptr when it cannot be loaded).
const dicom::TissueConfig* preset_defaults(App& a);
// Reset one class (ranges, priority, enabled flag, rules) to the preset default; display
// settings (color, opacity, visibility) are kept. False when the preset has no such class.
bool tissue_reset_class(App& a, const std::string& name, std::string* err);
// True when the class's classification settings equal the preset default.
bool tissue_is_default(App& a, const dicom::TissueClass& c);
// Presets of the given modality ("" = all) for the preset switcher.
const std::vector<std::array<std::string, 3>>& preset_list(App& a);
void apply_pref_colors(App& a);
void sync_slice_defaults(App& a);
const dicom::TissueClass* tissue_find(App& a, const std::string& name);
dicom::TissueClass* tissue_find_mut(App& a, const std::string& name);
void request_hist(App& a, int slot, int ch, int cls);
// Channel helpers. Class ranges are indexed by config channel slot k (a.prj.cfg.channels[k]);
// data lives in MultiChannel slots (named). Display range of config slot k (0..8 if unknown).
int mc_slot_of_cfg(const App& a, int k);
void cfg_display_range(const App& a, int k, float& lo, float& hi);
// Record a forced stack for channel NAME (-1 removes it); names are matched case-insensitively.
void set_pick(App& a, const std::string& name, int id);
int get_pick(const App& a, const std::string& name);
// Channel names usable with series.pick: the current config, the preset chosen for the
// scanned study and every known preset.
bool known_channel_name(const App& a, const std::string& name, std::string* canonical);
void tissue_set_visible_all(App& a, bool v);

// ------------------------------------------------------------------ gfx (gfx.cpp)
bool gfx_init(App& a, std::string* err);
void gfx_shutdown(App& a);
void gfx_make_target(App& a, int w, int h);
void gfx_render_scene(App& a);          // 3D scene into the current framebuffer
void gfx_render_inset(App& a);
void gfx_update_textures(App& a);
void gfx_draw_overlays(App& a);
bool body_mask_active(App& a);
std::vector<const dicom::TissueClass*> legend_classes(const App& a);         // ImGui draw-list overlays (axes, legend, hud)
bool gfx_save_png(const std::string& path, int w, int h, const std::vector<uint8_t>& rgba, std::string* err);
bool gfx_capture(App& a, const std::string& path, std::string* err);
std::string screenshot_path(App& a, const std::string& p);
Vec3 inset_to_world(const App& a, double nx, double ny);   // nx,ny in [0,1], origin top-left
double inset_extent(const App& a);
bool gray_available(const App& a);

bool meshes_shown(const App& a);
GLuint gfx_make_program(App& a, const char* vs, const char* fs, std::string* err);
GLint gfx_uniform(GLuint p, const char* n);
void gfx_set_mat4(GLint loc, const Mat4& m);
void gfx_draw_texture(App& a, GLuint tex, int blend);
Mat4 gfx_view_proj(App& a, int W, int H, Mat4& view, Mat4& proj);
void gfx_render_scene_into(App& a, int W, int H, bool transparentBg);
// Offscreen (tiled) rendering of the 3D scene / of a plane image into an RGBA8 image
// (straight alpha; opaque unless transparent).
bool gfx_render_offscreen(App& a, int W, int H, bool transparent, dicom::Image& out, int* tiles, std::string* err);
bool gfx_render_plane(App& a, int W, int H, const Vec3& c, const Vec3& u, const Vec3& v, double heightMm, bool transparent,
                      dicom::Image& out, int* tiles, std::string* err);

// ------------------------------------------------------------------ volume rendering (volren.cpp)
bool volren_init(App& a, std::string* err);
bool volume_visible(const App& a);
void volren_draw(App& a, const Mat4& view, const Mat4& proj, int W, int H);
bool volren_pick(App& a, const Mat4& vp, int px, int py, int W, int H, Vec3& out);
const std::vector<CmdDef>& volume_commands();
void volume_state_json(App& a, JV& j);

// ------------------------------------------------------------------ tools (tools.cpp)
std::vector<int> bone_class_ids(const App& a);
void tools_clear(App& a);
void tools_after_adopt(App& a);
void tools_after_reclassify(App& a);
bool tools_save_project(App& a, std::string* err);
void refresh_effective_labels(App& a);
void start_class_remesh(App& a, const std::set<int>& ids);
void replace_meshes(App& a, const std::set<int>& ids, std::vector<dicom::Mesh>&& ms);
bool isolate_start(App& a, const Vec3& w, std::string* err);
void paint_begin(App& a);
void paint_dab(App& a, const Vec3& w);
void paint_end(App& a);
const std::vector<CmdDef>& tools_commands();
void tools_state_json(App& a, JV& j);
bool start_job(App& a, const std::string& name, std::function<void(Job&)> work, std::function<void()> finish);

// ------------------------------------------------------------------ exports (export.cpp)
const std::vector<CmdDef>& export_commands();
void export_state_json(App& a, JV& j);

// ------------------------------------------------------------------ ui (ui.cpp, ui_tools.cpp)
void ui_draw(App& a);
bool ui_console_has_keyboard();      // console window focused / input active (no hotkeys)
const char* ui_console_input();      // current console input text (state JSON, GUI test sync)
void tools_refresh_counts(App& a);   // tissue voxel counts from the effective labels
void ui_style();
void ui_tools_menu_file(App& a);
void ui_tools_menu_view(App& a);
void ui_tools_menu_tools(App& a);
void ui_tools_draw(App& a);
bool ui_inset_mouse(App& a, double nx, double ny, bool hovered);

}  // namespace mv
