// ui_tools.cpp - Dear ImGui windows of the display, isolation and export tools:
// View > Display / Window preset / Bone display, Tools > Isolate (pick, ROI, paint,
// cleanup), File > Export 3D model and File > Export view (current view, high resolution,
// plane image, multi-panel figure). Every control issues a registry command.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "app.h"
#include "imgui.h"
#include "model_export.h"
#include "volume_render.h"
#include "window_presets.h"

namespace mv {

static void cmd(App& a, const std::string& line) {
    CmdResult r = run_command(a, line);
    if (!r.ok) { a.errors++; log(a, "ERROR: " + r.msg); a.pendingMsg = r.msg; }
    else if (!r.msg.empty()) log(a, r.msg);
}

static std::string key_of(App& a, const char* id) {
    auto it = a.prefs.keys.find(id);
    return it == a.prefs.keys.end() ? "" : it->second;
}

static std::string quote(const std::string& s) { return "\"" + s + "\""; }

static bool input_text(const char* label, std::string& s, size_t cap = 1024) {
    std::vector<char> buf(cap, 0);
    std::snprintf(buf.data(), cap, "%s", s.c_str());
    if (ImGui::InputText(label, buf.data(), cap)) {
        s = buf.data();
        return true;
    }
    return false;
}

static std::vector<dicom::WindowPreset> presets(App& a) {
    return dicom::window_presets_for(a.hasProject ? a.prj.mc.modality : "", &a.prj.cfg);
}

// ------------------------------------------------------------------ menus
void ui_tools_menu_file(App& a) {
    if (ImGui::MenuItem("Export 3D model...", key_of(a, "export_model").c_str(), false, !a.prj.meshes.empty() || a.hasLabels)) cmd(a, "ui.export_model 1");
    if (ImGui::MenuItem("Export view...", key_of(a, "export_view").c_str())) cmd(a, "ui.export_view 1");
}

static void bone_menu_items(App& a) {
    if (ImGui::MenuItem("Bone outline", key_of(a, "bone_outline").c_str(), a.prefs.boneOutline)) cmd(a, "bone.outline");
    if (ImGui::MenuItem("Edge-enhanced gray", key_of(a, "bone_edge").c_str(), a.prefs.boneEdge)) cmd(a, "bone.edge");
    if (ImGui::MenuItem("Bone classes (marrow / cortex)", nullptr, a.prefs.boneClasses)) cmd(a, "bone.classes");
    if (ImGui::MenuItem("Bone field surface", nullptr, a.prefs.boneField)) cmd(a, "bone.field");
}

void ui_tools_menu_view(App& a) {
    if (ImGui::BeginMenu("Display")) {
        const char* n[] = {"mesh", "volume", "hybrid"};
        const char* l[] = {"Mesh", "Volume", "Hybrid (mesh + volume)"};
        for (int i = 0; i < 3; i++)
            if (ImGui::MenuItem(l[i], i == 0 ? key_of(a, "view_display").c_str() : nullptr, (int)a.vol.display == i)) cmd(a, std::string("view.display ") + n[i]);
        ImGui::Separator();
        const char* m[] = {"label", "intensity", "mip"};
        for (int i = 0; i < 3; i++)
            if (ImGui::MenuItem((std::string("Volume: ") + m[i]).c_str(), nullptr, a.vol.mode == m[i], i == 0 ? a.hasLabels : !a.grays.empty()))
                cmd(a, std::string("volume.mode ") + m[i]);
        if (ImGui::BeginMenu("Transfer function")) {
            if (ImGui::MenuItem("window ramp", nullptr, a.vol.tf == "window")) cmd(a, "volume.tf window");
            for (auto& p : dicom::tf_preset_names())
                if (ImGui::MenuItem(p.c_str(), nullptr, a.vol.tf == p)) cmd(a, "volume.tf " + p);
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("CPU ray caster", nullptr, a.vol.forceCpu || !a.vol.gpuOk, a.vol.gpuOk)) cmd(a, "volume.cpu");
        if (ImGui::MenuItem("Display settings...", nullptr, a.dlg.volume)) cmd(a, "ui.display");
        ImGui::EndMenu();
    }
    std::vector<dicom::WindowPreset> ps = presets(a);
    if (ImGui::BeginMenu("Window preset", !ps.empty())) {
        GrayEntry* g = cur_gray(a);
        for (auto& p : ps) {
            std::string lab = p.label + "  (" + fmt("%g / %g", p.center, p.width) + ")";
            if (ImGui::MenuItem(lab.c_str(), nullptr, g && g->preset == p.name)) cmd(a, "window.preset " + p.name);
            if (ImGui::IsItemHovered() && !p.refs.empty()) ImGui::SetTooltip("references: %s (%s)", p.refs.c_str(), p.support.c_str());
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Next", key_of(a, "window_preset_next").c_str())) cmd(a, "window.preset next");
        if (ImGui::MenuItem("Automatic")) cmd(a, "window.preset auto");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Bone display")) {
        bone_menu_items(a);
        ImGui::EndMenu();
    }
}

void ui_tools_menu_tools(App& a) {
    if (ImGui::MenuItem("Isolate / edit labels...", nullptr, a.dlg.isolate)) cmd(a, "ui.isolate");
    if (ImGui::MenuItem("Pick structure", key_of(a, "isolate_pick").c_str(), a.iso.pickMode, a.hasLabels)) cmd(a, "isolate.mode");
    if (ImGui::MenuItem("Clear isolated structure", nullptr, false, a.iso.active)) cmd(a, "isolate.clear");
    ImGui::Separator();
    if (ImGui::MenuItem("Undo label edit", key_of(a, "paint_undo").c_str(), false, a.paint.edits.undo_depth() > 0)) cmd(a, "paint.undo");
    if (ImGui::MenuItem("Redo label edit", key_of(a, "paint_redo").c_str(), false, a.paint.edits.redo_depth() > 0)) cmd(a, "paint.redo");
    ImGui::Separator();
    if (ImGui::MenuItem("ROI from clip / slab", nullptr, false, a.volCorners.size() == 8)) cmd(a, "roi.from_clip");
    if (ImGui::MenuItem("Clear ROI", nullptr, false, a.roi.active)) cmd(a, "roi.clear");
}

// ------------------------------------------------------------------ inset mouse (paint / pick)
bool ui_inset_mouse(App& a, double nx, double ny, bool hovered) {
    bool inside = nx >= 0 && ny >= 0 && nx <= 1 && ny <= 1;
    if (a.iso.pickMode && hovered && inside && ImGui::IsMouseClicked(0)) {
        cmd(a, fmt("isolate.seed_inset %.5f %.5f", nx, ny));
        a.iso.pickMode = false;   // one pick per activation
        return false;
    }
    if (!a.paint.mode) return false;
    if (a.paint.stroking) {
        if (!ImGui::IsMouseDown(0)) paint_end(a);
        else if (inside) paint_dab(a, inset_to_world(a, nx, ny));
        return true;
    }
    if (hovered && inside && ImGui::IsMouseClicked(0)) {
        if (a.paint.mode == 1 && !tissue_find(a, a.paint.cls)) {
            a.pendingMsg = "choose the class to paint first (Tools > Isolate / edit labels)";
            return true;
        }
        paint_begin(a);
        paint_dab(a, inset_to_world(a, nx, ny));
    }
    return hovered && inside;
}

// ------------------------------------------------------------------ display settings
static void draw_display_window(App& a) {
    if (!a.dlg.volume) return;
    ImGui::SetNextWindowSize(ImVec2(400, 560), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImVec2(80, 90), ImGuiCond_Appearing);
    bool open = true;
    if (ImGui::Begin("Display settings", &open)) {
        ImGui::TextUnformatted("Display");
        const char* n[] = {"mesh", "volume", "hybrid"};
        for (int i = 0; i < 3; i++) {
            if (i) ImGui::SameLine();
            if (ImGui::RadioButton(n[i], (int)a.vol.display == i)) cmd(a, std::string("view.display ") + n[i]);
        }
        const char* m[] = {"label", "intensity", "mip"};
        ImGui::TextUnformatted("Volume rendering");
        for (int i = 0; i < 3; i++) {
            if (i) ImGui::SameLine();
            if (ImGui::RadioButton(m[i], a.vol.mode == m[i])) cmd(a, std::string("volume.mode ") + m[i]);
        }
        if (ImGui::BeginCombo("transfer function", a.vol.tf.c_str())) {
            if (ImGui::Selectable("window", a.vol.tf == "window")) cmd(a, "volume.tf window");
            for (auto& p : dicom::tf_preset_names())
                if (ImGui::Selectable(p.c_str(), a.vol.tf == p)) cmd(a, "volume.tf " + p);
            ImGui::EndCombo();
        }
        float q = a.vol.quality, r = a.vol.resScale, o = a.vol.opacity;
        if (ImGui::SliderFloat("quality", &q, 0.25f, 4.f, "%.2f")) cmd(a, fmt("volume.quality %.3f %.3f", q, a.vol.resScale));
        if (ImGui::SliderFloat("resolution", &r, 0.25f, 1.f, "%.2f")) cmd(a, fmt("volume.quality %.3f %.3f", a.vol.quality, r));
        if (ImGui::SliderFloat("opacity", &o, 0.f, 4.f, "%.2f")) cmd(a, fmt("volume.opacity %.3f", o));
        bool j = a.vol.jitter, s = a.vol.shading, h = a.vol.maskHidden, c = a.vol.forceCpu;
        if (ImGui::Checkbox("jitter", &j)) cmd(a, fmt("volume.jitter %d", j ? 1 : 0));
        ImGui::SameLine();
        if (ImGui::Checkbox("shading", &s)) cmd(a, fmt("volume.shading %d", s ? 1 : 0));
        ImGui::SameLine();
        if (ImGui::Checkbox("hide hidden tissues", &h)) cmd(a, fmt("volume.maskhidden %d", h ? 1 : 0));
        if (ImGui::Checkbox("CPU ray caster", &c)) cmd(a, fmt("volume.cpu %d", c ? 1 : 0));
        ImGui::SameLine();
        ImGui::TextDisabled("(%s)", a.vol.gpuOk ? "GPU available" : "GPU path unavailable");
        if (!a.vol.path.empty()) ImGui::Text("last frame: %s renderer%s", a.vol.path.c_str(), a.vol.path == "cpu" ? fmt(", %.0f ms", a.vol.lastMs).c_str() : "");
        ImGui::Separator();
        std::vector<dicom::WindowPreset> ps = presets(a);
        GrayEntry* g = cur_gray(a);
        if (!ps.empty()) {
            if (ImGui::BeginCombo("CT window", g && !g->preset.empty() ? g->preset.c_str() : "(manual)")) {
                for (auto& p : ps)
                    if (ImGui::Selectable((p.label + fmt("  %g / %g HU", p.center, p.width)).c_str(), g && g->preset == p.name)) cmd(a, "window.preset " + p.name);
                ImGui::EndCombo();
            }
        } else ImGui::TextDisabled("window presets: CT studies only");
        if (g) {
            float wl[2] = {g->wc, g->ww};
            if (ImGui::InputFloat2(g->units.empty() ? "center / width" : ("center / width " + g->units).c_str(), wl, "%.1f", ImGuiInputTextFlags_EnterReturnsTrue))
                cmd(a, fmt("slice.wl %g %g", wl[0], std::max(1e-3f, wl[1])));
        }
        ImGui::Separator();
        ImGui::TextUnformatted("Bone display");
        bool bo = a.prefs.boneOutline, be = a.prefs.boneEdge, bc = a.prefs.boneClasses, bf = a.prefs.boneField;
        if (ImGui::Checkbox("bone outline", &bo)) cmd(a, fmt("bone.outline %d", bo ? 1 : 0));
        ImGui::SameLine();
        float col[3] = {a.prefs.boneOutlineColor[0], a.prefs.boneOutlineColor[1], a.prefs.boneOutlineColor[2]};
        if (ImGui::ColorEdit3("##ocol", col, ImGuiColorEditFlags_NoInputs)) cmd(a, fmt("bone.outline_color %.3f %.3f %.3f", col[0], col[1], col[2]));
        float w = a.prefs.boneOutlineWidth;
        if (ImGui::SliderFloat("outline width px", &w, 0.5f, 8.f, "%.1f")) cmd(a, fmt("bone.outline_width %.2f", w));
        std::string pat = a.prefs.boneOutlineClasses;
        if (input_text("bone classes (patterns)", pat)) cmd(a, "bone.outline_classes " + (pat.empty() ? std::string("default") : quote(pat)));
        if (ImGui::Checkbox("edge-enhanced gray", &be)) cmd(a, fmt("bone.edge %d", be ? 1 : 0));
        float es = a.prefs.boneEdgeStrength;
        if (ImGui::SliderFloat("edge strength", &es, 0.f, 2.f, "%.2f")) cmd(a, fmt("bone.edge_strength %.3f", es));
        if (ImGui::Checkbox("bone classes in the classification", &bc)) cmd(a, fmt("bone.classes %d", bc ? 1 : 0));
        if (ImGui::Checkbox("bone field surface", &bf)) cmd(a, fmt("bone.field %d", bf ? 1 : 0));
        if (a.field.active) ImGui::Text("field: %s, %zu triangles", a.field.source.c_str(), a.field.triangles);
    }
    ImGui::End();
    if (!open) a.dlg.volume = false;
}

// ------------------------------------------------------------------ isolation / editing window
static void draw_isolate_window(App& a) {
    if (!a.dlg.isolate) return;
    ImGui::SetNextWindowSize(ImVec2(420, 640), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImVec2(500, 70), ImGuiCond_Appearing);
    bool open = true;
    if (ImGui::Begin("Isolate / edit labels", &open)) {
        if (!a.hasLabels) ImGui::TextDisabled("no label volume loaded");
        if (ImGui::CollapsingHeader("Isolate structure", ImGuiTreeNodeFlags_DefaultOpen)) {
            bool pm = a.iso.pickMode;
            if (ImGui::Checkbox("pick mode (click in 3D or on the plane image)", &pm)) cmd(a, fmt("isolate.mode %d", pm ? 1 : 0));
            std::string cl = a.iso.classes;
            if (input_text("classes (auto, all, selected, names)", cl, 512)) {
                if (!cl.empty()) cmd(a, "isolate.classes " + quote(cl));
            }
            int conn = a.iso.connectivity == 6 ? 0 : a.iso.connectivity == 18 ? 1 : 2;
            const char* cn[] = {"6", "18", "26"};
            if (ImGui::Combo("connectivity", &conn, cn, 3)) cmd(a, std::string("isolate.connectivity ") + cn[conn]);
            float sp = a.iso.splitMm;
            ImGui::SliderFloat("erosion split mm", &sp, 0.f, 6.f, "%.1f");
            if (ImGui::IsItemDeactivatedAfterEdit()) cmd(a, fmt("isolate.split %.2f", sp));
            if (a.iso.active) {
                ImGui::TextWrapped("%s", a.iso.msg.c_str());
                const dicom::TissueClass* c = a.prj.cfg.byId(a.iso.id);
                bool vis = c && c->visible;
                if (ImGui::Checkbox("show", &vis)) cmd(a, fmt("tissue.show %s %d", a.iso.name.c_str(), vis ? 1 : 0));
                ImGui::SameLine();
                if (ImGui::Button("Solo")) cmd(a, "isolate.solo");
                ImGui::SameLine();
                if (ImGui::Button("Show all")) cmd(a, "tissue.show all");
                ImGui::SameLine();
                if (ImGui::Button("Export...")) { a.mexp.isolatedOnly = true; cmd(a, "ui.export_model 1"); }
                ImGui::SameLine();
                if (ImGui::Button("Clear")) cmd(a, "isolate.clear");
            }
        }
        if (ImGui::CollapsingHeader("ROI box (LPS mm)", ImGuiTreeNodeFlags_DefaultOpen)) {
            static float lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
            static bool init = false;
            if (!init || ImGui::IsWindowAppearing()) {
                Vec3 l = a.roi.active ? a.roi.lo : a.bmin, h = a.roi.active ? a.roi.hi : a.bmax;
                for (int k = 0; k < 3; k++) { lo[k] = (float)l[k]; hi[k] = (float)h[k]; }
                init = true;
            }
            ImGui::InputFloat3("min x y z", lo, "%.1f");
            ImGui::InputFloat3("max x y z", hi, "%.1f");
            if (ImGui::Button("Apply ROI")) cmd(a, fmt("roi.set %g %g %g %g %g %g", lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]));
            ImGui::SameLine();
            if (ImGui::Button("ROI from clip / slab")) {
                cmd(a, "roi.from_clip");
                for (int k = 0; k < 3; k++) { lo[k] = (float)a.roi.lo[k]; hi[k] = (float)a.roi.hi[k]; }
            }
            ImGui::SameLine();
            if (ImGui::Button("Clear ROI")) cmd(a, "roi.clear");
            ImGui::TextDisabled(a.roi.active ? "ROI active: display, volume rendering, classification (tissue.apply) and export" : "no ROI");
        }
        if (ImGui::CollapsingHeader("Paint / erase (plane image)", ImGuiTreeNodeFlags_DefaultOpen)) {
            const char* modes[] = {"off", "paint", "erase", "restore"};
            for (int i = 0; i < 4; i++) {
                if (i) ImGui::SameLine();
                if (ImGui::RadioButton(modes[i], a.paint.mode == i)) cmd(a, std::string("paint.mode ") + modes[i]);
            }
            float r = a.paint.radiusMm;
            if (ImGui::SliderFloat("radius mm", &r, 0.5f, 30.f, "%.1f")) cmd(a, fmt("paint.radius %.2f", r));
            if (ImGui::RadioButton("disc", a.paint.disc)) cmd(a, "paint.shape disc");
            ImGui::SameLine();
            if (ImGui::RadioButton("sphere", !a.paint.disc)) cmd(a, "paint.shape sphere");
            if (ImGui::BeginCombo("class", a.paint.cls.empty() ? "(choose)" : a.paint.cls.c_str())) {
                for (auto& c : a.prj.cfg.classes) {
                    if (c.id <= 0 || c.id == a.iso.id || c.id == a.field.id) continue;
                    if (ImGui::Selectable(c.name.c_str(), a.paint.cls == c.name)) cmd(a, "paint.class " + c.name);
                }
                ImGui::EndCombo();
            }
            if (ImGui::Button(fmt("Undo (%zu)", a.paint.edits.undo_depth()).c_str())) cmd(a, "paint.undo");
            ImGui::SameLine();
            if (ImGui::Button(fmt("Redo (%zu)", a.paint.edits.redo_depth()).c_str())) cmd(a, "paint.redo");
            ImGui::SameLine();
            if (ImGui::Button("Clear edits")) cmd(a, "paint.clear");
            ImGui::Text("%zu edited voxel(s); saved with the project (labels_edit.nii.gz)", a.paint.edits.edited_count());
        }
        if (ImGui::CollapsingHeader("Cleanup", ImGuiTreeNodeFlags_DefaultOpen)) {
            static float mm3 = 50.f;
            static int scope = 0;
            ImGui::InputFloat("min island mm3", &mm3, 10.f, 100.f, "%.0f");
            const char* sc[] = {"all classes", "selected class"};
            ImGui::Combo("scope", &scope, sc, 2);
            if (ImGui::Button("Remove islands")) cmd(a, fmt("islands.remove %g %s", std::max(1.f, mm3), scope ? "selected" : "all"));
            ImGui::SameLine();
            if (ImGui::Button("Fill holes")) cmd(a, std::string("holes.fill ") + (scope ? "selected" : "all"));
            if (!a.lastCleanup.empty()) ImGui::TextWrapped("%s", a.lastCleanup.c_str());
        }
    }
    ImGui::End();
    if (!open) a.dlg.isolate = false;
}

// ------------------------------------------------------------------ export 3D model
static void draw_export_model(App& a) {
    if (!a.dlg.exportModel) return;
    ImGui::SetNextWindowSize(ImVec2(520, 640), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImVec2(160, 70), ImGuiCond_Appearing);
    bool open = true;
    ModelExportUi& m = a.mexp;
    if (ImGui::Begin("Export 3D model", &open)) {
        const char* fm[] = {"glb", "gltf", "obj", "stl", "ply", "3mf"};
        if (ImGui::Combo("format", &m.format, fm, 6)) {
            size_t d = m.path.rfind('.');
            m.path = (d == std::string::npos ? m.path : m.path.substr(0, d)) + "." + fm[m.format];
        }
        input_text("output file", m.path);
        ImGui::Checkbox("visible tissues only", &m.visibleOnly);
        ImGui::SameLine();
        ImGui::BeginDisabled(!a.iso.active);
        ImGui::Checkbox("isolated structure only", &m.isolatedOnly);
        ImGui::EndDisabled();
        if (!a.iso.active) m.isolatedOnly = false;
        ImGui::BeginChild("tissues", ImVec2(0, 150), true);
        for (auto& c : a.prj.cfg.classes) {
            if (c.id <= 0) continue;
            bool on = std::find(m.tissues.begin(), m.tissues.end(), c.name) != m.tissues.end();
            bool has = false;
            for (auto& x : a.prj.meshes) has = has || (x.label == c.id && x.triangleCount() > 0);
            ImGui::BeginDisabled(m.visibleOnly || m.isolatedOnly);
            if (ImGui::Checkbox((c.name + (has ? "" : "  (no mesh)")).c_str(), &on)) {
                if (on) m.tissues.push_back(c.name);
                else m.tissues.erase(std::remove(m.tissues.begin(), m.tissues.end(), c.name), m.tissues.end());
            }
            ImGui::EndDisabled();
        }
        ImGui::EndChild();
        bool glTF = m.format <= 1;
        const char* un[] = {"mm", "m"};
        const char* fr[] = {"RAS", "LPS"};
        const char* orr[] = {"scanner RAS", "facing +Z"};
        ImGui::BeginDisabled(glTF);
        ImGui::Combo("units", &m.units, un, 2);
        ImGui::Combo("frame", &m.frame, fr, 2);
        ImGui::EndDisabled();
        if (glTF && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("glTF is always metres, +Y up (spec)");
        ImGui::BeginDisabled(!glTF);
        ImGui::Combo("glTF orientation", &m.orient, orr, 2);
        ImGui::EndDisabled();
        ImGui::BeginDisabled(m.format != 3);
        ImGui::Checkbox("one merged STL", &m.mergeStl);
        ImGui::EndDisabled();
        ImGui::Checkbox("full-resolution re-extraction", &m.full);
        ImGui::SliderInt("smoothing iterations", &m.smooth, 0, 50);
        ImGui::SliderFloat("keep fraction (decimation)", &m.decimate, 0.02f, 1.f, "%.2f");
        ImGui::BeginDisabled(!a.roi.active);
        ImGui::Checkbox("crop to the ROI box", &m.roi);
        ImGui::EndDisabled();
        if (!a.roi.active) m.roi = false;
        if (ImGui::Button("Export", ImVec2(120, 0))) {
            std::string c = "export.model " + quote(m.path) + " format=" + fm[m.format];
            if (m.isolatedOnly) c += " isolated=1";
            else if (!m.visibleOnly && !m.tissues.empty()) {
                std::string t;
                for (auto& n : m.tissues) t += (t.empty() ? "" : ",") + n;
                c += " tissues=" + t;
            } else if (!m.visibleOnly) c += " visible=0";
            if (!glTF) c += std::string(" units=") + un[m.units] + " frame=" + (m.frame ? "lps" : "ras");
            if (glTF) c += m.orient ? " orient=facing" : " orient=scanner";
            if (m.format == 3 && m.mergeStl) c += " merge=1";
            if (m.full) c += " full=1";
            if (m.smooth > 0) c += fmt(" smooth=%d", m.smooth);
            if (m.decimate < 0.999f) c += fmt(" decimate=%.3f", m.decimate);
            if (m.roi) c += " roi=1";
            cmd(a, c);
        }
        ImGui::SameLine();
        if (ImGui::Button("Close")) open = false;
        if (a.lastExport.kind == "model") {
            ImGui::Separator();
            if (job_busy(a)) ImGui::TextColored(ImVec4(1, 0.8f, 0.2f, 1), "exporting...");
            ImGui::TextUnformatted("Mesh analysis report");
            ImGui::BeginChild("report", ImVec2(0, 0), true, ImGuiWindowFlags_HorizontalScrollbar);
            ImGui::TextUnformatted(a.lastExport.text.c_str());
            for (auto& f : a.lastExport.files) ImGui::TextDisabled("%s", f.c_str());
            ImGui::EndChild();
        }
    }
    ImGui::End();
    if (!open) a.dlg.exportModel = false;
}

// ------------------------------------------------------------------ export view / figure
static void draw_export_view(App& a) {
    if (!a.dlg.exportView) return;
    ImGui::SetNextWindowSize(ImVec2(560, 700), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImVec2(140, 60), ImGuiCond_Appearing);
    bool open = true;
    ViewExportUi& e = a.vexp;
    if (ImGui::Begin("Export view", &open)) {
        const char* what[] = {"Current view", "High resolution", "Plane image", "Figure"};
        for (int i = 0; i < 4; i++) {
            if (i) ImGui::SameLine();
            ImGui::RadioButton(what[i], &e.what, i);
        }
        const char* fm[] = {"png", "jpg", "tiff"};
        if (ImGui::Combo("format", &e.format, fm, 3)) {
            size_t d = e.path.rfind('.');
            e.path = (d == std::string::npos ? e.path : e.path.substr(0, d)) + "." + fm[e.format];
        }
        input_text("output file", e.path);
        if (e.what == 1 || e.what == 2) {
            ImGui::InputInt("width px", &e.w, 256, 1024);
            ImGui::InputInt("height px", &e.h, 256, 1024);
            e.w = std::max(16, std::min(16384, e.w));
            e.h = std::max(16, std::min(16384, e.h));
            int lim = std::min(a.maxRenderbuffer, std::min(a.maxViewport[0], a.maxViewport[1]));
            if (e.w > lim || e.h > lim) ImGui::TextDisabled("rendered in tiles (GPU limit %d px)", lim);
        }
        bool is3d = e.what <= 1, isFig = e.what == 3;
        if (!isFig) {
            ImGui::BeginDisabled(!is3d);
            ImGui::Checkbox("transparent background", &e.transparent);
            ImGui::EndDisabled();
            ImGui::Checkbox("legend", &e.legend);
            ImGui::SameLine();
            const char* corners[] = {"top left", "top right", "bottom left", "bottom right"};
            ImGui::SetNextItemWidth(130);
            ImGui::Combo("corner", &e.corner, corners, 4);
            ImGui::SameLine();
            ImGui::Checkbox("volumes", &e.volumes);
            ImGui::SetNextItemWidth(200);
            ImGui::SliderFloat("font scale", &e.fontScale, 0.5f, 4.f, "%.2f");
            bool sbOk = !is3d || a.cam.ortho;
            ImGui::BeginDisabled(!sbOk);
            ImGui::Checkbox("scale bar", &e.scalebar);
            ImGui::EndDisabled();
            if (!sbOk) {
                e.scalebar = false;
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("A scale bar is only meaningful in orthographic views:\nswitch View > Orthographic or export the plane image.");
            }
            ImGui::SameLine();
            if (is3d) ImGui::Checkbox("orientation cube", &e.cube);
            else ImGui::Checkbox("orientation labels", &e.orient);
            input_text("title", e.title, 256);
            if (ImGui::Button("Export", ImVec2(120, 0))) {
                static const char* cn[] = {"tl", "tr", "bl", "br"};
                std::string c = "export.view " + quote(e.path) + std::string(" format=") + fm[e.format];
                if (e.what == 1 || e.what == 2) c += fmt(" w=%d h=%d", e.w, e.h);
                if (e.what == 2) c += " view=plane";
                if (e.transparent && is3d) c += " transparent=1";
                c += e.legend ? std::string(" legend=") + cn[e.corner] : std::string(" legend=0");
                if (e.volumes) c += " volumes=1";
                if (e.scalebar) c += " scalebar=1";
                if (is3d && e.cube) c += " cube=1";
                if (!is3d && e.orient) c += " orient=1";
                if (e.fontScale != 1.f) c += fmt(" font=%.2f", e.fontScale);
                if (!e.title.empty()) c += " title=" + quote(e.title);
                cmd(a, c);
            }
        } else {
            dicom::FigureSpec& s = a.figSpec;
            if (s.panels.empty()) {
                for (const char* t : {"3d", "axial", "coronal", "sagittal"}) {
                    dicom::FigurePanelSpec p;
                    p.type = t;
                    s.panels.push_back(p);
                }
                s.rows = s.cols = 2;
            }
            ImGui::SetNextItemWidth(100);
            ImGui::InputInt("rows", &s.rows);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(100);
            ImGui::InputInt("cols", &s.cols);
            s.rows = std::max(1, std::min(6, s.rows));
            s.cols = std::max(1, std::min(6, s.cols));
            size_t n = (size_t)(s.rows * s.cols);
            while (s.panels.size() < n) { dicom::FigurePanelSpec p; p.type = "axial"; s.panels.push_back(p); }
            if (s.panels.size() > n) s.panels.resize(n);
            const char* types[] = {"3d", "axial", "coronal", "sagittal", "oblique"};
            for (size_t i = 0; i < s.panels.size(); i++) {
                ImGui::PushID((int)i);
                int t = 0;
                for (int k = 0; k < 5; k++)
                    if (s.panels[i].type == types[k]) t = k;
                ImGui::SetNextItemWidth(110);
                if (ImGui::Combo("##type", &t, types, 5)) s.panels[i].type = types[t];
                ImGui::SameLine();
                ImGui::SetNextItemWidth(160);
                input_text("##title", s.panels[i].title, 128);
                ImGui::SameLine();
                if (ImGui::Button("at current plane")) { s.panels[i].hasCenter = true; s.panels[i].center = a.pl.c; if (s.panels[i].type == "oblique") s.panels[i].normal = a.pl.n; }
                ImGui::SameLine();
                ImGui::TextDisabled("%s", s.panels[i].hasCenter ? fmt("(%.0f,%.0f,%.0f)", s.panels[i].center.x, s.panels[i].center.y, s.panels[i].center.z).c_str() : "current");
                ImGui::PopID();
            }
            ImGui::SetNextItemWidth(100);
            ImGui::InputInt("panel px", &s.panelW, 64, 256);
            s.panelW = std::max(64, std::min(4096, s.panelW));
            s.panelH = s.panelW;
            ImGui::SameLine();
            ImGui::SetNextItemWidth(100);
            ImGui::InputInt("gap", &s.gap);
            s.gap = std::max(0, std::min(200, s.gap));
            float bg[4] = {s.background[0] / 255.f, s.background[1] / 255.f, s.background[2] / 255.f, s.background[3] / 255.f};
            if (ImGui::ColorEdit4("background", bg, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar))
                for (int k = 0; k < 4; k++) s.background[k] = (uint8_t)std::lround(bg[k] * 255);
            const char* lp[] = {"right", "bottom", "overlay", "none"};
            int li = 0;
            for (int k = 0; k < 4; k++)
                if (s.legend == lp[k]) li = k;
            ImGui::SetNextItemWidth(120);
            if (ImGui::Combo("shared legend", &li, lp, 4)) s.legend = lp[li];
            ImGui::SameLine();
            ImGui::Checkbox("volumes", &s.legendVolumes);
            input_text("figure title", s.title, 256);
            if (ImGui::Button("Preview")) cmd(a, "figure.preview");
            ImGui::SameLine();
            if (ImGui::Button("Export figure", ImVec2(140, 0))) cmd(a, "export.figure " + quote(e.path));
            input_text("layout file", e.layoutPath);
            if (ImGui::Button("Save layout")) cmd(a, "figure.layout save " + quote(e.layoutPath));
            ImGui::SameLine();
            if (ImGui::Button("Load layout")) cmd(a, "figure.layout load " + quote(e.layoutPath));
            if (e.previewTex && e.previewW > 0) {
                float sc = std::min(1.f, 520.f / e.previewW);
                ImGui::Image((ImTextureID)(intptr_t)e.previewTex, ImVec2(e.previewW * sc, e.previewH * sc));
            }
        }
        if (a.lastExport.ok && (a.lastExport.kind == "view" || a.lastExport.kind == "figure"))
            ImGui::TextDisabled("last: %s (%dx%d, %d tile(s))", a.lastExport.path.c_str(), a.lastExport.width, a.lastExport.height, a.lastExport.tiles);
    }
    ImGui::End();
    if (!open) a.dlg.exportView = false;
}

void ui_tools_draw(App& a) {
    draw_display_window(a);
    draw_isolate_window(a);
    draw_export_model(a);
    draw_export_view(a);
}

}  // namespace mv
