#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <utility>

#include <SDL3/SDL_scancode.h>
#include <entt/entity/handle.hpp>
#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>
#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/matrix_decompose.hpp>
#include <app/input.h>
#include <asset/model.h>
#include <asset/resource.h>
#include <entity/animation.h>
#include <entity/camera.h>
#include <entity/transform.h>
#include <entity/tps_camera.h>
#include <physics/jolt.h>
#include <gfx/light.h>
#include <json.hpp>

namespace game {

    roj::Transform decomposeLocal(const glm::mat4& local) {
        roj::Transform transform{};
        glm::vec3 skew;
        glm::vec4 perspective;
        glm::decompose(local, transform.scale, transform.rotation, transform.position, skew, perspective);
        return transform;
    }
    enum ControlAction : roj::ActionMask {
        ActNudgeUp = roj::ActUser << 0,   // R
        ActNudgeDown = roj::ActUser << 1,   // F
        ActToggleCapture = roj::ActUser << 2,   // P
        ActJump = roj::ActUser << 3
    };

    inline const roj::KeyBinding kControlBindings[] = {
        { SDL_SCANCODE_R, ActNudgeUp },
        { SDL_SCANCODE_F, ActNudgeDown },
        { SDL_SCANCODE_P, ActToggleCapture },
        { SDL_SCANCODE_SPACE, ActJump },
    };

    struct ModelRequest { entt::entity asset; bool solid = false; };

    void placeLoadedModels(entt::registry& reg) {
        std::vector<entt::entity> ready;
        for (auto [target, req] : reg.view<ModelRequest>().each())
            if (reg.all_of<roj::ModelScene>(req.asset)) ready.push_back(target);

        for (const entt::entity target : ready) {
            const ModelRequest req = reg.get<ModelRequest>(target);  // copy: removed below
            const auto& scene = reg.get<roj::ModelScene>(req.asset);

            std::unordered_set<entt::entity> before;  // mesh instances that existed before this model
            if (req.solid)
                for (const entt::entity e : reg.view<roj::GfxMeshInstance>()) before.insert(e);

            roj::instantiateModel(entt::handle{ reg, target }, scene);
            std::cout << scene.animations.size();
            if (!scene.animations.empty()) {
                auto targ = reg.get<roj::Transform::Node>(target).target;
                const size_t spine = roj::rigFindNode(reg.get<roj::Rig>(targ), "spine_01_07");

                std::vector<float> upperMask = roj::animationMask(reg, targ, "spine_01_07");
                std::vector<float> lowerMask = roj::animationMask(reg, targ, "spine_01_07", 0.0f, 1.0f);
                // Lower body: animationPlay is exclusive, so it clears whatever was playing first.
                roj::AnimationPlayDesc lowerDesc;
                roj::AnimationPlayDesc upperDesc;

                lowerDesc.boneWeights = lowerMask;

                // Upper body: animationBlend starts the second clip alongside the first.
                upperDesc.boneWeights = upperMask;
                upperDesc.meshSpaceRotation = true;      // new
                if (spine != entt::null) {
                    upperDesc.boneWeights[spine] = 0.5f;   // set these on the descs before the two calls above
                    lowerDesc.boneWeights[spine] = 0.5f;
                }
                roj::animationPlay(reg, targ, "Walk", lowerDesc);

                roj::animationBlend(reg, targ, "Fist_Fight", upperDesc);
            }
            reg.remove<ModelRequest>(target);

            // Whatever mesh instances appeared belong to this model: request static collision for them.
            if (req.solid)
                for (const entt::entity e : reg.view<roj::GfxMeshInstance>())
                    if (!before.count(e)) reg.emplace<roj::StaticMeshCollider>(e);
        }
    }
   
    struct GameScene {
        entt::entity mapModel, playerModel;
        entt::entity map, player;
        bool mapSolid = false;  // true once the map's collision body exists
    };

