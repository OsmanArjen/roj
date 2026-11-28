#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <memory>
#include <string_view>
#include <thread>
#include <unordered_map>

#include <entt/entity/registry.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <app/clock.h>
#include <app/input.h>
#include <app/platform.h>
#include <asset/model.h>
#include <asset/resource.h>
#include <asset/texture.h>
#include <core/system.h>
#include <editor/scene.h>
#include <animation/animation.h>
#include <entity/camera.h>
#include <entity/tps_camera.h>
#include <entity/transform.h>
#include <gfx/renderer.h>
#include <imgui.h>
#include <imgui_impl_bgfx.h>
#include <imgui_impl_sdl3.h>

#include <game/game.h>


namespace fs = std::filesystem;

namespace {


    constexpr const char* kWindowTitle = "Roj Engine";
    constexpr int         kWindowWidth = 1920;
    constexpr int         kWindowHeight = 1080;
    constexpr float       kFixedHz = 60.0f;
    constexpr int         kImGuiView = 255;   // drawn on top; floating windows use the ids right below it
    constexpr auto        kResourceBudget = std::chrono::milliseconds(1);   // per-frame time for committing finished loads

    void resourcesInit(entt::registry& reg) {
        reg.ctx().emplace<tf::Executor>(std::max(2u, std::thread::hardware_concurrency()));
        roj::resourceType<std::shared_ptr<bimg::ImageContainer>, fs::path>(reg).connect<&roj::loadTextureFile>();
        roj::resourceType<std::shared_ptr<bimg::ImageContainer>, roj::EmbeddedTexture>(reg).connect<&roj::readEmbeddedTexture>();
        roj::resourceType<roj::ModelAsset, roj::ModelImport>(reg).connect<&roj::importModel>();
    }

    void imguiInit(const roj::Platform& platform) {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
        ImGui::StyleColorsDark();
        ImGui_ImplSDL3_InitForOther(platform.window);
        ImGui_Implbgfx_Init(kImGuiView, 0);
    }

    void imguiShutdown() {
        ImGui_Implbgfx_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
    }


}  // namespace

int main(int argc, char** argv) {
    roj::PlatformInit pinit;
    pinit.title = kWindowTitle;
    pinit.width = kWindowWidth;
    pinit.height = kWindowHeight;
    pinit.extraBindings = game::kControlBindings;
    pinit.extraBindingCount = uint32_t(std::size(game::kControlBindings));

    roj::ClockInit cinit;
    cinit.fixedHz = kFixedHz;

    roj::GfxInit rinit;

    roj::GfxContext renderer;
    roj::Platform   platform;
    entt::registry  registry;

    if (!roj::platformInit(platform, pinit))
        return 1;

    rinit.nwh = platform.nativeWindow;
    rinit.resolution = platform.pixelSize;
    if (!roj::gfxInitialize(registry, renderer, rinit)) {
        roj::platformShutdown(platform);
        return 1;
    }

    imguiInit(platform);
    renderer.settings.autoExposure = 0;   // default 1.0
    renderer.settings.ssao = 1;   // default 1.0
    renderer.settings.ssaoIntensity = 2.0f;   // default 1.0

    renderer.settings.envIntensity = 0.5f;
    renderer.settings.bloomThreshold = 1.5f;
    

	auto nameOf = [](const entt::registry& reg, entt::entity entity) -> const char* {
		const auto* name = reg.try_get<std::string>(entity);
		return name ? name->c_str() : nullptr;
		};
    roj::SceneEditor& editor = registry.ctx().emplace<roj::SceneEditor>();
	editor.name_of = nameOf;
    roj::Clock& clock = registry.ctx().emplace<roj::Clock>();
    roj::Input& input = registry.ctx().emplace<roj::Input>();
    roj::Camera& camera = registry.ctx().emplace<roj::Camera>();
    roj::clockInit(clock, cinit);
    resourcesInit(registry);
    game::gameInit(registry,argc, argv);
    while (!input.quit) {
        roj::clockTick(clock);
        roj::platformPollEvents(platform, input, &ImGui_ImplSDL3_ProcessEvent);


        if (roj::inputPressed(&input, game::ActToggleCapture))
            roj::platformSetMouseCaptured(platform, !platform.mouseCaptured);
        roj::resourcesUpdate(registry, std::chrono::steady_clock::now() + kResourceBudget);

        game::gameUpdate(registry);
        roj::animationUpdate(registry, clock.dt);                   // samples them into local poses
        roj::Transform::propagate(registry);
        roj::skinUpdate(registry);

        ImGui_ImplSDL3_NewFrame();
        ImGui_Implbgfx_NewFrame();
        ImGui::NewFrame();

        roj::draw_scene_editor(editor, registry);
        roj::draw_camera_fields(camera);
        //roj::scene_ui::animation_windows(editor, registry);
        ImGui::Render();
        ImGui_Implbgfx_RenderDrawLists(ImGui::GetDrawData());
        ImGui::RenderPlatformWindowsDefault();

        roj::GfxView& view = renderer.forwardView;
        view.origin = glm::ivec2(0);
        view.size = platform.pixelSize;
        const float aspect = view.size.y > 0 ? float(view.size.x) / float(view.size.y) : 1.0f;

        roj::cameraViewMatrix(&camera, glm::value_ptr(view.view));
        roj::cameraProjMatrix(&camera, aspect, bgfx::getCaps()->homogeneousDepth, glm::value_ptr(view.projection));
        view.eye = camera.position;

        roj::gfxSubmit(renderer, registry);
    }

    imguiShutdown();
    roj::gfxShutdown(renderer, registry);
    roj::platformShutdown(platform);
    return 0;
}