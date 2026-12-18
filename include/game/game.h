#pragma once

// Entry points used by main.cpp. This file only wires the modules together:
//
//   controls.h         input actions / key bindings
//   map_spec.h         plain data describing a map: settings, static models, player, lights
//   map_entity.h       map file -> list of entities (key/value text)
//   map_load.h         map entities -> MapSpec, by classname
//   map_texture.h      map texture index + material binding
//   model.h            model spec -> entity (async load, collision request)
//   level.h            the map's static models and lights in the registry, collision readiness
//   aim_math.h         aiming math helpers
//   intent.h           what an actor wants (move, aim, trigger): written by input or AI
//   locomotion.h       movement and jumping
//   shooter.h          the weapon: trigger, stance, fire gate
//   recoil.h           the kick that answers shots
//   projectile.h       the shots
//   player*.h          the player-only parts: input, camera, animation, aim, spawn
//   gameplay_schedule.h  the order all of the above run in
//
// Command line:   game --map <name> [--assets <dir>]
//   Loads <assets>/maps/<name>.json and <name>.obj. <assets> defaults to kDefaultAssetRoot.

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <utility>

#include <entt/entity/registry.hpp>
#include <app/clock.h>
#include <physics/jolt.h>

#include <game/controls.h>
#include <game/level.h>
#include <game/map_load.h>
#include <game/map_spec.h>
#include <game/model.h>
#include <game/gameplay.h>
#include <game/player.h>

namespace game {

    inline constexpr const char* kDefaultAssetRoot = "C:\\Projects\\roj\\assets\\scene\\map";
    inline constexpr int kMaxPhysicsSubsteps = 4;

    struct PhysicsSteps { int count; float dt; };

    inline PhysicsSteps physicsSteps(float dt, float maxHz) {
        if (maxHz <= 0.0f) return { 1, dt };
        const float maxStep = 1.1f / maxHz;
        const int count = std::clamp(static_cast<int>(std::ceil(dt / maxStep)), 1, kMaxPhysicsSubsteps);
        return { count, std::min(dt / count, maxStep) };
    }

    // Value of `--name value` or `--name=value`; empty if the option is absent.
    inline std::string argValue(int argc, char** argv, const char* name) {
        const std::size_t len = std::strlen(name);
        for (int i = 1; i < argc; ++i) {
            if (std::strcmp(argv[i], name) == 0)
                return i + 1 < argc ? argv[i + 1] : std::string{};
            if (std::strncmp(argv[i], name, len) == 0 && argv[i][len] == '=')
                return argv[i] + len + 1;
        }
        return {};
    }

    inline void gameInit(entt::registry& reg, int argc, char** argv) {
        roj::physicsInit(reg);
        bindControls(reg);   // after platformInit: needs the dispatcher

        const std::string mapName = argValue(argc, argv, "--map");
        const std::string assets = argValue(argc, argv, "--assets");
        const fs::path assetRoot = assets.empty() ? fs::path(kDefaultAssetRoot) : fs::path(assets);

        MapSpec map;
        if (mapName.empty())
            map = mapLoad(assetRoot, "engine_test").value_or(MapSpec{});
        else
            map = mapLoad(assetRoot, mapName).value_or(MapSpec{});

        mapTexturesInit(reg, map.textureRoot);

        levelInit(reg, map);
        if (map.player) playerSpawn(reg, *map.player);

        reg.ctx().emplace<MapSpec>(std::move(map));
    }

    inline void gameUpdate(entt::registry& reg, float dt) {
        const auto& map = reg.ctx().get<MapSpec>();

        levelUpdate(reg);
        placeLoadedModels(reg);

        gameplayInput(reg, dt);

        // Nothing simulates until the world it stands in exists (loading is async).
        if (reg.ctx().get<LevelState>().collisionReady) {
            const PhysicsSteps steps = physicsSteps(dt, map.physicsMaxStepHz);
            for (int i = 0; i < steps.count; ++i) {
                gameplayFixedStep(reg, steps.dt);
                roj::physicsStep(reg, steps.dt);
            }
        }

        gameplaySync(reg, dt);      // Jolt -> Transform, recoil, camera
        gameplayAnimate(reg, dt);   // reads the camera gameplaySync just updated
        gameplayFire(reg, dt);      // reads what gameplayAnimate decided
    }

}  // namespace game
