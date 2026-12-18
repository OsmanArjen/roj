#pragma once

// Player gameplay: the procedural part of the animation. Turns the body toward where the camera
// looks and bends the spine so the gun points at the target. The math helpers are in aim_math.h.

#include <cmath>

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/gtx/quaternion.hpp>
#include <entity/transform.h>

#include <game/aim_math.h>
#include <game/player_animator.h>
#include <game/player_components.h>

namespace game {

    // ---- Tuning -------------------------------------------------------------------------------

    // Procedural tuning. "Per frame" values are for 60 FPS and get scaled by dt.
    inline const float kStationaryTurnThreshold = glm::radians(45.0f);
    inline constexpr float kStationaryTurnLerp = 0.05f;                    // per frame
    inline constexpr float kSpineAimMaxAngle = 0.1f;                       // radians per frame
    inline constexpr float kSpineIntoSprintMaxAngle = 0.01f;               // radians per frame
    // How far the spine target is biased back to its neutral pose, so the character doesn't hunch
    // sideways to aim. The gun can rest up to this many radians off target; 0 aims exactly.
    inline constexpr float kSpineUpwardsPull = 0.1f;

    // Aiming (the toggle is PlayerInputConfig in player_input.h, the move speed is LocomotionSpec in
    // locomotion.h, the range is PlayerCameraConfig in player_camera.h).
    inline const float kAimTurnThreshold = glm::radians(4.0f);  // standing still: legs follow the look direction closely
    inline constexpr float kAimTurnLerp = 0.25f;                // per frame, body turn rate while aiming
    inline constexpr float kSpineAimingMaxAngle = 0.25f;        // radians per frame, spine catches up faster while aiming

    // Spine re-aim while the sprint pose is fading out: none while the sprint node weighs at
    // least this much, then capped until the sprint pose is gone.
    inline constexpr float kSpineReaimHoldWeight = 0.25f;
    inline constexpr float kSpineSprintFadeMaxAngle = 0.05f;               // radians per frame
    inline constexpr float kFireReaimHoldWeight = 0.05f;   // like kSpineReaimHoldWeight, while firing

    // ---- Body turn and spine aim --------------------------------------------------------------

    // Turns the legs. Standing still, they stay planted until the player looks too far to one
    // side and then step round; otherwise they follow the look direction.
    inline void playerUpdateBodyYaw(BodyFacing& body, const PlayerAnimationInput& input, float frames) {
        const bool stationary = !input.isMoving && input.isGrounded && !input.isSprinting;
        // While aiming or firing the legs stay close to the look direction instead of waiting for 45 degrees.
        const float threshold = glm::mix(kStationaryTurnThreshold, kAimTurnThreshold, input.stanceWeight);
        const float turnLerp = glm::mix(kStationaryTurnLerp, kAimTurnLerp, input.stanceWeight);

        if (stationary) {
            // Measured from the target, so a fast mouse flick can't make the target overshoot.
            const float offset = wrapAngle(input.lookYaw - body.targetYaw);
            if (offset > threshold)
                body.targetYaw = wrapAngle(body.targetYaw + threshold);
            else if (offset < -threshold)
                body.targetYaw = wrapAngle(body.targetYaw - threshold);
        }
        else {
            body.targetYaw = input.lookYaw;
        }

        const float alpha = 1.0f - std::pow(1.0f - turnLerp, frames);
        const float goal = stationary ? body.targetYaw : input.lookYaw;
        body.yaw = wrapAngle(body.yaw + wrapAngle(goal - body.yaw) * alpha);
    }

    // Bends the spine so the gun points along aimDirection, or lets the sprint clip take over.
    // While aiming or firing, the target blends toward the crosshair point: the gun sits beside the
    // camera, so pointing it parallel to the camera would miss the crosshair by that offset.
    // `muzzle` is the node whose forward axis is aimed (Muzzle::node).
    // Reads last frame's global matrices, so it closes in on the target over a few frames.
    // sprintWeight is the sprint node's weight: re-aiming waits while that pose still moves the gun.
    // Returns how far the gun is from the direction it is being aimed in (radians), or a negative
    // value while that isn't known (sprinting, or the rig has no matrices yet). Without a spine
    // target or muzzle there is nothing to wait for, so it returns 0.
    inline float playerAimSpine(entt::registry& reg, const PlayerAnimator& animator, entt::entity muzzle,
        const PlayerAnimationInput& input, float sprintWeight, float frames) {
        if (animator.spineTarget == entt::null || muzzle == entt::null) return 0.0f;

        const glm::quat neutral(1.0f, 0.0f, 0.0f, 0.0f);
        glm::quat current = reg.get<roj::Transform>(animator.spineTarget).rotation;
        if (!isFiniteRotation(current)) current = neutral;
        glm::quat next = current;
        float aimError = -1.0f;

        if (input.isSprinting) {
            next = rotateTowards(current, neutral, kSpineIntoSprintMaxAngle * frames);
        }
        else {
            const auto* spineGlobal = reg.try_get<roj::Transform::GlobalMatrix>(animator.spineTarget);
            const auto* gunGlobal = reg.try_get<roj::Transform::GlobalMatrix>(muzzle);
            if (!spineGlobal || !gunGlobal) return -1.0f;

            // Not computed yet on the frame the spine target is inserted.
            const glm::mat3 spineBasis(*spineGlobal);
            const glm::mat3 gunBasis(*gunGlobal);
            if (!isUsableBasis(spineBasis) || !isUsableBasis(gunBasis)) return -1.0f;

            const glm::vec3 gunForward = glm::normalize(gunBasis * kGunForward);

            // The same blend the launcher uses for the shot, so the gun and the shot agree.
            const glm::vec3 gunPosition{glm::mat4(*gunGlobal)[3]};
            glm::vec3 aimDir = aimTowardPoint(input.aimDirection, gunPosition, input.aimPoint, input.stanceWeight);

            // Recoil moves the target up and sideways; the spine follows it quickly, so the kick
            // shows on the gun. Yaw first, so the pitch axis is taken from the turned direction.
            aimDir = pitchedUp(yawedBy(aimDir, input.recoilYaw), input.recoilPitch);
            aimError = std::acos(glm::clamp(glm::dot(gunForward, aimDir), -1.0f, 1.0f));

            // No hunch-correction while aiming or firing: the gun should rest exactly on target.
            const float upwardsPull = glm::mix(kSpineUpwardsPull, 0.0f, input.stanceWeight);
            float aimMaxAngle = glm::mix(kSpineAimMaxAngle, kSpineAimingMaxAngle, input.stanceWeight);
            const float holdWeight = input.firing ? kFireReaimHoldWeight : kSpineReaimHoldWeight;
            if (sprintWeight >= holdWeight)
                aimMaxAngle = 0.0f;
            else if (sprintWeight > 0.0f)
                aimMaxAngle = glm::min(aimMaxAngle, kSpineSprintFadeMaxAngle);

            // Both directions in the spine target's own space, where its rotation is applied.
            const glm::mat3 toLocal = glm::inverse(spineBasis);
            const glm::quat alignment = glm::rotation(
                glm::normalize(toLocal * gunForward),
                glm::normalize(toLocal * aimDir));

            const glm::quat aimed = glm::normalize(current * alignment);
            const glm::quat pulledUp = rotateTowards(aimed, neutral, upwardsPull);
            next = rotateTowards(current, pulledUp, aimMaxAngle * frames);
        }

        if (!isFiniteRotation(next)) next = neutral;
        reg.patch<roj::Transform>(animator.spineTarget, [&](roj::Transform& t) { t.rotation = next; });
        return aimError;
    }

}  // namespace game
