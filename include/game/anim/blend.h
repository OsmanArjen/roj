#pragma once

// Weight fading and direction blending. Pure math.

#include <array>
#include <cmath>

#include <glm/glm.hpp>

namespace game::anim {

    inline constexpr float kBlendThreshold = 0.01f;  // fade-ins start here, fade-outs end below it

    // The fraction of its weight that something fading out keeps this frame.
    // The floor avoids 0 / 0 after a very long hitch.
    inline float blendKeep(float rate, float frames) {
        return glm::max(std::pow(rate, frames), 1e-6f);
    }

    inline float fadedIn(float weight, float keep) {
        return glm::clamp(weight / keep, kBlendThreshold, 1.0f);
    }

    // Returns exactly 0 once the weight drops below the threshold.
    inline float fadedOut(float weight, float keep) {
        const float faded = weight * keep;
        return faded < kBlendThreshold ? 0.0f : faded;
    }

    // One step toward `desired` (> 0), geometric in both directions.
    inline float approachWeight(float weight, float desired, float keep) {
        if (weight < desired) return glm::min(weight / keep, desired);
        return glm::max(weight * keep, desired);
    }

    // Shares of { forward, back, left, right } for a move direction (+X right, +Y forward).
    // They add up to 1; a 45-degree diagonal is an even mix of two.
    inline std::array<float, 4> walkBlendWeights(const glm::vec2& localVelocity, float deadzone) {
        std::array<float, 4> weights{ 1.0f, 0.0f, 0.0f, 0.0f };
        const float speed = glm::length(localVelocity);
        if (speed <= 1e-4f) return weights;

        const glm::vec2 dir = localVelocity / speed;
        const glm::vec2 share = dir / (std::abs(dir.x) + std::abs(dir.y));
        weights = { glm::max(share.y, 0.0f), glm::max(-share.y, 0.0f),
                    glm::max(-share.x, 0.0f), glm::max(share.x, 0.0f) };

        deadzone = glm::clamp(deadzone, 0.0f, 0.49f);  // 0.5 or more could remove everything
        float total = 0.0f;
        for (float& w : weights) {
            w = glm::max(w - deadzone, 0.0f);
            total += w;
        }
        for (float& w : weights) w /= glm::max(total, 1e-4f);
        return weights;
    }

}  // namespace game::anim