#pragma once

// Lower-body state machine: what the physics character did -> what the legs should be doing.
// No ECS and no animation library, so it can be unit tested on its own.

#include <cmath>

#include <glm/glm.hpp>

#include <game/anim/tuning.h>

namespace game::anim {

    enum class LowerBodyState { Idle, Walk, Falling, Land };

    // What the physics character did this frame.
    struct CharacterMotion {
        glm::vec2 localVelocity{ 0.0f };  // m/s, +X right, +Y forward
        float verticalSpeed = 0.0f;       // m/s, up is positive
        bool grounded = true;
        bool jumpPressed = false;
    };

    struct LocomotionInput {
        // Filled by readMotion().
        glm::vec2 localVelocity{ 0.0f };
        bool isMoving = false;        // the body is really moving
        bool justJumped = false;      // physics has just taken off
        bool isGrounded = true;       // ignored right after take-off
        float airTime = 0.0f;         // seconds without ground contact
        float verticalSpeed = 0.0f;
        float walkRate = 1.0f;        // playback rates that match the ground speed
        float sprintRate = 1.0f;
        // Filled by the caller.
        bool isSprinting = false;
        bool firing = false;          // blend out of sprint quickly
        float timeToGround = -1.0f;   // predicted seconds until touchdown; negative = unknown
        float gravity = 9.81f;        // m/s^2, downward
    };

    // The state machine's memory.
    struct Locomotion {
        LowerBodyState lowerBody = LowerBodyState::Idle;
        bool moving = false;
        float airTime = 0.0f;
        float jumpRequest = 0.0f;     // time left in which a take-off counts as a jump
        float jumpGrace = 0.0f;       // time left during which ground contact is ignored
        float fallSpeed = 0.0f;       // fastest downward speed of the current fall
        bool touchedDown = false;     // while in Land: have the feet reached the ground
        float sinceTouchdown = 0.0f;  // while in Land: time since they did
        int walkClip = -1;  // 0 forward, 1 back, 2 left, 3 right; -1 = not walking
    };

    // The landing clip as the state machine sees it. It may move `time`, or ask for a (re)start.
    struct LandPlayhead {
        float duration = 0.0f;
        float time = 0.0f;
        bool active = false;
        bool finished = false;
        bool restart = false;
    };

    // In the air, or landing before the feet have reached the ground.
    inline bool isAirborne(const Locomotion& state) {
        return state.lowerBody == LowerBodyState::Falling
            || (state.lowerBody == LowerBodyState::Land && !state.touchedDown);
    }

    inline float landContactTime(const LocomotionTuning& tuning, float clipDuration) {
        return glm::clamp(tuning.landContactTime, 0.0f, clipDuration);
    }

    // How long before touchdown the landing clip has to start so its contact lines up.
    inline float landLeadTime(const LocomotionTuning& tuning, float clipDuration) {
        return glm::min(landContactTime(tuning, clipDuration) / tuning.landPlaySpeed, tuning.landMaxLead);
    }

    // Seconds to fall `distance` starting at downSpeed (m/s).
    inline float timeToFall(float distance, float downSpeed, float gravity) {
        if (gravity <= 0.0f)
            return downSpeed > 0.0f ? distance / downSpeed : -1.0f;
        return (std::sqrt(downSpeed * downSpeed + 2.0f * gravity * distance) - downSpeed) / gravity;
    }

    // Fills the movement part of the input and updates the timers behind it.
    // fullSpeed is the normal (not sprinting) move speed.
    inline void readMotion(Locomotion& state, const LocomotionTuning& tuning, const CharacterMotion& motion,
        float fullSpeed, float dt, LocomotionInput& input) {
        const float speed = glm::length(motion.localVelocity);
        state.moving = speed > (state.moving ? tuning.moveStopSpeed : tuning.moveStartSpeed);
        input.localVelocity = motion.localVelocity;
        input.isMoving = state.moving;
        input.verticalSpeed = motion.verticalSpeed;

        input.walkRate = glm::clamp(speed / glm::max(fullSpeed * tuning.walkClipSpeedScale, 0.01f),
            tuning.minWalkRate, tuning.maxWalkRate);
        input.sprintRate = tuning.sprintClipRate * glm::clamp(
            speed / glm::max(fullSpeed * tuning.sprintSpeedScale, 0.01f),
            tuning.minSprintClipFactor, tuning.maxSprintClipFactor);

        state.jumpGrace = glm::max(state.jumpGrace - dt, 0.0f);
        state.jumpRequest = glm::max(state.jumpRequest - dt, 0.0f);
        if (motion.jumpPressed)
            state.jumpRequest = tuning.jumpRequestTime;

        // A jump counts once the body really goes up. Landing recovery doesn't block it.
        input.justJumped = !isAirborne(state) && state.jumpRequest > 0.0f
            && motion.verticalSpeed > tuning.takeoffSpeed;
        if (input.justJumped) {
            state.jumpRequest = 0.0f;
            state.jumpGrace = tuning.jumpGraceTime;
        }

        input.isGrounded = motion.grounded && state.jumpGrace <= 0.0f;
        state.airTime = input.isGrounded ? 0.0f : state.airTime + dt;
        input.airTime = state.airTime;
    }

