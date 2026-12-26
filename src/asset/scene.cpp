#include <app/log.h>
#include <asset/resource.h>
#include <asset/texture.h>
#include <asset/model.h>

#include <gfx/resource/mesh.h>

#include <entity/transform.h>
#include <animation/animation.h>

#include <entt/container/dense_map.hpp>
#include <entt/container/dense_set.hpp>
#include <entt/core/hashed_string.hpp>
#include <entt/entity/handle.hpp>
#include <entt/entity/registry.hpp>
#include <entt/signal/dispatcher.hpp>
#include <assimp/GltfMaterial.h>

#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/matrix_decompose.hpp>

#include <cassert>
#include <filesystem>
#include <thread>
#include <algorithm>
#include <iostream>
namespace {

    roj::GfxPbrMaterial convertMaterial(entt::registry& reg, roj::ModelScene& model, std::shared_ptr<aiMaterial> aimat) {
        // A texture is addressed by (semantic, slot); every texture below uses slot 0.
        auto load = [&](aiTextureType type, unsigned int slot = 0) -> entt::entity {
            aiString name;
            if (aimat->GetTexture(type, slot, &name) != AI_SUCCESS)
                return entt::null;

            const auto parentPath = (name.data[0] == '*') ? model.modelPath : model.assetPath;
            const std::string strkey = (std::filesystem::path(parentPath) / name.C_Str()).string();
            const entt::id_type key = entt::hashed_string(strkey.c_str());

            auto cached = roj::resourceFind<roj::GfxTextureData>(reg, key);
            if (cached != entt::null) return cached;
            return roj::resourceLoad<roj::GfxTextureData>(reg, key, std::filesystem::path(model.assetPath) / name.C_Str());
            };

        roj::GfxPbrMaterial material;

        // ---- core glTF PBR ----
        material.albedo = load(aiTextureType_BASE_COLOR);
        material.normal = load(aiTextureType_NORMALS);
        material.metallicRoughness = load(aiTextureType_GLTF_METALLIC_ROUGHNESS);
        material.emissive = load(aiTextureType_EMISSIVE);
        material.occlusion = load(aiTextureType_LIGHTMAP);

        aiColor4D color;
        if (aimat->Get(AI_MATKEY_BASE_COLOR, color) == AI_SUCCESS)
            material.baseColor = { color.r, color.g, color.b, color.a };

        aiColor3D emissive;
        if (aimat->Get(AI_MATKEY_COLOR_EMISSIVE, emissive) == AI_SUCCESS)
            material.emissiveFactor = { emissive.r, emissive.g, emissive.b };

        aimat->Get(AI_MATKEY_METALLIC_FACTOR, material.metallicFactor);
        aimat->Get(AI_MATKEY_ROUGHNESS_FACTOR, material.roughnessFactor);

        // These two were declared in the struct but never filled.
        aimat->Get(AI_MATKEY_GLTF_TEXTURE_SCALE(aiTextureType_NORMALS, 0), material.normalScale);
        aimat->Get(AI_MATKEY_GLTF_TEXTURE_STRENGTH(aiTextureType_LIGHTMAP, 0), material.occlusionStrength);

        aiString alphaMode;
        if (aimat->Get(AI_MATKEY_GLTF_ALPHAMODE, alphaMode) == AI_SUCCESS) {
            std::string_view modeStr(alphaMode.C_Str());
            if (modeStr == "MASK")       material.alphaMode = roj::GfxAlphaMode::Mask;
            else if (modeStr == "BLEND") material.alphaMode = roj::GfxAlphaMode::Blend;
            else                         material.alphaMode = roj::GfxAlphaMode::Opaque;
        }

        aimat->Get(AI_MATKEY_GLTF_ALPHACUTOFF, material.alphaCutoff);

        bool twoside;
        if (aimat->Get(AI_MATKEY_TWOSIDED, twoside) == AI_SUCCESS)
            material.doubleSided = twoside;

        return material;
    }

