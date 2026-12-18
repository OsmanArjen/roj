#pragma once

// Player gameplay: the PlayerController component (locomotion state), movement, jumping, and the
// physics / camera access helpers. Nothing here touches animation or shooting.
//
//   player_controller.h  - this file
//   shooter.h            - trigger, stance, recoil: the weapon
//   player_animator.h    - animation graph, state machine, fading
//   player_aim.h         - body yaw, spine aim
//   aim_math.h           - math helpers for the above
//   player.h             - spawn, input, sync and animate passes, and the order they run in

#include <cmath>
#include <cstdint>

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>
#include <app/input.h>
#include <entity/camera.h>
#include <game/tps_camera.h>
#include <physics/jolt.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/RayCast.h>

#include <game/map_spec.h>
#include <game/controls.h>

namespace game {

    struct PlayerController {
        // Tuning, copied from PlayerSpec at spawn.
        float moveSpeed = 0.0f;
        float facingOffset = 0.0f;
        PlayerRigSpec rig;           // clip and bone names the animation code looks up

        // State.
        float bodyYaw = 0.0f;        // radians; where the legs face (same convention as camera yaw)
        float bodyTargetYaw = 0.0f;  // where the legs are turning to while standing still
        glm::vec3 moveDir{ 0.0f };   // camera-relative input direction for this frame (world space)
        bool sprint = false;         // sprint key is held (and nothing stops it: aiming, firing)
        bool aiming = false;         // aim intent: right mouse toggles (or holds, see kAimIsToggle); camera eases toward it
        float aimWeight = 0.0f;      // 0..1 eased aim blend, copied from the camera each frame

        // Jump timing (playerInput / playerMove).
        bool jumpHeld = false;       // jump key is held
        float jumpBuffer = 0.0f;     // seconds left in which a jump press is remembered
        float coyote = 0.0f;         // seconds left in which a jump is still allowed after leaving the ground
        float jumpLockout = 0.0f;    // seconds after a jump during which no new jump or coyote time starts
        bool jumpRising = false;     // a jump we started is still going up (so releasing the key can cut it)
        bool jumpStarted = false;    // playerMove just asked physics to jump; read once by the animation code

        // Set when the animation graph could not be built (see playerBuildAnimator), so it is not retried every frame.
        bool animatorFailed = false;
    };

    // ---- Tuning -------------------------------------------------------------------------------

    // Aiming. Everything here is blended in by the camera's aim weight, so nothing snaps.
    // The body-turn and spine constants for aiming are in player_aim.h; the weapon's are in shooter.h.
    inline constexpr bool kAimIsToggle = true;          // true: right mouse toggles aim; false: aim while right mouse is held
    inline constexpr float kAimMoveSpeedScale = 0.65f;  // walk speed multiplier while aiming (sprint is off)
    inline constexpr float kAimRange = 100.0f;          // how far the crosshair ray looks for a target

    // Sprint. The boost is applied in playerMove. walkRate keeps using the normal moveSpeed.
    inline constexpr float kSprintSpeedScale = 1.6f;       // sprint speed = moveSpeed * this (try 1.5 - 1.7)

    // Jump feel (playerMove). Times in seconds.
    inline constexpr float kJumpBufferTime = 0.12f;        // a press this long before landing still jumps
    inline constexpr float kCoyoteTime = 0.1f;             // a jump still works this long after leaving the ground
    inline constexpr float kJumpLockoutTime = 0.15f;       // after a jump: no second jump, no coyote time (physics may still report ground)
    inline constexpr float kFallGravityScale = 1.6f;       // gravity multiplier while falling; 1 = off
    inline constexpr float kJumpCutFactor = 0.5f;          // upward speed kept when the jump key is released early; 1 = off

