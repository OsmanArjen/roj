#include <animation/animation.h>
#include <entity/transform.h>

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <unordered_map>
#include <optional>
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

    struct PoseEntry {
        entt::id_type node = entt::null;     // graph node that produced this entry
        glm::vec3 position{ 0.0f };
        glm::quat rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
        glm::vec3 scale{ 0.0f };
        float positionWeight = 0.0f;
        float rotationWeight = 0.0f;
        float scaleWeight = 0.0f;

        bool any() const { return positionWeight > 0.0f || rotationWeight > 0.0f || scaleWeight > 0.0f; }
    };

    struct NodePoseStack {
        std::vector<PoseEntry> entries;
    };


    void accumulate(NodePoseStack& stack, entt::id_type graphNode,
        const roj::AnimationChannel& channel, float time, float weight) {
        PoseEntry acc;
        acc.node = graphNode;
        if (!channel.position.times.empty()) {
            acc.position = sampleValue(channel.position, time);
            acc.positionWeight = weight;
        }
        if (!channel.rotation.times.empty()) {
            acc.rotation = sampleValue(channel.rotation, time);
            acc.rotationWeight = weight;
        }
        if (!channel.scale.times.empty()) {
            acc.scale = sampleValue(channel.scale, time);
            acc.scaleWeight = weight;
        }
        stack.entries.push_back(acc);
    }

    void stampWeight(PoseEntry& e, float weight) {
        if (e.positionWeight > 0.0f) e.positionWeight = weight;
        if (e.rotationWeight > 0.0f) e.rotationWeight = weight;
        if (e.scaleWeight > 0.0f) e.scaleWeight = weight;
    }

    // Running weighted average: after the call `value` is the average of everything folded in so far.
    template <typename T>
    void blendValue(T& value, float& weight, const T& other, float otherWeight) {
        if (!(otherWeight > 0.0f))
            return;
        if (!(weight > 0.0f)) {
            value = other;
            weight = otherWeight;
            return;
        }
        weight += otherWeight;
        value = interpolate(value, other, otherWeight / weight);
    }

    void blendInto(PoseEntry& acc, const PoseEntry& entry) {
        blendValue(acc.position, acc.positionWeight, entry.position, entry.positionWeight);
        blendValue(acc.rotation, acc.rotationWeight, entry.rotation, entry.rotationWeight);
        blendValue(acc.scale, acc.scaleWeight, entry.scale, entry.scaleWeight);
    }

    // Additive: position/scale are summed, rotations are composed as `delta * accumulated` (the delta lives in the
    // parent's frame). The weights only mark "present" here; pushResult stamps the node weight afterwards.
    void addInto(PoseEntry& acc, const PoseEntry& entry) {
        static const glm::quat identity(1.0f, 0.0f, 0.0f, 0.0f);
        if (entry.positionWeight > 0.0f) {
            acc.position += entry.position * entry.positionWeight;
            acc.positionWeight = 1.0f;
        }
        if (entry.rotationWeight > 0.0f) {
            acc.rotation = interpolate(identity, entry.rotation, entry.rotationWeight) * acc.rotation;
            acc.rotationWeight = 1.0f;
        }
        if (entry.scaleWeight > 0.0f) {
            acc.scale += entry.scale * entry.scaleWeight;
            acc.scaleWeight = 1.0f;
        }
    }

    const roj::AnimationClip* clipOf(const entt::registry& reg, entt::entity clip) {
        return reg.valid(clip) ? reg.try_get<roj::AnimationClip>(clip) : nullptr;
    }

    glm::mat4 globalMatrixOf(const entt::registry& reg, entt::entity entity) {
        const auto* global = reg.try_get<roj::Transform::GlobalMatrix>(entity);
        return global ? glm::mat4(*global) : glm::mat4(1.0f);
    }

} // namespace

namespace roj {

