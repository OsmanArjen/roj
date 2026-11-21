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

        float weight = 1.0f;                // whole-animation blend weight
        std::vector<float> boneWeights;     // the mask: per node index. Empty = 1 everywhere; a non-empty mask
        bool meshSpaceRotation = false;
    };

    struct AnimationPlayer {
        std::vector<ActiveAnimation> animations;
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


    // `names[i]` is the name of `nodes[i]`. Names are only used to look nodes up (rigFindNode, animationMask).
    Rig makeRig(const entt::registry& reg, std::vector<entt::entity> nodes, std::vector<entt::id_type> parents, std::vector<std::string> names, std::vector<RigJoint> joints);

    // Node index for a name, or Rig::npos.
    size_t rigFindNode(const Rig& rig, std::string_view name);


    entt::entity animationFindClip(const entt::registry& reg, std::string_view name);

    void animationPlay(entt::registry& reg, entt::entity rigEntity, entt::entity clip, bool loop = true);
    bool animationPlay(entt::registry& reg, entt::entity rigEntity, entt::entity clip, const AnimationPlayDesc& desc);
    bool animationPlay(entt::registry& reg, entt::entity rigEntity, std::string_view clipName, const AnimationPlayDesc& desc = {});


    bool animationBlend(entt::registry& reg, entt::entity rigEntity, entt::entity clip, const AnimationPlayDesc& desc = {});
    bool animationBlend(entt::registry& reg, entt::entity rigEntity, std::string_view clipName, const AnimationPlayDesc& desc = {});

    bool animationEnsure(entt::registry& reg, entt::entity rigEntity, entt::entity clip, const AnimationPlayDesc& desc = {});

    void animationRemove(entt::registry& reg, entt::entity rigEntity, entt::entity clip);
    void animationStop(entt::registry& reg, entt::entity rigEntity);


    ActiveAnimation* animationFind(entt::registry& reg, entt::entity rigEntity, entt::entity clip = entt::null);
    const ActiveAnimation* animationFind(const entt::registry& reg, entt::entity rigEntity, entt::entity clip = entt::null);

    std::vector<float> animationMask(const entt::registry& reg, entt::entity rigEntity, std::initializer_list<std::string_view> roots, float inside = 1.0f, float outside = 0.0f);
    std::vector<float> animationMask(const entt::registry& reg, entt::entity rigEntity, std::string_view root, float inside = 1.0f, float outside = 0.0f);

    void animationPause(entt::registry& reg, entt::entity rigEntity);
    void animationResume(entt::registry& reg, entt::entity rigEntity);

    // `clip` names one active animation; entt::null means the primary one (animationIsPlaying: any of them).
    void animationSetSpeed(entt::registry& reg, entt::entity rigEntity, float speed, entt::entity clip = entt::null);
    void animationSeek(entt::registry& reg, entt::entity rigEntity, float phase, entt::entity clip = entt::null);

    entt::entity animationCurrent(const entt::registry& reg, entt::entity rigEntity);   // the primary animation's clip
    bool  animationIsPlaying(const entt::registry& reg, entt::entity rigEntity, entt::entity clip = entt::null);
    bool  animationFinished(const entt::registry& reg, entt::entity rigEntity, entt::entity clip = entt::null);
    float animationPhase(const entt::registry& reg, entt::entity rigEntity, entt::entity clip = entt::null);

    void animationUpdate(entt::registry& reg, float dt);
    void skinUpdate(entt::registry& reg);
}