    void loadEmbeddeds(roj::ModelScene& scene, entt::registry& reg, roj::ModelAsset& asset) {
        for (uint32_t i = 0; i < asset.embedded.size(); i++) {
            const std::string strkey = (std::filesystem::path(scene.modelPath) / ("*" + std::to_string(i))).string();
            const entt::id_type key = entt::hashed_string(strkey.c_str());
            roj::resourceLoad<roj::GfxTextureData>(reg, key, std::move(asset.embedded[i]));
        }
    }

    void loadMaterials(roj::ModelScene& scene, entt::registry& reg, roj::ModelAsset& asset) {
        for (uint32_t i = 0; i < asset.materials.size(); i++) {
            scene.materials[i] = convertMaterial(reg, scene, asset.materials[i]);
        }
    }

    void loadMeshes(roj::ModelScene& scene, entt::registry& reg, roj::ModelAsset& asset) {
        for (uint32_t i = 0; i < asset.meshes.size(); i++) {
            scene.meshes[i] = reg.create();
            reg.emplace<roj::GfxMeshData>(scene.meshes[i], std::move(asset.meshes[i]));
        }
    }
    void loadAnimations(roj::ModelScene& scene, entt::registry& reg, roj::ModelAsset& asset) {
        for (uint32_t i = 0; i < asset.animations.size(); i++) {
            scene.animations[i] = reg.create();
            reg.emplace<roj::AnimationClip>(scene.animations[i], std::move(asset.animations[i]));
        }
    }

    roj::Transform decomposeLocal(const glm::mat4& local) {
        roj::Transform transform{};
        glm::vec3 skew;
        glm::vec4 perspective;
        glm::decompose(local, transform.scale, transform.rotation, transform.position, skew, perspective);
        return transform;
    }

    std::vector<entt::entity> instantiateNodes(entt::registry& reg, const roj::ModelScene& model,
        entt::entity rootEntity) {
        const roj::NodeTable& nodes = model.nodes;

        std::vector<entt::entity> nodeEntities(nodes.names.size());
        nodeEntities[0] = rootEntity;
        reg.create(nodeEntities.begin() + 1, nodeEntities.end());
        for (size_t row = 0; row < nodes.names.size(); row++) {
            const entt::entity entity = nodeEntities[row];
            const entt::entity parentEntity = nodes.parents[row] == entt::null
                ? entt::entity{ entt::null }
            : nodeEntities[nodes.parents[row]];

            reg.emplace<std::string>(entity, nodes.names[row]);
            reg.emplace<roj::Transform>(entity, decomposeLocal(nodes.locals[row]));
            roj::Transform::attach(reg, entity, parentEntity);

            if (nodes.meshes[row] != entt::null) {
                reg.emplace<roj::GfxMeshInstance>(entity, model.meshes[nodes.meshes[row]]);
                if (nodes.skinned[row])
                    reg.emplace<roj::SkinPalette>(entity, roj::SkinPalette{ rootEntity, std::vector<glm::mat4>(model.rig.joints.size(), glm::mat4(1.0f)) });
                if (nodes.materials[row] != entt::null)
                    reg.emplace<roj::GfxPbrMaterial>(entity, model.materials[nodes.materials[row]]);
            }
        }
        return nodeEntities;
    }

    roj::ModelNodes instantiateModel(entt::handle root, const roj::ModelScene& model) {
        entt::registry& reg = *root.registry();
        entt::entity sceneRoot = reg.create();
        std::vector<entt::entity> nodeEntities = instantiateNodes(reg, model, sceneRoot);
        roj::Transform::attach(reg, sceneRoot, root.entity());
        if (model.animations.empty() && model.rig.joints.empty())
            return { sceneRoot, nodeEntities };

        std::vector<entt::entity> rigEntities;
        std::vector<std::string> rigNames;
        std::vector<entt::id_type> rigParents;
        for (const auto& [node, name] : model.rig.nodes) {
            rigEntities.push_back(nodeEntities[node.sceneNode]);
            rigNames.push_back(name);
            rigParents.push_back(node.parentIdx);
        }
        reg.emplace<roj::Rig>(sceneRoot, roj::makeRig(reg, rigEntities, rigParents, rigNames, model.rig.joints));
        return { sceneRoot, nodeEntities };
    }

    const roj::ModelScene* sceneOf(const entt::registry& reg, entt::entity instance) {
        const auto* model = reg.try_get<roj::ModelInstance>(instance);
        return model ? reg.try_get<roj::ModelScene>(model->asset) : nullptr;
    }

