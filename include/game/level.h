#pragma once

// The static world: level models, lights, and whether collision exists yet.
// Gameplay code only reads LevelState; it never touches level loading.

#include <entt/entity/registry.hpp>
#include <gfx/light.h>
#include <physics/jolt.h>

#include <game/config.h>
#include <game/model.h>

namespace game {

    // Registry-context singleton.
    struct LevelState {
        bool collisionReady = false;   // true once static colliders have been built
    };

    inline void spawnLight(entt::registry& reg, const LightSpec& spec) {
        roj::GfxPointLight light;
        if (spec.intensity)   light.intensity = *spec.intensity;
        if (spec.castShadows) light.castShadows = *spec.castShadows;

        const entt::entity entity = reg.create();
        reg.emplace<roj::Transform>(entity, makeTransform(spec.transform));
        reg.emplace<roj::GfxPointLight>(entity, light);
    }

    inline void levelInit(entt::registry& reg, const GameConfig& cfg) {
        bool anySolid = false;
        for (const ModelSpec& level : cfg.levels) {
            spawnModel(reg, level);
            anySolid |= level.solid;
        }
        for (const LightSpec& light : cfg.lights)
            spawnLight(reg, light);

        // Nothing to wait for if no level asks for collision.
        reg.ctx().emplace<LevelState>().collisionReady = !anySolid;
    }

    inline void levelUpdate(entt::registry& reg) {
        if (roj::physicsBuildStaticColliders(reg) > 0)
            reg.ctx().get<LevelState>().collisionReady = true;
    }

}  // namespace game
