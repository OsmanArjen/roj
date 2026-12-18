#pragma once

// Small math helpers for aiming: angles, rotations and direction blending. Pure functions with no
// components and no game state, so any module (player, projectile, enemies) can use them.

#include <cmath>

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/gtx/quaternion.hpp>

namespace game {

    // The gun node's forward axis, in the gun node's own space.
    inline const glm::vec3 kGunForward{ 0.0f, 0.0f, 1.0f };

    inline float wrapAngle(float radians) {
        return std::remainder(radians, glm::two_pi<float>());
    }

    // Moves value toward target by at most maxDelta.
    inline float approachFloat(float value, float target, float maxDelta) {
        if (std::abs(target - value) <= maxDelta) return target;
        return value + (target > value ? maxDelta : -maxDelta);
    }

    // Rotates from `from` toward `to` by at most maxAngle radians.
    inline glm::quat rotateTowards(const glm::quat& from, const glm::quat& to, float maxAngle) {
        const float cosHalf = glm::min(std::abs(glm::dot(from, to)), 1.0f);
        const float angle = 2.0f * std::acos(cosHalf);
        if (angle <= maxAngle) return to;
        return glm::normalize(glm::slerp(from, to, maxAngle / angle));
    }

    // False for matrices that can't be used to find a direction: all zero, collapsed or non-finite.
    inline bool isUsableBasis(const glm::mat3& m) {
        const glm::vec3 x = m * glm::vec3(1.0f, 0.0f, 0.0f);
        const glm::vec3 y = m * glm::vec3(0.0f, 1.0f, 0.0f);
        const glm::vec3 z = m * glm::vec3(0.0f, 0.0f, 1.0f);
        for (const glm::vec3& axis : { x, y, z }) {
            const float lengthSq = glm::dot(axis, axis);
            if (!std::isfinite(lengthSq) || lengthSq < 1e-12f) return false;
        }
        // Volume relative to the axis lengths, so a small model scale (0.01) is still accepted.
        const float volume = glm::dot(glm::normalize(x), glm::cross(glm::normalize(y), glm::normalize(z)));
        return std::abs(volume) > 0.5f;
    }

    inline bool isFiniteRotation(const glm::quat& q) {
        return std::isfinite(q.w) && std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z);
    }

    // Tilts dir upward by `radians` (about the horizontal axis across it). Used for the recoil kick.
    inline glm::vec3 pitchedUp(const glm::vec3& dir, float radians) {
        if (radians <= 0.0f) return dir;
        const glm::vec3 axis = glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), dir);
        const float lengthSq = glm::dot(axis, axis);
        if (lengthSq < 1e-6f) return dir;   // straight up or down: no horizontal axis
        // A positive angle about up x dir tips dir downward, hence the minus.
        return glm::normalize(glm::angleAxis(-radians, axis * (1.0f / std::sqrt(lengthSq))) * dir);
    }

    // Turns dir about the world up axis by `radians`, in the same sense as camera.yaw. Used for the
    // sideways recoil kick.
    inline glm::vec3 yawedBy(const glm::vec3& dir, float radians) {
        if (radians == 0.0f) return dir;
        return glm::normalize(glm::angleAxis(radians, glm::vec3(0.0f, 1.0f, 0.0f)) * dir);
    }

    // Turns `dir` toward `target` as seen from `origin`: weight 0 = unchanged, 1 = straight at it.
    // The spine aim and the launcher both use this, so the gun and the shot can't disagree.
    inline glm::vec3 aimTowardPoint(const glm::vec3& dir, const glm::vec3& origin,
        const glm::vec3& target, float weight) {
        if (weight <= 0.0f) return dir;
        const glm::vec3 toPoint = target - origin;
        const float distSq = glm::dot(toPoint, toPoint);
        if (distSq <= 1e-4f) return dir;
        const glm::vec3 blended = glm::mix(dir, toPoint * (1.0f / std::sqrt(distSq)), weight);
        return glm::dot(blended, blended) > 1e-6f ? glm::normalize(blended) : dir;
    }

}  // namespace game
