#pragma once
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/gtc/quaternion.hpp>
#include <entt/core/fwd.hpp>
#include <entt/entity/fwd.hpp>
#include <entt/entity/entity.hpp>
#include <entt/container/dense_map.hpp>
#include <animation/graph.h>
#include <animation/threaded_graph.h>
namespace roj {


    template <typename T>
    struct AnimationTrack {
        std::vector<float> times;
        std::vector<T> values;
    };

    struct AnimationChannel {
        entt::id_type node = 0;
        AnimationTrack<glm::vec3> position;
        AnimationTrack<glm::quat> rotation;
        AnimationTrack<glm::vec3> scale;
    };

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

    struct ActiveAnimation {
        float time = 0.0f;
        float speed = 1.0f;
        bool loop = true;
        bool playing = false;
        float weight = 1.0f;// whole-animation blend weight
    };


    struct AnimationPlayer {
        AnimationGraph basegraph;
        ThreadedAnimationGraph threadedgraph;
        entt::dense_map<entt::id_type, ActiveAnimation> animations;
    };

    struct SkinPalette {
        entt::entity rig = entt::null;
        std::vector<glm::mat4> matrices;
    };

    // parents[i] < i is guaranteed
    Rig makeRig(const entt::registry& reg, 
        std::vector<entt::entity> nodes, 
        std::vector<entt::id_type> parents, 
        std::vector<std::string> names, 
        std::vector<SkinJoint> skinJoints);
    size_t rigFindNode(const Rig& rig, std::string_view name);
    entt::entity animationFindClip(const entt::registry& reg, std::string_view name);
    void animationUpdate(entt::registry& reg, float dt);
    void skinUpdate(entt::registry& reg);
}