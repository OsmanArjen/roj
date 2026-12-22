#pragma once

// What stands in the scene: a map and the models in it. A map is <assets>/maps/<name>.json + <name>.obj:
//
//   worldspawn         physics_max_step_hz, solid (does the .obj collide, default 1)
//   info_player_start  origin, rotation_vec (only its yaw), move_speed
//   light_point        origin, brightness, color, cast_shadows
//   static_mesh        model_path ("models/foo.glb"), origin, rotation_vec (degrees XYZ), modelscale_vec, solid (default 1)
//
// Everything else a map holds is ignored and listed in the Log.

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <entt/entity/entity.hpp>
#include <entt/entity/fwd.hpp>
#include <glm/glm.hpp>

namespace roj { struct ModelAsset; struct Transform; }

namespace workbench {

    namespace fs = std::filesystem;

    // Paths are UTF-8 on screen and in files, whatever the system uses.
    std::string toUtf8(const fs::path& path);
    fs::path    fromUtf8(const std::string& text);

    struct Placement {
        glm::vec3 position{ 0.0f };
        glm::vec3 rotationDeg{ 0.0f };   // Euler XYZ
        glm::vec3 scale{ 1.0f };
    };
    roj::Transform toTransform(const Placement& at);

    // ---- map_file.cpp -----------------------------------------------------------------------------

    // A map as it was read. Without models it is the test floor.
    struct Map {
        struct Mesh {
            fs::path  file;
            fs::path  textures;               // what texture paths in the file are relative to
            Placement at;
            bool      solid = true;
            bool      isGeometry = false;     // the .obj: takes its textures from MapTextures
        };
        struct Light {
            glm::vec3 position{ 0.0f };
            std::optional<float>     intensity;     // empty = what the engine's light starts with
            std::optional<glm::vec3> color;
            std::optional<bool>      castShadows;
        };
        struct Start {
            glm::vec3 feet{ 0.0f };
            float     yaw = 0.0f;             // degrees, > 0 turns right
            float     moveSpeed = 3.0f;       // m/s
        };

        float                physicsMaxStepHz = 0.0f;
        std::vector<Mesh>    meshes;
        std::vector<Light>   lights;
        std::optional<Start> start;
    };

    std::optional<Map> mapLoad(const fs::path& assets, const std::string& name);   // empty, with a line in the Log, if it can't

    // ---- map_textures.cpp -------------------------------------------------------------------------

    // Which files in <assets>/textures belong to the material "castle/brick1": castle/brick1.png,
    // brick1_metallicRoughness.png and brick1_normal.png. Importer threads read it.
    struct MapTextures {
        std::unordered_map<std::string, std::array<std::string, 3>> byMaterial;
    };
    MapTextures mapTexturesFind(const fs::path& root);
    void        mapTexturesBind(const MapTextures& textures, roj::ModelAsset& asset);   // an import's postprocess

    // ---- world.cpp --------------------------------------------------------------------------------

    struct World {
        Map         map;                         // the open one
        MapTextures textures;
        bool        collisionReady = false;      // every solid model is there and has its colliders
        std::size_t trianglesBuilt = 0;          // in those colliders
        entt::entity floorMesh = entt::null;     // the test floor's. Made once and kept
    };

    void worldInit(World& world, entt::registry& reg, const fs::path& assets);   // starts empty: worldOpen comes next
    void worldClear(entt::registry& reg);        // everything with a Transform, and the colliders. Loaded files stay
    void worldForgetFiles(World& world, entt::registry& reg, const fs::path& assets);   // after worldClear
    void worldOpen(World& world, entt::registry& reg, Map map);
    void worldUpdate(World& world, entt::registry& reg);   // every frame: takes in models that finished loading

    // From `from` along `dir` (length 1) to the nearest collider of the world, or `range` if there is none before that.
    float rayDistance(entt::registry& reg, const glm::vec3& from, const glm::vec3& dir, float range);

    // ---- model.cpp --------------------------------------------------------------------------------

    // Component, on the root of every model. Loading is asynchronous, so its nodes come later. They hang below this
    // entity: root -> scene root (has the Rig, if there is one) -> nodes.
    struct Model {
        entt::entity asset = entt::null;         // has a ModelScene once the file is loaded
        fs::path     file;
        bool         solid = false;
        bool         placed = false;             // the nodes exist (or never will: see the Log)
    };

    entt::entity spawnModel(const World& world, entt::registry& reg, const Map::Mesh& mesh);
    void         placeLoadedModels(entt::registry& reg);
    void         removeModel(entt::registry& reg, entt::entity root);
    entt::entity modelRig(const entt::registry& reg, entt::entity root);   // null if it isn't there yet, or has none

}  // namespace workbench
