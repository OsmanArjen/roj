// The pose math. Rotations are blended with normalized lerp: cheaper than slerp, and independent of the order in which
// several poses are added together.
#include "pose.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <type_traits>

namespace {

    using namespace roj;

    const glm::quat identityRotation(1.0f, 0.0f, 0.0f, 0.0f);

    glm::quat nlerp(const glm::quat& a, glm::quat b, float t) {
        if (glm::dot(a, b) < 0.0f)
            b = -b;  // q and -q are the same rotation; take the one on the near side
        return glm::normalize(a * (1.0f - t) + b * t);
    }

    // Component-wise a / b that treats a zero reference as "no change".
    glm::vec3 ratio(const glm::vec3& a, const glm::vec3& b) {
        return { b.x != 0.0f ? a.x / b.x : 1.0f, b.y != 0.0f ? a.y / b.y : 1.0f, b.z != 0.0f ? a.z / b.z : 1.0f };
    }

    std::uint32_t parentOf(const Rig& rig, std::uint32_t bone) {
        if (bone >= rig.parents.size() || rig.parents[bone] >= bone)
            return animationInvalid;
        return static_cast<std::uint32_t>(rig.parents[bone]);
    }

    // The value of a track at `time`: binary search for the surrounding keys, then interpolate. Times are an array of
    // their own, so the search reads nothing but times.
    template <typename T>
    T sampleTrack(const AnimationTrack<T>& track, float time) {
        const std::vector<float>& times = track.times;
        if (time <= times.front()) return track.values.front();
        if (time >= times.back())  return track.values.back();
        const std::size_t to = static_cast<std::size_t>(std::upper_bound(times.begin(), times.end(), time) - times.begin());
        const std::size_t from = to - 1;
        const float t = (time - times[from]) / (times[to] - times[from]);  // times[from] <= time < times[to]
        if constexpr (std::is_same_v<T, glm::quat>)
            return glm::normalize(glm::slerp(track.values[from], track.values[to], t));
        else
            return glm::mix(track.values[from], track.values[to], t);
    }

} // namespace

namespace roj {

    // -------------------------------------------------------------------------------------------------------------
    // Finding and filling buffers

    PoseView poseAt(AnimationPoseBuffers& poses, std::uint32_t slot) {
        const std::size_t offset = static_cast<std::size_t>(slot) * poses.boneCount;
        return { poses.translations.data() + offset, poses.rotations.data() + offset, poses.scales.data() + offset, poses.boneCount };
    }

    PoseView poseAt(const AnimationPoseBuffers& poses, std::uint32_t slot) {
        const std::size_t offset = static_cast<std::size_t>(slot) * poses.boneCount;
        return { poses.translations.data() + offset, poses.rotations.data() + offset, poses.scales.data() + offset, poses.boneCount };
    }

    void poseCopy(const PoseView& output, const AnimationPose& input) {
        std::copy(input.translation, input.translation + output.count, output.translation);
        std::copy(input.rotation, input.rotation + output.count, output.rotation);
        std::copy(input.scale, input.scale + output.count, output.scale);
    }

    void poseSetRest(const PoseView& output, const Rig& rig) {
        for (std::uint32_t bone = 0; bone < output.count; ++bone) {
            const bool known = bone < rig.rest.size();
            output.translation[bone] = known ? rig.rest[bone].position : glm::vec3(0.0f);
            output.rotation[bone] = known ? rig.rest[bone].rotation : identityRotation;
            output.scale[bone] = known ? rig.rest[bone].scale : glm::vec3(1.0f);
        }
    }

    void poseSetIdentity(const PoseView& output) {
        std::fill(output.translation, output.translation + output.count, glm::vec3(0.0f));
        std::fill(output.rotation, output.rotation + output.count, identityRotation);
        std::fill(output.scale, output.scale + output.count, glm::vec3(1.0f));
    }

    // -------------------------------------------------------------------------------------------------------------
    // Sampling

    void poseSampleClip(const PoseView& output, const Rig& rig, const AnimationClip& clip, float time) {
        poseSetRest(output, rig);
        for (const AnimationChannel& channel : clip.channels) {
            if (channel.node >= output.count)
                continue;
            if (!channel.position.times.empty()) output.translation[channel.node] = sampleTrack(channel.position, time);
            if (!channel.rotation.times.empty()) output.rotation[channel.node] = sampleTrack(channel.rotation, time);
            if (!channel.scale.times.empty())    output.scale[channel.node] = sampleTrack(channel.scale, time);
        }
    }

    void poseSampleClipAdditive(const PoseView& output, const AnimationClip& clip, float time) {
        poseSetIdentity(output);
        for (const AnimationChannel& channel : clip.channels) {
            if (channel.node >= output.count)
                continue;
            if (!channel.position.times.empty())
                output.translation[channel.node] = sampleTrack(channel.position, time) - channel.position.values.front();
            if (!channel.rotation.times.empty())
                output.rotation[channel.node] = glm::normalize(sampleTrack(channel.rotation, time) * glm::inverse(channel.rotation.values.front()));
            if (!channel.scale.times.empty())
                output.scale[channel.node] = ratio(sampleTrack(channel.scale, time), channel.scale.values.front());
        }
    }

