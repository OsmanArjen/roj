#pragma once

// Weapon handling: trigger -> stance -> gun-ready gate -> shot. It knows nothing about animation,
// the camera, recoil or what a shot is, so a player, an enemy or a turret can all use it.
//
// An entity that shoots has Shooter + ShooterSpec + TriggerIntent (shooterAttach adds all three):
//
//   ShooterSpec     tuning, one per weapon; never written at runtime
//   Shooter         state, and the `fire` output
//   TriggerIntent   input from the owner (intent.h)
//   AimBlend        optional input: how far the owner is aimed down sights (intent.h)
//   GunAim          optional input: how far the gun is from the direction it is aimed in
//                   (whatever poses the gun writes it; without it the gun is always ready)
//   Muzzle          the node shots leave along; launchers read it
//
// Systems, in the order gameplay_schedule.h runs them each frame:
//
//   shooterReadTrigger   TriggerIntent -> trigger, stance timer, pending click
//   shooterUpdate        stance blend, shot timer, cooldown
//   (animation poses the gun and writes GunAim)
//   shooterResolve       decides `fire`
//   (a launcher shoots while shooterCanShoot, and calls shooterOnShot once per shot)
//
// Everything that reacts to a shot (recoil, muzzle flash, sound, hit markers) watches shotCount
// instead of being called from the launcher, so launchers never need to know about them.

#include <algorithm>
#include <cstdint>

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>

#include <game/aim_math.h>
#include <game/intent.h>

namespace game {

    // The node whose forward axis shots leave along. Added by whoever builds the rig.
    struct Muzzle {
        entt::entity node = entt::null;
    };

    // Tuning. Times in seconds.
    struct ShooterSpec {
        float fireInterval = 0.1f;                  // seconds between shots while the trigger is held

        // Shooting from the hip.
        float stanceHold = 0.35f;                   // the stance outlasts the last shot by this long
        float raiseTime = 0.08f;                    // stance 0 -> 1; also the shortest delay for a cold hip shot
        float lowerTime = 0.35f;                    // stance 1 -> 0 once it ends
        float readyWeight = 0.95f;                  // stance needed before a shot may leave
        float readyAngle = glm::radians(8.0f);      // how far the gun may be off the aim direction
        float raiseMaxTime = 0.3f;                  // a shot is never held longer than this after it is wanted
    };

    struct Shooter {
        // State.
        bool trigger = false;           // the trigger is held
        float stanceTime = 0.0f;        // seconds left of the hip-fire stance; refreshed while the trigger is held
        float fireWeight = 0.0f;        // 0..1 eased stance blend (body turned to the target, gun raised)
        float stanceWeight = 0.0f;      // max(aim blend, fireWeight): how much of the "gun at the target" stance is up
        float attackTime = 0.0f;        // seconds a shot has been wanted (trigger held or click pending)
        bool shotPending = false;       // a click was seen and no shot has left since; cleared by shooterOnShot
        bool gunReady = false;          // the gun is raised and points where it is being aimed
        std::uint32_t shotCount = 0;    // incremented per shot; recoil / flash / sound / hit-marker code watches it
        float cooldown = 0.0f;          // may dip slightly below 0 (carried overshoot, see shooterTickCooldown)

        // Output: a shot is wanted, and the gun is ready (or has waited long enough).
        // Launchers fire on this (through shooterCanShoot), never on the raw trigger.
        bool fire = false;
    };

    // Written by whatever poses the gun (the animation code). Without this component the weapon has
    // no gun to wait for, so it is always ready.
    struct GunAim {
        float error = -1.0f;            // radians between the gun and the direction it is aimed in; negative = not known
    };

    inline void shooterAttach(entt::registry& reg, entt::entity e, const ShooterSpec& spec = {}) {
        reg.emplace<ShooterSpec>(e, spec);
        reg.emplace<Shooter>(e);
        reg.emplace<TriggerIntent>(e);
    }

    // ---- Queries ------------------------------------------------------------------------------

    inline bool shooterWantsShot(const Shooter& s) {
        return s.trigger || s.shotPending;
    }

