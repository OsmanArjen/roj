#pragma once

// Plain data describing a map: its settings and the things placed in it. No behaviour, no engine
// types, no file format: map_load.h fills these from a map file, model.h / level.h / player.h turn
// them into entities.
// The map format and its entity keys are documented at the top of map_load.h.

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

namespace game {

    namespace fs = std::filesystem;

    struct TransformSpec {
        glm::vec3 position{ 0.0f };
        glm::vec3 rotationDeg{ 0.0f };   // Euler XYZ, degrees
        glm::vec3 scale{ 1.0f };
    };

    struct ModelSpec {
        fs::path      assetPath;
        fs::path      model;                // full path to the model file
        TransformSpec transform;
        bool          solid = false;        // request static mesh colliders for it
        bool          mapMaterials = false; // bind materials from the map texture index (map geometry only)
    };

    // Names inside the character asset that the player code looks up. The defaults match the
    // current Mixamo character, so a map only lists what differs.
    struct PlayerRigSpec {
        // Clips. All of them are required.
        std::string forward = "WalkForward";
        std::string back = "WalkBackward";
        std::string idle = "Idle";
        std::string left = "StrafeLeft";
        std::string right = "StrafeRight";
        std::string falling = "FallingIdle";
        std::string land = "JumpDown";
        std::string sprint = "RifleRun";

        // Nodes for the procedural aim. If either is missing, aiming is disabled (the rest works).
        std::string spineBone = "mixamorig:Spine1";   // the aim node is inserted between this bone and its parent
        std::string gunBone = "BlasterN";             // the node whose forward axis points at the target
    };

    struct PlayerSpec {
        ModelSpec     model;
        float         moveSpeed = 3.0f;      // m/s. Not 0: a missing key would make the player silently unable to move
        float         facingOffset = 0.0f;   // last argument of thirdPersonFacingYaw
        PlayerRigSpec rig;
    };

    struct LightSpec {
        TransformSpec        transform;
        std::optional<float> intensity;
        std::optional<bool>  castShadows;
    };

    // A whole map, as read from <name>.json + <name>.obj. Also kept in the registry context after
    // loading, for the settings that are read every frame.
    struct MapSpec {
        float                     physicsMaxStepHz = 0.0f;   // worldspawn
        fs::path                  textureRoot;               // where the map textures live; may not exist
        std::vector<ModelSpec>    staticModels;              // the map geometry first, then every static_mesh
        std::optional<PlayerSpec> player;                    // info_player_start
        std::vector<LightSpec>    lights;                    // light_point
    };

}  // namespace game
