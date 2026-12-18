#pragma once

// Locomotion: ground and air movement plus jumping for a physics character. It knows nothing about
// the player, the camera, animation or shooting: it turns a MoveIntent into a velocity request.
//
// An entity that moves has LocomotionSpec + Locomotion + MoveIntent (locomotionAttach adds all
// three) and a roj::PhysicsCharacter. AimBlend is optional and only slows the walk while aiming.
//
//   LocomotionSpec   tuning, one per entity; never written at runtime
//   Locomotion       jump timers and the resolved sprint flag
//   MoveIntent       input from the owner (intent.h)
//
// locomotionUpdate runs once per physics step, before the step (see gameplay_schedule.h). The
// helpers above it take plain data and need no registry, so they can be unit-tested on their own.

#include <cmath>

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>

#include <game/character_access.h>
#include <game/intent.h>

namespace game {

    // Tuning. Times in seconds.
    struct LocomotionSpec {
        float moveSpeed = 0.0f;
        float aimSpeedScale = 0.65f;      // walk speed multiplier at full aim weight (sprint is off while aiming)
        float sprintSpeedScale = 1.6f;    // sprint speed = moveSpeed * this (try 1.5 - 1.7); walkRate keeps using moveSpeed

        // Jump feel.
        float jumpBufferTime = 0.12f;     // a press this long before landing still jumps
        float coyoteTime = 0.1f;          // a jump still works this long after leaving the ground
        float jumpLockoutTime = 0.15f;    // after a jump: no second jump, no coyote time (physics may still report ground)
        float fallGravityScale = 1.6f;    // gravity multiplier while falling; 1 = off
        float jumpCutFactor = 0.5f;       // upward speed kept when the jump key is released early; 1 = off

        // Horizontal response: seconds to go from standstill to moveSpeed (sprint takes proportionally
        // longer). 0 = instant. Braking is the same maths in reverse, and also applies when the target
        // is slower or points the other way.
        float groundAccelTime = 0.08f;
        float groundBrakeTime = 0.06f;    // slightly quicker than accelerating
        float airAccelTime = 0.30f;       // weaker air control
        float airBrakeTime = 0.45f;
    };

    struct Locomotion {
        bool sprint = false;          // sprint is wanted AND allowed (written by actorGateSprint, actor_rules.h)
        float jumpBuffer = 0.0f;      // seconds left in which a jump press is remembered
        float coyote = 0.0f;          // seconds left in which a jump is still allowed after leaving the ground
        float jumpLockout = 0.0f;     // seconds after a jump during which no new jump or coyote time starts
        bool jumpRising = false;      // a jump we started is still going up (so releasing the key can cut it)
        bool jumpStarted = false;     // physics was just asked to jump; read once by the animation code
    };

    inline void locomotionAttach(entt::registry& reg, entt::entity e, const LocomotionSpec& spec) {
        reg.emplace<LocomotionSpec>(e, spec);
        reg.emplace<Locomotion>(e);
        reg.emplace<MoveIntent>(e);
    }

    // ---- Pure helpers -------------------------------------------------------------------------

    // The one rule for "moving mostly forward". The sprint boost applies it to the input direction
    // (MoveIntent::local); the sprint pose applies it to the actual velocity (player_animate.h). Both
    // use this, so the speed boost and the pose can't disagree about what counts as forward.
    inline bool isForwardDirection(float forward, float sideways) {
        return forward > 0.0f && forward + 1e-3f >= std::abs(sideways);
    }

    // Jump timing. The press is remembered (buffer) and the ground is remembered (coyote), so the
    // jump happens whenever the two overlap. It is consumed once physics is asked. Right after a jump,
    // physics may still report ground; that must not refresh coyote time. Returns true on the step
    // that starts a jump.
    inline bool locomotionResolveJump(const LocomotionSpec& spec, Locomotion& st, bool pressed, bool grounded, float dt) {
        if (pressed) st.jumpBuffer = spec.jumpBufferTime;
        st.jumpBuffer = glm::max(st.jumpBuffer - dt, 0.0f);
        st.jumpLockout = glm::max(st.jumpLockout - dt, 0.0f);
        const bool onGround = grounded && st.jumpLockout <= 0.0f && !st.jumpRising;
        st.coyote = onGround ? spec.coyoteTime : glm::max(st.coyote - dt, 0.0f);

        const bool jump = st.jumpBuffer > 0.0f && st.coyote > 0.0f && st.jumpLockout <= 0.0f;
        if (jump) {
            st.jumpBuffer = 0.0f;
            st.coyote = 0.0f;
            st.jumpLockout = spec.jumpLockoutTime;
            st.jumpRising = true;
            st.jumpStarted = true;
        }
        return jump;
    }

