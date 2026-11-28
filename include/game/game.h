#pragma once

// Entry points used by main.cpp. This file only wires the modules together:
//
//   controls.h     input actions / key bindings
//   config.h       plain data describing a game
//   config_json.h  JSON file -> config
//   model.h        model spec -> entity (async load, animation layers, collision request)
//   level.h        level models, lights, collision readiness
//   player.h       player component + input / move / sync passes
//
// Config path: argv[1] if given, otherwise kDefaultConfigPath.

#include <algorithm>
#include <filesystem>
#include <utility>

#include <entt/entity/registry.hpp>
#include <app/clock.h>
#include <physics/jolt.h>

#include <game/config.h>
#include <game/config_json.h>
#include <game/controls.h>
#include <game/level.h>
#include <game/model.h>
#include <game/player.h>
#include <game/projectile.h>

namespace game {

    inline constexpr const char* kDefaultConfigPath = "C:\\Projects\\roj\\game.json";

    inline void gameInit(entt::registry& reg, int argc, char** argv) {
        roj::physicsInit(reg);

        const fs::path configPath = argc > 1 ? fs::path(argv[1]) : fs::path(kDefaultConfigPath);
        GameConfig cfg;
        loadGameConfig(configPath, cfg);   // on failure cfg stays empty and the error is logged

        levelInit(reg, cfg);
        if (cfg.player) playerSpawn(reg, *cfg.player);

        reg.ctx().emplace<GameConfig>(std::move(cfg));
    }

    inline void gameUpdate(entt::registry& reg) {
        const auto& cfg = reg.ctx().get<GameConfig>();
        const float dt = reg.ctx().get<roj::Clock>().dtReal;
        const float physDt = cfg.physicsMaxStepHz > 0.0f ? std::min(dt, 1.0f / cfg.physicsMaxStepHz) : dt;

        levelUpdate(reg);
        placeLoadedModels(reg);

        playerInput(reg, dt);

        // Nothing simulates until the world it stands in exists (loading is async).
        if (reg.ctx().get<LevelState>().collisionReady) {
            playerMove(reg, physDt);
            roj::physicsStep(reg, physDt);
        }

        playerSync(reg, dt);
        game::projectileUpdate(reg, dt);
    }

}  // namespace game
