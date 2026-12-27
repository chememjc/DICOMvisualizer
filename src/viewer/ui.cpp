// ui.cpp - Dear ImGui windows: menus, tissue panel, preferences, console, inset, dialogs.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>

#include "app.h"
#include "imgui.h"
#include "json.h"

namespace mv {
namespace fs = std::filesystem;

static void cmd(App& a, const std::string& line) {
    CmdResult r = run_command(a, line);
    if (!r.ok) { a.errors++; log(a, "ERROR: " + r.msg); a.pendingMsg = r.msg; }
    else if (!r.msg.empty()) log(a, r.msg);
}

void ui_style() {
    ImGui::StyleColorsDark();
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 4.f;
    s.FrameRounding = 3.f;
    s.Colors[ImGuiCol_WindowBg].w = 0.93f;
}

static bool menu_toggle(App& a, const char* label, bool cur, const char* command, const char* shortcut = nullptr) {
    if (ImGui::MenuItem(label, shortcut, cur)) { cmd(a, command); return true; }
    return false;
}

static std::string key_of(App& a, const char* id) {
    auto it = a.prefs.keys.find(id);
    return it == a.prefs.keys.end() ? "" : it->second;
}

// ------------------------------------------------------------------ menu bar
static void draw_menu(App& a) {
    if (!ImGui::BeginMainMenuBar()) return;
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("Open...", key_of(a, "file_open").c_str())) cmd(a, "ui.open 1");
        if (ImGui::MenuItem("Save project", key_of(a, "file_save").c_str(), false, a.hasProject)) cmd(a, "project.save");
        ImGui::Separator();
        if (ImGui::MenuItem("Export mesh...")) { a.dlg.saveAs = true; a.dlg.saveKind = 0; a.dlg.saveName = "model_export.glb"; }
        if (ImGui::MenuItem("Export slice image...")) { a.dlg.saveAs = true; a.dlg.saveKind = 1; a.dlg.saveName = "slice.png"; }
        ui_tools_menu_file(a);
        if (ImGui::MenuItem("Screenshot", key_of(a, "screenshot").c_str())) cmd(a, "screenshot");
        ImGui::Separator();
        if (ImGui::MenuItem("Quit", key_of(a, "app_quit").c_str())) cmd(a, "quit");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        menu_toggle(a, "Meshes", a.ui.meshes, "ui.meshes", key_of(a, "ui_meshes").c_str());
        menu_toggle(a, "Legend", a.ui.legend, "ui.legend", key_of(a, "ui_legend").c_str());
        menu_toggle(a, "Bounding box", a.ui.bbox, "ui.bbox", key_of(a, "ui_bbox").c_str());
        menu_toggle(a, "2D inset", a.ui.inset, "ui.inset", key_of(a, "ui_inset").c_str());
        menu_toggle(a, "Orientation axes", a.ui.axes, "ui.axes");
        menu_toggle(a, "HUD", a.ui.hud, "ui.hud");
        menu_toggle(a, "Orthographic", a.cam.ortho, "camera.ortho", key_of(a, "camera_ortho").c_str());
        ImGui::Separator();
        if (ImGui::BeginMenu("Preset view")) {
            const char* names[] = {"anterior", "posterior", "left", "right", "superior", "inferior"};
            const char* ids[] = {"view_anterior", "view_posterior", "view_left", "view_right", "view_superior", "view_inferior"};
            for (int i = 0; i < 6; i++)
                if (ImGui::MenuItem(names[i], key_of(a, ids[i]).c_str())) cmd(a, std::string("camera.view ") + names[i]);
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Reset camera", key_of(a, "camera_reset").c_str())) cmd(a, "camera.reset");
        ImGui::Separator();
        ui_tools_menu_view(a);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Plane")) {
        if (ImGui::BeginMenu("Base orientation")) {
            const char* n[] = {"axial", "coronal", "sagittal"};
            for (int i = 0; i < 3; i++)
                if (ImGui::MenuItem(n[i], nullptr, (int)a.pl.base == i)) cmd(a, std::string("plane.base ") + n[i]);
            if (ImGui::MenuItem("Cycle", key_of(a, "plane_base").c_str())) cmd(a, "plane.base next");
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Reset plane", key_of(a, "plane_reset").c_str())) cmd(a, "plane.reset");
        if (ImGui::BeginMenu("Clip mode")) {
            const char* n[] = {"off", "above", "below", "slab", "ghost"};
            for (int i = 0; i < 5; i++)
                if (ImGui::MenuItem(n[i], nullptr, (int)a.pl.clip == i)) cmd(a, std::string("clip.mode ") + n[i]);
            if (ImGui::MenuItem("Cycle", key_of(a, "clip_mode").c_str())) cmd(a, "clip.mode next");
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Flip kept side", key_of(a, "clip_flip").c_str())) cmd(a, "clip.flip");
        float sl = a.pl.slabMm;
        ImGui::SetNextItemWidth(160);
        if (ImGui::SliderFloat("Slab mm", &sl, 0.5f, 200.f)) cmd(a, fmt("clip.slab %.3f", sl));
        if (ImGui::BeginMenu("Slice display")) {
            const char* n[] = {"gray", "label", "blend"};
            for (int i = 0; i < 3; i++)
                if (ImGui::MenuItem(n[i], nullptr, (int)a.pl.slice == i, i == 0 || a.hasLabels)) cmd(a, std::string("slice.mode ") + n[i]);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Gray source", !a.grays.empty())) {
            for (auto& g : a.grays)
                if (ImGui::MenuItem(g.name.c_str(), nullptr, a.pl.channel == g.name)) cmd(a, "slice.channel " + g.name);
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Auto window/level")) cmd(a, "slice.wl auto");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Tissues")) {
        menu_toggle(a, "Tissue panel", a.ui.tissues, "ui.tissues", key_of(a, "ui_tissues").c_str());
        if (ImGui::MenuItem("Show all")) cmd(a, "tissue.show all");
        if (ImGui::MenuItem("Show none")) cmd(a, "tissue.show none");
        if (ImGui::MenuItem("Apply ranges", nullptr, false, a.segDirty)) cmd(a, "tissue.apply");
        menu_toggle(a, "Auto-apply", a.ui.autoApply, "tissue.auto");
        if (ImGui::MenuItem("Load tissue config...")) { a.dlg.saveAs = true; a.dlg.saveKind = 3; a.dlg.saveName = "tissues.json"; }
        if (ImGui::MenuItem("Save tissue config...")) { a.dlg.saveAs = true; a.dlg.saveKind = 2; a.dlg.saveName = "tissues_edit.json"; }
        if (ImGui::MenuItem("Reset to defaults")) cmd(a, "tissue.reset");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Tools")) {
        menu_toggle(a, "Preferences", a.ui.prefs, "ui.prefs", key_of(a, "ui_prefs").c_str());
        menu_toggle(a, "Command console", a.ui.console, "ui.console", key_of(a, "ui_console").c_str());
        ImGui::Separator();
        ui_tools_menu_tools(a);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help")) {
        menu_toggle(a, "Key bindings / help", a.ui.help, "ui.help", key_of(a, "ui_help").c_str());
        ImGui::Separator();
        ImGui::TextDisabled("dicomview %s", DV_VERSION);
        ImGui::EndMenu();
    }
    if (job_busy(a)) {
        std::lock_guard<std::mutex> l(a.job.m);
        ImGui::SameLine(ImGui::GetWindowWidth() - 360);
        ImGui::TextColored(ImVec4(1, 0.8f, 0.2f, 1), "working: %s", a.job.name.c_str());
    }
    ImGui::EndMainMenuBar();
}

// ------------------------------------------------------------------ file browser
static void draw_open_dialog(App& a) {
    if (!a.dlg.open) return;
    ImGui::SetNextWindowSize(ImVec2(640, 460), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImVec2(120, 80), ImGuiCond_Appearing);
    bool open = true;
    if (!ImGui::Begin("Open", &open)) { ImGui::End(); a.dlg.open = open; return; }
    if (a.dlg.browsePath.empty()) {
        a.dlg.browsePath = logical_cwd();
    }
    char buf[1024];
    std::snprintf(buf, sizeof buf, "%s", a.dlg.browsePath.c_str());
    ImGui::SetNextItemWidth(-60);
    if (ImGui::InputText("##path", buf, sizeof buf, ImGuiInputTextFlags_EnterReturnsTrue)) {
        std::error_code ec;
        if (fs::is_directory(buf, ec)) a.dlg.browsePath = buf;
        else if (fs::exists(buf, ec)) { a.dlg.browseSel = buf; }
    }
    ImGui::SameLine();
    if (ImGui::Button("Up")) {
        fs::path p(a.dlg.browsePath);
        if (p.has_parent_path()) a.dlg.browsePath = p.parent_path().generic_string();
    }
    ImGui::BeginChild("files", ImVec2(0, -70), true);
    std::vector<fs::directory_entry> dirs, files;
    std::error_code ec;
    for (fs::directory_iterator it(a.dlg.browsePath, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
        std::string nm = it->path().filename().generic_string();
        if (nm.empty() || nm[0] == '.') continue;
        std::error_code e2;
        if (it->is_directory(e2)) dirs.push_back(*it); else files.push_back(*it);
    }
    auto byname = [](const fs::directory_entry& x, const fs::directory_entry& y) { return x.path().filename() < y.path().filename(); };
    std::sort(dirs.begin(), dirs.end(), byname);
    std::sort(files.begin(), files.end(), byname);
    for (auto& d : dirs) {
        std::string label = "[dir] " + d.path().filename().generic_string();
        bool sel = a.dlg.browseSel == d.path().generic_string();
        if (ImGui::Selectable(label.c_str(), sel, ImGuiSelectableFlags_AllowDoubleClick)) {
            a.dlg.browseSel = d.path().generic_string();
            if (ImGui::IsMouseDoubleClicked(0)) { a.dlg.browsePath = d.path().generic_string(); a.dlg.browseSel.clear(); }
        }
    }
    for (auto& f : files) {
        std::string label = f.path().filename().generic_string();
        bool sel = a.dlg.browseSel == f.path().generic_string();
        if (ImGui::Selectable(label.c_str(), sel, ImGuiSelectableFlags_AllowDoubleClick)) {
            a.dlg.browseSel = f.path().generic_string();
            if (ImGui::IsMouseDoubleClicked(0)) { cmd(a, "file.open \"" + a.dlg.browseSel + "\""); }
        }
    }
    ImGui::EndChild();
    ImGui::TextWrapped("Selected: %s", a.dlg.browseSel.empty() ? "(none)" : a.dlg.browseSel.c_str());
    if (ImGui::Button("Open selected")) { if (!a.dlg.browseSel.empty()) cmd(a, "file.open \"" + a.dlg.browseSel + "\""); }
    ImGui::SameLine();
    if (ImGui::Button("Open this folder as study/project")) cmd(a, "file.open \"" + a.dlg.browsePath + "\"");
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) cmd(a, "ui.open 0");
    ImGui::End();
    if (!open) a.dlg.open = false;
}

static void draw_save_dialog(App& a) {
    if (!a.dlg.saveAs) return;
    const char* titles[] = {"Export mesh (.glb .ply .obj .stl)", "Export slice image (.png)", "Save tissue config (.json)", "Load tissue config (.json)"};
    ImGui::SetNextWindowSize(ImVec2(520, 130), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImVec2(200, 160), ImGuiCond_Appearing);
    bool open = true;
    if (ImGui::Begin(titles[a.dlg.saveKind], &open)) {
        char buf[1024];
        std::snprintf(buf, sizeof buf, "%s", a.dlg.saveName.c_str());
        if (ImGui::InputText("path", buf, sizeof buf)) a.dlg.saveName = buf;
        const char* cmds[] = {"export.mesh", "export.slice", "config.save", "config.load"};
        if (ImGui::Button("OK")) { cmd(a, std::string(cmds[a.dlg.saveKind]) + " \"" + a.dlg.saveName + "\""); a.dlg.saveAs = false; }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) a.dlg.saveAs = false;
    }
    ImGui::End();
    if (!open) a.dlg.saveAs = false;
}

// ------------------------------------------------------------------ series picker
static void draw_series_dialog(App& a) {
    if (!a.dlg.series) return;
    ImGui::SetNextWindowSize(ImVec2(980, 520), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImVec2(60, 60), ImGuiCond_Appearing);
    bool open = true;
    if (ImGui::Begin("Select series", &open)) {
        ImGui::TextWrapped("Study: %s  (%zu stacks, %zu DICOM files). Choose the stack for each channel (auto = pick by sequence parameters).",
                           a.sourcePath.c_str(), a.scan.stacks.size(), a.scan.dicomFiles);
        ImGui::Text("Modality %s, preset %s%s%s", a.scanModality.c_str(), a.scanPreset.c_str(), a.scanWhy.empty() ? "" : " -- ",
                    a.scanWhy.c_str());
        const std::vector<std::string>& chn = a.scanChannels;
        const int nch = std::min((int)chn.size(), dicom::kNumChannels);
        ImGui::BeginChild("tbl", ImVec2(0, -90), true);
        if (ImGui::BeginTable("stacks", 7 + nch, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY)) {
            ImGui::TableSetupColumn("id"); ImGui::TableSetupColumn("series"); ImGui::TableSetupColumn("description");
            ImGui::TableSetupColumn("ori"); ImGui::TableSetupColumn("matrix"); ImGui::TableSetupColumn("TR/TE/TI");
            ImGui::TableSetupColumn("role");
            for (int c = 0; c < nch; c++) ImGui::TableSetupColumn(chn[(size_t)c].c_str());
            ImGui::TableHeadersRow();
            for (auto& s : a.scan.stacks) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::Text("%d", s.id);
                ImGui::TableNextColumn(); ImGui::Text("%d", s.seriesNumber);
                ImGui::TableNextColumn(); ImGui::TextUnformatted(s.seriesDescription.c_str());
                ImGui::TableNextColumn(); ImGui::TextUnformatted(s.orientation.c_str());
                ImGui::TableNextColumn(); ImGui::Text("%dx%dx%d", s.cols, s.rows, s.nslices);
                ImGui::TableNextColumn(); ImGui::Text("%.0f/%.0f/%.0f", s.tr, s.te, s.ti);
                ImGui::TableNextColumn();
                {
                    dicom::RoleInfo ri = dicom::stack_role(s);
                    if (ri.excluded) ImGui::TextDisabled("%s", dicom::role_name(ri.role));
                    else ImGui::TextUnformatted(dicom::role_name(ri.role));
                }
                for (int c = 0; c < nch; c++) {
                    ImGui::TableNextColumn();
                    ImGui::PushID(s.id * 8 + c);
                    const std::string& nm = chn[(size_t)c];
                    if (ImGui::RadioButton("##r", get_pick(a, nm) == s.id)) cmd(a, fmt("series.pick %s %d", nm.c_str(), s.id));
                    ImGui::PopID();
                }
            }
            ImGui::EndTable();
        }
        ImGui::EndChild();
        for (int c = 0; c < nch; c++) {
            if (c) ImGui::SameLine();
            const std::string& nm = chn[(size_t)c];
            if (ImGui::Button(fmt("%s: auto", nm.c_str()).c_str())) cmd(a, fmt("series.pick %s -1", nm.c_str()));
        }
        char cb[1024];
        std::snprintf(cb, sizeof cb, "%s", a.cacheDir.c_str());
        if (ImGui::InputText("cache dir", cb, sizeof cb)) a.cacheDir = cb;
        if (ImGui::Button("Build project")) cmd(a, "project.build");
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) a.dlg.series = false;
    }
    ImGui::End();
    if (!open) a.dlg.series = false;
}