    inline LowerBodyState groundState(const LocomotionInput& input) {
        return input.isMoving && glm::length(input.localVelocity) > 0.0f
            ? LowerBodyState::Walk : LowerBodyState::Idle;
    }

    inline void startFalling(Locomotion& state) {
        state.lowerBody = LowerBodyState::Falling;
        state.fallSpeed = 0.0f;
    }

    inline void startLanding(Locomotion& state, LandPlayhead& land, float time, bool touchedDown) {
        state.lowerBody = LowerBodyState::Land;
        state.touchedDown = touchedDown;
        state.sinceTouchdown = 0.0f;
        land.time = time;
        land.restart = true;
    }

    inline void updateFalling(Locomotion& state, const LocomotionTuning& tuning,
        const LocomotionInput& input, LandPlayhead& land) {
        state.fallSpeed = glm::max(state.fallSpeed, -input.verticalSpeed);
        const float contact = landContactTime(tuning, land.duration);

        if (input.isGrounded) {
            // Touched down without a prediction: skip the clip's airborne part.
            if (state.fallSpeed >= tuning.minLandImpactSpeed)
                startLanding(state, land, contact, true);
            else
                state.lowerBody = groundState(input);
            return;
        }

        // About to touch down: start early so the clip's contact meets the real one.
        const float untilGround = input.timeToGround;
        if (untilGround >= 0.0f && untilGround <= landLeadTime(tuning, land.duration)
            && -input.verticalSpeed + input.gravity * untilGround >= tuning.minLandImpactSpeed) {
            startLanding(state, land, glm::max(contact - untilGround * tuning.landPlaySpeed, 0.0f), false);
        }
    }

    inline void updateLanding(Locomotion& state, const LocomotionTuning& tuning,
        const LocomotionInput& input, LandPlayhead& land, float dt) {
        const float contact = landContactTime(tuning, land.duration);

        if (!state.touchedDown) {
            if (input.isGrounded) {
                state.touchedDown = true;
                land.time = glm::max(land.time, contact);
            }
            else if (input.timeToGround < 0.0f
                || input.timeToGround > landLeadTime(tuning, land.duration) + tuning.landAbortMargin) {
                // The ground is no longer where it was predicted (e.g. drifted past a ledge).
                // Not startFalling(): the fall speed built up so far still counts.
                state.lowerBody = LowerBodyState::Falling;
            }
            else {
                land.time = glm::min(land.time, contact);  // don't play the impact in mid-air
            }
            return;
        }

        state.sinceTouchdown += dt;
        if (input.justJumped || input.airTime > tuning.airborneDelay)
            startFalling(state);
        else if ((input.isMoving && state.sinceTouchdown >= tuning.landImpactTime)
            || !land.active || land.finished)
            state.lowerBody = groundState(input);  // straight to walking if moving
    }
    // Diagonals go to forward/back.
    inline int pickWalkClip(int current, const glm::vec2& velocity, float hysteresis) {
        const glm::vec2 dir = glm::normalize(velocity);
        const float bias = (current == 0 || current == 1) ? hysteresis : 1e-3f;
        if (std::abs(dir.x) <= std::abs(dir.y) + bias)
            return dir.y >= 0.0f ? 0 : 1;
        return dir.x >= 0.0f ? 3 : 2;
    }
    inline void stepLocomotion(Locomotion& state, const LocomotionTuning& tuning,
        const LocomotionInput& input, LandPlayhead& land, float dt) {
        switch (state.lowerBody) {
        case LowerBodyState::Falling:
            updateFalling(state, tuning, input, land);
            break;
        case LowerBodyState::Land:
            updateLanding(state, tuning, input, land, dt);
            break;
        default:
            if (input.justJumped || input.airTime > tuning.airborneDelay)
                startFalling(state);
            else
                state.lowerBody = groundState(input);
            break;
        }
        state.walkClip = state.lowerBody == LowerBodyState::Walk
            ? pickWalkClip(state.walkClip, input.localVelocity, tuning.directionHysteresis)
            : -1;
    }

}  // namespace game::anim