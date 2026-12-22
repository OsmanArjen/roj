#pragma once

// Walking around: a physics capsule with the camera at its eyes. There is one player at most.
//
// Per frame:  playerReadInput     keys and mouse -> Player
//             playerMove          Player -> the capsule's velocity, before every physics step
//             playerLook          the mouse and the capsule's new place -> Camera

#include <entt/entity/entity.hpp>
#include <entt/entity/fwd.hpp>
#include <glm/glm.hpp>

#include <app/input.h>
#include <physics/jolt.h>

namespace workbench {

    struct Workbench;

    // Bound to keys in workbenchInit. Walking itself uses the engine's own bindings (W A S D, right mouse).
    enum WalkAction : roj::ActionMask {
        ActJump = roj::ActUser << 0,          // Space
        ActSprint = roj::ActUser << 1,        // Left Shift
        ActWalk = roj::ActUser << 2,          // F5
        ActStopWalking = roj::ActUser << 3,   // Escape
    };

    // The sliders in the Player window. Times are in seconds.
    struct WalkSettings {
        float moveSpeed = 3.0f;           // m/s. A map can set its own
        float sprintSpeedScale = 1.6f;    // only forward, and not while aiming
        float aimSpeedScale = 0.65f;

        // From standing still to moveSpeed, and back. 0 = at once.
        float groundAccelTime = 0.08f;
        float groundBrakeTime = 0.06f;
        float airAccelTime = 0.30f;
        float airBrakeTime = 0.45f;

        float jumpBufferTime = 0.12f;     // a press this long before landing still jumps
        float coyoteTime = 0.1f;          // a jump still works this long after leaving the ground
        float jumpLockoutTime = 0.15f;    // after a jump physics may still report ground; ignore it this long
        float fallGravityScale = 1.6f;    // 1 = off
        float jumpCutFactor = 0.5f;       // upward speed kept when the key is released early; 1 = off

        float eyeHeight = 1.65f;          // above the feet
        float lookSpeed = 0.12f;          // degrees per pixel
        float aimLookScale = 0.6f;        // of lookSpeed
        float aimFovScale = 0.85f;        // of the field of view
        float aimInTime = 0.18f;
        float aimOutTime = 0.20f;

        roj::CharacterDesc body;          // its size is only read when the player is spawned
    };

    // Component, on the player.
    struct Player {
        // What you press.
        glm::vec2 move{ 0.0f };           // x right, y forward, length 0 or 1
        bool sprint = false;
        bool aiming = false;
        bool jumpHeld = false;
        bool jumpPressed = false;         // stays true until a physics step has seen it

        float yaw = 0.0f, pitch = 0.0f;   // degrees
        float aim = 0.0f;                 // 0 .. 1, evenly over aimInTime
        float hipFovY = 60.0f;            // the camera's, when not aiming

        float jumpBuffer = 0.0f;          // seconds left of each of the three times above
        float coyote = 0.0f;
        float jumpLockout = 0.0f;
        bool  jumpRising = false;         // going up in a jump, so releasing the key can cut it
    };

    // ---- player.cpp -------------------------------------------------------------------------------

    void walkUpdate(Workbench& wb, entt::registry& reg);   // F5, Escape and Workbench::walk
    void walkStop(Workbench& wb, entt::registry& reg);     // the camera stays where you were looking from

    void playerReadInput(entt::registry& reg);
    void playerLook(entt::registry& reg, const WalkSettings& settings, float dt);

    // ---- movement.cpp -----------------------------------------------------------------------------

    void      playerMove(entt::registry& reg, const WalkSettings& settings, float stepDt);
    glm::vec3 characterVelocity(const roj::PhysicsCharacter& character);

}  // namespace workbench