// ------------------------------------------------------------------ job window / messages
static void draw_job(App& a) {
    if (job_busy(a)) {
        ImVec2 ds = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, ds.y * 0.4f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(560, 300), ImGuiCond_Appearing);
        ImGui::Begin("Working", nullptr, ImGuiWindowFlags_NoCollapse);
        double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - a.job.t0).count();
        std::string st, lg;
        { std::lock_guard<std::mutex> l(a.job.m); st = a.job.status; lg = a.job.log; }
        ImGui::Text("%s  (%.0f s)", a.job.name.c_str(), secs);
        ImGui::ProgressBar(-1.0f * (float)ImGui::GetTime(), ImVec2(-1, 0), st.c_str());
        ImGui::BeginChild("joblog", ImVec2(0, 0), true);
        ImGui::TextUnformatted(lg.c_str());
        ImGui::EndChild();
        ImGui::End();
    }
    if (!a.pendingMsg.empty()) {
        ImGui::OpenPopup("Message");
    }
    {
        ImVec2 ds = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, ds.y * 0.5f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    }
    if (ImGui::BeginPopupModal("Message", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        // TextWrapped in an auto-resizing window collapses to its narrowest width: wrap at the
        // text's own width, at most 600 px (or the display width)
        float wrap = std::min({ImGui::CalcTextSize(a.pendingMsg.c_str()).x, 600.f, ImGui::GetIO().DisplaySize.x - 60.f});
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + std::max(wrap, 120.f));
        ImGui::TextUnformatted(a.pendingMsg.c_str());
        ImGui::PopTextWrapPos();
        if (ImGui::Button("OK") || a.pendingMsg.empty()) { a.pendingMsg.clear(); ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
}

// ------------------------------------------------------------------ tissue panel
// Histogram of MultiChannel slot ch on the true (signed) value axis [axLo, axHi] of config
// slot k (its display range); the class range of slot k is shaded.
static void draw_hist(App& a, const dicom::TissueClass& c, int k, int ch) {
    const float H = 64.f;
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    float W = std::max(200.f, ImGui::GetContentRegionAvail().x - 8.f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + W, p0.y + H), IM_COL32(20, 20, 24, 255));
    float axLo, axHi;
    cfg_display_range(a, k, axLo, axHi);
    auto xpos = [&](float v) { return p0.x + W * std::max(0.f, std::min(1.f, (v - axLo) / (axHi - axLo))); };
    const int NC = dicom::kNumChannels;
    auto bars = [&](const std::vector<double>& h, ImU32 col) {
        if (h.empty()) return;
        double mx = 0;
        for (double x : h) mx = std::max(mx, std::log1p(x));
        if (mx <= 0) return;
        float bw = W / (float)h.size();
        for (size_t i = 0; i < h.size(); i++) {
            float hh = (float)(std::log1p(h[i]) / mx) * (H - 2);
            dl->AddRectFilled(ImVec2(p0.x + bw * (float)i, p0.y + H - hh), ImVec2(p0.x + bw * (float)(i + 1) - 0.5f, p0.y + H), col);
        }
    };
    request_hist(a, ch, ch, -1);
    if (a.hist[ch].ch == ch) bars(a.hist[ch].data, IM_COL32(120, 120, 130, 255));
    request_hist(a, NC + ch, ch, c.id);
    if (a.hist[NC + ch].ch == ch && a.hist[NC + ch].cls == c.id) bars(a.hist[NC + ch].data, IM_COL32(c.color[0], c.color[1], c.color[2], 220));
    if (axLo < 0.f && axHi > 0.f)   // zero line on signed axes
        dl->AddLine(ImVec2(xpos(0.f), p0.y), ImVec2(xpos(0.f), p0.y + H), IM_COL32(120, 160, 255, 120));
    if (c.hasRange[k]) {
        float xl = xpos(c.lo[k]), xh = xpos(c.hi[k]);
        dl->AddRectFilled(ImVec2(xl, p0.y), ImVec2(xh, p0.y + H), IM_COL32(255, 255, 255, 40));
        if (!dicom::range_lo_open(c.lo[k])) dl->AddLine(ImVec2(xl, p0.y), ImVec2(xl, p0.y + H), IM_COL32(255, 220, 80, 255));
        if (!dicom::range_hi_open(c.hi[k])) dl->AddLine(ImVec2(xh, p0.y), ImVec2(xh, p0.y + H), IM_COL32(255, 220, 80, 255));
    }
    ImGui::Dummy(ImVec2(W, H + 2));
    ImGui::TextDisabled("%g", axLo);
    ImGui::SameLine(std::max(40.f, W - 40.f));
    ImGui::TextDisabled("%g", axHi);
}

