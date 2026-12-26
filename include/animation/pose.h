#pragma once
#include "animation.h"
#include <span>
namespace roj::detail {
    struct PoseBuffer {
        struct ConstView {
            const glm::vec3* positions;
            const glm::quat* rotations;
            const glm::vec3* scales;
            uint32_t jointCount = 0;
        };

        struct MutableView {
            glm::vec3* positions;
            glm::quat* rotations;
            glm::vec3* scales;
            uint32_t jointCount = 0;
        };
        //Joint b of pose s is at[s * jointCount + b]
        std::vector<glm::vec3> positions;
        std::vector<glm::quat> rotations;
        std::vector<glm::vec3> scales;
        uint32_t jointCount = 0;
    };

    PoseBuffer::MutableView poseAt(PoseBuffer& poses, std::uint32_t slot);
    PoseBuffer::ConstView poseAt(const PoseBuffer& poses, std::uint32_t slot);

    void poseCopy(const PoseBuffer::MutableView& output, const PoseBuffer::ConstView& input);
    void poseSetRest(const PoseBuffer::MutableView& output, const Rig& rig);
    void poseSetIdentity(const PoseBuffer::MutableView& output);  
    void poseSampleClip(const PoseBuffer::MutableView& output, const Rig& rig, const AnimationClip& clip, float time);
	void poseBlend(const PoseBuffer::MutableView& output, const PoseBuffer& buffer, std::span<const uint32_t> slots, std::span<const float> weights);
    void poseLayer(const PoseBuffer::MutableView& output, const PoseBuffer& buffer, uint32_t baseSlot, uint32_t overlaySlot, std::span<const float> mask, float weight);
}