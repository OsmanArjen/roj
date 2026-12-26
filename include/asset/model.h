#pragma once
#include <charconv>
#include <cstring>
#include <cstdint>
#include <string>
#include <vector>
#include <optional>
#include <filesystem>

#include <glm/mat4x4.hpp>
#include <entt/entity/fwd.hpp>
#include <entt/entity/entity.hpp>
#include <entt/container/dense_map.hpp>
#include <entt/signal/delegate.hpp>
#include <assimp/material.h>

#include <asset/texture.h>
#include <gfx/resource/mesh.h>
#include <gfx/resource/material.h>

#include <animation/animation.h>
#include <entt/container/table.hpp>
namespace roj {

    struct NodeTable {
        std::vector<std::string> names;
        std::vector<entt::id_type> parents;
        std::vector<uint32_t> subtrees;
        std::vector<glm::mat4> locals;
        std::vector<entt::id_type> meshes;
        std::vector<entt::id_type> materials;
        std::vector<uint8_t> skinned;
    };

    struct ModelRig {
        using name_t = std::string;
        struct RigNode { entt::id_type sceneNode = entt::null; entt::id_type parentIdx = entt::null; };
        entt::table<RigNode, name_t> nodes;
        std::vector<SkinJoint> joints;

    };

    struct ModelAsset {
        static void on_construct(entt::registry& registry, const entt::entity entt);
        std::string modelPath, assetPath, log;
        NodeTable nodes;
        ModelRig rig;
        std::vector<entt::id_type> armatures;
        std::vector<GfxMeshData> meshes;
        std::vector<AnimationClip> animations;
        std::vector<std::shared_ptr<aiMaterial>> materials;
        std::vector<EmbeddedTexture> embedded;   // indexed by aiScene::mTextures index
    };

    struct ModelImport {
        std::filesystem::path modelPath;
        std::filesystem::path assetPath;
        entt::delegate<void(ModelAsset&)> postprocess;
    };

    struct ModelScene {
        static void on_construct(entt::registry& registry, const entt::entity entt);   // the ModelInstances that waited for it get their nodes
        static void on_destroy(entt::registry& registry, const entt::entity entt);     // its meshes, clips and nodes go with it
        std::string modelPath, assetPath, log;
        NodeTable nodes;                       // empty means "no model"; the root is row 0
        ModelRig rig;
        std::vector<entt::entity> meshes;
        std::vector<entt::entity> animations;
        std::vector<GfxPbrMaterial> materials;
    };

    struct ModelInstance {
        static void on_construct(entt::registry& registry, const entt::entity entt);
        static void on_update(entt::registry& registry, const entt::entity entt);
        static void on_destroy(entt::registry& registry, const entt::entity entt);
        entt::entity asset{ entt::null };   // the entity resourceLoad<ModelAsset> returned
    };

    struct ModelNodes { entt::entity root; std::vector<entt::entity> entities; };
    struct ModelReady { entt::entity entity; };

    std::optional<ModelAsset> importModel(const ModelImport& in);

    void assetInit(entt::registry& reg);   // the loader threads, and which function loads what

}