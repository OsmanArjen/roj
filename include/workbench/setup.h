#pragma once

// What is open, as plain data: the map, the models in it, the graph on each one, and the camera. This is
// what gets saved to a file, and opening a map, reopening a saved setup and reloading files from disk are all
// the same thing: clear the world, then put a Setup in it.

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <entt/entity/fwd.hpp>
#include <glm/glm.hpp>

#include <entity/camera.h>
#include <workbench/animation.h>
#include <workbench/world.h>

namespace workbench {

    struct Workbench;

    // One model you added.
    struct ModelSetup {
        std::string file;                // relative to the assets folder if it is inside it
        Placement   at;
        GraphChoice choice;              // of the clips only the names are saved, not the entities
        std::vector<std::pair<std::string, std::vector<float>>> pins;   // by name
    };

    struct Setup {
        std::string map;                     // a name in <assets>/maps; empty = the test floor
        std::optional<roj::Camera> camera;   // empty = the map's player start
        std::vector<ModelSetup> models;
    };

    // Component, on every model you added. The map's own models don't have it.
    struct AddedModel {
        std::string file;                    // as in ModelSetup
        std::optional<ModelSetup> waiting;   // still loading: the graph it should get once its rig exists
        bool standUp = false;                // still loading: put its lowest point where its root is now
    };

    Setup setupCapture(const Workbench& wb, const entt::registry& reg);
    void  setupOpen(Workbench& wb, entt::registry& reg, const Setup& setup);
    void  setupFinishModels(Workbench& wb, entt::registry& reg);   // every frame: graphs for models that just loaded

    // The second one puts it where the camera looks, and selects it.
    entt::entity addModel(Workbench& wb, entt::registry& reg, const ModelSetup& model);
    entt::entity addModelInView(Workbench& wb, entt::registry& reg, const std::string& file);

    fs::path setupFile(const Workbench& wb, const std::string& name);
    bool     setupSave(const Setup& setup, const fs::path& file);
    std::optional<Setup> setupLoad(const fs::path& file);

}  // namespace workbench
