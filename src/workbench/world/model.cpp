#include <workbench/world.h>

#include <system_error>

#include <entt/core/hashed_string.hpp>
#include <entt/entity/handle.hpp>
#include <entt/entity/registry.hpp>

#include <animation/animation.h>
#include <app/log.h>
#include <asset/model.h>
#include <asset/resource.h>
#include <entity/transform.h>
#include <physics/jolt.h>
#include <workbench/scene.h>

namespace workbench {

    // The map's geometry and a model you add go exactly the same way. A file is only loaded once, however many
    // models use it.
    entt::entity spawnModel(const World& world, entt::registry& reg, const Map::Mesh& mesh) {
        std::error_code ec;
        if (!fs::is_regular_file(mesh.file, ec)) ROJ_LOG_ERROR("model file not found: %s", toUtf8(mesh.file).c_str());

        roj::ModelImport in;
        in.modelPath = mesh.file;
        in.assetPath = mesh.textures;
        if (mesh.isGeometry) in.postprocess.connect<&mapTexturesBind>(world.textures);

        const entt::entity root = reg.create();
        reg.emplace<std::string>(root, toUtf8(mesh.file.stem()));
        reg.emplace<roj::Transform>(root, toTransform(mesh.at));

        Model model;
        model.asset = roj::resourceLoad<roj::ModelAsset>(reg, entt::hashed_string(toUtf8(mesh.file).c_str()), in);
        model.file = mesh.file;
        model.solid = mesh.solid;
        reg.emplace<Model>(root, std::move(model));
        return root;
    }

    void placeLoadedModels(entt::registry& reg) {
        std::vector<entt::entity> ready;
        for (const auto [root, model] : reg.view<Model>().each())
            if (!model.placed && reg.all_of<roj::ModelScene>(model.asset)) ready.push_back(root);

        for (const entt::entity root : ready) {
            Model& model = reg.get<Model>(root);
            model.placed = true;
            const auto& scene = reg.get<roj::ModelScene>(model.asset);
            if (scene.nodes.names.empty()) {   // the import failed, and this is the only place that knows why
                ROJ_LOG_ERROR("%s", scene.log.c_str());
                continue;
            }
            const bool solid = model.solid;
            roj::instantiateModel(entt::handle{ reg, root }, scene);
            if (!solid) continue;
            for (const entt::entity e : withChildren(reg, root))
                if (reg.all_of<roj::GfxMeshInstance>(e)) reg.emplace<roj::StaticMeshCollider>(e);
        }
    }

    void removeModel(entt::registry& reg, entt::entity root) {
        const std::vector<entt::entity> all = withChildren(reg, root);
        reg.destroy(all.begin(), all.end());
    }

    entt::entity modelRig(const entt::registry& reg, entt::entity root) {
        const auto* node = reg.try_get<roj::Transform::Node>(root);
        const entt::entity sceneRoot = node ? node->target : entt::entity{ entt::null };
        return sceneRoot != entt::null && reg.all_of<roj::Rig>(sceneRoot) ? sceneRoot : entt::entity{ entt::null };
    }

}  // namespace workbench
