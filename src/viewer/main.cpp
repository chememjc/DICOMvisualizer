// main.cpp - dicomview: interactive OpenGL viewer for DICOM MRI studies, projects, volumes and meshes.
#ifdef __linux__
#include <unistd.h>
#ifdef __linux__
#include <dlfcn.h>
#endif
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <mutex>
#include <thread>

#include "app.h"
#include "cpu_affinity.h"
#include "platform.h"
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"

using namespace mv;

static App* g_app = nullptr;
static float g_scrollY = 0.f;

static const char* kUsage = R"TXT(dicomview - interactive OpenGL 3D viewer for DICOM MRI and CT

usage: dicomview [options] [PATH]

PATH is one of
  a DICOM study directory   scanned; GUI shows a series picker, CLI uses --stack NAME=ID (or auto);
                            modality (MR/CT) and tissue preset are chosen automatically unless given;
                            a project is built in a background thread and cached in --cache DIR
                            (default: <PATH>/../dicomview_cache/<name of PATH>; an existing cache of the same
                            study is reused unless --rebuild)
  a project directory       (contains project.json: channels, labels.nii.gz, tissues.json, model.glb)
  a volume file             .nii .nii.gz .nrrd .nhdr  (no labels: label mode is disabled)
  a mesh file               .glb .gltf .ply .obj .stl (no volume: no capping, plane still clips)