static std::string range_text(float lo, float hi, const char* f) {
    std::string l = dicom::range_lo_open(lo) ? std::string("-inf") : fmt(f, lo);
    std::string h = dicom::range_hi_open(hi) ? std::string("inf") : fmt(f, hi);
    return l + ".." + h;
}

// Support label of config slot k from the class's "support" JSON (a string for all channels or
// {channel: label}); "" when not stated.
static std::string support_of(const dicom::TissueClass& c, const std::string& channel) {
    if (c.supportJson.empty()) return "";
    dicom::Json j;
    if (!dicom::Json::parse(c.supportJson, j)) return "";
    if (j.isString()) return j.asString();
    if (j.isObject())
        for (auto& m : j.members())
            if (lower(m.first) == lower(channel) && m.second.isString()) return m.second.asString();
    return "";
}

// Preset switcher: presets of the project's modality; selecting one runs config.preset.
static void draw_preset_switcher(App& a) {
    const std::string mod = a.hasProject ? a.prj.mc.modality : a.prj.cfg.modality;
    std::string cur = a.prj.cfg.presetName.empty() ? std::string("(custom)") : a.prj.cfg.presetName;
    ImGui::SetNextItemWidth(260);
    if (ImGui::BeginCombo("preset", cur.c_str())) {
        for (auto& p : preset_list(a)) {
            if (!mod.empty() && p[2] != mod) continue;
            std::string lab = p[0] + (p[1].empty() ? "" : "  (" + p[1] + ")");
            if (ImGui::Selectable(lab.c_str(), p[0] == a.prj.cfg.presetName)) cmd(a, "config.preset " + p[0]);
        }
        ImGui::EndCombo();
    }
    if (!a.prj.cfg.status.empty()) { ImGui::SameLine(); ImGui::TextDisabled("status: %s", a.prj.cfg.status.c_str()); }
}

