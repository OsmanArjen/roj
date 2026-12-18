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

namespace roj::anim {
    struct PoseView {
        glm::vec3* translation = nullptr;
        glm::quat* rotation = nullptr;
        glm::vec3* scale = nullptr;
        std::uint32_t count = 0;
    };

    struct CPoseView {
        const glm::vec3* translation = nullptr;
        const glm::quat* rotation = nullptr;
        const glm::vec3* scale = nullptr;
        std::uint32_t count = 0;
    };

    // Memory for several poses, as three parallel arrays. Bone b of pose s is at [s * boneCount + b].
    // Sized by the first evaluate, because only then the rig is known.
    struct PoseBuffers {
        std::uint32_t boneCount = 0;
        std::vector<glm::vec3> translations;
        std::vector<glm::quat> rotations;
        std::vector<glm::vec3> scales;
    };
}