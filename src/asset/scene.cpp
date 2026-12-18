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

#include <assimp/GltfMaterial.h>

#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/matrix_decompose.hpp>

#include <algorithm>
#include <iostream>
namespace {
    using texture_res_t = std::shared_ptr<bimg::ImageContainer>;

    roj::GfxPbrMaterial convertMaterial(entt::registry& reg, roj::ModelAsset& model, std::shared_ptr<aiMaterial> aimat) {
        // A texture is addressed by (semantic, slot). Most semantics only use slot 0,
        // but the extension textures below share a semantic and differ by slot.
        auto load = [&](aiTextureType type, unsigned int slot = 0) -> entt::entity {
            aiString name;
            if (aimat->GetTexture(type, slot, &name) != AI_SUCCESS)
                return entt::null;

            const auto parentPath = (name.data[0] == '*') ? model.modelPath : model.assetPath;
            const std::string strkey = (std::filesystem::path(parentPath) / name.C_Str()).string();
            const entt::id_type key = entt::hashed_string(strkey.c_str());

            auto cached = roj::resourceFind<texture_res_t>(reg, key);
            if (cached != entt::null) return cached;
            return roj::resourceLoad<texture_res_t>(reg, key, std::filesystem::path(model.assetPath) / name.C_Str());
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

        // ---- KHR_materials_clearcoat ----
        aimat->Get(AI_MATKEY_CLEARCOAT_FACTOR, material.clearcoatFactor);
        aimat->Get(AI_MATKEY_CLEARCOAT_ROUGHNESS_FACTOR, material.clearcoatRoughnessFactor);
        aimat->Get(AI_MATKEY_GLTF_TEXTURE_SCALE(aiTextureType_CLEARCOAT, 2), material.clearcoatNormalScale);
        material.clearcoat = load(AI_MATKEY_CLEARCOAT_TEXTURE);            // CLEARCOAT, slot 0
        material.clearcoatRoughness = load(AI_MATKEY_CLEARCOAT_ROUGHNESS_TEXTURE);  // CLEARCOAT, slot 1
        material.clearcoatNormal = load(AI_MATKEY_CLEARCOAT_NORMAL_TEXTURE);     // CLEARCOAT, slot 2

        // ---- KHR_materials_transmission ----
        aimat->Get(AI_MATKEY_TRANSMISSION_FACTOR, material.transmissionFactor);
        material.transmission = load(AI_MATKEY_TRANSMISSION_TEXTURE);               // TRANSMISSION, slot 0

        // ---- KHR_materials_volume ----
        aimat->Get(AI_MATKEY_VOLUME_THICKNESS_FACTOR, material.thicknessFactor);
        aimat->Get(AI_MATKEY_VOLUME_ATTENUATION_DISTANCE, material.attenuationDistance);
        material.thickness = load(AI_MATKEY_VOLUME_THICKNESS_TEXTURE);              // TRANSMISSION, slot 1

        aiColor3D attenuation;
        if (aimat->Get(AI_MATKEY_VOLUME_ATTENUATION_COLOR, attenuation) == AI_SUCCESS)
            material.attenuationColor = { attenuation.r, attenuation.g, attenuation.b };

        // ---- KHR_materials_ior ----
        aimat->Get(AI_MATKEY_REFRACTI, material.ior);

        return material;
    }

    void loadEmbeddeds(roj::ModelScene& scene, entt::registry& reg, const roj::ModelAsset& asset) {
        for (uint32_t i = 0; i < asset.embedded.size(); i++) {
            const std::string strkey = (std::filesystem::path(scene.modelPath) / ("*" + std::to_string(i))).string();
            const entt::id_type key = entt::hashed_string(strkey.c_str());
            roj::resourceLoad<texture_res_t>(reg, key, std::cref(asset.embedded[i]));
        }
    }

    void loadMaterials(roj::ModelScene& scene, entt::registry& reg, roj::ModelAsset& asset) {
        for (uint32_t i = 0; i < asset.materials.size(); i++) {
            scene.materials[i] = convertMaterial(reg, asset, asset.materials[i]);
        }
    }

    void loadMeshes(roj::ModelScene& scene, entt::registry& reg, const roj::ModelAsset& asset) {
        for (uint32_t i = 0; i < asset.meshes.size(); i++){
            scene.meshes[i] = reg.create();
            reg.emplace<roj::GfxMeshData>(scene.meshes[i], std::move(asset.meshes[i]));
        }
    }
    void loadAnimations(roj::ModelScene& scene, entt::registry& reg, const roj::ModelAsset& asset) {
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

} 

namespace roj {

    void ModelAsset::on_construct(entt::registry& reg, const entt::entity asset_e) {
        ModelAsset& asset = reg.get<ModelAsset>(asset_e);
        ModelScene scene;
        scene.modelPath = asset.modelPath;
        scene.assetPath = (asset.assetPath.empty() ? asset.modelPath : asset.assetPath);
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

    void instantiateModel(entt::handle root, const ModelScene& model) {
        if (model.nodes.names.empty())
            return;
        entt::registry& reg = *root.registry();
        entt::entity sceneRoot = reg.create();
        std::vector<entt::entity> nodeEntities = instantiateNodes(reg, model, sceneRoot);
        roj::Transform::attach(reg, sceneRoot, root.entity());
        if (model.animations.empty() && model.rig.joints.empty())
            return; 

        std::vector<entt::entity> rigEntities;
        std::vector<std::string> rigNames;
		std::vector<entt::id_type> rigParents;
        for (const auto& [node, name] : model.rig.nodes) {
            rigEntities.push_back(nodeEntities[node.sceneNode]);
            rigNames.push_back(name);
			rigParents.push_back(node.parentIdx);
        }
        reg.emplace<Rig>(sceneRoot, makeRig(reg, rigEntities, rigParents, rigNames, model.rig.joints));
    }


} // namespace roj