#pragma once

// Turns ModelSpecs into live models. Knows nothing about levels or gameplay: a static model of the
// map and a player character go through exactly the same path.

#include <iostream>
#include <system_error>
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

#include <game/map_spec.h>
#include <game/map_texture.h>

namespace game {

    // Component: "instantiate this asset onto this entity once it has finished loading".
    struct ModelRequest {
        entt::entity asset = entt::null;
        bool solid = false;
    };

    inline roj::Transform decomposeLocal(const glm::mat4& local) {
        roj::Transform transform{};
        glm::vec3 skew;
        glm::vec4 perspective;
        glm::decompose(local, transform.scale, transform.rotation, transform.position, skew, perspective);
        return transform;
    }

    inline roj::Transform makeTransform(const TransformSpec& spec) {
        roj::Transform t{};
        t.position = spec.position;
        t.rotation = glm::quat(glm::radians(spec.rotationDeg));
        t.scale = spec.scale;
        return t;
    }

    inline entt::entity spawnModel(entt::registry& reg, const ModelSpec& spec) {
        // Loading is async and a missing file just never finishes, so say so up front.
        std::error_code ec;
        if (!fs::is_regular_file(spec.model, ec))
            std::cerr << "[game] model file not found: " << spec.model.string() << '\n';

        roj::ModelImport in;
        in.assetPath = spec.assetPath.string();
        in.modelPath = spec.model.string();

        // Map geometry takes its textures from the map texture index (see mapTexturesInit).
        if (spec.mapMaterials)
            if (const auto* index = reg.ctx().find<MapTextureIndex>())
                in.postprocess.connect<&mapMaterialsBind>(*index);

        const entt::entity asset = roj::resourceLoad<roj::ModelAsset>(reg, in);

        const entt::entity instance = reg.create();
        reg.emplace<roj::Transform>(instance, makeTransform(spec.transform));
        reg.emplace<ModelRequest>(instance, ModelRequest{ asset, spec.solid });
        return instance;
    }

    inline void placeLoadedModels(entt::registry& reg) {
        std::vector<entt::entity> ready;
        reg.view<ModelRequest>().each([&](entt::entity target, const ModelRequest& req) {
            if (reg.all_of<roj::ModelScene>(req.asset)) ready.push_back(target);
            });

        // EnTT appends new components to the end of their pool, so the mesh instances a model adds
        // are exactly the pool's tail. That finds them in O(new) instead of copying every existing
        // mesh instance (every live projectile has one) into a set for each model that finishes.
        auto& instances = reg.storage<roj::GfxMeshInstance>();

        for (const entt::entity target : ready) {
            const ModelRequest req = reg.get<ModelRequest>(target);
            const auto& scene = reg.get<roj::ModelScene>(req.asset);

            const std::size_t firstNew = instances.size();
            roj::instantiateModel(entt::handle{ reg, target }, scene);
            reg.remove<ModelRequest>(target);

            // Whatever mesh instances appeared belong to this model: request static collision for them.
            if (req.solid)
                for (std::size_t i = firstNew; i < instances.size(); ++i)
                    reg.emplace<roj::StaticMeshCollider>(instances.data()[i]);
        }
    }

}  // namespace game