    inline void gameInit(entt::registry& reg, int argc, char** argv) {
        roj::physicsInit(reg);
        auto& gameCtx = reg.ctx().emplace<GameScene>();
        roj::ModelImport in;
        in.assetPath = "C:\\Projects\\roj\\assets\\scene";
        in.modelPath = "C:\\Projects\\roj\\assets\\scene\\level_blockout.glb";
        gameCtx.mapModel = roj::resourceLoad<roj::ModelAsset>(reg, in);

        entt::entity mapInstance = reg.create();
        reg.emplace<roj::Transform>(mapInstance, decomposeLocal(glm::identity<glm::mat4>()));
        reg.emplace<ModelRequest>(mapInstance, gameCtx.mapModel, true);

        roj::ModelImport in_b;
        in_b.assetPath = "C:\\Projects\\roj\\assets\\scene";
        in_b.modelPath = "C:\\Projects\\roj\\assets\\scene\\tps_test.glb";
        gameCtx.playerModel = roj::resourceLoad<roj::ModelAsset>(reg, in_b);

        gameCtx.player = reg.create();
        roj::Transform spawn = decomposeLocal(glm::identity<glm::mat4>());
        spawn.position = { 6.0f, 2.0f, 0.0f };  // starts in the air so you see it fall onto the plane
        reg.emplace<roj::Transform>(gameCtx.player, spawn);
        reg.emplace<ModelRequest>(gameCtx.player, gameCtx.playerModel);
        roj::physicsAddCharacter(reg, gameCtx.player);  // reads the Transform for its spawn position

        auto& tps = reg.ctx().emplace<roj::ThirdPersonController>();
        tps.probe = &roj::physicsCameraProbe;  // field names: use whatever your controller calls them
        tps.probeUser = &reg;



        auto light = reg.create();
        roj::Transform lightspawn = decomposeLocal(glm::identity<glm::mat4>());
        lightspawn.position = { 0.0f, 2.0f, 0.0f };  // starts in the air so you see it fall onto the plane
        roj::GfxPointLight pointlight;
        pointlight.intensity = 5;
        pointlight.castShadows = true;
        reg.emplace<roj::Transform>(light, lightspawn);
        reg.emplace<roj::GfxPointLight>(light, pointlight);
      
    }

    inline void gameUpdate(entt::registry& reg) {
        static float knightYaw = 0.0f;
        auto& gameCtx = reg.ctx().get<GameScene>();
        auto& tps = reg.ctx().get<roj::ThirdPersonController>();
        auto& camera = reg.ctx().get<roj::Camera>();
        auto& input = reg.ctx().get<roj::Input>();
        auto& clock = reg.ctx().get<roj::Clock>();
        if (roj::physicsBuildStaticColliders(reg) > 0) gameCtx.mapSolid = true;
        placeLoadedModels(reg);

        constexpr float kMoveSpeed = 16.0f;
        const float dt = clock.dtReal;

        const glm::vec3 dir = roj::thirdPersonMoveDirection(&camera, input);
        knightYaw = roj::thirdPersonFacingYaw(knightYaw, dir, glm::radians(720.0f), dt, 0.0f);

        // The knight only simulates once the world it stands in exists (loading is async).
        if (gameCtx.mapSolid) {
            const float physDt = std::min(dt, 1.0f / 30.0f);
            const bool jumped = input.pressed & game::ActJump;

            roj::physicsCharacterMove(reg, gameCtx.player, { dir.x * kMoveSpeed, 0.0f, dir.z * kMoveSpeed }, jumped, physDt);
            roj::physicsStep(reg, physDt);
        }

        // 2. Jolt -> Transform (one patch per frame)
        reg.patch<roj::Transform>(gameCtx.player, [&](roj::Transform& t) {
            t.position = roj::physicsCharacterPosition(reg, gameCtx.player);
            t.rotation = glm::vec3(0.0f, knightYaw, 0.0f);
            roj::thirdPersonUpdate(&tps, &camera, t.position, input, dt);   // after the knight moved
            });

    }

}  // namespace game