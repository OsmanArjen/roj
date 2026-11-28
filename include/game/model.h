#pragma once

// Turns ModelSpecs into live models. Knows nothing about levels or gameplay: a level wall and a
// player character go through exactly the same path.

#include <iostream>
#include <unordered_set>
#include <utility>
#include <vector>

#include <entt/entity/handle.hpp>
#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/gtx/matrix_decompose.hpp>
#include <asset/model.h>
#include <asset/resource.h>
#include <animation/animation.h>
#include <entity/transform.h>
#include <physics/jolt.h>

#include <game/config.h>

namespace game {

    // Component: "instantiate this asset onto this entity once it has finished loading".
    struct ModelRequest {
        entt::entity           asset;
        bool                   solid = false;
        std::vector<AnimLayer> animation;
    };

    struct AnimationLayers {
        struct Layer {
            entt::entity idle = entt::null;   // clip played while the layer's trigger is off
            entt::entity active = entt::null;   // clip played while it is on (== idle: never switches)
            AnimTrigger  trigger = AnimNone;
            entt::entity current = entt::null;   // clip the layer is playing right now
        };

        entt::entity       rig = entt::null;     // entity that owns the AnimationPlayer
        std::vector<Layer> layers;               // same order as they were started
        AnimTriggerMask    triggers = 0;         // which triggers are on this frame
    };


    inline roj::Transform decomposeLocal(const glm::mat4& local) {
        roj::Transform transform{};
        glm::vec3 skew;
        glm::vec4 perspective;
        glm::decompose(local, transform.scale, transform.rotation, transform.position, skew, perspective);
        return transform;
    }

    inline roj::Transform makeTransform(const TransformSpec& spec) {
        roj::Transform t = decomposeLocal(glm::mat4(1.0f));
        t.position = spec.position;
        t.rotation = glm::quat(glm::radians(spec.rotationDeg));
        t.scale = spec.scale;
        return t;
    }

    inline entt::entity spawnModel(entt::registry& reg, const ModelSpec& spec) {
        roj::ModelImport in;
        in.assetPath = spec.assetPath.string();
        in.modelPath = spec.model.string();
        const entt::entity asset = roj::resourceLoad<roj::ModelAsset>(reg, in);

        const entt::entity instance = reg.create();
        reg.emplace<roj::Transform>(instance, makeTransform(spec.transform));
        reg.emplace<ModelRequest>(instance, ModelRequest{ asset, spec.solid, spec.animation });
        return instance;
    }

    inline void placeLoadedModels(entt::registry& reg) {
        std::vector<entt::entity> ready;
        for (auto [target, req] : reg.view<ModelRequest>().each())
            if (reg.all_of<roj::ModelScene>(req.asset)) ready.push_back(target);

        for (const entt::entity target : ready) {
            ModelRequest req = std::move(reg.get<ModelRequest>(target));   // moved out: removed below
            const auto& scene = reg.get<roj::ModelScene>(req.asset);

            std::unordered_set<entt::entity> before;   // mesh instances that existed before this model
            if (req.solid)
                for (const entt::entity e : reg.view<roj::GfxMeshInstance>()) before.insert(e);

            roj::instantiateModel(entt::handle{ reg, target }, scene);

            reg.remove<ModelRequest>(target);

            // Whatever mesh instances appeared belong to this model: request static collision for them.
            if (req.solid)
                for (const entt::entity e : reg.view<roj::GfxMeshInstance>())
                    if (!before.count(e)) reg.emplace<roj::StaticMeshCollider>(e);
        }
    }

}  // namespace game