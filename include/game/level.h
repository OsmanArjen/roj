#pragma once

// The static part of a map once it is in the registry: its static models, its lights, and whether
// collision exists yet. Gameplay code only reads LevelState; it never touches level loading.

#include <cstddef>

#include <entt/entity/registry.hpp>
#include <gfx/light.h>
#include <physics/jolt.h>

#include <game/map_spec.h>
#include <game/model.h>

namespace game {

    // Registry-context singleton.
    struct LevelState {
        bool collisionReady = false;       // true once every solid static model has its static colliders
        std::size_t collidersBuilt = 0;    // static colliders built so far
    };

    inline void spawnLight(entt::registry& reg, const LightSpec& spec) {
        roj::GfxPointLight light;
        if (spec.intensity)   light.intensity = *spec.intensity;
        if (spec.castShadows) light.castShadows = *spec.castShadows;

        const entt::entity entity = reg.create();
        reg.emplace<roj::Transform>(entity, makeTransform(spec.transform));
        reg.emplace<roj::GfxPointLight>(entity, light);
    }

    inline void levelInit(entt::registry& reg, const MapSpec& map) {
        bool anySolid = false;
        for (const ModelSpec& model : map.staticModels) {
            spawnModel(reg, model);
            anySolid |= model.solid;
        }
        for (const LightSpec& light : map.lights)
            spawnLight(reg, light);

        // Nothing to wait for if no static model asks for collision.
        reg.ctx().emplace<LevelState>().collisionReady = !anySolid;
    }

    // A model's colliders are only requested when it is placed (see placeLoadedModels), so while a
    // solid static model is still loading, part of the world doesn't exist for physics yet.
    inline bool solidModelPending(entt::registry& reg) {
        bool pending = false;
        reg.view<ModelRequest>().each([&](const ModelRequest& request) {
            pending = pending || request.solid;
            });
        return pending;
    }

    // Collision is ready when every solid static model has been placed and its colliders built.
    // Checking only "some collider was built" (as this used to) is a race: the smallest model
    // finishes loading first, physics starts, and the player falls through a floor that isn't there yet.
    inline void levelUpdate(entt::registry& reg) {
        auto& state = reg.ctx().get<LevelState>();
        state.collidersBuilt += static_cast<std::size_t>(roj::physicsBuildStaticColliders(reg));
        if (!state.collisionReady && state.collidersBuilt > 0 && !solidModelPending(reg))
            state.collisionReady = true;
    }

}  // namespace game
