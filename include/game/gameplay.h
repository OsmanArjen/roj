#pragma once

// The order gameplay systems run in, in one place. game.h calls these five phases each frame:
//
//   gameplayInput(reg, dt)          raw input / AI -> intents -> trigger and sprint
//   gameplayFixedStep(reg, physDt)  intents -> physics character (once per physics step)
//   (physics step happens in game.h)
//   gameplaySync(reg, dt)           Jolt -> Transform, recoil, camera, aim blend, crosshair point
//   gameplayAnimate(reg, dt)        stance, animation, body turn, spine aim; decides whether a shot may leave
//   gameplayFire(reg, dt)           projectiles fire while Shooter::fire is set, old ones despawn
//
// Module map (what each header owns; none of the generic ones include anything player-specific):
//
//   intent.h              MoveIntent, AimIntent, AimBlend, AimTarget, TriggerIntent
//   character_access.h    the only header that touches Jolt (grounded, velocity, ground ray, ...)
//   locomotion.h          movement and jumping            -> reads MoveIntent
//   shooter.h             trigger, stance, fire gate      -> reads TriggerIntent, AimBlend, GunAim
//   recoil.h              kick                            -> watches Shooter::shotCount
//   projectile.h          what a shot is                  -> reads Shooter, Muzzle, AimTarget
//   actor_rules.h         rules between modules (sprint is blocked while aiming or firing)
//   player_*.h            the player-only parts: input producer, camera, animation glue
//
// Related constants elsewhere: the spine re-aim hold while firing is kFireReaimHoldWeight in
// player_aim.h; the other procedural body-turn and spine tuning is there too.

#include <entt/entity/registry.hpp>

#include <game/actor_rules.h>
#include <game/character_access.h>
#include <game/locomotion.h>
#include <game/player_animate.h>
#include <game/player_camera.h>
#include <game/player_input.h>
#include <game/projectile.h>
#include <game/recoil.h>
#include <game/shooter.h>

namespace game {

    inline void gameplayInput(entt::registry& reg, float dt) {
        // Producers: exactly one per kind of actor. Each writes the same intent components.
        playerReadInput(reg);
        // enemyThink(reg, dt);

        // Consumers of the intents. The weapon goes first: the sprint rule reads its stance.
        shooterReadTrigger(reg, dt);
        actorGateSprint(reg);
    }

    inline void gameplayFixedStep(entt::registry& reg, float physDt) {
        locomotionUpdate(reg, physDt);
    }

    inline void gameplaySync(entt::registry& reg, float dt) {
        characterSyncTransforms(reg);
        recoilUpdate(reg, dt);          // before the camera: the camera applies the aim kick
        playerCameraUpdate(reg, dt);    // writes AimBlend and AimTarget
    }

    inline void gameplayAnimate(entt::registry& reg, float dt) {
        shooterUpdate(reg, dt);         // stance and shot timer don't depend on the model
        playerAnimate(reg, dt);         // writes GunAim
        shooterResolve(reg);            // decides `fire`
    }

    inline void gameplayFire(entt::registry& reg, float dt) {
        projectileUpdate(reg, dt);
    }

    // ---- Adding a turret or an enemy ---------------------------------------------------------
    //
    //   const entt::entity e = /* spawn the model or mesh */;
    //   aimAttach(reg, e);                       // AimIntent, AimBlend, AimTarget
    //   shooterAttach(reg, e, shooterSpec);      // ShooterSpec, Shooter, TriggerIntent
    //   recoilAttach(reg, e, recoilProfile);     // optional
    //   projectileGunAttach(reg, e, gun);        // plus a Muzzle { barrelNode }
    //   locomotionAttach(reg, e, locomotionSpec) // only if it walks (needs a PhysicsCharacter)
    //
    // Its AI pass then writes TriggerIntent::held, AimTarget::point and AimBlend::weight (1 for a
    // turret that is always on target) and MoveIntent if it walks. With no GunAim component its gun
    // is always ready, so it fires as soon as the trigger is held. Everything else (stance,
    // cooldown, shots, recoil) runs through the same systems as the player.

}  // namespace game