    // -------------------------------------------------------------------------------------------------------------
    // Combining

    void poseBlendWeighted(const PoseView& output, const AnimationPoseBuffers& poses, const std::uint32_t* slots,
        const float* weights, std::uint32_t count) {
        if (count == 0)
            return;
        if (count == 1) {
            poseCopy(output, poseAt(poses, slots[0]));
            return;
        }
        float total = 0.0f;
        for (std::uint32_t input = 0; input < count; ++input)
            total += weights[input];

        // One input at a time rather than one bone at a time: each pass reads a single pose from front to back.
        const AnimationPose first = poseAt(poses, slots[0]);
        const float firstWeight = weights[0] / total;
        for (std::uint32_t bone = 0; bone < output.count; ++bone) {
            output.translation[bone] = first.translation[bone] * firstWeight;
            output.rotation[bone] = first.rotation[bone] * firstWeight;
            output.scale[bone] = first.scale[bone] * firstWeight;
        }
        for (std::uint32_t input = 1; input < count; ++input) {
            const AnimationPose pose = poseAt(poses, slots[input]);
            const float weight = weights[input] / total;
            for (std::uint32_t bone = 0; bone < output.count; ++bone) {
                // Flip the rotation onto the side of the running sum, otherwise q and -q (the same rotation) cancel out.
                const float side = glm::dot(output.rotation[bone], pose.rotation[bone]) < 0.0f ? -weight : weight;
                output.translation[bone] += pose.translation[bone] * weight;
                output.rotation[bone] = output.rotation[bone] + pose.rotation[bone] * side;
                output.scale[bone] += pose.scale[bone] * weight;
            }
        }
        for (std::uint32_t bone = 0; bone < output.count; ++bone)
            output.rotation[bone] = glm::normalize(output.rotation[bone]);
    }

    void poseAdditive(const PoseView& output, const AnimationPose& base, const AnimationPose& delta, float amount) {
        const float strength = std::abs(amount);
        for (std::uint32_t bone = 0; bone < output.count; ++bone) {
            const glm::quat rotation = amount < 0.0f ? glm::conjugate(delta.rotation[bone]) : delta.rotation[bone];
            const glm::vec3 scale = amount < 0.0f ? ratio(glm::vec3(1.0f), delta.scale[bone]) : delta.scale[bone];
            output.translation[bone] = base.translation[bone] + delta.translation[bone] * amount;
            output.rotation[bone] = glm::normalize(nlerp(identityRotation, rotation, strength) * base.rotation[bone]);
            output.scale[bone] = base.scale[bone] * glm::mix(glm::vec3(1.0f), scale, strength);
        }
    }

    void poseLayer(const PoseView& output, const AnimationPose& base, const AnimationPose& overlay, float alpha, PoseMask mask) {
        for (std::uint32_t bone = 0; bone < output.count; ++bone) {
            const float t = bone < mask.count ? alpha * mask.weights[bone] : 0.0f;
            output.translation[bone] = glm::mix(base.translation[bone], overlay.translation[bone], t);
            output.rotation[bone] = nlerp(base.rotation[bone], overlay.rotation[bone], t);
            output.scale[bone] = glm::mix(base.scale[bone], overlay.scale[bone], t);
        }
    }

    void poseLayerMeshSpace(const PoseView& output, const AnimationPose& base, const AnimationPose& overlay, float alpha,
        PoseMask mask, const Rig& rig, glm::quat* scratch) {
        // Rotations in the character's space instead of relative to the parent.
        glm::quat* baseModel = scratch;
        glm::quat* overlayModel = baseModel + output.count;
        glm::quat* outputModel = overlayModel + output.count;

        for (std::uint32_t bone = 0; bone < output.count; ++bone) {
            const float t = bone < mask.count ? alpha * mask.weights[bone] : 0.0f;
            output.translation[bone] = glm::mix(base.translation[bone], overlay.translation[bone], t);
            output.scale[bone] = glm::mix(base.scale[bone], overlay.scale[bone], t);

            // parents[bone] < bone, so every parent's model rotation is ready here.
            const std::uint32_t parent = parentOf(rig, bone);
            const bool root = parent == animationInvalid;
            baseModel[bone] = root ? base.rotation[bone] : baseModel[parent] * base.rotation[bone];
            overlayModel[bone] = root ? overlay.rotation[bone] : overlayModel[parent] * overlay.rotation[bone];
            if (t > 0.0f) {
                // Blend the direction the bone faces, then find the local rotation that gives it under this parent.
                outputModel[bone] = nlerp(baseModel[bone], overlayModel[bone], t);
                output.rotation[bone] = root ? outputModel[bone] : glm::normalize(glm::inverse(outputModel[parent]) * outputModel[bone]);
            }
            else {
                output.rotation[bone] = base.rotation[bone];
                outputModel[bone] = root ? output.rotation[bone] : outputModel[parent] * output.rotation[bone];
            }
        }
    }

} // namespace roj::detail
