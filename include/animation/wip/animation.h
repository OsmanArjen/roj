#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/gtc/quaternion.hpp>

#include <entt/core/fwd.hpp>
#include <entt/core/hashed_string.hpp>
#include <entt/entity/entity.hpp>
#include <entt/entity/fwd.hpp>

namespace roj::animation {
    template <typename T>
    struct AnimationTrack {
        std::vector<float> times;
        std::vector<T> values;
    };

    // All tracks that animate one rig node. Empty tracks leave that part of the transform alone.
    struct AnimationChannel {
        entt::id_type node = 0;  // rig node index
        AnimationTrack<glm::vec3> position;
        AnimationTrack<glm::quat> rotation;
        AnimationTrack<glm::vec3> scale;
    };

    // Shared asset: a component on its own entity, referred to by that entity.
    struct AnimationClip {
        std::string name;
        float duration = 0.0f;
        std::vector<AnimationChannel> channels;
    };

    struct NodePose { glm::vec3 position; glm::quat rotation; glm::vec3 scale; };
    struct SkinJoint { entt::id_type node; glm::mat4 inverseBind; };

    struct Rig {
        std::vector<entt::entity> nodes;    // node index  -> entity
        std::vector<std::string> names;     // node index  -> name (same order as `nodes`; may be empty strings)
        std::vector<NodePose> rest;         // node index  -> local pose at instantiation
        std::vector<SkinJoint> skinJoints;       // joint index -> node + inverse bind matrix
        std::vector<entt::id_type> parents;
    };

    struct AnimationGraph {
        
        
    };

}