// Literature references of the selected class: keys resolved against the preset's reference list.
static void draw_class_refs(App& a, const dicom::TissueClass& c) {
    dicom::Json keys, list;
    if (!dicom::Json::parse(c.refsJson, keys) || !keys.isArray() || keys.size() == 0) {
        ImGui::TextDisabled("references: none (convention or local calibration, see the notes)");
        return;
    }
    dicom::Json::parse(a.prj.cfg.refsJson, list);
    if (!list.isArray() || list.size() == 0) {
        if (const dicom::TissueConfig* d = preset_defaults(a)) dicom::Json::parse(d->refsJson, list);
    }
    ImGui::Text("References:");
    for (auto& k : keys.items()) {
        if (!k.isString()) continue;
        std::string cit;
        if (list.isArray())
            for (auto& r : list.items())
                if (r.isObject() && r.get("key").asString("") == k.asString()) {
                    cit = r.get("citation").asString("");
                    std::string doi = r.get("doi").asString(""), pmid = r.get("pmid").asString("");
                    if (!doi.empty()) cit += " doi:" + doi;
                    else if (!pmid.empty()) cit += " PMID " + pmid;
                }
        ImGui::Bullet();
        ImGui::TextWrapped("%s%s%s", k.asString().c_str(), cit.empty() ? "" : ": ", cit.c_str());
    }
}