    Rig makeRig(const entt::registry& reg, std::vector<entt::entity> nodes, std::vector<entt::id_type> parents, std::vector<std::string> names, std::vector<SkinJoint> skinJoints) {
        Rig rig;
        rig.rest.reserve(nodes.size());
        for (const entt::entity entity : nodes) {
            const Transform& transform = reg.get<Transform>(entity);
            rig.rest.push_back({ transform.position, transform.rotation, transform.scale });
        }
        rig.parents = std::move(parents);
        rig.nodes = std::move(nodes);
        rig.names = std::move(names);
        rig.skinJoints = std::move(skinJoints);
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
    void animationUpdate(entt::registry& reg, float dt) {

        reg.view<AnimationPlayer, Rig>().each([&](AnimationPlayer& player, const Rig& rig) {
            auto& bgraph = player.basegraph;
            auto& tgraph = player.threadedgraph;
            for (auto&& [c, anim] : player.animations) {
                if (!anim.playing)
                    continue;
                const AnimationClip* clip = clipOf(reg, bgraph.tryGet(c)->clip);
                if (!clip) continue;
                anim.time = wrapTime(anim.time + dt * anim.speed, clip->duration, anim.loop, anim.playing);
            }

            const auto& order = tgraph.postorder();
            if (order.empty())
                return;

            std::vector<NodePoseStack> accum(rig.nodes.size());
            for (const entt::id_type n : order) {
                const AnimationGraphNode* node = bgraph.tryGet(n);

                if (node->type == AnimationNodeType::Clip) {
                    const auto it = player.animations.find(n);
                    if (it == player.animations.end()) continue;
                    const ActiveAnimation& active = it->second;
                    const AnimationClip* clip = clipOf(reg, node->clip);
                    if (!clip) continue;
                    for (const auto& channel : clip->channels) {
                        if (channel.node >= accum.size()) continue;
                        if (tgraph.masksOut(n, bgraph.targetMask(channel.node))) continue; // mask check
                        accumulate(accum[channel.node], n, channel, active.time, node->weight * active.weight);
                    }
                    continue;
                }

                const bool additive = node->type == AnimationNodeType::Add;
                for (size_t i = 0; i < accum.size(); ++i) {
                    auto& entries = accum[i].entries;
                    PoseEntry out;
                    bool first = true;
                    for (const entt::id_type child : tgraph.children(n)) {
                        const bool isBase = std::exchange(first, false);
                        // Must be `if`, not `while`: a shared child can sit on the stack twice in a row.
                        if (entries.empty() || entries.back().node != child) continue;
                        const PoseEntry in = entries.back();
                        entries.pop_back();
                        if (additive && !isBase) addInto(out, in);
                        else blendInto(out, in); // all weights in `out` start at 0, so the base is copied
                    }
                    if (!out.any()) continue;
                    out.node = n;
                    stampWeight(out, node->weight);
                    entries.push_back(out);
                }
            }

            const entt::id_type root = order.back();
            for (size_t i = 0; i < rig.nodes.size(); ++i) {
                const auto& entries = accum[i].entries;
                if (entries.empty() || entries.back().node != root || !entries.back().any()) continue;
                if (!reg.valid(rig.nodes[i])) continue;
                const PoseEntry& pose = entries.back();
                const NodePose& rest = rig.rest[i];
                reg.patch<roj::Transform>(rig.nodes[i], [&](roj::Transform& t) {
                    t.position = pose.positionWeight > 0.0f ? pose.position : rest.position;
                    t.rotation = pose.rotationWeight > 0.0f ? pose.rotation : rest.rotation;
                    t.scale = pose.scaleWeight > 0.0f ? pose.scale : rest.scale;
                    });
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

            skin.matrices.resize(rig->skinJoints.size());
            for (size_t j = 0; j < rig->skinJoints.size(); j++) {
                const SkinJoint& joint = rig->skinJoints[j];
                const glm::mat4 jointWorld = globalMatrixOf(reg, rig->nodes[joint.node]);
                skin.matrices[j] = meshFromWorld * jointWorld * joint.inverseBind;
            }
            });
    }

} // namespace roj