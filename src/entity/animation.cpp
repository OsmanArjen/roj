#include <entity/animation.h>
#include <entity/transform.h>

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <unordered_map>

namespace {


    struct KeySpan { size_t from, to; float blend; };

    KeySpan findSpan(const std::vector<float>& times, float time) {
        const size_t last = times.size() - 1;
        if (time <= times.front()) return { 0, 0, 0.0f };
        if (time >= times.back())  return { last, last, 0.0f };

        // First key strictly after `time`; the span is that key and the one before it.
        const size_t to = std::upper_bound(times.begin(), times.end(), time) - times.begin();
        const size_t from = to - 1;
        const float length = times[to] - times[from];
        return { from, to, length > 0.0f ? (time - times[from]) / length : 0.0f };
    }

    glm::vec3 interpolate(const glm::vec3& a, const glm::vec3& b, float t) { return glm::mix(a, b, t); }

    // Shortest-arc blend. glm::slerp falls back to a plain lerp for near-parallel inputs, so renormalise.
    glm::quat interpolate(const glm::quat& a, const glm::quat& b, float t) {
        return glm::normalize(glm::slerp(a, b, t));
    }

    // The track's value at `time`. The track must not be empty.
    template <typename T>
    T sampleValue(const roj::AnimationTrack<T>& track, float time) {
        const KeySpan span = findSpan(track.times, time);
        return interpolate(track.values[span.from], track.values[span.to], span.blend);
    }

    // Brings `time` back into [0, duration]. Looping wraps; otherwise it clamps and stops playback.
    float wrapTime(float time, float duration, bool loop, bool& playing)
    {
        // Zero, negative, or NaN duration: nothing sensible to play.
        if (!(duration > 0.0f)) {
            playing = false;
            return 0.0f;
        }

        if (loop) {
            time = std::fmod(time, duration);
            if (time < 0.0f)
                time += duration;
            // Guard: a tiny negative value + duration can round up to exactly `duration`.
            if (time >= duration)
                time = 0.0f;
            return time;               // playing is left untouched
        }

        // Non-looping: stop when we hit either end.
        if (time < 0.0f || time >= duration)
            playing = false;

        return std::clamp(time, 0.0f, duration);
    }

    struct PoseAccum {
        glm::vec3 position{ 0.0f };
        glm::quat rotation{ 0.0f, 0.0f, 0.0f, 0.0f };   // sum of weighted, sign-aligned quaternions; normalised at the end
        glm::vec3 scale{ 0.0f };
        float positionWeight = 0.0f;
        float rotationWeight = 0.0f;
        float scaleWeight = 0.0f;
    };

    void accumulateRotation(PoseAccum& acc, glm::quat rotation, float weight) {
        if (glm::dot(rotation, acc.rotation) < 0.0f)
            rotation = -rotation;
        acc.rotation += rotation * weight;
        acc.rotationWeight += weight;
    }

    void accumulate(PoseAccum& acc, const roj::AnimationChannel& channel, float time, float weight, bool withRotation) {
        if (!channel.position.times.empty()) {
            acc.position += sampleValue(channel.position, time) * weight;
            acc.positionWeight += weight;
        }
        if (withRotation && !channel.rotation.times.empty())
            accumulateRotation(acc, sampleValue(channel.rotation, time), weight);
        if (!channel.scale.times.empty()) {
            acc.scale += sampleValue(channel.scale, time) * weight;
            acc.scaleWeight += weight;
        }
    }

    struct MeshSpaceInput {
        const roj::ActiveAnimation* anim;
        std::vector<const roj::AnimationChannel*> channel;  // per node: the clip's channel, or null
        std::vector<glm::quat> clipMeshRotation;            // per node: the orientation this clip alone gives it,
    };

    bool hasRotationTrack(const MeshSpaceInput& input, size_t node) {
        const roj::AnimationChannel* channel = input.channel[node];
        return channel && !channel->rotation.times.empty();
    }