    void createNodes(entt::registry& reg, entt::entity instance) {
        auto& dispatcher = reg.ctx().get<entt::dispatcher>();
        const roj::ModelScene* scene = sceneOf(reg, instance);
        if (!scene || scene->nodes.names.empty()) return;   // not loaded yet, or it couldn't be
        if (!reg.all_of<roj::Transform>(instance)) {
            return;
        }
        reg.emplace<roj::ModelNodes>(instance, instantiateModel(entt::handle{ reg, instance }, *scene));
        dispatcher.enqueue<roj::ModelReady>(roj::ModelReady{ instance });
    }

    void removeNodes(entt::registry& reg, entt::entity instance) {
        const auto* nodes = reg.try_get<roj::ModelNodes>(instance);
        if (!nodes) return;
        if (reg.valid(nodes->root)) reg.destroy(nodes->root);   // and everything below it
        reg.remove<roj::ModelNodes>(instance);
    }

    std::vector<entt::entity> instancesOf(entt::registry& reg, entt::entity asset) {
        std::vector<entt::entity> instances;
        for (const auto [entity, model] : reg.view<const roj::ModelInstance>().each())
            if (model.asset == asset) instances.push_back(entity);
        return instances;
    }

}

namespace roj {

    void assetInit(entt::registry& reg) {
        reg.ctx().emplace<tf::Executor>(std::max(2u, std::thread::hardware_concurrency()));
        resourceType<GfxTextureData, std::filesystem::path>(reg).connect<&loadTextureFile>();
        resourceType<GfxTextureData, EmbeddedTexture>(reg).connect<&readEmbeddedTexture>();
        resourceType<ModelAsset, ModelImport>(reg).connect<&importModel>();
    }

    void ModelAsset::on_construct(entt::registry& reg, const entt::entity asset_e) {
        ModelAsset& asset = reg.get<ModelAsset>(asset_e);
        ModelScene scene;
        scene.modelPath = asset.modelPath;
        scene.assetPath = (asset.assetPath.empty() ? std::filesystem::path(asset.modelPath).parent_path().generic_string() : asset.assetPath);
        scene.log = asset.log;
        scene.nodes = std::move(asset.nodes);
        scene.rig = std::move(asset.rig);
        scene.meshes.resize(asset.meshes.size());
        scene.materials.resize(asset.materials.size());
        scene.animations.resize(asset.animations.size());

        loadMeshes(scene, reg, asset);
        loadAnimations(scene, reg, asset);
        loadEmbeddeds(scene, reg, asset);
        loadMaterials(scene, reg, asset);
        reg.emplace<ModelScene>(asset_e, std::move(scene));
    }
    void ModelScene::on_construct(entt::registry& reg, const entt::entity asset) {

        const ModelScene& scene = reg.get<ModelScene>(asset);
        if (scene.nodes.names.empty()) {
            roj::logWrite(roj::LogError, "%s", scene.log.c_str());
            return;
        }
        for (const entt::entity instance : instancesOf(reg, asset))
            if (!reg.all_of<ModelNodes>(instance)) createNodes(reg, instance);
    }

    void ModelScene::on_destroy(entt::registry& reg, const entt::entity asset) {
        const ModelScene& scene = reg.get<ModelScene>(asset);
        for (const entt::entity instance : instancesOf(reg, asset)) removeNodes(reg, instance);
        for (const entt::entity mesh : scene.meshes) if (reg.valid(mesh)) reg.destroy(mesh);
        for (const entt::entity clip : scene.animations) if (reg.valid(clip)) reg.destroy(clip);
    }

    void ModelInstance::on_construct(entt::registry& reg, const entt::entity entity) {
        assert(reg.all_of<Transform>(entity) && "ModelInstance needs a Transform first");
        createNodes(reg, entity);
    }

    void ModelInstance::on_update(entt::registry& reg, const entt::entity entity) {
        removeNodes(reg, entity);
        createNodes(reg, entity);
    }

    void ModelInstance::on_destroy(entt::registry& reg, const entt::entity entity) {
        removeNodes(reg, entity);
    }


} // namespace roj