    // The owner only has to compute the aim point while something reads it.
    inline bool shooterNeedsAimPoint(const Shooter& s, float aimWeight) {
        return aimWeight > 0.0f || s.fireWeight > 0.0f || s.stanceTime > 0.0f;
    }

    // aimError: radians between the gun and the direction it is aimed in; negative = not known.
    inline bool shooterGunIsReady(const Shooter& s, const ShooterSpec& spec, float aimError) {
        return s.stanceWeight >= spec.readyWeight && aimError >= 0.0f && aimError <= spec.readyAngle;
    }

    // What a launcher checks before it shoots.
    inline bool shooterCanShoot(const Shooter& s) {
        return s.fire && s.cooldown <= 0.0f;
    }

    // ---- Per-frame steps (pure) ---------------------------------------------------------------

    // Firing raises the stance and keeps it up for a moment after the last shot. A quick click can be
    // over before the gun is up, so it is remembered until a shot leaves.
    inline void shooterApplyTrigger(Shooter& s, const ShooterSpec& spec, const TriggerIntent& in, float dt) {
        s.trigger = in.held;
        s.stanceTime = in.held ? spec.stanceHold : glm::max(s.stanceTime - dt, 0.0f);
        if (in.pressed) s.shotPending = true;
        if (in.cancel) s.shotPending = false;
    }

    inline void shooterBlendStance(Shooter& s, const ShooterSpec& spec, float aimWeight, float dt) {
        const bool stance = s.stanceTime > 0.0f;
        s.fireWeight = approachFloat(s.fireWeight, stance ? 1.0f : 0.0f,
            dt / glm::max(stance ? spec.raiseTime : spec.lowerTime, 1e-4f));
        s.stanceWeight = glm::max(aimWeight, s.fireWeight);
        s.attackTime = shooterWantsShot(s) ? s.attackTime + dt : 0.0f;
    }

    // A timer reset to its interval throws the overshoot away, so the fire rate would depend on the
    // frame rate. Let it dip below zero and add the interval per shot instead: the remainder carries
    // over. The floor keeps at most one frame of it, so a trigger left idle can't bank shots.
    inline void shooterTickCooldown(Shooter& s, float dt) {
        s.cooldown = std::max(s.cooldown - dt, -dt);
    }

    // Decides whether a wanted shot may leave. After raiseMaxTime it leaves regardless, so the gun
    // can never hold a shot forever.
    inline void shooterDecide(Shooter& s, const ShooterSpec& spec, bool gunReady) {
        s.gunReady = gunReady;
        s.fire = shooterWantsShot(s) && (gunReady || s.attackTime >= spec.raiseMaxTime);
    }

    // A launcher calls this once per shot that leaves the gun. It counts the shot, restarts the
    // cooldown and clears the pending click.
    inline void shooterOnShot(Shooter& s, const ShooterSpec& spec) {
        s.cooldown += spec.fireInterval;
        s.shotPending = false;
        ++s.shotCount;
    }

    // ---- Systems ------------------------------------------------------------------------------

    inline void shooterReadTrigger(entt::registry& reg, float dt) {
        reg.view<Shooter, const ShooterSpec, const TriggerIntent>().each(
            [&](Shooter& s, const ShooterSpec& spec, const TriggerIntent& in) {
                shooterApplyTrigger(s, spec, in, dt);
            });
    }

    // Stance blend, shot timer and cooldown. Needs no model.
    inline void shooterUpdate(entt::registry& reg, float dt) {
        reg.view<Shooter, const ShooterSpec>().each(
            [&](entt::entity e, Shooter& s, const ShooterSpec& spec) {
                const auto* aim = reg.try_get<AimBlend>(e);
                shooterBlendStance(s, spec, aim ? aim->weight : 0.0f, dt);
                shooterTickCooldown(s, dt);
            });
    }

    // Run after whatever writes GunAim.
    inline void shooterResolve(entt::registry& reg) {
        reg.view<Shooter, const ShooterSpec>().each(
            [&](entt::entity e, Shooter& s, const ShooterSpec& spec) {
                const auto* gun = reg.try_get<GunAim>(e);
                const bool ready = !gun || shooterGunIsReady(s, spec, gun->error);   // no rig, so no gun to wait for
                shooterDecide(s, spec, ready);
            });
    }

}  // namespace game