    float maskWeight(const roj::ActiveAnimation& anim, size_t node) {
        if (anim.boneWeights.empty())
            return 1.0f;
        return node < anim.boneWeights.size() ? anim.boneWeights[node] : 0.0f;
    }

    const roj::AnimationClip* clipOf(const entt::registry& reg, entt::entity clip) {
        return reg.valid(clip) ? reg.try_get<roj::AnimationClip>(clip) : nullptr;
    }

    roj::ActiveAnimation makeActive(entt::entity clip, const roj::AnimationClip& data, const roj::AnimationPlayDesc& desc) {
        roj::ActiveAnimation active;
        active.clip = clip;
        active.time = std::clamp(desc.phase, 0.0f, 1.0f) * data.duration;
        active.speed = desc.speed;
        active.loop = desc.loop;
        active.playing = true;
        active.weight = desc.weight;
        active.boneWeights = desc.boneWeights;
        active.meshSpaceRotation = desc.meshSpaceRotation;
        return active;
    }

    void setLocalPose(entt::registry& reg, entt::entity entity, const roj::NodePose& pose) {
        if (!reg.valid(entity)) return;
        reg.patch<roj::Transform>(entity, [&](roj::Transform& transform) {
            transform.position = pose.position;
            transform.rotation = pose.rotation;
            transform.scale = pose.scale;
            });
    }

    bool resetsNode(const roj::Rig& rig, size_t node, bool resetUndriven) {
        return resetUndriven && node > 0 && node < rig.rest.size();
    }

    roj::NodePose resolvePose(const entt::registry& reg, const roj::Rig& rig, size_t node, const PoseAccum& acc, bool reset) {
        roj::NodePose pose;
        if (reset) {
            pose = rig.rest[node];
        }
        else {
            const roj::Transform& current = reg.get<roj::Transform>(rig.nodes[node]);
            pose = { current.position, current.rotation, current.scale };
        }
        if (acc.positionWeight > 0.0f) pose.position = acc.position / acc.positionWeight;
        if (acc.rotationWeight > 0.0f) pose.rotation = glm::normalize(acc.rotation);
        if (acc.scaleWeight > 0.0f)    pose.scale = acc.scale / acc.scaleWeight;
        return pose;
    }

    void accumulateLocal(const entt::registry& reg, const entt::dense_map<entt::entity, roj::ActiveAnimation>& animations, std::vector<PoseAccum>& accum) {
        for (const auto& [entity, anim] : animations) {
            const roj::AnimationClip* clip = clipOf(reg, entity);
            if (!clip || !(anim.weight > 0.0f))
                continue;
            for (const roj::AnimationChannel& channel : clip->channels) {
                if (channel.node >= accum.size())
                    continue;
                const float weight = anim.weight * maskWeight(anim, channel.node);
                if (weight > 0.0f)
                    accumulate(accum[channel.node], channel, anim.time, weight, !anim.meshSpaceRotation);
            }
        }
    }