static void draw_tissue_panel(App& a) {
    if (!a.ui.tissues) return;
    ImGui::SetNextWindowSize(ImVec2(720, 820), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImVec2(20, 180), ImGuiCond_Appearing);
    bool open = true;
    if (!ImGui::Begin("Tissues", &open)) { ImGui::End(); a.ui.tissues = open; return; }
    auto& cls = a.prj.cfg.classes;
    if (cls.empty()) ImGui::TextWrapped("No tissue classes (open a processed project or a mesh file).");
    if (ImGui::Button("Show all")) cmd(a, "tissue.show all");
    ImGui::SameLine();
    if (ImGui::Button("Show none")) cmd(a, "tissue.show none");
    ImGui::SameLine();
    if (ImGui::Button("Reset")) cmd(a, "tissue.reset");
    ImGui::SameLine();
    bool aa = a.ui.autoApply;
    if (ImGui::Checkbox("Auto-apply", &aa)) cmd(a, aa ? "tissue.auto 1" : "tissue.auto 0");
    if (a.segDirty) { ImGui::SameLine(); ImGui::TextColored(ImVec4(1, 0.8f, 0.2f, 1), "pending"); }
    ImGui::BeginDisabled(!a.segDirty || job_busy(a));
    if (ImGui::Button("Apply")) cmd(a, "tissue.apply");
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Load config...")) { a.dlg.saveAs = true; a.dlg.saveKind = 3; a.dlg.saveName = "tissues.json"; }
    ImGui::SameLine();
    if (ImGui::Button("Save config...")) { a.dlg.saveAs = true; a.dlg.saveKind = 2; a.dlg.saveName = "tissues_edit.json"; }
    if (!cls.empty()) draw_preset_switcher(a);
    if (ImGui::BeginTable("tis", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("show"); ImGui::TableSetupColumn("color"); ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthFixed, 300.f);
        ImGui::TableSetupColumn("opacity"); ImGui::TableSetupColumn("mm3"); ImGui::TableSetupColumn("voxels");
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < cls.size(); i++) {
            dicom::TissueClass& c = cls[i];
            if (c.id <= 0) continue;
            ImGui::PushID((int)i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            bool vis = c.visible;
            if (ImGui::Checkbox("##v", &vis)) cmd(a, fmt("tissue.show %s %d", c.name.c_str(), vis ? 1 : 0));
            ImGui::TableNextColumn();
            float col[3] = {c.color[0] / 255.f, c.color[1] / 255.f, c.color[2] / 255.f};
            if (ImGui::ColorEdit3("##c", col, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel))
                cmd(a, fmt("tissue.color %s %d %d %d", c.name.c_str(), (int)std::lround(col[0] * 255), (int)std::lround(col[1] * 255), (int)std::lround(col[2] * 255)));
            ImGui::TableNextColumn();
            long long vox0 = -1;
            for (auto& s : a.stats) if (s.id == c.id) vox0 = s.voxels;
            if (vox0 < 0 && !a.stats.empty()) vox0 = 0;
            std::string nm = c.label.empty() ? c.name : c.label;
            if (vox0 == 0) nm += " (0 voxels)";
            if (ImGui::Selectable((nm + "##n").c_str(), a.selTissue == (int)i, ImGuiSelectableFlags_None, ImVec2(245, 0))) a.selTissue = (int)i;
            ImGui::SameLine();
            if (ImGui::SmallButton("solo")) cmd(a, "tissue.solo " + c.name);
            ImGui::TableNextColumn();
            float op = c.opacity;
            ImGui::SetNextItemWidth(90);
            if (ImGui::SliderFloat("##o", &op, 0.f, 1.f, "%.2f")) cmd(a, fmt("tissue.opacity %s %.3f", c.name.c_str(), op));
            ImGui::TableNextColumn();
            long long vox = 0;
            double vol = 0;
            for (auto& s : a.stats) if (s.id == c.id) { vox = s.voxels; vol = s.volumeMm3; }
            ImGui::Text("%.0f", vol);
            ImGui::TableNextColumn();
            ImGui::Text("%lld", vox);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    bool anyNorm = false;
    for (int ch = 0; ch < dicom::kNumChannels; ch++) if (!a.prj.mc.norm[ch].empty()) anyNorm = true;
    if (!anyNorm && !cls.empty()) { ImGui::Separator(); ImGui::TextDisabled("No multi-channel data loaded: range editing and re-classification are unavailable."); }
    if (anyNorm && a.selTissue >= 0 && a.selTissue < (int)cls.size() && cls[(size_t)a.selTissue].id > 0) {
        dicom::TissueClass& c = cls[(size_t)a.selTissue];
        ImGui::Separator();
        ImGui::Text("Range editor: %s (id %d)", c.name.c_str(), c.id);
        const dicom::TissueConfig* defCfg = preset_defaults(a);
        const dicom::TissueClass* defCls = defCfg ? defCfg->byName(c.name) : nullptr;
        ImGui::SameLine();
        bool isDef = tissue_is_default(a, c);
        ImGui::BeginDisabled(!defCls || isDef);
        if (ImGui::SmallButton("Reset to default")) cmd(a, "tissue.reset " + c.name);
        ImGui::EndDisabled();
        if (defCls && !isDef) { ImGui::SameLine(); ImGui::TextColored(ImVec4(1, 0.8f, 0.2f, 1), "edited"); }
        if (!c.enabled) { ImGui::SameLine(); ImGui::TextDisabled("(disabled in this preset)"); }
        int pr = c.priority;
        ImGui::SetNextItemWidth(100);
        if (ImGui::InputInt("priority", &pr)) cmd(a, fmt("tissue.priority %s %d", c.name.c_str(), pr));
        bool haveNorm = false;
        for (int ch = 0; ch < dicom::kNumChannels; ch++) if (!a.prj.mc.norm[ch].empty()) haveNorm = true;
        if (!haveNorm) ImGui::TextWrapped("No normalized channels loaded: ranges cannot be edited or re-applied.");
        // one row per configured channel (k = config slot); value axis = the channel's display range
        for (int k = 0; k < a.prj.cfg.numChannels(); k++) {
            const dicom::ChannelSpec& cs = a.prj.cfg.channels[(size_t)k];
            const char* cn = cs.name.c_str();
            int ch = mc_slot_of_cfg(a, k);
            ImGui::PushID(k + 100);
            float dLo, dHi;
            cfg_display_range(a, k, dLo, dHi);
            bool en = c.hasRange[k];
            if (ImGui::Checkbox(cn, &en)) cmd(a, fmt("tissue.enable_range %s %s %d", c.name.c_str(), cn, en ? 1 : 0));
            bool openLo = dicom::range_lo_open(c.lo[k]), openHi = dicom::range_hi_open(c.hi[k]);
            float lo = openLo ? dLo : c.lo[k], hi = openHi ? dHi : c.hi[k];
            float speed = (dHi - dLo) / 400.f;
            const char* f = (dHi - dLo) > 50.f ? "%.0f" : "%.2f";
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-230);
            if (ImGui::DragFloatRange2("##r", &lo, &hi, speed, dLo, dHi, (std::string("lo ") + f).c_str(), (std::string("hi ") + f).c_str())) {
                std::string sl = openLo && lo <= dLo + speed * 0.5f ? "-inf" : fmt("%.4f", lo);
                std::string sh = openHi && hi >= dHi - speed * 0.5f ? "inf" : fmt("%.4f", hi);
                cmd(a, fmt("tissue.range %s %s %s %s", c.name.c_str(), cn, sl.c_str(), sh.c_str()));
            }
            ImGui::SameLine();
            bool ol = openLo;
            if (ImGui::Checkbox("open lo", &ol))
                cmd(a, fmt("tissue.range %s %s %s %s", c.name.c_str(), cn, ol ? "-inf" : fmt("%.4f", dLo).c_str(),
                           openHi ? "inf" : fmt("%.4f", hi).c_str()));
            ImGui::SameLine();
            bool oh = openHi;
            if (ImGui::Checkbox("open hi", &oh))
                cmd(a, fmt("tissue.range %s %s %s %s", c.name.c_str(), cn, openLo ? "-inf" : fmt("%.4f", lo).c_str(),
                           oh ? "inf" : fmt("%.4f", dHi).c_str()));
            if (!cs.units.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", cs.units.c_str()); }
            {   // default range and support label of this channel
                std::string dtxt = "default: ";
                int dk = defCfg ? defCfg->channelIndex(cs.name) : -1;
                if (!defCls) dtxt += "n/a";
                else if (dk < 0 || !defCls->hasRange[dk]) dtxt += "unconstrained";
                else dtxt += range_text(defCls->lo[dk], defCls->hi[dk], f);
                std::string sup = support_of(c, cs.name);
                if (!sup.empty()) dtxt += "   support: " + sup;
                ImGui::TextDisabled("  %s", dtxt.c_str());
            }
            if (ch >= 0 && !a.prj.mc.norm[ch].empty()) draw_hist(a, c, k, ch);
            else ImGui::TextDisabled("  (channel %s not present in this project)", cn);
            ImGui::PopID();
        }
        ImGui::TextDisabled("gray: whole volume   colored: this class   shaded: active range");
        if (!c.spatial.empty()) ImGui::TextDisabled("spatial rule: %s", c.spatial.c_str());
        if (!c.notes.empty()) { ImGui::Text("Notes:"); ImGui::SameLine(); ImGui::TextWrapped("%s", c.notes.c_str()); }
        draw_class_refs(a, c);
    }
    ImGui::End();
    if (!open) a.ui.tissues = false;
}

// ------------------------------------------------------------------ preferences
static void draw_prefs(App& a) {
    if (!a.ui.prefs) return;
    ImGui::SetNextWindowSize(ImVec2(800, 760), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImVec2(250, 50), ImGuiCond_Appearing);
    bool open = true;
    if (!ImGui::Begin("Preferences", &open)) { ImGui::End(); a.ui.prefs = open; return; }
    if (ImGui::Button("Save")) cmd(a, "prefs.save");
    ImGui::SameLine();
    if (ImGui::Button("Defaults")) cmd(a, "prefs.defaults");
    ImGui::SameLine();
    if (ImGui::Button("Contrasting palette")) cmd(a, "prefs.palette");
    ImGui::TextDisabled("%s", a.prefsPath.c_str());
    if (ImGui::CollapsingHeader("Tissue colors", ImGuiTreeNodeFlags_DefaultOpen)) {
        int n = 0;
        for (auto& c : a.prj.cfg.classes) {
            if (c.id <= 0) continue;
            float col[3] = {c.color[0] / 255.f, c.color[1] / 255.f, c.color[2] / 255.f};
            if (n % 2) ImGui::SameLine(300);
            if (ImGui::ColorEdit3(c.name.c_str(), col, ImGuiColorEditFlags_NoInputs))
                cmd(a, fmt("tissue.color %s %d %d %d", c.name.c_str(), (int)std::lround(col[0] * 255), (int)std::lround(col[1] * 255), (int)std::lround(col[2] * 255)));
            n++;
        }
    }
    if (ImGui::CollapsingHeader("Key bindings (click to rebind, Esc cancels)", ImGuiTreeNodeFlags_DefaultOpen)) {
        int n = 0;
        for (auto& act : key_actions()) {
            ImGui::PushID(act.id);
            if (n % 2) ImGui::SameLine(390);
            std::string lab = a.rebinding == act.id ? "press a key..." : a.prefs.keys[act.id];
            if (ImGui::Button(lab.c_str(), ImVec2(130, 0))) cmd(a, std::string("prefs.rebind ") + act.id);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s  [%s]  (right-click: reset to %s)", act.label, act.command, act.defKeys);
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) cmd(a, std::string("prefs.bind ") + act.id + " " + act.defKeys);
            ImGui::SameLine();
            ImGui::TextUnformatted(act.label);
            ImGui::PopID();
            n++;
        }
    }
    static bool prevSettings = false;
    if (a.ui.prefsSettings != prevSettings) { ImGui::SetNextItemOpen(a.ui.prefsSettings, ImGuiCond_Always); prevSettings = a.ui.prefsSettings; }
    bool setOpen = ImGui::CollapsingHeader("Settings");
    if (a.ui.prefsSettings) ImGui::SetScrollHereY(0.0f);
    if (setOpen) {
        for (auto& e : pref_entries(a.prefs)) {
            ImGui::PushID(e.name);
            switch (e.kind) {
                case PrefEntry::F: {
                    float v = *(float*)e.p;
                    if (ImGui::SliderFloat(e.name, &v, e.lo, e.hi)) cmd(a, fmt("prefs.set %s %.6g", e.name, v));
                    break;
                }
                case PrefEntry::I: {
                    int v = *(int*)e.p;
                    if (ImGui::InputInt(e.name, &v)) cmd(a, fmt("prefs.set %s %d", e.name, v));
                    break;
                }
                case PrefEntry::B: {
                    bool v = *(bool*)e.p;
                    if (ImGui::Checkbox(e.name, &v)) cmd(a, fmt("prefs.set %s %d", e.name, v ? 1 : 0));
                    break;
                }
                case PrefEntry::C3: {
                    float* c = (float*)e.p;
                    float v[3] = {c[0], c[1], c[2]};
                    if (ImGui::ColorEdit3(e.name, v)) cmd(a, fmt("prefs.set %s %.4f %.4f %.4f", e.name, v[0], v[1], v[2]));
                    break;
                }
                case PrefEntry::S: {
                    char b[512];
                    std::snprintf(b, sizeof b, "%s", ((std::string*)e.p)->c_str());
                    if (ImGui::InputText(e.name, b, sizeof b, ImGuiInputTextFlags_EnterReturnsTrue)) cmd(a, std::string("prefs.set ") + e.name + " \"" + b + "\"");
                    break;
                }
                case PrefEntry::E: {
                    std::string cur = *(std::string*)e.p;
                    if (ImGui::BeginCombo(e.name, cur.c_str())) {
                        std::string o = e.opts, item;
                        for (size_t i = 0; i <= o.size(); i++) {
                            if (i == o.size() || o[i] == '|') {
                                if (ImGui::Selectable(item.c_str(), item == cur)) cmd(a, std::string("prefs.set ") + e.name + " " + item);
                                item.clear();
                            } else item += o[i];
                        }
                        ImGui::EndCombo();
                    }
                    break;
                }
            }
            if (ImGui::IsItemHovered() && e.doc) ImGui::SetTooltip("%s", e.doc);
            ImGui::PopID();
        }
    }
    ImGui::End();
    if (!open) a.ui.prefs = false;
}

// ------------------------------------------------------------------ help overlay
static void draw_help(App& a) {
    if (!a.ui.help) return;
    ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, ds.y * 0.5f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    // fit small displays (e.g. 1280x800): the table scrolls inside the window
    ImGui::SetNextWindowSize(ImVec2(std::min(900.f, ds.x - 40.f), std::min(960.f, ds.y - ImGui::GetFrameHeight() - 40.f)),
                             ImGuiCond_Appearing);
    bool open = true;
    if (ImGui::Begin("Help - key bindings", &open)) {
        ImGui::TextWrapped("Mouse: left-drag = trackball rotate, right/middle-drag = pan, wheel = zoom, double-click = recenter on picked point. "
                           "Ctrl+left-drag = rotate the slicing plane, Ctrl+wheel = move plane along its normal. "
                           "Shift = fine (x%.1f), Ctrl = coarse (x%.0f) for plane keys.", a.prefs.fineFactor, a.prefs.coarseFactor);
        ImGui::Separator();
        if (ImGui::BeginTable("keys", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders)) {
            ImGui::TableSetupColumn("key"); ImGui::TableSetupColumn("action"); ImGui::TableSetupColumn("command");
            ImGui::TableHeadersRow();
            for (auto& act : key_actions()) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::TextUnformatted(a.prefs.keys[act.id].c_str());
                ImGui::TableNextColumn(); ImGui::TextUnformatted(act.label);
                ImGui::TableNextColumn(); ImGui::TextUnformatted(act.command);
            }
            ImGui::EndTable();
        }
        ImGui::TextDisabled("Backquote opens the command console ('help' lists all commands).");
    }
    ImGui::End();
    if (!open) a.ui.help = false;
}

