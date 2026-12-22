#include <workbench/workbench.h>

#include <algorithm>
#include <cstdio>

#include <entt/entity/registry.hpp>
#include <imgui.h>
#include <imgui_internal.h>   // DockBuilder, and what windows.ini knows about a window

#include <app/clock.h>
#include <asset/resource.h>
#include <workbench/extend.h>

namespace workbench {

    namespace {

        // "###Log" keeps it the same window while its title changes.
        std::string idOf(const Window& window) { return window.title ? std::string("###") + window.name : window.name; }

        void setupMenu(Workbench& wb, entt::registry& reg) {
            if (!ImGui::BeginMenu("Setup")) return;
            char (&name)[64] = wb.setupName;
            ImGui::TextDisabled("Map, models, graphs, pins and camera");
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
            const bool enter = ImGui::InputTextWithHint("##name", "name", name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue);
            ImGui::SameLine();
            ImGui::BeginDisabled(name[0] == '\0');
            if ((ImGui::Button("Save") || enter) && name[0] != '\0') {
                setupSave(setupCapture(wb, reg), setupFile(wb, name));
                scanAssets(wb);
            }
            ImGui::EndDisabled();
            ImGui::Separator();
            for (const std::string& saved : wb.setups)
                if (ImGui::MenuItem(saved.c_str())) {
                    wb.openNext = setupLoad(setupFile(wb, saved));
                    std::snprintf(name, sizeof name, "%s", saved.c_str());   // so saving again updates it
                }
            ImGui::EndMenu();
        }

        void windowsMenu(Workbench& wb, ImGuiID dock) {
            if (!ImGui::BeginMenu("Windows")) return;
            for (const Window* window : entries<Window>()) {
                const bool closed = wb.closedWindows.contains(window->name);
                if (!ImGui::MenuItem(window->name, nullptr, !closed)) continue;
                if (closed) wb.closedWindows.erase(window->name);
                else wb.closedWindows.insert(window->name);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Default layout")) defaultLayout(wb, dock);
            ImGui::EndMenu();
        }

        void keysMenu() {
            if (!ImGui::BeginMenu("Keys")) return;
            const auto row = [](const char* keys, const char* what) {
                ImGui::TextUnformatted(keys);
                ImGui::SameLine(ImGui::GetFontSize() * 13.0f);
                ImGui::TextDisabled("%s", what);
                };
            ImGui::SeparatorText("Camera");
            row("Right mouse", "look");
            row("... + W A S D Space Ctrl", "fly. Shift is faster, the wheel sets the speed");
            row("Alt + left mouse", "orbit");
            row("Middle mouse", "pan");
            row("Wheel", "closer, farther");
            row("F", "show all of the selected thing");
            ImGui::SeparatorText("Scene");
            row("Click", "select. Click again for the part under the mouse");
            row("W  E  R", "move, rotate, scale");
            ImGui::SeparatorText("Walking");
            row("F5, Escape", "start, stop");
            row("W A S D Space Shift", "walk, jump, sprint");
            row("Right mouse", "aim");
            ImGui::SeparatorText("Blend space");
            row("Drag", "a clip or the blend point. Ctrl snaps to whole numbers");
            ImGui::EndMenu();
        }

        // The dock node that windows of this place are in now, or 0. You may have moved them, so it is looked up
        // from one that is already docked.
        ImGuiID nodeOf(Dock place) {
            if (place == Dock::Floating) return 0;
            for (const Window* window : entries<Window>()) {
                if (window->dock != place) continue;
                const ImGuiWindowSettings* saved = ImGui::FindWindowSettingsByID(ImHashStr(idOf(*window).c_str()));
                if (saved && saved->DockId != 0) return saved->DockId;
            }
            return 0;
        }

    }  // namespace

    void defaultLayout(Workbench& wb, ImGuiID dock) {
        wb.closedWindows.clear();
        ImGui::DockBuilderRemoveNode(dock);
        ImGui::DockBuilderAddNode(dock, ImGuiDockNodeFlags(ImGuiDockNodeFlags_DockSpace) | ImGuiDockNodeFlags_PassthruCentralNode);
        ImGui::DockBuilderSetNodeSize(dock, ImGui::GetMainViewport()->WorkSize);

        ImGuiID center = dock, node[4];   // indexed by Dock
        node[int(Dock::Bottom)] = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.34f, nullptr, &center);
        ImGuiID& left = node[int(Dock::Left)] = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.16f, nullptr, &center);
        node[int(Dock::Right)] = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.27f, nullptr, &center);
        node[int(Dock::LeftBottom)] = ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.45f, nullptr, &left);

        for (const Window* window : entries<Window>())
            ImGui::DockBuilderDockWindow(idOf(*window).c_str(), window->dock == Dock::Floating ? 0 : node[int(window->dock)]);
        ImGui::DockBuilderFinish(dock);
    }

    void menuBar(Workbench& wb, entt::registry& reg, ImGuiID dock) {
        if (!ImGui::BeginMainMenuBar()) return;
        setupMenu(wb, reg);
        windowsMenu(wb, dock);
        keysMenu();
        ImGui::Separator();

        if (ImGui::MenuItem(wb.playing ? "Stop (Esc)" : "Walk (F5)")) wb.walk = wb.playing ? Workbench::Walk::Stop : Workbench::Walk::Here;
        roj::Clock& clock = reg.ctx().get<roj::Clock>();
        if (ImGui::MenuItem("Pause", nullptr, clock.paused)) clock.paused = !clock.paused;
        if (ImGui::MenuItem("Step", nullptr, false, clock.paused)) wb.step = true;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
        ImGui::SliderFloat("##speed", &clock.timeScale, 0.05f, 2.0f, "time x %.2f", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) clock.timeScale = 1.0f;

        char status[96];
        const std::size_t loading = roj::resourcesPending(reg);
        const float fps = ImGui::GetIO().Framerate;   // Clock's dt is capped, so it never shows less than 10
        if (loading > 0) std::snprintf(status, sizeof status, "loading %zu    %.0f fps", loading, fps);
        else std::snprintf(status, sizeof status, "%.0f fps", fps);
        ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::CalcTextSize(status).x - ImGui::GetStyle().ItemSpacing.x * 2.0f);
        ImGui::TextUnformatted(status);
        ImGui::EndMainMenuBar();
    }

    void drawWindows(Workbench& wb, entt::registry& reg) {
        for (const Window* window : entries<Window>()) {
            if (wb.closedWindows.contains(window->name)) continue;
            const std::string id = idOf(*window);
            if (!ImGui::FindWindowSettingsByID(ImHashStr(id.c_str())))   // new since the layout was saved
                ImGui::SetNextWindowDockID(nodeOf(window->dock), ImGuiCond_FirstUseEver);

            bool open = true;
            if (ImGui::Begin(window->title ? (window->title(wb) + id).c_str() : id.c_str(), &open, window->flags)) window->draw(wb, reg);
            ImGui::End();
            if (!open) wb.closedWindows.insert(window->name);
        }
    }

}  // namespace workbench
