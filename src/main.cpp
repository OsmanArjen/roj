#include <filesystem>

#include <entt/entity/registry.hpp>
#include <entt/signal/dispatcher.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <app/clock.h>
#include <app/input.h>
#include <app/platform.h>

#include <asset/model.h>
#include <asset/resource.h>
#include <asset/texture.h>

#include <animation/animation.h>

#include <entity/camera.h>
#include <entity/transform.h>
#include <gfx/renderer.h>
#include <game/game.h>
namespace fs = std::filesystem;

namespace {

    constexpr const char* kWindowTitle = "Roj Engine";
    constexpr int         kWindowWidth = 1920;
    constexpr int         kWindowHeight = 1080;
    constexpr float       kFixedHz = 60.0f;
    constexpr auto        kResourceBudget = std::chrono::milliseconds(1);   // per-frame time for committing finished loads

    void resourcesInit(entt::registry& reg) {
        reg.ctx().emplace<tf::Executor>(std::max(2u, std::thread::hardware_concurrency()));
        roj::resourceType<std::shared_ptr<bimg::ImageContainer>, fs::path>(reg).connect<&roj::loadTextureFile>();
        roj::resourceType<std::shared_ptr<bimg::ImageContainer>, roj::EmbeddedTexture>(reg).connect<&roj::readEmbeddedTexture>();
        roj::resourceType<roj::ModelAsset, roj::ModelImport>(reg).connect<&roj::importModel>();
    }

    // Window close, OS quit and the quit action all arrive as the same event.
    void onQuitRequested(bool& quit, const roj::QuitRequested&) {
        quit = true;
    }

}  // namespace

int main(int argc, char** argv) {
    roj::PlatformConfig pconfig;
    pconfig.title = kWindowTitle;
    pconfig.width = kWindowWidth;
    pconfig.height = kWindowHeight;

    roj::ClockInit cinit;
    cinit.fixedHz = kFixedHz;

    roj::GfxInit rinit;
    entt::registry  registry;

    if (!roj::platformInit(registry, pconfig))
        return 1;

    // platformInit put the dispatcher, window data and input data on the registry.
    auto& events = registry.ctx().get<entt::dispatcher>();
    const auto& native = registry.ctx().get<roj::NativeWindow>();
    const auto& window = registry.ctx().get<roj::WindowState>();

    bool quit = false;
    events.sink<roj::QuitRequested>().connect<&onQuitRequested>(quit);

    rinit.nwh = native.window;
    rinit.resolution = window.pixelSize;
    if (!roj::gfxInitialize(registry, rinit)) {
        roj::platformShutdown(registry);
        return 1;
    }

    roj::Clock& clock = registry.ctx().emplace<roj::Clock>();
    roj::Camera& camera = registry.ctx().emplace<roj::Camera>();
    roj::clockInit(clock, cinit);
    resourcesInit(registry);
    game::gameInit(registry, argc, argv);   // also binds the game's controls
    while (!quit) {
        roj::clockTick(clock);
        roj::platformPollEvents(registry);   // SDL -> InputState + queued events
        events.update();                     // run handlers (platform commands, quit, ...)
        roj::resourcesUpdate(registry, std::chrono::steady_clock::now() + kResourceBudget);
        game::gameUpdate(registry, clock.dt);
        roj::animationUpdate(registry, clock.dt);
        roj::Transform::propagate(registry);
        roj::skinUpdate(registry);

        roj::GfxView& view = registry.ctx().get<roj::GfxView>();
        view.origin = glm::ivec2(0);
        view.size = window.pixelSize;

        const float aspect = window.pixelSize.y > 0 ? float(window.pixelSize.x) / float(window.pixelSize.y) : 1.0f;
        roj::cameraViewMatrix(camera, glm::value_ptr(view.view));
        roj::cameraProjMatrix(camera, aspect, bgfx::getCaps()->homogeneousDepth, glm::value_ptr(view.projection));

        roj::gfxSubmit(registry);
    }

    roj::gfxShutdown(registry);
    roj::platformShutdown(registry);
    return 0;
}