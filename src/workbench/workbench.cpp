#include <workbench/workbench.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <system_error>
#include <utility>

#include <SDL3/SDL.h>
#include <bgfx/bgfx.h>
#include <entt/entity/registry.hpp>
#include <entt/signal/dispatcher.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <imgui.h>
#include <imgui_impl_bgfx.h>
#include <imgui_impl_sdl3.h>
#include <imgui_internal.h>   // DockBuilder: where the scene view is
#include <ImGuizmo.h>

#include <app/clock.h>
#include <app/input.h>
#include <app/platform.h>
#include <asset/resource.h>
#include <entity/camera.h>
#include <entity/transform.h>
#include <gfx/renderer.h>
#include <physics/jolt.h>
#include <workbench/ui.h>

namespace workbench {

    namespace {

        constexpr bgfx::ViewId kUiView = 255;   // after every view of the renderer (kGfxViewCount)
        constexpr const char* kLastSetup = "last";

        // ---- input and log ---------------------------------------------------------------------

        void onSdlEvent(Workbench& wb, const SDL_Event& event) {
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_DROP_FILE && event.drop.data) wb.dropped.push_back(event.drop.data);
        }

        void onLog(roj::LogLevel level, const char* message, void* user) {
            std::fprintf(stderr, "[roj] %s\n", message);
            Log& log = *static_cast<Log*>(user);
            const std::lock_guard lock(log.mutex);
            log.lines.push_back({ level, message });
            if (level == roj::LogError) ++log.errors;
        }

        // While something else has the mouse (the player, a camera drag), ImGui must not see it.
        void shareInput(const entt::registry& reg) {
            constexpr ImGuiConfigFlags kHandsOff = ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoMouseCursorChange | ImGuiConfigFlags_NoKeyboard;
            ImGuiIO& io = ImGui::GetIO();
            if (reg.ctx().get<roj::InputState>().mouseCaptured) io.ConfigFlags |= kHandsOff;
            else io.ConfigFlags &= ~kHandsOff;
        }

        // ---- physics ---------------------------------------------------------------------------

        // Nothing moves until the world it stands on is there (loading is asynchronous), nor while paused.
        void stepPhysics(Workbench& wb, entt::registry& reg, float dt) {
            playerReadInput(reg);
            if (wb.world.collisionReady && dt > 0.0f) {
                constexpr int kMostSteps = 4;
                int steps = 1;
                float stepDt = dt;
                if (const float maxHz = wb.world.map.physicsMaxStepHz; maxHz > 0.0f) {
                    const float longest = 1.1f / maxHz;
                    steps = std::clamp(int(std::ceil(dt / longest)), 1, kMostSteps);
                    stepDt = std::min(dt / float(steps), longest);
                }
                for (int i = 0; i < steps; ++i) {
                    playerMove(reg, wb.walking, stepDt);
                    roj::physicsStep(reg, stepDt);
                }
            }
            for (const auto [e, character, transform] : reg.view<const roj::PhysicsCharacter, const roj::Transform>().each()) {
                const glm::vec3 position = roj::physicsCharacterPosition(reg, e);
                reg.patch<roj::Transform>(e, [&](roj::Transform& t) { t.position = position; });
            }
            playerLook(reg, wb.walking, dt);
        }

        // ---- the view --------------------------------------------------------------------------

        // Points the renderer at the part of the window that is left for the scene.
        void updateView(Workbench& wb, entt::registry& reg, ImGuiID dock) {
            const ImGuiIO& io = ImGui::GetIO();
            const ImVec2 scale = io.DisplayFramebufferScale;
            const ImGuiDockNode* center = ImGui::DockBuilderGetCentralNode(dock);

            Viewport& v = wb.viewport;
            const glm::ivec2 window = reg.ctx().get<roj::WindowState>().pixelSize;
            v.origin = glm::clamp(glm::ivec2(center->Pos.x * scale.x, center->Pos.y * scale.y), glm::ivec2(0), window - 1);
            v.size = glm::clamp(glm::ivec2(center->Size.x * scale.x, center->Size.y * scale.y), glm::ivec2(1), window - v.origin);
            v.hovered = !io.WantCaptureMouse && ImGui::IsMousePosValid()
                && ImGui::IsMouseHoveringRect(center->Pos, ImVec2(center->Pos.x + center->Size.x, center->Pos.y + center->Size.y), false);

            const auto& camera = reg.ctx().get<roj::Camera>();
            auto& view = reg.ctx().get<roj::GfxView>();
            view.origin = v.origin;
            view.size = v.size;
            roj::cameraViewMatrix(camera, glm::value_ptr(view.view));
            roj::cameraProjMatrix(camera, float(v.size.x) / float(v.size.y), bgfx::getCaps()->homogeneousDepth, glm::value_ptr(view.projection));
        }

