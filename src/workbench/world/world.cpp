#include <workbench/world.h>

#include <memory>
#include <utility>

#include <bimg/bimg.h>
#include <entt/entity/registry.hpp>
#include <glm/gtc/quaternion.hpp>

#include <asset/model.h>
#include <asset/resource.h>
#include <entity/shapes.h>
#include <entity/transform.h>
#include <gfx/light.h>
#include <physics/jolt.h>

#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/RayCast.h>

namespace workbench {

    namespace {

        entt::entity place(entt::registry& reg, const char* name, const Placement& at) {
            const entt::entity e = reg.create();
            reg.emplace<std::string>(e, name);
            reg.emplace<roj::Transform>(e, toTransform(at));
            return e;
        }

        // What there is without a map: a floor to stand on and a sun.
        void spawnTestFloor(World& world, entt::registry& reg) {
            constexpr float kSize = 40.0f, kThickness = 0.2f;
            if (world.floorMesh == entt::null) {
                // Not roj::createMesh: it flips the winding, and with the renderer's culling a shape is then drawn
                // inside out.
                world.floorMesh = reg.create();
                reg.emplace<roj::GfxMeshData>(world.floorMesh, roj::shapes::box({ kSize, kThickness, kSize }));
            }
            const entt::entity floor = place(reg, "Test floor", { .position = { 0.0f, -0.5f * kThickness, 0.0f } });   // the top is at 0
            reg.emplace<roj::GfxMeshInstance>(floor, world.floorMesh);
            reg.emplace<roj::GfxPbrMaterial>(floor, roj::makeColorMaterial({ 0.32f, 0.34f, 0.37f, 1.0f }, 0.0f, 0.9f));
            reg.emplace<roj::StaticMeshCollider>(floor);

            // Its position is only there so you can click on it.
            const entt::entity sun = place(reg, "Sun", { .position = { 0.0f, 6.0f, 0.0f }, .rotationDeg = { -50.0f, 150.0f, 0.0f } });
            reg.emplace<roj::GfxDirectionalLight>(sun);
        }

        void spawnLight(entt::registry& reg, const Map::Light& from) {
            roj::GfxPointLight light;
            light.intensity = from.intensity.value_or(light.intensity);
            light.color = from.color.value_or(light.color);
            light.castShadows = from.castShadows.value_or(light.castShadows);
            reg.emplace<roj::GfxPointLight>(place(reg, "Point light", { .position = from.position }), light);
        }

        template <typename Component>
        std::vector<entt::entity> allWith(entt::registry& reg) {
            const auto view = reg.view<Component>();
            return { view.begin(), view.end() };
        }

    }  // namespace

    std::string toUtf8(const fs::path& path) {
        const std::u8string text = path.generic_u8string();
        return { text.begin(), text.end() };
    }

    fs::path fromUtf8(const std::string& text) {
        return fs::path(std::u8string(text.begin(), text.end()));
    }

    roj::Transform toTransform(const Placement& at) {
        roj::Transform t;
        t.position = at.position;
        t.rotation = glm::quat(glm::radians(at.rotationDeg));
        t.scale = at.scale;
        return t;
    }

    void worldInit(World& world, entt::registry& reg, const fs::path& assets) {
        roj::physicsInit(reg);
        world.textures = mapTexturesFind(assets / "textures");
    }

    void worldClear(entt::registry& reg) {
        roj::physicsShutdown(reg);   // a static collider has no handle, so the only way to drop one is a new physics world
        const std::vector<entt::entity> placed = allWith<roj::Transform>(reg);
        reg.destroy(placed.begin(), placed.end());
        roj::physicsInit(reg);
    }

    void worldForgetFiles(World& world, entt::registry& reg, const fs::path& assets) {
        roj::resourcesFlush(reg);   // waits for loads that are still running

        for (const entt::entity e : allWith<roj::ModelScene>(reg)) {
            const auto& scene = reg.get<roj::ModelScene>(e);
            reg.destroy(scene.meshes.begin(), scene.meshes.end());
            reg.destroy(scene.animations.begin(), scene.animations.end());
            roj::resourceUnload<roj::ModelAsset>(reg, e);
        }
        for (const entt::entity e : allWith<roj::resource_id>(reg))   // everything else that was loaded by name
            roj::resourceUnload<std::shared_ptr<bimg::ImageContainer>>(reg, e);

        world.textures = mapTexturesFind(assets / "textures");
    }

    void worldOpen(World& world, entt::registry& reg, Map map) {
        world.map = std::move(map);
        world.trianglesBuilt = 0;

        bool anySolid = world.map.meshes.empty();
        if (world.map.meshes.empty()) spawnTestFloor(world, reg);
        for (const Map::Mesh& mesh : world.map.meshes) {
            spawnModel(world, reg, mesh);
            anySolid |= mesh.solid;
        }
        for (const Map::Light& light : world.map.lights) spawnLight(reg, light);
        world.collisionReady = !anySolid;   // then there is nothing to wait for

        roj::Transform::propagate(reg);     // colliders are made in world space, in the next worldUpdate
    }

    void worldUpdate(World& world, entt::registry& reg) {
        world.trianglesBuilt += roj::physicsBuildStaticColliders(reg);   // for what was placed in the last frame, and has its matrix
        if (!world.collisionReady && world.trianglesBuilt > 0) {
            // Not ready at the first collider: the smallest model is there first, and the player would fall through
            // a floor that is still loading.
            bool waiting = false;
            for (const auto [root, model] : reg.view<const Model>().each()) waiting |= model.solid && !model.placed;
            world.collisionReady = !waiting;
        }
        placeLoadedModels(reg);
    }

    float rayDistance(entt::registry& reg, const glm::vec3& from, const glm::vec3& dir, float range) {
        const glm::vec3 delta = dir * range;
        const JPH::RRayCast ray{ JPH::RVec3(from.x, from.y, from.z), JPH::Vec3(delta.x, delta.y, delta.z) };
        JPH::RayCastResult hit;
        const bool found = reg.ctx().get<roj::PhysicsWorld>().system->GetNarrowPhaseQuery().CastRay(ray, hit,
            JPH::SpecifiedBroadPhaseLayerFilter(roj::kBroadStatic), JPH::SpecifiedObjectLayerFilter(roj::kLayerStatic));
        return found ? hit.mFraction * range : range;
    }

}  // namespace workbench