    void accumulateMeshSpaceRotation(const entt::registry& reg, const roj::Rig& rig, const entt::dense_map<entt::entity, roj::ActiveAnimation>& animations,
        bool resetUndriven, std::vector<PoseAccum>& accum) {
        const size_t nodeCount = rig.nodes.size();

        std::vector<MeshSpaceInput> inputs;
        for (const auto& [_, anim] : animations) {
            const roj::AnimationClip* clip = clipOf(reg, anim.clip);
            if (!anim.meshSpaceRotation || !clip || !(anim.weight > 0.0f))
                continue;
            inputs.push_back({ &anim, std::vector<const roj::AnimationChannel*>(nodeCount, nullptr), std::vector<glm::quat>(nodeCount) });
            for (const roj::AnimationChannel& channel : clip->channels)
                if (channel.node < nodeCount)
                    inputs.back().channel[channel.node] = &channel;     // kept even where the mask is 0: ancestors still shape the clip's own pose
        }
        if (inputs.empty())
            return;

        const glm::quat identity(1.0f, 0.0f, 0.0f, 0.0f);
        std::vector<glm::quat> finalMeshRotations(nodeCount);     // final mesh rotation of every node visited so far

        for (size_t i = 0; i < nodeCount; i++) {
            const size_t parent = rig.parents[i];
            const bool hasParent = parent != entt::null;
            const glm::quat parentMesh = hasParent ? finalMeshRotations[parent] : identity;
            const glm::quat parentInverse = glm::inverse(parentMesh);
            PoseAccum& acc = accum[i];

            for (MeshSpaceInput& input : inputs) {
                if (!hasRotationTrack(input, i)) continue;
                const glm::quat parentOwn = hasParent ? input.clipMeshRotation[parent] : identity;
                input.clipMeshRotation[i] = parentOwn * sampleValue(input.channel[i]->rotation, input.anim->time);
                const float weight = input.anim->weight * maskWeight(*input.anim, i);
                if (weight > 0.0f)
                    accumulateRotation(acc, parentInverse * input.clipMeshRotation[i], weight);
            }

            const entt::entity entity = rig.nodes[i];
            const glm::quat local = reg.valid(entity)
                ? resolvePose(reg, rig, i, acc, resetsNode(rig, i, resetUndriven)).rotation
                : identity;
            
            finalMeshRotations[i] = parentMesh * local;
            for (MeshSpaceInput& input : inputs) {
                if (!hasParent)
                    input.clipMeshRotation[i] = finalMeshRotations[i];
                else if (!hasRotationTrack(input, i))
                    input.clipMeshRotation[i] = input.clipMeshRotation[parent] * local;
            }
        }
    }

    void writePose(entt::registry& reg, const roj::Rig& rig, const std::vector<PoseAccum>& accum, bool resetUndriven) {
        for (size_t i = 0; i < rig.nodes.size(); i++) {
            const PoseAccum& acc = accum[i];
            const bool driven = acc.positionWeight > 0.0f || acc.rotationWeight > 0.0f || acc.scaleWeight > 0.0f;
            const bool reset = resetsNode(rig, i, resetUndriven);
            const entt::entity entity = rig.nodes[i];
            if ((driven || reset) && reg.valid(entity))
                setLocalPose(reg, entity, resolvePose(reg, rig, i, acc, reset));
        }
    }

    void applyBlend(entt::registry& reg, const roj::Rig& rig, const entt::dense_map<entt::entity, roj::ActiveAnimation>& animations, bool resetUndriven) {
        std::vector<PoseAccum> accum(rig.nodes.size());
        accumulateLocal(reg, animations, accum);
        accumulateMeshSpaceRotation(reg, rig, animations, resetUndriven, accum);
        writePose(reg, rig, accum, resetUndriven);
    }

    void updateTransitions(entt::registry& reg, const roj::Rig&, roj::AnimationPlayer& player, float dt) {
		auto& animations = player.animations;
        for (auto&& [layer, transition] : player.transitions) {
            float remainingWeight = 1.0f;

            for (auto it = transition.fades.begin(); it != transition.fades.end();) {
                
				it->weight = std::max(0.0f, it->weight - it->rate * dt);
                if (!animations.contains(it->clip)) {
                    it = transition.fades.erase(it);
                    continue;
                }
				roj::ActiveAnimation& anim = animations.at(it->clip);
				anim.weight = it->weight;
				remainingWeight -= it->weight;
				if (it->weight <= 0.0f) {
                    animations.erase(it->clip);
					it = transition.fades.erase(it);
				}
				else {
					++it;
				}
            }
			if (transition.currentClip != entt::null && player.animations.contains(transition.currentClip)) {
				roj::ActiveAnimation& anim = player.animations.at(transition.currentClip);
                anim.weight = std::max(0.0f, remainingWeight);
			}
        }
    }
    void restoreRestPose(entt::registry& reg, const roj::Rig& rig) { applyBlend(reg, rig, {}, true); }

