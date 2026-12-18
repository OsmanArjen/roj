#pragma once

// The player is an entity assembled from generic modules plus a few player-only components:
//
//   locomotion.h          LocomotionSpec, Locomotion, MoveIntent     movement and jumping
//   shooter.h             ShooterSpec, Shooter, TriggerIntent        trigger, stance, gun-ready gate
//   recoil.h              RecoilProfile, Recoil                      kick that answers shots
//   projectile.h          ProjectileGun (+ Muzzle, added by the rig) what a shot is
//   intent.h              AimIntent, AimBlend, AimTarget             aiming
//   player_components.h   Player, BodyFacing, PlayerRig, CameraKick  player-only data
//
// and driven by these player-only systems:
//
//   player_input.h        raw input -> intents
//   player_camera.h       recoil kick on the camera, camera update, aim blend, crosshair point
//   player_animate.h      gameplay state -> animation, body turn, spine aim, GunAim
//
// The order they run in each frame is in gameplay_schedule.h. An enemy reuses the generic modules and
// only swaps the player-only parts for its own AI pass (see the example at the bottom of that file).

#include <cmath>

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>
#include <entity/transform.h>
#include <physics/jolt.h>

#include <game/intent.h>
#include <game/locomotion.h>
#include <game/map_spec.h>
#include <game/model.h>
#include <game/player_animate.h>
#include <game/player_camera.h>
#include <game/player_components.h>
#include <game/player_input.h>
#include <game/projectile.h>
#include <game/recoil.h>
#include <game/shooter.h>

namespace game {

    // Spawns the player model, gives it a physics character and a weapon, and sets up the
    // third-person camera. The camera follows the Player entity, so the config supports a single player.
    inline entt::entity playerSpawn(entt::registry& reg, const PlayerSpec& spec) {
        const entt::entity entity = spawnModel(reg, spec.model);

        reg.emplace<Player>(entity);
        aimAttach(reg, entity);

        LocomotionSpec locomotion;
        locomotion.moveSpeed = spec.moveSpeed;
        locomotionAttach(reg, entity, locomotion);

        shooterAttach(reg, entity);
        recoilAttach(reg, entity);
        projectileGunAttach(reg, entity);

        auto& body = reg.emplace<BodyFacing>(entity);
        body.modelOffset = spec.facingOffset;
        body.yaw = glm::radians(spec.model.transform.rotationDeg.y) - spec.facingOffset;
        body.targetYaw = body.yaw;
        reg.emplace<PlayerRig>(entity).spec = spec.rig;
        reg.emplace<CameraKick>(entity);

        roj::physicsAddCharacter(reg, entity);   // reads the Transform for its spawn position
        playerCameraInit(reg);

        return entity;
    }

}  // namespace game