// ------------------------------------------------------------------ console
static bool g_consoleClear = false;   // empty the (still active) input field after a command
static int console_cb(ImGuiInputTextCallbackData* d) {
    App* a = (App*)d->UserData;
    if (d->EventFlag == ImGuiInputTextFlags_CallbackAlways) {
        if (g_consoleClear) { d->DeleteChars(0, d->BufTextLen); g_consoleClear = false; }
        return 0;
    }
    if (d->EventFlag == ImGuiInputTextFlags_CallbackCharFilter) return d->EventChar == '`' ? 1 : 0;
    if (d->EventFlag == ImGuiInputTextFlags_CallbackHistory) {
        static int pos = -1;
        int n = (int)a->history.size();
        if (n == 0) return 0;
        if (d->EventKey == ImGuiKey_UpArrow) pos = pos < 0 ? n - 1 : std::max(0, pos - 1);
        else if (d->EventKey == ImGuiKey_DownArrow) pos = pos < 0 ? -1 : (pos + 1 >= n ? -1 : pos + 1);
        d->DeleteChars(0, d->BufTextLen);
        if (pos >= 0) d->InsertChars(0, a->history[(size_t)pos].c_str());
    }
    return 0;
}

static char g_consoleBuf[512] = "";
const char* ui_console_input() { return g_consoleBuf; }
static int g_consoleFocus = 0;
static bool g_consoleKeys = false;   // the console owns the keyboard (main.cpp: no hotkeys)
bool ui_console_has_keyboard() { return g_consoleKeys; }
static void draw_console(App& a) {
    static bool wasOpen = false;
    g_consoleKeys = false;
    if (!a.ui.console) { wasOpen = false; return; }
    if (!wasOpen) { wasOpen = true; g_consoleFocus = 4; }
    ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(10, ds.y - 290), ImGuiCond_Appearing);
    ImGui::SetNextWindowSize(ImVec2(std::min(900.f, ds.x - 20), 280), ImGuiCond_Appearing);
    bool open = true;
    if (ImGui::Begin("Console", &open)) {
        ImGui::BeginChild("log", ImVec2(0, -ImGui::GetFrameHeightWithSpacing()), true);
        for (auto& l : a.logLines) ImGui::TextUnformatted(l.c_str());
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 20) ImGui::SetScrollHereY(1.f);
        ImGui::EndChild();
        char* buf = g_consoleBuf;
        int& focusFrames = g_consoleFocus;
        if (focusFrames > 0) { ImGui::SetKeyboardFocusHere(); focusFrames--; }
        ImGui::SetNextItemWidth(-1);
        ImGuiInputTextFlags fl = ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory |
                                 ImGuiInputTextFlags_CallbackCharFilter | ImGuiInputTextFlags_CallbackAlways;
        // Enter keeps the field active, so keys typed right after a command are not lost (or taken as hotkeys)
        ImGuiIO& io = ImGui::GetIO();
        bool keep = io.ConfigInputTextEnterKeepActive;
        io.ConfigInputTextEnterKeepActive = true;
        bool entered = ImGui::InputText("##cmd", buf, sizeof g_consoleBuf, fl, console_cb, &a);
        io.ConfigInputTextEnterKeepActive = keep;
        if (entered) {
            g_consoleClear = true;
            std::string line = buf;
            buf[0] = 0;
            if (!line.empty()) {
                a.history.push_back(line);
                log(a, "> " + line);
                CmdResult r = run_command(a, line);
                if (!r.ok) { a.errors++; log(a, "ERROR: " + r.msg); }
                else if (!r.msg.empty()) {
                    size_t p = 0;
                    while (p < r.msg.size()) { size_t q = r.msg.find('\n', p); if (q == std::string::npos) q = r.msg.size(); log(a, r.msg.substr(p, q - p)); p = q + 1; }
                }
            }
        }
        // While the input field is active or about to be re-focused, printable keys belong to the
        // console even in the frames between Enter and the re-activation.
        g_consoleKeys = ImGui::IsItemActive() || focusFrames > 0 || ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    } else { /* collapsed */ }
    ImGui::End();
    if (!open) a.ui.console = false;
}