    glm::mat4 globalMatrixOf(const entt::registry& reg, entt::entity entity) {
        const auto* global = reg.try_get<roj::Transform::GlobalMatrix>(entity);
        return global ? glm::mat4(*global) : glm::mat4(1.0f);
    }

    template <typename Registry>
    auto* playerOf(Registry& reg, entt::entity rigEntity) {
        return reg.valid(rigEntity) ? reg.template try_get<roj::AnimationPlayer>(rigEntity) : nullptr;
    }

    bool isInSubtree(const entt::registry& reg, entt::entity entity, entt::entity root) {
        if (entity == root)
            return true;
        const auto* node = reg.try_get<roj::Transform::Node>(entity);
        const auto* rootNode = reg.try_get<roj::Transform::Node>(root);
        if (!node || !rootNode || node->lineage != rootNode->lineage || node->depth <= rootNode->depth)
            return false;

        entt::entity ancestor = entity;
        for (auto steps = node->depth - rootNode->depth; steps > 0; --steps) {
            const auto* up = reg.try_get<roj::Transform::Node>(ancestor);
            if (!up)
                return false;
            ancestor = up->source;
        }
        return ancestor == root;
    }

} // namespace

namespace roj {

    Rig makeRig(const entt::registry& reg, std::vector<entt::entity> nodes, std::vector<entt::id_type> parents, std::vector<std::string> names, std::vector<RigJoint> joints) {
        Rig rig;
        rig.rest.reserve(nodes.size());
        for (const entt::entity entity : nodes) {
            const Transform& transform = reg.get<Transform>(entity);
            rig.rest.push_back({ transform.position, transform.rotation, transform.scale });
        }
        rig.parents = std::move(parents);
        rig.nodes = std::move(nodes);
        rig.names = std::move(names);
        rig.joints = std::move(joints);
        return rig;
    }

    size_t rigFindNode(const Rig& rig, std::string_view name) {
        for (size_t i = 0; i < rig.names.size(); i++)
            if (rig.names[i] == name)
                return i;
        return entt::null;
    }

    entt::entity animationFindClip(const entt::registry& reg, std::string_view name) {
        for (const auto [entity, clip] : reg.view<const AnimationClip>().each())
            if (clip.name == name)
                return entity;
        return entt::null;
    }

    bool animationPlay(entt::registry& reg, entt::entity rigEntity, entt::entity clip, const AnimationPlayDesc& desc) {
        if (!reg.valid(rigEntity))
            return false;
        const Rig* rig = reg.try_get<Rig>(rigEntity);
        const AnimationClip* data = clipOf(reg, clip);
        if (!rig || !data)
            return false;

        restoreRestPose(reg, *rig);
        AnimationPlayer& player = reg.get_or_emplace<AnimationPlayer>(rigEntity);
        player.transitions.clear();
        player.animations.clear();
        player.animations.insert_or_assign(clip, makeActive(clip, *data, desc));
        return true;
    }

    bool animationBlend(entt::registry& reg, entt::entity rigEntity, entt::entity clip, const AnimationPlayDesc& desc) {
        if (!reg.valid(rigEntity) || !reg.all_of<Rig>(rigEntity))
            return false;
        const AnimationClip* data = clipOf(reg, clip);
        if (!data)
            return false;

        AnimationPlayer& player = reg.get_or_emplace<AnimationPlayer>(rigEntity);
        ActiveAnimation started = makeActive(clip, *data, desc);
		player.animations.insert_or_assign(clip, std::move(started));
        return true;
    }

