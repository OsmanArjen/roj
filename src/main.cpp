#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>

#include <entt/entity/registry.hpp>
#include <entt/signal/dispatcher.hpp>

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
#include <workbench/workbench.h>
namespace fs = std::filesystem;

namespace {

    constexpr const char* kWindowTitle = "Roj Workbench";
    constexpr const char* kDefaultAssetRoot = "C:\\Projects\\roj\\assets\\scene\\map";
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

    // The renderer follows the size of its view, but nothing tells bgfx that the window itself changed.
    // This belongs next to bgfx::init in gfx/renderer.cpp, and the flags are the ones it uses there.
    void onWindowResized(const roj::WindowResized& ev) {
        if (ev.pixelSize.x <= 0 || ev.pixelSize.y <= 0) return;   // minimized
        bgfx::SwapChain swapChain;
        swapChain.width = uint32_t(ev.pixelSize.x);
        swapChain.height = uint32_t(ev.pixelSize.y);
        bgfx::reset(BGFX_RESET_VSYNC | BGFX_RESET_MAXANISOTROPY, &swapChain);
    }

    // Value of `--name value` or `--name=value`; empty if the option is absent.
    std::string argValue(int argc, char** argv, const char* name) {
        const std::size_t len = std::strlen(name);
        for (int i = 1; i < argc; ++i) {
            if (std::strcmp(argv[i], name) == 0)
                return i + 1 < argc ? argv[i + 1] : std::string{};
            if (std::strncmp(argv[i], name, len) == 0 && argv[i][len] == '=')
                return argv[i] + len + 1;
        }
        return {};
    }

}  // namespace

// Command line: --assets <dir>, the folder with maps/, models/ and textures/. Everything else is in the windows.
int main(int argc, char** argv) {
    roj::PlatformConfig pconfig;
    pconfig.title = kWindowTitle;
    pconfig.width = kWindowWidth;
    pconfig.height = kWindowHeight;
    pconfig.mouseCaptured = false;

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
    events.sink<roj::WindowResized>().connect<&onWindowResized>();

    rinit.nwh = native.window;
    rinit.resolution = window.pixelSize;
    if (!roj::gfxInitialize(registry, rinit)) {
        roj::platformShutdown(registry);
        return 1;
    }

    roj::Clock& clock = registry.ctx().emplace<roj::Clock>();
    registry.ctx().emplace<roj::Camera>();
    roj::clockInit(clock, cinit);
    resourcesInit(registry);

    const std::string assets = argValue(argc, argv, "--assets");
    workbench::Workbench bench;
    workbench::workbenchInit(bench, registry, assets.empty() ? fs::path(kDefaultAssetRoot) : fs::path(assets));

    while (!quit) {
        roj::clockTick(clock);
        roj::platformPollEvents(registry);   // SDL -> InputState + queued events
        events.update();                     // run handlers (platform commands, quit, ...)
        roj::resourcesUpdate(registry, std::chrono::steady_clock::now() + kResourceBudget);
        workbench::workbenchUpdate(bench, registry);   // opens what you asked for, moves the camera
        roj::animationUpdate(registry, clock.dt);
        roj::Transform::propagate(registry);
        roj::skinUpdate(registry);

        workbench::workbenchDraw(bench, registry);     // the windows, and the GfxView the scene is drawn with
        roj::gfxSubmit(registry);
    }

    workbench::workbenchShutdown(bench, registry);
    roj::gfxShutdown(registry);
    roj::platformShutdown(registry);
    return 0;
}
