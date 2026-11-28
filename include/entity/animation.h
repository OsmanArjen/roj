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
    struct RigJoint { entt::id_type node; glm::mat4 inverseBind; };


    struct Rig {
        std::vector<entt::entity> nodes;    // node index  -> entity
        std::vector<std::string> names;     // node index  -> name (same order as `nodes`; may be empty strings)
        std::vector<NodePose> rest;         // node index  -> local pose at instantiation
        std::vector<RigJoint> joints;       // joint index -> node + inverse bind matrix
        std::vector<entt::id_type> parents;       
    };

    struct ActiveAnimation {
        entt::entity clip = entt::null;
        float time = 0.0f;
        float speed = 1.0f;
        bool loop = true;
        bool playing = false;
        float weight = 1.0f;// whole-animation blend weight
        std::vector<float> boneWeights;    
        bool meshSpaceRotation = false;
    };

    struct AnimationFade {
        entt::entity clip = entt::null;
        entt::id_type layer = entt::null;
        float weight = 0.0f;
        float rate = 0.0f;
    };

    struct AnimationTransition {
		entt::entity currentClip = entt::null;
        std::vector<AnimationFade> fades;
    };
    struct AnimationPlayer {
        entt::dense_map<entt::entity, ActiveAnimation> animations;
		entt::dense_map<entt::id_type, AnimationTransition> transitions;
    };

    struct AnimationPlayDesc {
        bool  loop = true;
        float speed = 1.0f;
        float phase = 0.0f;
        float weight = 1.0f;
        std::vector<float> boneWeights;     // see ActiveAnimation::boneWeights; build with animationMask
        bool meshSpaceRotation = false;     // see ActiveAnimation::meshSpaceRotation
    };

    struct SkinPalette {
        entt::entity rig = entt::null;
        std::vector<glm::mat4> matrices;
    };

    // parents[i] < i is guaranteed
    Rig makeRig(const entt::registry& reg, std::vector<entt::entity> nodes, std::vector<entt::id_type> parents, std::vector<std::string> names, std::vector<RigJoint> joints);

    size_t rigFindNode(const Rig& rig, std::string_view name);

    entt::entity animationFindClip(const entt::registry& reg, std::string_view name);

    bool animationPlay(entt::registry& reg, entt::entity rigEntity, entt::entity clip, const AnimationPlayDesc& desc);
    bool animationBlend(entt::registry& reg, entt::entity rigEntity, entt::entity clip, const AnimationPlayDesc& desc = {});
	bool animationTransition(entt::registry& reg, entt::entity rigEntity, entt::entity clip, entt::id_type layer, const AnimationPlayDesc& desc = {});

    ActiveAnimation* animationFind(entt::registry& reg, entt::entity rigEntity, entt::entity clip = entt::null);
    const ActiveAnimation* animationFind(const entt::registry& reg, entt::entity rigEntity, entt::entity clip = entt::null);

    std::vector<float> animationMask(const entt::registry& reg, entt::entity rigEntity, std::initializer_list<std::string_view> roots, float inside = 1.0f, float outside = 0.0f);
    std::vector<float> animationMask(const entt::registry& reg, entt::entity rigEntity, std::string_view root, float inside = 1.0f, float outside = 0.0f);

    void animationUpdate(entt::registry& reg, float dt);
    void skinUpdate(entt::registry& reg);
}