        std::vector<std::string> filesIn(const fs::path& folder, const fs::path& relativeTo, std::initializer_list<const char*> extensions) {
            std::vector<std::string> out;
            std::error_code ec;
            for (const auto& entry : fs::recursive_directory_iterator(folder, fs::directory_options::skip_permission_denied, ec)) {
                const std::string extension = toUtf8(entry.path().extension());
                if (entry.is_regular_file(ec) && std::find(extensions.begin(), extensions.end(), extension) != extensions.end())
                    out.push_back(toUtf8(entry.path().lexically_relative(relativeTo)));
            }
            std::sort(out.begin(), out.end());
            return out;
        }

    }  // namespace

    void scanAssets(Workbench& wb) {
        wb.models = filesIn(wb.assets / "models", wb.assets, { ".glb", ".gltf", ".obj" });   // what assimp is built with

        wb.maps.clear();   // an exported map is <name>.json + <name>.obj
        std::error_code ec;
        for (const std::string& file : filesIn(wb.assets / "maps", wb.assets / "maps", { ".json" })) {
            const std::string name = file.substr(0, file.size() - 5);
            if (fs::is_regular_file(wb.assets / "maps" / fromUtf8(name + ".obj"), ec)) wb.maps.push_back(name);
        }

        wb.setups.clear();
        for (const std::string& file : filesIn(wb.assets / "workbench", wb.assets / "workbench", { ".json" }))
            wb.setups.push_back(file.substr(0, file.size() - 5));
    }

    // ---- frame ----------------------------------------------------------------------------------

    void workbenchInit(Workbench& wb, entt::registry& reg, const fs::path& assets) {
        wb.assets = assets;
        roj::logSetSink(&onLog, &wb.log);

        std::error_code ec;
        fs::create_directories(wb.assets / "workbench", ec);
        wb.layoutFile = toUtf8(wb.assets / "workbench" / "windows.ini");

        ImGui::CreateContext();
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        ImGui::GetIO().IniFilename = wb.layoutFile.c_str();
        uiStyle(std::max(SDL_GetWindowDisplayScale(roj::platformSdlWindow(reg)), 1.0f));
        ImGui_ImplSDL3_InitForOther(roj::platformSdlWindow(reg));
        ImGui_Implbgfx_Init(kUiView);
        roj::SdlEventTap tap;
        tap.connect<&onSdlEvent>(wb);
        roj::platformSetEventTap(reg, tap);

        // Escape stops walking here, so it can't also close the program. Close the window for that.
        auto& events = reg.ctx().get<entt::dispatcher>();
        events.trigger(roj::UnbindAction{ roj::ActQuit | roj::ActToggleMouse });
        for (const roj::Binding& key : { roj::Binding{ roj::InputSource::Key, SDL_SCANCODE_F5, ActWalk },
            roj::Binding{ roj::InputSource::Key, SDL_SCANCODE_ESCAPE, ActStopWalking },
            roj::Binding{ roj::InputSource::Key, SDL_SCANCODE_SPACE, ActJump },
            roj::Binding{ roj::InputSource::Key, SDL_SCANCODE_LSHIFT, ActSprint } })
            events.trigger(roj::BindInput{ key });

        worldInit(wb.world, reg, wb.assets);
        scanAssets(wb);
        wb.openNext = setupLoad(setupFile(wb, kLastSetup)).value_or(Setup{});
    }

    void workbenchShutdown(Workbench& wb, entt::registry& reg) {
        walkStop(wb, reg);
        setupSave(setupCapture(wb, reg), setupFile(wb, kLastSetup));

        roj::platformSetEventTap(reg, {});
        ImGui_Implbgfx_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        roj::logSetSink(nullptr, nullptr);
        roj::resourcesFlush(reg);          // no importer may still be running when the registry goes
        roj::physicsShutdown(reg);
    }

    void workbenchUpdate(Workbench& wb, entt::registry& reg) {
        const bool focused = reg.ctx().get<roj::WindowState>().focused;
        if (focused && !wb.focused) scanAssets(wb);   // you may be back from exporting something
        wb.focused = focused;

        for (const entt::entity model : std::exchange(wb.removeNext, {}))
            if (reg.valid(model)) removeModel(reg, model);
        if (wb.openNext) setupOpen(wb, reg, *std::exchange(wb.openNext, std::nullopt));
        setupFinishModels(wb, reg);
        for (const std::string& file : std::exchange(wb.dropped, {})) {
            const fs::path inside = fromUtf8(file).lexically_relative(wb.assets);
            const bool isInside = !inside.empty() && *inside.begin() != "..";
            addModelInView(wb, reg, isInside ? toUtf8(inside) : toUtf8(fromUtf8(file)));
        }

        walkUpdate(wb, reg);
        if (!wb.playing) cameraUpdate(wb, reg);

        roj::Clock& clock = reg.ctx().get<roj::Clock>();
        if (std::exchange(wb.step, false)) clock.dt = clock.fixedDt;

        worldUpdate(wb.world, reg);
        stepPhysics(wb, reg, clock.dt);
    }

    void workbenchDraw(Workbench& wb, entt::registry& reg) {
        if (reg.ctx().get<roj::WindowState>().minimized) {
            reg.ctx().get<roj::GfxView>().size = glm::ivec2(0);   // gfxSubmit skips the frame
            roj::platformSleep(16);
            return;
        }

        if (!reg.valid(wb.selected)) wb.selected = entt::null;

        shareInput(reg);
        ImGui_ImplSDL3_NewFrame();
        ImGui_Implbgfx_NewFrame();
        ImGui::NewFrame();
        ImGuizmo::BeginFrame();

        const ImGuiID dock = ImHashStr("workbench");
        const bool firstTime = !ImGui::DockBuilderGetNode(dock);   // there is no saved layout
        if (firstTime) defaultLayout(wb, dock);
        menuBar(wb, reg, dock);
        ImGui::DockSpaceOverViewport(dock, nullptr, ImGuiDockNodeFlags_PassthruCentralNode);
        updateView(wb, reg, dock);

        overlayDraw(wb, reg);
        drawWindows(wb, reg);
        if (firstTime)
            for (const char* front : { "Inspector", "Animation" }) ImGui::SetWindowFocus(front);

        ImGui::Render();
        bgfx::setViewMode(kUiView, bgfx::ViewMode::Sequential);   // windows are drawn in the order ImGui wants
        ImGui_Implbgfx_RenderDrawLists(ImGui::GetDrawData());
    }

}  // namespace workbench