    // Horizontal response: seconds to go from standstill to moveSpeed (sprint takes proportionally
    // longer). 0 = instant, which is how it behaved before. Braking is the same maths in reverse, and
    // also applies when the target is slower or points the other way.
    inline constexpr float kGroundAccelTime = 0.08f;
    inline constexpr float kGroundBrakeTime = 0.06f;       // slightly quicker than accelerating
    inline constexpr float kAirAccelTime = 0.30f;          // weaker air control
    inline constexpr float kAirBrakeTime = 0.45f;

    // ---- Physics and camera access ------------------------------------------------------------
    // Kept in one place. Adjust to match physics/jolt.h and entity/camera.h.

    inline bool playerIsGrounded(entt::registry& reg, entt::entity entity) {
        return roj::physicsCharacterGrounded(reg, entity);
    }

    // The velocity after the physics step, so walls and slopes are already accounted for.
    inline glm::vec3 playerVelocity(entt::registry& reg, entt::entity entity) {
        const JPH::Vec3 v = reg.get<roj::PhysicsCharacter>(entity).body->GetLinearVelocity();
        return { v.GetX(), v.GetY(), v.GetZ() };
    }

    // Gravity as a positive number, m/s^2.
    inline float playerGravity(entt::registry& reg) {
        return -reg.ctx().get<roj::PhysicsWorld>().system->GetGravity().GetY();
    }

    // Overwrites the vertical speed (up is positive) and keeps the horizontal speed. Used for the
    // jump cut and the extra fall gravity. This writes to the character's body directly; if jolt.cpp
    // owns vertical motion in another way, do these two things there instead.
    inline void playerSetVerticalVelocity(entt::registry& reg, entt::entity entity, float y) {
        auto& character = reg.get<roj::PhysicsCharacter>(entity);
        const JPH::Vec3 v = character.body->GetLinearVelocity();
        character.body->SetLinearVelocity(JPH::Vec3(v.GetX(), y, v.GetZ()));
    }

    // Camera recoil is a pitch offset on top of mouse look. Check the field name, the unit (degrees
    // here, like camera.yaw) and which sign is up.
    inline void playerAddCameraPitch(roj::Camera& camera, float degrees) {
        camera.pitch += degrees;
    }

    // The sideways part of the camera recoil. Same unit as camera.yaw (degrees).
    inline void playerAddCameraYaw(roj::Camera& camera, float degrees) {
        camera.yaw += degrees;
    }

    // Distance from the feet to static geometry straight below, or negative if none is in range.
    inline float playerGroundDistance(entt::registry& reg, const glm::vec3& feet, float range) {
        constexpr float lift = 0.2f;   // start a little above, in case the feet are touching
        const auto& world = reg.ctx().get<roj::PhysicsWorld>();
        const JPH::RRayCast ray{ JPH::RVec3(feet.x, feet.y + lift, feet.z), JPH::Vec3(0.0f, -(range + lift), 0.0f) };
        JPH::RayCastResult hit;
        if (!world.system->GetNarrowPhaseQuery().CastRay(ray, hit,
            JPH::SpecifiedBroadPhaseLayerFilter(roj::kBroadStatic),
            JPH::SpecifiedObjectLayerFilter(roj::kLayerStatic)))
            return -1.0f;
        return glm::max(hit.mFraction * (range + lift) - lift, 0.0f);
    }

    // ---- Movement -----------------------------------------------------------------------------

    // The one rule for "moving mostly forward". The sprint boost applies it to the input direction
    // (playerMovesForward); the sprint pose applies it to the actual velocity (player.h). Both
    // use this, so the speed boost and the pose can't disagree about what counts as forward.
    inline bool isForwardDirection(float forward, float sideways) {
        return forward > 0.0f && forward + 1e-3f >= std::abs(sideways);
    }

    // True when the input points mostly along the camera's forward axis, so only forward movement
    // gets the sprint boost.
    inline bool playerMovesForward(const glm::vec3& moveDir, const roj::Camera& camera) {
        return isForwardDirection(glm::dot(moveDir, roj::cameraPlanarForward(camera)),
            glm::dot(moveDir, roj::cameraPlanarRight(camera)));
    }