// ------------------------------------------------------------------ 2D inset
static void draw_inset(App& a) {
    if (!a.ui.inset) return;
    ImGui::SetNextWindowSize(ImVec2(420, 520), ImGuiCond_Appearing);
    ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(ds.x - 440, 60 + 250), ImGuiCond_Appearing);
    bool open = true;
    if (ImGui::Begin("Plane image (2D)", &open)) {
        float sz = std::min(ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y - 70.f);
        sz = std::max(sz, 64.f);
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        a.insetRect[0] = p0.x; a.insetRect[1] = p0.y; a.insetRect[2] = sz; a.insetRect[3] = sz;
        ImGui::Image((ImTextureID)(intptr_t)a.insetTex, ImVec2(sz, sz), ImVec2(0, 1), ImVec2(1, 0));
        bool hov = ImGui::IsItemHovered();
        if (a.paint.mode || a.iso.pickMode) {   // capture the mouse (no window move) while editing / picking
            ImVec2 after = ImGui::GetCursorScreenPos();
            ImGui::SetCursorScreenPos(p0);
            ImGui::InvisibleButton("##inset_input", ImVec2(sz, sz));
            hov = ImGui::IsItemHovered() || ImGui::IsItemActive();
            ImGui::SetCursorScreenPos(after);
        }
        ImDrawList* dl = ImGui::GetWindowDrawList();
        auto lab = [&](const Vec3& d, ImVec2 pos) {
            double ax = std::fabs(d.x), ay = std::fabs(d.y), az = std::fabs(d.z);
            const char* s = (ax >= ay && ax >= az) ? (d.x > 0 ? "L" : "R") : (ay >= ax && ay >= az) ? (d.y > 0 ? "P" : "A") : (d.z > 0 ? "S" : "I");
            dl->AddText(pos, IM_COL32(255, 230, 80, 255), s);
        };
        lab(a.pl.u, ImVec2(p0.x + sz - 14, p0.y + sz * 0.5f - 7));
        lab(-a.pl.u, ImVec2(p0.x + 4, p0.y + sz * 0.5f - 7));
        lab(a.pl.v, ImVec2(p0.x + sz * 0.5f - 4, p0.y + 2));
        lab(-a.pl.v, ImVec2(p0.x + sz * 0.5f - 4, p0.y + sz - 16));
        {
            ImVec2 m = ImGui::GetMousePos();
            if (ui_inset_mouse(a, (m.x - p0.x) / sz, (m.y - p0.y) / sz, hov) && a.paint.mode) {
                float r = (float)(a.paint.radiusMm / inset_extent(a) * sz);
                dl->AddCircle(m, std::max(2.f, r), IM_COL32(255, 120, 40, 255), 32, 1.5f);
            }
        }
        if (hov) {
            ImVec2 m = ImGui::GetMousePos();
            double nx = (m.x - p0.x) / sz, ny = (m.y - p0.y) / sz;
            probe_world(a, inset_to_world(a, nx, ny));
            dl->AddLine(ImVec2(m.x - 8, m.y), ImVec2(m.x + 8, m.y), IM_COL32(255, 255, 0, 255));
            dl->AddLine(ImVec2(m.x, m.y - 8), ImVec2(m.x, m.y + 8), IM_COL32(255, 255, 0, 255));
        }
        ImGui::TextWrapped("%s", a.probe.valid ? a.probe.text.c_str() : "hover the image for a readout");
        ImGui::Text("extent %.0f mm  mode %s", inset_extent(a), slice_name(a.pl.slice));
    }
    ImGui::End();
    if (!open) a.ui.inset = false;
}

void ui_draw(App& a) {
    draw_menu(a);
    draw_tissue_panel(a);
    draw_prefs(a);
    draw_inset(a);
    draw_help(a);
    draw_console(a);
    draw_open_dialog(a);
    draw_save_dialog(a);
    draw_series_dialog(a);
    ui_tools_draw(a);
    draw_job(a);
}

}  // namespace mv
