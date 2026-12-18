#pragma once

// The camera side of the player: the recoil kick on top of mouse look, the third-person camera
// update, and the two things the camera produces for everyone else: the aim blend (AimBlend) and
// the crosshair point (AimTarget).
//
// Runs on entities with Player + AimIntent + AimBlend + AimTarget + CameraKick. Recoil and Shooter
// are optional: without them the camera just follows.

#include <glm/glm.hpp>
#include <entt/entity/registry.hpp>
#include <app/input.h>
#include <entity/camera.h>
#include <game/tps_camera.h>
#include <physics/jolt.h>

#include <game/character_access.h>
#include <game/intent.h>
#include <game/player_components.h>
#include <game/recoil.h>
#include <game/shooter.h>

namespace game {

    // Registry ctx variable; created on first use. Tune the defaults, or change it at runtime
    // (these are the values you flip while checking that the kick goes the right way).
    struct PlayerCameraConfig {
        float kickPitchSign = 1.0f;   // flip to -1 if the camera kicks downward
        float kickYawSign = 1.0f;     // the gun yaws about +Y by the kick angle, like the body does for camera.yaw; flip if the camera and the gun kick to opposite sides
        float aimRange = 100.0f;      // how far the crosshair ray looks for a target
    };

    // ---- Camera access ------------------------------------------------------------------------
    // Kept in one place. Adjust to match entity/camera.h.

    // Same unit as camera.yaw (degrees).
    inline void cameraAddYaw(roj::Camera& camera, float degrees) {
        camera.yaw += degrees;
    }

    // Check the field name, the unit (degrees here, like camera.yaw) and which sign is up.
    inline void cameraAddPitch(roj::Camera& camera, float degrees) {
        camera.pitch += degrees;
    }

    // Camera recoil is an offset on top of mouse look: take last frame's out, put the new one in,
    // BEFORE the camera update. The camera builds its view there, and the aim direction and the
    // crosshair point are read from it, so the kick shows on screen and the gun and shots follow it.
    //
    // This add-then-subtract is the fragile part of the recoil: if the camera clamps pitch in
    // between, taking the offset out again drifts at the limit. The robust fix is an offset field
    // in roj::Camera that the view adds and mouse look never sees. It is all in this one function.
    inline void cameraApplyKick(roj::Camera& camera, CameraKick& kick, const glm::vec2& desired) {
        cameraAddYaw(camera, -kick.applied.x);
        cameraAddPitch(camera, -kick.applied.y);
        kick.applied = desired;
        cameraAddYaw(camera, kick.applied.x);
        cameraAddPitch(camera, kick.applied.y);
    }

    // ---- Setup and system ---------------------------------------------------------------------

    // The camera follows the Player entity, so this supports a single player.
    inline void playerCameraInit(entt::registry& reg) {
        auto& tps = reg.ctx().emplace<roj::ThirdPersonController>();
        tps.probe = &roj::physicsCameraProbe;
        tps.probeUser = &reg;
    }

    // Run after the physics step and after recoilUpdate (the kick it applies comes from there).
    inline void playerCameraUpdate(entt::registry& reg, float dt) {
        auto& camera = reg.ctx().emplace<roj::Camera>();
        auto& input = reg.ctx().emplace<roj::InputState>();
        auto& tps = reg.ctx().emplace<roj::ThirdPersonController>();
        const PlayerCameraConfig cfg = reg.ctx().emplace<PlayerCameraConfig>();   // copied: ctx entries can move when the ctx grows

        reg.view<const Player, const AimIntent, AimBlend, AimTarget, CameraKick>().each(
            [&](entt::entity e, const Player&, const AimIntent& aim, AimBlend& blend, AimTarget& target, CameraKick& kick) {
                const glm::vec3 position = characterPosition(reg, e);

                glm::vec2 offset{ 0.0f };
                if (const auto* recoil = reg.try_get<Recoil>(e))
                    offset = { recoil->aim.current.x * cfg.kickYawSign, recoil->aim.current.y * cfg.kickPitchSign };
                cameraApplyKick(camera, kick, offset);

                tps.aiming = aim.aiming;
                roj::thirdPersonUpdate(&tps, camera, position, input, dt);

                // The camera owns the aim blend; movement, the body turn and the weapon just read it.
                blend.weight = tps.aimWeight;

                // Firing needs the crosshair point too, even when the camera isn't in aim mode.
                const auto* shooter = reg.try_get<Shooter>(e);
                const bool needed = shooter ? shooterNeedsAimPoint(*shooter, blend.weight) : blend.weight > 0.0f;
                if (needed)
                    target.point = roj::thirdPersonAimPoint(&tps, &camera, cfg.aimRange);
            });
    }

}  // namespace game
