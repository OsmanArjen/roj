#pragma once

// Glue between the gameplay components and the animation modules (player_animator.h, player_aim.h).
// Gameplay state goes in as one PlayerAnimationInput per frame; what comes back is written to:
//   BodyFacing and the Transform rotation   the procedural body turn
//   Locomotion::jumpStarted                 consumed (read once)
//   GunAim                                  how far the gun is from its aim direction (the weapon's gate)
//
// The leg animations follow what the physics character is actually doing (velocity, ground
// contact, distance to the ground), not which keys are held.

#include <cmath>

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <animation/animation.h>
#include <entity/camera.h>
#include <entity/transform.h>

#include <game/aim_math.h>
#include <game/character_access.h>
#include <game/intent.h>
#include <game/locomotion.h>
#include <game/player_aim.h>
#include <game/player_animator.h>
#include <game/player_camera.h>
#include <game/player_components.h>
#include <game/recoil.h>
#include <game/shooter.h>

namespace game {

    // Everything besides the character's motion that the animation reads, borrowed for one entity.
    struct PlayerAnimationSources {
        const LocomotionSpec& locomotionSpec;
        Locomotion& locomotion;
        const Shooter& shooter;
        const AimTarget& aimTarget;
        glm::vec2 gunKick;          // radians (yaw, pitch): the gun channel of the recoil
        float cameraKickYaw;        // degrees: the part of camera.yaw that is recoil
    };

    // Writes the predicted seconds until the feet reach the ground into `input`. Only looks while
    // coming down.
    inline void playerPredictLanding(entt::registry& reg, entt::entity entity, const PlayerAnimator& animator,
        float fallGravityScale, const glm::vec3& velocity, PlayerAnimationInput& input) {
        if (!playerIsAirborne(animator) || input.isGrounded || velocity.y >= 0.5f) return;

        // Falling is heavier than rising (see LocomotionSpec::fallGravityScale), so the prediction uses that.
        input.gravity = worldGravity(reg) * (velocity.y > 0.0f ? 1.0f : fallGravityScale);
        const float downSpeed = glm::max(-velocity.y, 0.0f);
        const float maxLead = animator.tuning.locomotion.landMaxLead;
        const float range = downSpeed * maxLead
            + 0.5f * glm::max(input.gravity, 0.0f) * maxLead * maxLead + 0.5f;
        const float distance = groundDistance(reg, characterPosition(reg, entity), range);
        if (distance >= 0.0f)
            input.timeToGround = timeToFall(distance, -velocity.y, input.gravity);
    }

    // Everything the animation code needs this frame, gathered in one place.
    inline PlayerAnimationInput playerBuildAnimationInput(entt::registry& reg, entt::entity entity,
        PlayerAnimationSources src, PlayerAnimator& animator, const roj::Camera& camera, float dt) {
        const glm::vec3 velocity = characterVelocity(reg, entity);

        PlayerMotion motion;
        motion.localVelocity = {
            kStrafeSign * glm::dot(velocity, roj::cameraPlanarRight(camera)),
            glm::dot(velocity, roj::cameraPlanarForward(camera)) };
        motion.verticalSpeed = velocity.y;
        motion.grounded = characterGrounded(reg, entity);
        motion.jumpPressed = src.locomotion.jumpStarted;   // physics was asked to jump; the lift follows right away
        src.locomotion.jumpStarted = false;

        PlayerAnimationInput input;
        playerReadMotion(animator, motion, src.locomotionSpec.moveSpeed, dt, input);
        playerPredictLanding(reg, entity, animator, src.locomotionSpec.fallGravityScale, velocity, input);

        // The legs follow where the player looks, not the sideways recoil kick on top of it.
        input.lookYaw = glm::radians(camera.yaw - src.cameraKickYaw);
        input.aimDirection = roj::cameraRotation(camera) * glm::vec3(0.0f, 0.0f, 1.0f);
        input.aimPoint = src.aimTarget.point;
        input.stanceWeight = src.shooter.stanceWeight;
        input.firing = src.shooter.stanceTime > 0.0f;
        input.recoilPitch = src.gunKick.y;
        input.recoilYaw = src.gunKick.x;
        // Bumps that briefly lose ground contact don't interrupt a sprint.
        input.isSprinting = animator.jumpGrace <= 0.0f
            && input.airTime <= animator.tuning.locomotion.airborneDelay
            && src.locomotion.sprint && input.isMoving
            && isForwardDirection(input.localVelocity.y, input.localVelocity.x);
        return input;
    }

    // Turns the character's motion into an animation state, plays the matching clips, then applies
    // the procedural body turn and spine aim, and reports the gun's aim error through GunAim.
    // Without a model (the animator could not be built) there is no GunAim, so the gun is always ready.
    // Run between shooterUpdate and shooterResolve.
    inline void playerAnimate(entt::registry& reg, float dt) {
        const auto& camera = reg.ctx().get<roj::Camera>();

        reg.view<const Player, PlayerRig, BodyFacing, const LocomotionSpec, Locomotion, const Shooter, const AimTarget>().each(
            [&](entt::entity entity, const Player&, PlayerRig& rig, BodyFacing& body, const LocomotionSpec& locomotionSpec,
                Locomotion& locomotion, const Shooter& shooter, const AimTarget& aimTarget) {

                if (!rig.failed && !reg.all_of<PlayerAnimator>(entity))
                    playerBuildAnimator(reg, entity);   // sets PlayerRig::failed when the graph cannot be built

                auto* animator = reg.try_get<PlayerAnimator>(entity);
                if (!animator) {
                    reg.remove<GunAim>(entity);
                    return;
                }
                auto& animPlayer = reg.get<roj::AnimationPlayer>(animator->rig);

                const auto* recoil = reg.try_get<Recoil>(entity);
                const auto* kick = reg.try_get<CameraKick>(entity);
                const PlayerAnimationSources sources{
                    locomotionSpec, locomotion, shooter, aimTarget,
                    recoil ? recoil->gun.current : glm::vec2(0.0f),
                    kick ? kick->applied.x : 0.0f };
                const PlayerAnimationInput input = playerBuildAnimationInput(reg, entity, sources, *animator, camera, dt);

                const float frames = dt * 60.0f;
                playerTransition(*animator, animPlayer, input, dt);
                const float sprintWeight = playerUpdateAnimations(*animator, animPlayer, input, frames);

                playerUpdateBodyYaw(body, input, frames);
                reg.patch<roj::Transform>(entity, [&](roj::Transform& t) {
                    t.rotation = glm::quat(glm::vec3(0.0f, body.yaw + body.modelOffset, 0.0f));
                    });

                entt::entity muzzleNode = entt::null;   // absent when the aim rig is disabled
                if (const auto* muzzle = reg.try_get<Muzzle>(entity)) muzzleNode = muzzle->node;
                const float aimError = playerAimSpine(reg, *animator, muzzleNode, input, sprintWeight, frames);

                reg.get_or_emplace<GunAim>(entity).error = aimError;
                });
    }

}  // namespace game
