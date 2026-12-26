#include <chrono>
#include <filesystem>

#include <entt/entity/registry.hpp>
#include <entt/signal/dispatcher.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <app/clock.h>
#include <app/input.h>
#include <app/platform.h>

#include <asset/model.h>
#include <asset/resource.h>

#include <animation/animation.h>
#include <animation/graph.h>

#include <entity/camera.h>
#include <entity/shapes.h>
#include <entity/transform.h>
#include <gfx/light.h>
#include <gfx/renderer.h>

namespace fs = std::filesystem;

namespace {
    void buildLevel(entt::registry& reg) {
        const fs::path models = "../../../assets/scene/map/models";   // from out/build/<preset>, like the shaders
        const auto character = roj::resourceLoad<roj::ModelAsset>(reg, entt::hashed_string{ "character" }, roj::ModelImport{ models / "character.glb", models });

        for (float x : { -1.2f, 0.0f, 1.2f }) {
            const auto guard = reg.create();
            reg.emplace<roj::Transform>(guard, glm::vec3(x, 0, 0), glm::angleAxis(glm::pi<float>() + x * 0.5f, glm::vec3(0, 1, 0)));
            reg.emplace<roj::ModelInstance>(guard, character);
        }

        const auto floor = roj::spawn(reg, roj::shapes::box({ 12, 0.1f, 12 }), roj::makeColorMaterial({ 0.35f, 0.36f, 0.38f, 1 }));
        reg.emplace<roj::Transform>(floor, glm::vec3(0, -0.05f, 0));

        const auto sun = reg.create();
        reg.emplace<roj::Transform>(sun, glm::vec3(0), glm::quat(glm::radians(glm::vec3(-50, 30, 0))));
        reg.emplace<roj::GfxDirectionalLight>(sun);

        reg.ctx().get<roj::Camera>().position = { 0, 1.1f, -3.6f };
    }

    // The nodes exist now, so there is a Rig to animate. All guards share one graph: it plays the first clip.
    void onModelReady(entt::registry& reg, const roj::ModelReady& ev) {
        static entt::entity graph = entt::null;
        if (graph == entt::null) {
            const auto& scene = reg.get<roj::ModelScene>(reg.get<roj::ModelInstance>(ev.entity).asset);
            roj::AnimationGraph::Builder builder;
            const uint32_t clip = roj::animBuilderAddClip(builder, scene.animations[0]);
            graph = reg.create();
            roj::animBuilderBuild(builder, clip, reg.emplace<roj::AnimationGraph>(graph));
        }
        reg.emplace<roj::AnimationGraph::Instance>(reg.get<roj::ModelNodes>(ev.entity).root).graph = graph;
    }

    void onQuitRequested(bool& quit, const roj::QuitRequested&) { quit = true; }

}  // namespace

int main() {
    entt::registry  registry;
    roj::PlatformInit pconfig;
    pconfig.title = "Roj";
    pconfig.width = 1920;
    pconfig.height = 1080;
    pconfig.mouseCaptured = false;

    roj::ClockInit cinit;
    cinit.fixedHz = 60.f;

    if (!roj::platformInit(registry, pconfig))
        return 1;

    auto& events = registry.ctx().get<entt::dispatcher>();
    const auto& native = registry.ctx().get<roj::NativeWindow>();
    const auto& window = registry.ctx().get<roj::WindowState>();

    bool quit = false;
    events.sink<roj::QuitRequested>().connect<&onQuitRequested>(quit);
    events.sink<roj::ModelReady>().connect<&onModelReady>(registry);

    if (!roj::gfxInitialize(registry, "../../../assets/shaders/compiled", bgfx::RendererType::Vulkan)) {
        roj::platformShutdown(registry);
        return 1;
    }

    roj::Clock& clock = registry.ctx().emplace<roj::Clock>();
    roj::clockInit(clock, cinit);

    registry.ctx().emplace<roj::Camera>();
    roj::assetInit(registry);
    buildLevel(registry);

    while (!quit) {
        roj::clockTick(clock);
        roj::platformPollEvents(registry);
        events.update();
        roj::resourcesUpdate(registry, std::chrono::steady_clock::now() + std::chrono::milliseconds(1));
        roj::animationUpdate(registry, clock.dt);
        roj::Transform::propagate(registry);
        roj::skinUpdate(registry);

        roj::gfxSubmit(registry);
    }

    roj::gfxShutdown(registry);
    roj::platformShutdown(registry);
    return 0;
}