    // Moves the horizontal velocity toward the target by at most the allowed change this step.
    // fullSpeed is the speed the times refer to (the normal move speed).
    inline glm::vec3 playerApproachVelocity(const glm::vec3& current, const glm::vec3& target,
        float fullSpeed, bool airborne, float dt) {
        const bool braking = glm::length(target) < glm::length(current) || glm::dot(target, current) < 0.0f;
        const float time = airborne ? (braking ? kAirBrakeTime : kAirAccelTime)
            : (braking ? kGroundBrakeTime : kGroundAccelTime);
        if (time <= 0.0f) return target;

        const glm::vec3 delta = target - current;
        const float distance = glm::length(delta);
        const float maxStep = glm::max(fullSpeed, 0.01f) / time * dt;
        if (distance <= maxStep) return target;
        return current + delta * (maxStep / distance);
    }

    inline void playerMove(entt::registry& reg, float physDt) {
        const auto& camera = reg.ctx().get<roj::Camera>();
        const float gravity = playerGravity(reg);

        reg.view<PlayerController>().each([&](entt::entity entity, PlayerController& p) {
            const bool grounded = playerIsGrounded(reg, entity);
            const glm::vec3 velocity = playerVelocity(reg, entity);

            // Jump timing. The press is remembered (buffer) and the ground is remembered (coyote),
            // so the jump happens whenever the two overlap. It is consumed once physics is asked.
            // Right after a jump, physics may still report ground; that must not refresh coyote time.
            p.jumpBuffer = glm::max(p.jumpBuffer - physDt, 0.0f);
            p.jumpLockout = glm::max(p.jumpLockout - physDt, 0.0f);
            const bool onGround = grounded && p.jumpLockout <= 0.0f && !p.jumpRising;
            p.coyote = onGround ? kCoyoteTime : glm::max(p.coyote - physDt, 0.0f);

            const bool jump = p.jumpBuffer > 0.0f && p.coyote > 0.0f && p.jumpLockout <= 0.0f;
            if (jump) {
                p.jumpBuffer = 0.0f;
                p.coyote = 0.0f;
                p.jumpLockout = kJumpLockoutTime;
                p.jumpRising = true;
                p.jumpStarted = true;
            }

            // Vertical feel. Not on the step that starts a jump: physics sets that speed.
            if (!jump) {
                float vy = velocity.y;
                if (p.jumpRising) {
                    if (vy <= 0.0f)
                        p.jumpRising = false;          // past the top (or the jump never left the ground)
                    else if (!p.jumpHeld) {
                        vy *= kJumpCutFactor;          // released early: a short hop
                        p.jumpRising = false;
                    }
                }
                if (!grounded && vy < 0.0f)
                    vy -= gravity * (kFallGravityScale - 1.0f) * physDt;   // heavier on the way down
                if (vy != velocity.y)
                    playerSetVerticalVelocity(reg, entity, vy);
            }

            // Horizontal: the target speed, then a limited step toward it from the actual velocity.
            const bool sprinting = p.sprint && playerMovesForward(p.moveDir, camera);
            const float speed = p.moveSpeed * glm::mix(1.0f, kAimMoveSpeedScale, p.aimWeight)
                * (sprinting ? kSprintSpeedScale : 1.0f);
            const glm::vec3 target{ p.moveDir.x * speed, 0.0f, p.moveDir.z * speed };
            const glm::vec3 current{ velocity.x, 0.0f, velocity.z };
            // coyote > 0 also covers the moment after running off a ledge, so control doesn't drop at once.
            const glm::vec3 command = playerApproachVelocity(current, target, p.moveSpeed, p.coyote <= 0.0f, physDt);

            roj::physicsCharacterMove(reg, entity, { command.x, 0.0f, command.z }, jump, physDt);
            });
    }

}  // namespace game