    bool animationTransition(entt::registry& reg, entt::entity rigEntity, entt::entity newClip,
        entt::id_type layer, const AnimationPlayDesc& desc) {
        constexpr float duration = 0.2f;
        if (!reg.valid(rigEntity) || !reg.all_of<Rig>(rigEntity)) return false;

        AnimationPlayer& player = reg.get_or_emplace<AnimationPlayer>(rigEntity);
        AnimationTransition& t = player.transitions[layer];

        if (t.currentClip == newClip && player.animations.contains(newClip)) return true;

        // The clip we're leaving fades out from whatever weight it has right now.
        if (t.currentClip != entt::null) {
            if (auto it = player.animations.find(t.currentClip); it != player.animations.end())
                t.fades.push_back({ t.currentClip, layer, it->second.weight, 1.0f / duration });
        }

        // If newClip was still fading out from an earlier switch, cancel that fade; it resumes from its current weight.
        std::erase_if(t.fades, [&](const AnimationFade& f) { return f.clip == newClip; });
        t.currentClip = newClip;

        if (player.animations.contains(newClip)) return true;

        AnimationPlayDesc start = desc;
        start.weight = 0.0f;                       // updateTransitions ramps it up
        return animationBlend(reg, rigEntity, newClip, start);
    }

    ActiveAnimation* animationFind(entt::registry& reg, entt::entity rig, entt::entity clip) {
        AnimationPlayer* p = playerOf(reg, rig);
        if (!p) return nullptr;
        if (clip == entt::null) return p->animations.empty() ? nullptr : &p->animations.begin()->second;
        auto it = p->animations.find(clip);
        return it == p->animations.end() ? nullptr : &it->second;
    }

    const ActiveAnimation* animationFind(const entt::registry& reg, entt::entity rig, entt::entity clip) {
        const AnimationPlayer* p = playerOf(reg, rig);
        if (!p) return nullptr;
        if (clip == entt::null) return p->animations.empty() ? nullptr : &p->animations.begin()->second;
        auto it = p->animations.find(clip);
        return it == p->animations.end() ? nullptr : &it->second;
    }

    std::vector<float> animationMask(const entt::registry& reg, entt::entity rigEntity,
        std::initializer_list<std::string_view> roots, float inside, float outside) {
        const Rig* rig = reg.valid(rigEntity) ? reg.try_get<Rig>(rigEntity) : nullptr;
        if (!rig)
            return {};

        std::vector<float> mask(rig->nodes.size(), outside);
        for (const std::string_view name : roots) {
            const size_t root = rigFindNode(*rig, name);
            if (root >= rig->nodes.size())
                continue;
            for (size_t i = 0; i < mask.size(); i++)
                if (isInSubtree(reg, rig->nodes[i], rig->nodes[root]))
                    mask[i] = inside;
        }
        return mask;
    }

    std::vector<float> animationMask(const entt::registry& reg, entt::entity rigEntity, std::string_view root, float inside, float outside) {
        return animationMask(reg, rigEntity, { root }, inside, outside);
    }

    void animationUpdate(entt::registry& reg, float dt) {
        reg.view<AnimationPlayer, Rig>().each([&](AnimationPlayer& player, const Rig& rig) {
            bool advanced = false;
            for (auto&& [_, anim] : player.animations) {
                if (!anim.playing)
                    continue;
                const AnimationClip* clip = clipOf(reg, anim.clip);
                if (!clip) continue;
                anim.time = wrapTime(anim.time + dt * anim.speed, clip->duration, anim.loop, anim.playing);
                advanced = true;
            }
            if (advanced) {
                updateTransitions(reg, rig, player, dt);
                applyBlend(reg, rig, player.animations, false);
            }
        });
    }

    void skinUpdate(entt::registry& reg) {
        reg.view<SkinPalette>().each([&](entt::entity entity, SkinPalette& skin) {
            if (!reg.valid(skin.rig))
                return;
            const Rig* rig = reg.try_get<Rig>(skin.rig);
            if (!rig)
                return;

            const glm::mat4 meshFromWorld = glm::inverse(globalMatrixOf(reg, entity));

            skin.matrices.resize(rig->joints.size());
            for (size_t j = 0; j < rig->joints.size(); j++) {
                const RigJoint& joint = rig->joints[j];
                const glm::mat4 jointWorld = globalMatrixOf(reg, rig->nodes[joint.node]);
                skin.matrices[j] = meshFromWorld * jointWorld * joint.inverseBind;
            }
            });
    }

} // namespace roj