options
  --headless            hidden window, offscreen render (auto-wraps in xvfb-run when no DISPLAY on Linux)
  --size WxH            window / offscreen size (default 1280x800)
  --window              keep a real window even with --screenshot / --dump-state
  --cmd "CMD"           run a registry command (repeatable); see --list-commands
  --script FILE         run commands from FILE (one per line, # comments)
  --repl                read commands from stdin
  --screenshot FILE     headless shortcut: run commands, save a PNG, exit
  --dump-state FILE     write the state JSON after the script, then exit (headless)
  --stack ID            view a single DICOM stack as a plain volume (no processing)
  --stack NAME=ID       force stack ID for preset channel NAME when building a project (repeatable,
                        e.g. --stack HU=2 or --stack T2=4); --t2/--t1/--stir ID are aliases
  --preset NAME|PATH    tissue preset for building (mr_spine, mr_brain, ct_default, ...; default auto)
  --modality auto|mr|ct study modality for building (default auto: CT if CT stacks dominate)
  --cache DIR           project cache directory for DICOM input
  --rebuild             ignore an existing cache
  --prefs FILE          preferences file (default ~/.config/dicomview/prefs.json, on Windows
                        %APPDATA%\dicomview\prefs.json); --no-prefs ignores it
  --no-gpu              do not use CUDA in the processing library
  --igpu                do not offload rendering to the NVIDIA GPU (also DICOMVIEW_NO_PRIME=1)
  --pick-series         with a DICOM dir: stop at the series picker instead of building automatically
  --cpu-volume          volume rendering with the CPU ray caster (also used when the GL path fails)
  --glsl 330|150        shader language version (default 330 core; 150 on macOS)
  --cores p|e|all       CPU core class for processing threads
  -v                    verbose (prints GL_RENDERER, log lines)
  --list-commands       print all registered commands and exit
  --version             print the version and exit
  --help                this text
exit status is non-zero if any command or job failed.

mouse: left-drag trackball, right/middle-drag pan, wheel zoom, double-click recenter,
       Ctrl+left-drag rotate the slicing plane, Ctrl+wheel move the plane along its normal.
keys (rebindable in Preferences, press H for the list): numpad 8/2 4/6 7/9 rotate the plane, +/- translate,
       arrows in-plane, 5 reset, 0 base orientation, . flip side, Enter clip mode, / * step sizes,
       G slice mode, L legend, T tissues, P prefs, B bbox, I inset, M meshes, 1-6 views, R reset, O ortho,
       ` console, S/F12 screenshot, Ctrl+O/S/Q, V display mode, W CT window preset, Shift+B bone outline,
       Shift+E edge-enhanced gray, Shift+I isolation pick, Ctrl+Z/Y undo/redo label edits,
       Ctrl+E export 3D model, Ctrl+Shift+E export view. Shift = fine, Ctrl = coarse.
hybrid graphics: on Linux with an NVIDIA GPU, dicomview re-executes itself with PRIME render offload
       (__NV_PRIME_RENDER_OFFLOAD=1 __GLX_VENDOR_LIBRARY_NAME=nvidia); falls back to the default GPU if
       that fails. tools/dicomview-nvidia.sh forces it explicitly. Use -v to see GL_RENDERER.
)TXT";

// ------------------------------------------------------------------ GLFW callbacks
#ifdef _WIN32
extern "C" __declspec(dllimport) short __stdcall GetKeyState(int vk);

// With NumLock on, Windows releases Shift for the duration of a keypad key and reports the key as the cursor
// key printed on it (Shift + keypad 8 = Up). GLFW still names the keypad key, so this pair means "Shift is held".
static bool keypad_shift_held(int key) {
    static const int cursor[10] = {0x2D, 0x23, 0x28, 0x22, 0x25, 0x0C, 0x27, 0x24, 0x26, 0x21};   // VK codes of keypad 0..9
    if (key < GLFW_KEY_KP_0 || key > GLFW_KEY_KP_9 || !(GetKeyState(0x90) & 1)) return false;    // 0x90: NumLock
    return GetKeyState(cursor[key - GLFW_KEY_KP_0]) < 0;
}
#endif

static void cb_key(GLFWwindow* w, int key, int sc, int action, int mods) {
#ifdef _WIN32
    if (keypad_shift_held(key)) mods |= GLFW_MOD_SHIFT;
#endif
    ImGui_ImplGlfw_KeyCallback(w, key, sc, action, mods);
    if (!g_app || (action != GLFW_PRESS && action != GLFW_REPEAT)) return;
    ImGuiIO& io = ImGui::GetIO();
    if (g_app->rebinding.empty() && (io.WantTextInput || ui_console_has_keyboard()) && key != GLFW_KEY_ESCAPE &&
        !(mods & GLFW_MOD_CONTROL))
        return;
    handle_key(*g_app, key, mods, action == GLFW_REPEAT);
}
static void cb_char(GLFWwindow* w, unsigned c) { ImGui_ImplGlfw_CharCallback(w, c); }
static bool g_dblClick = false;
// Ctrl at the last button press / wheel step. ImGui looks for the key press of Ctrl, but a desktop can keep it
// for itself (GNOME with "locate pointer"): the state that comes with the mouse event is right in every case.
static bool g_clickCtrl = false, g_wheelCtrl = false;
static bool x11_ctrl_down() {   // GLFW does not report the modifiers of a wheel step
#ifdef __linux__
    using GetDisplay = void* (*)();
    using RootWindow = unsigned long (*)(void*);
    using QueryPointer = int (*)(void*, unsigned long, unsigned long*, unsigned long*, int*, int*, int*, int*, unsigned*);
    static void* lib = dlopen("libX11.so.6", RTLD_LAZY | RTLD_NOLOAD);
    static auto display = (GetDisplay)dlsym(RTLD_DEFAULT, "glfwGetX11Display");
    static auto root = lib ? (RootWindow)dlsym(lib, "XDefaultRootWindow") : nullptr;
    static auto query = lib ? (QueryPointer)dlsym(lib, "XQueryPointer") : nullptr;
    void* d = display && root && query ? display() : nullptr;
    if (!d) return false;
    unsigned long r, c;
    int rx, ry, x, y;
    unsigned mask = 0;
    query(d, root(d), &r, &c, &rx, &ry, &x, &y, &mask);
    return mask & 4;   // ControlMask
#else
    return false;
#endif
}
static void cb_mouse(GLFWwindow* w, int b, int a, int m) {
    ImGui_ImplGlfw_MouseButtonCallback(w, b, a, m);
    if (a == GLFW_PRESS) g_clickCtrl = m & GLFW_MOD_CONTROL;
    // frame-rate independent double-click detection (0.4 s, 6 px)
    static double lastT = -10, lx = 0, ly = 0;
    if (b == GLFW_MOUSE_BUTTON_LEFT && a == GLFW_PRESS) {
        double t = glfwGetTime(), x, y;
        glfwGetCursorPos(w, &x, &y);
        if (t - lastT < 0.4 && std::fabs(x - lx) < 6 && std::fabs(y - ly) < 6) { g_dblClick = true; lastT = -10; }
        else { lastT = t; lx = x; ly = y; }
    }
}
static void cb_scroll(GLFWwindow* w, double x, double y) { ImGui_ImplGlfw_ScrollCallback(w, x, y); g_scrollY += (float)y; g_wheelCtrl = x11_ctrl_down(); }
static void cb_cursor(GLFWwindow* w, double x, double y) { ImGui_ImplGlfw_CursorPosCallback(w, x, y); }
static void cb_enter(GLFWwindow* w, int e) { ImGui_ImplGlfw_CursorEnterCallback(w, e); }
static void cb_focus(GLFWwindow* w, int f) { ImGui_ImplGlfw_WindowFocusCallback(w, f); }

// ------------------------------------------------------------------ mouse -> commands
// Ctrl modifier of the mouse actions (Ctrl+drag rotates the plane, Ctrl+wheel moves it). With the
// macOS behaviours ImGui swaps Ctrl and Cmd (io.KeyCtrl = Cmd, io.KeySuper = the Control key) and
// turns Control+left click into a right click; on macOS either key counts and that click is a
// Ctrl+left drag again.
static bool mouse_ctrl(const ImGuiIO& io) {
#ifdef __APPLE__
    return io.KeyCtrl || io.KeySuper;
#else
    return io.KeyCtrl;
#endif
}
static bool g_dragCtrlLeft = false;   // drag button is ImGui's right button, but the gesture is Ctrl+left
static void do_mouse(App& a) {
    ImGuiIO& io = ImGui::GetIO();
    float sx = io.DisplayFramebufferScale.x > 0 ? io.DisplayFramebufferScale.x : 1.f;
    float sy = io.DisplayFramebufferScale.y > 0 ? io.DisplayFramebufferScale.y : 1.f;
    double mx = io.MousePos.x * sx, my = io.MousePos.y * sy;
    bool valid = io.MousePos.x > -1e5f;
    double W = std::max(1, a.viewW), H = std::max(1, a.viewH);
    if (a.iso.pickMode && valid && !io.WantCaptureMouse && ImGui::IsMouseClicked(0) && !mouse_ctrl(io) && !g_clickCtrl) {
        // isolation pick: the click seeds the component instead of starting a trackball drag
        run_command(a, fmt("isolate.seed_screen %d %d", (int)mx, (int)my));
        a.iso.pickMode = false;   // one pick per activation (Shift+I again for the next)
        g_dblClick = false;
        g_scrollY = 0;
        return;
    }
    if (!a.dragActive && valid && !io.WantCaptureMouse) {
        for (int b = 0; b < 3; b++)
            if (ImGui::IsMouseClicked(b)) {
                a.dragActive = true;
                a.dragButton = b;
                a.dragCtrl = mouse_ctrl(io) || g_clickCtrl;
                g_dragCtrlLeft = b == 1 && io.MouseCtrlLeftAsRightClick;
                if (g_dragCtrlLeft) a.dragCtrl = true;
                a.lastMx = mx;
                a.lastMy = my;
                break;
            }
    }
    if (g_dblClick) {
        g_dblClick = false;
        if (valid && !io.WantCaptureMouse) run_command(a, fmt("camera.pick %d %d", (int)mx, (int)my));
    }
    if (a.dragActive) {
        if (!ImGui::IsMouseDown(a.dragButton)) { a.dragActive = false; }
        else if (valid && (mx != a.lastMx || my != a.lastMy)) {
            double x0 = 2.0 * a.lastMx / W - 1.0, y0 = 1.0 - 2.0 * a.lastMy / H, x1 = 2.0 * mx / W - 1.0, y1 = 1.0 - 2.0 * my / H;
            if (a.dragButton == 0 || g_dragCtrlLeft) {
                // aspect-correct trackball: scale x by aspect so the ball is round
                double asp = W / H;
                std::string c = (a.dragCtrl ? "plane.arcball " : "camera.arcball ") + fmt("%.6f %.6f %.6f %.6f", x0 * std::min(1.0, asp), y0 * std::min(1.0, 1.0 / asp) , x1 * std::min(1.0, asp), y1 * std::min(1.0, 1.0 / asp));
                run_command(a, c);
            } else {
                run_command(a, fmt("camera.pan %.3f %.3f", mx - a.lastMx, my - a.lastMy));
            }
            a.lastMx = mx;
            a.lastMy = my;
        }
    }
    if (valid && !io.WantCaptureMouse && io.MouseWheel != 0.f) {
        float wv = io.MouseWheel;
        if (mouse_ctrl(io) || g_wheelCtrl) run_command(a, fmt("plane.translate n %.6g", wv * a.pl.transStep));
        else {
            double f = std::pow(1.12, (double)wv * a.prefs.zoomSens * (a.prefs.invertZoom ? -1 : 1));
            run_command(a, fmt("camera.zoom %.6f", f));
        }
    }
    g_scrollY = 0;
}

// ------------------------------------------------------------------ HiDPI fonts
// ImGui lays out in screen coordinates and the backend scales the draw data by the framebuffer
// scale (2 on Retina displays). The font atlas is rasterized at that density so text stays crisp
// instead of being magnified from a 1x atlas. Rebuilt when the window moves to a display with a
// different scale. Call outside ImGui::NewFrame / Render.
static float g_fontDensity = 0.f;
static void update_font_density(App& a, float scale) {
    scale = std::max(1.f, std::min(4.f, scale));
    if (std::fabs(scale - g_fontDensity) < 0.01f) return;
    ImGuiIO& io = ImGui::GetIO();
    bool rebuild = g_fontDensity > 0.f;
    g_fontDensity = scale;
    a.fontDensity = scale;
    if (rebuild) ImGui_ImplOpenGL3_DestroyFontsTexture();
    io.Fonts->Clear();
    ImFontConfig cfg;
    cfg.RasterizerDensity = scale;
    io.Fonts->AddFontDefault(&cfg);
    if (rebuild) ImGui_ImplOpenGL3_CreateFontsTexture();
}

// ------------------------------------------------------------------ stdin REPL
static std::mutex g_replMx;
static std::deque<std::string> g_replLines;
static std::atomic<bool> g_replEof{false};

int main(int argc, char** argv) {
    if (argc <= 1) dicom::plat::init_desktop_program();
    else dicom::plat::init_program();
    App* ap = new App();
    App& a = *ap;
    g_app = ap;
#ifdef __APPLE__
    a.glslHeader = "#version 150\n";
#endif
    std::vector<std::string> cmds, scripts;
    std::string path, shotFile, dumpFile;
    bool repl = false, windowForced = false, noPrefs = false, list = false, igpu = false;
    int W = 1280, H = 800;
    std::string cores;
    for (int i = 1; i < argc; i++) {
        std::string s = dicom::plat::native_path_to_generic(argv[i]);
        auto nx = [&](const char* what) -> std::string {
            if (i + 1 >= argc) { std::fprintf(stderr, "dicomview: %s needs a value\n", what); std::exit(2); }
            return dicom::plat::native_path_to_generic(argv[++i]);
        };
        if (s == "--help" || s == "-h") { std::fputs(kUsage, stdout); return 0; }
        else if (s == "--version") { std::printf("dicomview %s\n", DV_VERSION); return 0; }
        else if (s == "--list-commands") list = true;
        else if (s == "--headless") a.headless = true;
        else if (s == "--window") windowForced = true;
        else if (s == "--size") {
            std::string v = nx("--size");
            if (std::sscanf(v.c_str(), "%dx%d", &W, &H) != 2 || W < 64 || H < 64) { std::fprintf(stderr, "bad --size\n"); return 2; }
        }
        else if (s == "--cmd") cmds.push_back(nx("--cmd"));
        else if (s == "--script") scripts.push_back(nx("--script"));
        else if (s == "--repl") repl = true;
        else if (s == "--screenshot") shotFile = nx("--screenshot");
        else if (s == "--dump-state") dumpFile = nx("--dump-state");
        else if (s == "--stack") {
            std::string v = nx("--stack");
            size_t eq = v.find('=');
            if (eq == std::string::npos) a.stackOnly = std::atoi(v.c_str());
            else if (eq == 0 || eq + 1 >= v.size()) { std::fprintf(stderr, "dicomview: --stack expects ID or NAME=ID\n"); return 2; }
            else set_pick(a, v.substr(0, eq), std::atoi(v.c_str() + eq + 1));
        }
        else if (s == "--t2") set_pick(a, "T2", std::atoi(nx("--t2").c_str()));
        else if (s == "--t1") set_pick(a, "T1", std::atoi(nx("--t1").c_str()));
        else if (s == "--stir") set_pick(a, "STIR", std::atoi(nx("--stir").c_str()));
        else if (s == "--preset") { a.popt.preset = nx("--preset"); a.forceRebuild = true; }
        else if (s == "--modality") {
            a.popt.modality = lower(nx("--modality"));
            if (a.popt.modality != "auto" && a.popt.modality != "mr" && a.popt.modality != "ct") {
                std::fprintf(stderr, "dicomview: --modality must be auto, mr or ct\n");
                return 2;
            }
            if (a.popt.modality != "auto") a.forceRebuild = true;
        }
        else if (s == "--cache") { a.cacheDir = nx("--cache"); a.cacheDirExplicit = true; }
        else if (s == "--rebuild") a.forceRebuild = true;
        else if (s == "--prefs") a.prefsPath = nx("--prefs");
        else if (s == "--no-prefs") noPrefs = true;
        else if (s == "--no-gpu") a.noGpu = true;
        else if (s == "--igpu") igpu = true;
        else if (s == "--pick-series") a.pickSeries = true;
        else if (s == "--cpu-volume") a.vol.forceCpu = true;
        else if (s == "--glsl") {
            std::string v = nx("--glsl");
            if (v == "330") a.glslHeader = "#version 330 core\n";
            else if (v == "150") a.glslHeader = "#version 150\n";
            else { std::fprintf(stderr, "dicomview: --glsl must be 330 or 150\n"); return 2; }
        }
        else if (s == "--cores") cores = nx("--cores");
        else if (s == "-v" || s == "--verbose") a.verbose = true;
        else if (!s.empty() && s[0] == '-' && s.size() > 1) { std::fprintf(stderr, "dicomview: unknown option %s (see --help)\n", s.c_str()); return 2; }
        else path = s;
    }
    if (list) { std::fputs(command_help_text().c_str(), stdout); return 0; }
#ifndef __linux__
    (void)igpu;   // NVIDIA PRIME offload exists on Linux only
#endif
    if ((!shotFile.empty() || !dumpFile.empty()) && !windowForced) a.headless = true;
    if (!cores.empty()) {
        bool ok;
        dicom::CoreClass cc = dicom::parse_core_class(cores, &ok);
        if (!ok) { std::fprintf(stderr, "bad --cores (p|e|all)\n"); return 2; }
        dicom::set_default_core_class(cc);
    }
    if (!a.pick.empty()) a.forceRebuild = true;
    if (!a.popt.preset.empty()) {
        dicom::TissueConfig chk;
        std::string e;
        if (!dicom::load_preset(a.popt.preset, chk, &e)) { std::fprintf(stderr, "dicomview: --preset: %s\n", e.c_str()); return 2; }
    }

#ifdef __linux__
    if (a.headless && !std::getenv("DISPLAY") && !std::getenv("WAYLAND_DISPLAY") && !std::getenv("DICOMVIEW_NO_XVFB")) {
        setenv("DICOMVIEW_NO_XVFB", "1", 1);
        // rebuild properly: xvfb-run -a -s "..." exe args
        std::vector<char*> v2 = {(char*)"xvfb-run", (char*)"-a", (char*)"-s", (char*)"-screen 0 1920x1080x24"};
        for (int i = 0; i < argc; i++) v2.push_back(argv[i]);
        v2.push_back(nullptr);
        execvp("xvfb-run", v2.data());
        std::fprintf(stderr, "dicomview: no DISPLAY and xvfb-run not available\n");
    }
#endif

#ifdef __linux__
    {
        bool nv = ::access("/proc/driver/nvidia/version", R_OK) == 0;
        bool already = std::getenv("__NV_PRIME_RENDER_OFFLOAD") || std::getenv("DICOMVIEW_NO_PRIME") || std::getenv("DICOMVIEW_NO_XVFB");
        if (nv && !igpu && !already) {
            setenv("__NV_PRIME_RENDER_OFFLOAD", "1", 1);
            setenv("__GLX_VENDOR_LIBRARY_NAME", "nvidia", 1);
            setenv("DICOMVIEW_PRIME_TRIED", "1", 1);
            execv("/proc/self/exe", argv);
        }
    }
#endif
    // preferences
    if (a.prefsPath.empty()) a.prefsPath = prefs_default_path();
    a.prefsEnabled = !noPrefs;
    if (a.prefsEnabled) {
        std::string e;
        std::ifstream t(a.prefsPath, std::ios::binary);
        if (t.good()) { if (!prefs_load(a.prefs, a.prefsPath, &e)) std::fprintf(stderr, "dicomview: prefs: %s\n", e.c_str()); }
    }
    a.ui.legend = a.prefs.showLegend;
    a.ui.hud = a.prefs.showHud;
    a.ui.axes = a.prefs.showAxes;
    sync_slice_defaults(a);
    if (const char* e = std::getenv("DICOMVIEW_STATE_FILE")) a.stateFileEnv = e;

    // window
    auto primeFallback = [&]() {
#ifdef __linux__
        if (std::getenv("DICOMVIEW_PRIME_TRIED")) {
            unsetenv("__NV_PRIME_RENDER_OFFLOAD"); unsetenv("__GLX_VENDOR_LIBRARY_NAME"); unsetenv("DICOMVIEW_PRIME_TRIED");
            setenv("DICOMVIEW_NO_PRIME", "1", 1);
            std::fprintf(stderr, "dicomview: NVIDIA offload unavailable on this display, using the default GPU\n");
            execv("/proc/self/exe", argv);
        }
#endif
    };
#ifdef __APPLE__
    glfwInitHint(GLFW_COCOA_CHDIR_RESOURCES, GLFW_FALSE);   // in the app bundle: keep the working directory
#endif
    if (!glfwInit()) { primeFallback(); std::fprintf(stderr, "dicomview: glfwInit failed (no display? try --headless or xvfb-run)\n"); return 2; }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
#ifdef __APPLE__
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#endif
    if (a.headless) glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    else glfwWindowHint(GLFW_SAMPLES, 4);
    a.win = glfwCreateWindow(W, H, "dicomview", nullptr, nullptr);
    if (!a.win) { primeFallback(); std::fprintf(stderr, "dicomview: cannot create an OpenGL 3.3 core window\n"); glfwTerminate(); return 2; }
    glfwMakeContextCurrent(a.win);
    glfwSwapInterval(a.headless ? 0 : 1);
    glewExperimental = GL_TRUE;
    GLenum ge = glewInit();
    if (ge != GLEW_OK) { std::fprintf(stderr, "dicomview: glewInit: %s\n", (const char*)glewGetErrorString(ge)); return 2; }
    glGetError();
    std::string gerr;
    if (!gfx_init(a, &gerr)) { std::fprintf(stderr, "dicomview: %s\n", gerr.c_str()); return 2; }
    if (a.verbose) std::fprintf(stderr, "[dicomview] GL_RENDERER: %s\n[dicomview] GL_VERSION: %s\n[dicomview] max 3D texture: %d\n", a.glRenderer.c_str(), a.glVersion.c_str(), a.maxTex3D);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    ui_style();
    ImGui_ImplGlfw_InitForOpenGL(a.win, false);
#ifdef __APPLE__
    ImGui_ImplOpenGL3_Init("#version 150");
#else
    ImGui_ImplOpenGL3_Init("#version 330 core");
#endif
    glfwSetKeyCallback(a.win, cb_key);
    glfwSetCharCallback(a.win, cb_char);
    glfwSetMouseButtonCallback(a.win, cb_mouse);
    glfwSetScrollCallback(a.win, cb_scroll);
    glfwSetCursorPosCallback(a.win, cb_cursor);
    glfwSetCursorEnterCallback(a.win, cb_enter);
    glfwSetWindowFocusCallback(a.win, cb_focus);
    int baseW = W, baseH = H;
    if (a.headless) gfx_make_target(a, W, H);
    {
        int fw = 0, fh = 0, ww = 0, wh = 0;
        glfwGetFramebufferSize(a.win, &fw, &fh);
        glfwGetWindowSize(a.win, &ww, &wh);
        update_font_density(a, a.headless || ww <= 0 ? 1.f : (float)fw / (float)ww);
    }

    // initial load and scripts
    if (!path.empty()) {
        a.autoBuild = !a.pickSeries && (a.headless || !cmds.empty() || !scripts.empty() || !shotFile.empty() || !a.pick.empty());
        std::string e;
        if (!open_path(a, path, &e)) { std::fprintf(stderr, "dicomview: %s\n", e.c_str()); a.errors++; }
        else a.blockJobs = true;
    } else {
        cam_reset(a);
    }
    for (auto& c : cmds) queue_command(a, c);
    for (auto& sf : scripts) {
        std::ifstream f(sf, std::ios::binary);
        if (!f) { std::fprintf(stderr, "dicomview: cannot read script %s\n", sf.c_str()); return 2; }
        std::string line;
        while (std::getline(f, line)) queue_command(a, line);
    }
    if (!shotFile.empty()) queue_command(a, "screenshot \"" + shotFile + "\"");
    if (!dumpFile.empty()) queue_command(a, "state.dump \"" + dumpFile + "\"");
    if (!shotFile.empty() || !dumpFile.empty()) queue_command(a, "quit");
    std::thread replThread;
    if (repl) {
        replThread = std::thread([]() {
            std::string line;
            while (std::getline(std::cin, line)) { std::lock_guard<std::mutex> l(g_replMx); g_replLines.push_back(line); }
            g_replEof = true;
        });
        replThread.detach();
    }

    bool scripted = a.headless || !cmds.empty() || !scripts.empty();
    bool needRestore = false;
    double tLoaded = -1;
    long fLoaded = 0;
    while (!a.quit) {
        glfwPollEvents();
        if (tLoaded < 0 && !job_busy(a) && a.frames > 2 && (a.hasProject || !a.grays.empty() || !a.gm.empty())) { tLoaded = glfwGetTime(); fLoaded = a.frames; }
        if (!a.headless && glfwWindowShouldClose(a.win)) break;
        poll_jobs(a);
        tick_auto_apply(a);
        if (!a.remeshPending.empty() && !job_busy(a)) start_class_remesh(a, {});
        if (repl) {
            std::lock_guard<std::mutex> l(g_replMx);
            while (!g_replLines.empty()) { a.cmdq.push_back(g_replLines.front()); g_replLines.pop_front(); }
        }
        if (a.reqW > 0 && a.reqH > 0) {   // window.size
            if (a.headless) { baseW = a.reqW; baseH = a.reqH; gfx_make_target(a, baseW, baseH); }
            else glfwSetWindowSize(a.win, a.reqW, a.reqH);
            a.reqW = a.reqH = 0;
        }
        // size of the 3D target
        if (a.headless) {
            if (a.shot.active && a.shot.w > 0 && (a.fbW != a.shot.w || a.fbH != a.shot.h)) { gfx_make_target(a, a.shot.w, a.shot.h); needRestore = true; }
            else if (needRestore && !a.shot.active) { gfx_make_target(a, baseW, baseH); needRestore = false; }
            a.viewW = a.fbW; a.viewH = a.fbH;
        } else {
            glfwGetFramebufferSize(a.win, &a.viewW, &a.viewH);
            glfwGetWindowSize(a.win, &a.winW, &a.winH);
            a.fbScale = a.winW > 0 ? (float)a.viewW / (float)a.winW : 1.f;
            update_font_density(a, a.fbScale);
        }
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        if (a.headless) {
            io.DisplaySize = ImVec2((float)a.fbW, (float)a.fbH);
            io.DisplayFramebufferScale = ImVec2(1.f, 1.f);
        }
        ImGui::NewFrame();
        process_queue(a);
        do_mouse(a);
        ui_draw(a);
        gfx_draw_overlays(a);
        ImGui::Render();

        if (a.ui.inset) gfx_render_inset(a);
        glBindFramebuffer(GL_FRAMEBUFFER, a.headless ? a.tgtFbo : 0);
        gfx_render_scene(a);
        glBindFramebuffer(GL_FRAMEBUFFER, a.headless ? a.tgtFbo : 0);
        glViewport(0, 0, a.viewW, a.viewH);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        if (a.shot.active) {
            if (a.shot.delay > 0) a.shot.delay--;
            else {
                std::string e;
                if (!gfx_capture(a, a.shot.path, &e)) { a.errors++; log(a, "ERROR: screenshot: " + e); }
                else log(a, "screenshot saved: " + a.shot.path);
                a.shot.active = false;
            }
        }
        if (!a.headless) glfwSwapBuffers(a.win);
        else glFinish();
        a.frames++;
        if (a.blockFrames > 0) a.blockFrames--;
        if (a.headless && !a.cmdq.empty() == false && !a.blockJobs && a.blockFrames == 0 && !job_busy(a) && !a.shot.active) {
            if (!repl || g_replEof) { if (scripted || a.headless) a.quit = true; }
        }
    }
    if (job_busy(a) && a.job.th.joinable()) a.job.th.join();
    for (int i = 0; i < 6; i++) if (a.hist[i].pending) a.hist[i].fut.wait();
    if (a.verbose && tLoaded >= 0 && a.frames - fLoaded > 20)
        std::fprintf(stderr, "[dicomview] rendered %ld frames in %.2f s = %.1f fps (%dx%d, %zu display tris, %s)\n", a.frames - fLoaded, glfwGetTime() - tLoaded,
                     (double)(a.frames - fLoaded) / (glfwGetTime() - tLoaded), a.viewW, a.viewH, a.totalDispTris, a.glRenderer.c_str());
    int rc = a.errors > 0 ? 1 : 0;
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    gfx_shutdown(a);
    glfwDestroyWindow(a.win);
    glfwTerminate();
    std::fflush(stdout);
    std::_Exit(rc);   // skip static destruction of detached REPL thread / large buffers
}
