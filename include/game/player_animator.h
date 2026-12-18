#pragma once

// Player glue for game/anim: where clip and bone names come from, plus the procedural spine node
// and muzzle used for aiming. The body turn and spine aim are in player_aim.h.

#include <cstddef>
#include <iostream>

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>

#include <game/map_spec.h>
#include <game/model.h>
#include <game/locomotion.h>
#include <game/player_components.h>
#include <game/shooter.h>

#include <game/anim/character_animator.h>

namespace game {

    using anim::AnimationName;
    using anim::LowerBodyState;
    using anim::approachWeight;
    using anim::blendKeep;
    using anim::fadedIn;
    using anim::fadedOut;
    using anim::kAnimationCount;
    using anim::kBlendThreshold;
    using anim::timeToFall;
    using PlayerMotion = anim::CharacterMotion;

    // Which side of the camera's right axis plays StrafeRight. -1: the character's right is the
    // opposite of the camera's +right. Flip to 1 if A and D play each other's strafe clips.
    inline constexpr float kStrafeSign = -1.0f;

    struct PlayerAnimationInput : anim::LocomotionInput {
        float lookYaw = 0.0f;                        // radians, camera yaw
        glm::vec3 aimDirection{ 0.0f, 0.0f, 1.0f };  // world space, unit length
        glm::vec3 aimPoint{ 0.0f };                  // world space, point under the crosshair
        float stanceWeight = 0.0f;                   // how much the body faces the target
        float recoilPitch = 0.0f;                    // radians the aim target is raised
        float recoilYaw = 0.0f;                      // radians the aim target is turned (see yawedBy)
    };

    struct PlayerAnimator : anim::CharacterAnimator {
        entt::entity spineTarget = entt::null;  // procedural node: Spine -> this -> Spine1
    };

    inline anim::AnimatorTuning playerAnimatorTuning(const LocomotionSpec& locomotion) {
        anim::AnimatorTuning tuning;
        tuning.locomotion.sprintSpeedScale = locomotion.sprintSpeedScale;
        return tuning;
    }

    // Inserts a node between the spine bone and its parent, and records the gun node as the
    // Muzzle. Animation only writes to rig nodes, so the inserted node's rotation is ours.
    // If either bone is missing, aiming is disabled and neither is created.
    inline void playerAttachProceduralTargets(entt::registry& reg, entt::entity entity, const roj::Rig& rig,
        const PlayerRigSpec& names, PlayerAnimator& animator) {
        const std::size_t nodeCount = rig.nodes.size();
        const std::size_t spine = roj::rigFindNode(rig, names.spineBone.c_str());
        const std::size_t gun = roj::rigFindNode(rig, names.gunBone.c_str());
        if (spine >= nodeCount || gun >= nodeCount) {
            std::cerr << "player aim disabled: '" << names.spineBone << "' or '" << names.gunBone
                << "' not found in rig\n";
            return;
        }
        const std::size_t parent = rig.parents[spine];
        if (parent >= spine) {
            std::cerr << "player aim disabled: '" << names.spineBone << "' has no parent node\n";
            return;
        }

        const entt::entity target = reg.create();
        // Explicitly the identity: the aim code treats this rotation as "neutral".
        reg.emplace<roj::Transform>(target, makeTransform({}));
        // insert(node, child, parent): parent -> node -> child
        if (!roj::Transform::insert(reg, target, rig.nodes[spine], rig.nodes[parent])) {
            std::cerr << "player aim disabled: could not insert the spine target\n";
            reg.destroy(target);
            return;
        }

        animator.spineTarget = target;
        reg.emplace<Muzzle>(entity, Muzzle{ rig.nodes[gun] });
    }

    // Does nothing until the model has been instantiated. A missing clip marks the controller as
    // failed, so this is not retried every frame.
    inline void playerBuildAnimator(entt::registry& reg, entt::entity entity) {
        if (reg.all_of<ModelRequest>(entity)) return;  // still loading

        const auto* model = reg.try_get<roj::Transform::Node>(entity);
        if (!model) return;
        const entt::entity rigOwner = model->target;
        if (!reg.all_of<roj::Rig>(rigOwner)) return;

        auto& playerRig = reg.get<PlayerRig>(entity);
        const PlayerRigSpec& names = playerRig.spec;
        const anim::ClipNames clips{ names.idle, names.forward, names.back, names.left,
                                     names.right, names.falling, names.land, names.sprint };

        PlayerAnimator animator;
        animator.tuning = playerAnimatorTuning(reg.get<LocomotionSpec>(entity));
        if (!anim::buildCharacterGraph(reg, rigOwner, clips, anim::kMixamoMasks, animator)) {
            playerRig.failed = true;
            return;
        }

        playerAttachProceduralTargets(reg, entity, reg.get<roj::Rig>(rigOwner), names, animator);
        reg.emplace<PlayerAnimator>(entity, animator);
    }

    inline bool playerIsAirborne(const PlayerAnimator& animator) {
        return anim::isAirborne(animator);
    }

    inline void playerReadMotion(PlayerAnimator& animator, const PlayerMotion& motion,
        float fullSpeed, float dt, PlayerAnimationInput& input) {
        anim::readMotion(animator, animator.tuning.locomotion, motion, fullSpeed, dt, input);
    }

    inline void playerTransition(PlayerAnimator& animator, roj::AnimationPlayer& player,
        const PlayerAnimationInput& input, float dt) {
        anim::transition(animator, player, input, dt);
    }

    inline float playerUpdateAnimations(const PlayerAnimator& animator, roj::AnimationPlayer& player,
        const PlayerAnimationInput& input, float frames) {
        return anim::updatePose(animator, player, input, frames);
    }

}  // namespace game