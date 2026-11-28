#pragma once

// Plain data describing a game. No behaviour, no engine types, no JSON: config_json.h fills these
// from a file, model.h / level.h / player.h turn them into entities.
//
// File format (see config_json.h). Optional fields that are left out keep the engine default:
//
//   {
//     "assetPath": "C:/Projects/roj/assets/scene",   // default asset dir for every model
//     "physicsMaxStepHz": 30,                         // physics dt is clamped to 1/hz (0 = no clamp)
//     "levels": [                                     // static world geometry
//       { "model": "level_blockout.glb", "solid": true,
//         "position": [0,0,0], "rotationDeg": [0,0,0], "scale": [1,1,1] }
//     ],
//     "player": {                                     // same model fields as a level, plus:
//       "model": "tps_test.glb", "position": [6,2,0],
//       "moveSpeed": 16, "turnRateDeg": 720, "facingOffset": 0,
//       "animation": [                                // first layer = animationPlay (exclusive),
//         { "clip": "Idle",                           // every following layer = animationBlend
//           "switch": { "when": "moving",             // optional: while this trigger is on the layer
//                       "clip": "Walk" },             //   plays "Walk" instead of "Idle"
//                                                     //   triggers: "moving", "attacking"
//           "mask": { "bone": "spine_01_07",          // optional per-bone mask (applies to both clips):
//                     "subtree": 0, "rest": 1,        //   weights for bone subtree / everything else
//                     "boneWeight": 0.5 },            //   override for the mask bone itself
//           "meshSpaceRotation": false }
//       ]
//     },
//     "lights": [ { "position": [0,2,0], "intensity": 5, "castShadows": true } ]
//   }

#include <cstdint>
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

    // What can make an animation layer swap to its alternate clip. Gameplay code decides when each
    // one is on (see player.h); the model code only reads the bits.
    using AnimTriggerMask = std::uint32_t;

    enum AnimTrigger : AnimTriggerMask {
        AnimNone = 0,
        AnimMoving = 1u << 0,
        AnimAttacking = 1u << 1,
		AnimSneaking = 1u << 2,
    };

    // One animation layer: a clip, optionally swapped for another clip while a trigger is on,
    // optionally restricted to part of the skeleton. The mask and options apply to both clips.
    struct AnimLayer {
        std::string              clip;               // plays while the trigger is off (always, if there is none)
        std::string              activeClip;         // plays while `trigger` is on; empty = layer never switches
        AnimTrigger              trigger = AnimNone;
        std::string              maskBone;           // empty = whole body
        std::optional<glm::vec2> maskWeights;        // {bone subtree, everything else}
        std::optional<float>     maskBoneWeight;     // weight override for the mask bone itself
        std::optional<bool>      meshSpaceRotation;
    };

    struct ModelSpec {
        fs::path               assetPath;
        fs::path               model;                // full path to the model file
        TransformSpec          transform;
        bool                   solid = false;        // request static mesh colliders for it
        std::vector<AnimLayer> animation;
    };

    struct PlayerSpec {
        ModelSpec model;
        float     moveSpeed = 0.0f;
        float     turnRateDeg = 720.0f;
        float     facingOffset = 0.0f;               // last argument of thirdPersonFacingYaw
    };

    struct LightSpec {
        TransformSpec        transform;
        std::optional<float> intensity;
        std::optional<bool>  castShadows;
    };

    struct GameConfig {
        float                     physicsMaxStepHz = 0.0f;
        std::vector<ModelSpec>    levels;
        std::optional<PlayerSpec> player;
        std::vector<LightSpec>    lights;
    };

}  // namespace game