    // Vertical feel: the jump cut and the heavier fall. Returns the vertical speed physics should
    // have (equal to `vy` when nothing needs to change). Not used on the step that starts a jump:
    // physics sets that speed.
    inline float locomotionShapeVertical(const LocomotionSpec& spec, Locomotion& st, float vy,
        bool jumpHeld, bool grounded, float gravity, float dt) {
        if (st.jumpRising) {
            if (vy <= 0.0f)
                st.jumpRising = false;          // past the top (or the jump never left the ground)
            else if (!jumpHeld) {
                vy *= spec.jumpCutFactor;       // released early: a short hop
                st.jumpRising = false;
            }
        }
        if (!grounded && vy < 0.0f)
            vy -= gravity * (spec.fallGravityScale - 1.0f) * dt;   // heavier on the way down
        return vy;
    }

    inline float locomotionTargetSpeed(const LocomotionSpec& spec, const Locomotion& st, const MoveIntent& in, float aimWeight) {
        const bool sprinting = st.sprint && isForwardDirection(in.local.y, in.local.x);
        return spec.moveSpeed * glm::mix(1.0f, spec.aimSpeedScale, aimWeight)
            * (sprinting ? spec.sprintSpeedScale : 1.0f);
    }

    // Moves the horizontal velocity toward the target by at most the allowed change this step.
    inline glm::vec3 locomotionApproach(const LocomotionSpec& spec, const glm::vec3& current,
        const glm::vec3& target, bool airborne, float dt) {
        const bool braking = glm::length(target) < glm::length(current) || glm::dot(target, current) < 0.0f;
        const float time = airborne ? (braking ? spec.airBrakeTime : spec.airAccelTime)
            : (braking ? spec.groundBrakeTime : spec.groundAccelTime);
        if (time <= 0.0f) return target;

        const glm::vec3 delta = target - current;
        const float distance = glm::length(delta);
        const float maxStep = glm::max(spec.moveSpeed, 0.01f) / time * dt;
        if (distance <= maxStep) return target;
        return current + delta * (maxStep / distance);
    }

    // ---- System -------------------------------------------------------------------------------

    inline void locomotionUpdate(entt::registry& reg, float dt) {
        const float gravity = worldGravity(reg);

        reg.view<const LocomotionSpec, Locomotion, MoveIntent>().each(
            [&](entt::entity e, const LocomotionSpec& spec, Locomotion& st, MoveIntent& in) {
                const bool grounded = characterGrounded(reg, e);
                const glm::vec3 velocity = characterVelocity(reg, e);

                const bool jumpRequested = in.jumpPressed;
                in.jumpPressed = false;   // consumed: the buffer owns it from here
                const bool jump = locomotionResolveJump(spec, st, jumpRequested, grounded, dt);

                if (!jump) {
                    const float vy = locomotionShapeVertical(spec, st, velocity.y, in.jumpHeld, grounded, gravity, dt);
                    if (vy != velocity.y)
                        characterSetVerticalVelocity(reg, e, vy);
                }

                // Horizontal: the target speed, then a limited step toward it from the actual velocity.
                const auto* aim = reg.try_get<AimBlend>(e);
                const float speed = locomotionTargetSpeed(spec, st, in, aim ? aim->weight : 0.0f);
                const glm::vec3 target{ in.dir.x * speed, 0.0f, in.dir.z * speed };
                const glm::vec3 current{ velocity.x, 0.0f, velocity.z };
                // coyote > 0 also covers the moment after running off a ledge, so control doesn't drop at once.
                const glm::vec3 command = locomotionApproach(spec, current, target, st.coyote <= 0.0f, dt);

                characterMove(reg, e, command, jump, dt);
            });
    }

}  // namespace game
