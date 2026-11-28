#pragma once

// Player gameplay. The player is just an entity carrying a PlayerController component; the
// functions below are plain passes over every entity that has one. They run in this order each
// frame (see game.h):
//
//   playerInput  - read input, write intent (moveDir, jump, sprint, attacking, aiming) into the component
//   playerMove   - feed that intent to the physics character
//   (physics step happens in game.h)
//   playerSync   - copy the simulated position into Transform, move the camera (mouse look), drive the
//                  animations, turn the body and aim the spine where the camera looks

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/gtx/quaternion.hpp>
#include <app/input.h>
#include <animation/animation.h>
#include <entity/camera.h>
#include <entity/transform.h>
#include <entity/tps_camera.h>
#include <physics/jolt.h>

#include <game/config.h>
#include <game/controls.h>
#include <game/model.h>

namespace game {

    struct PlayerController {
        // Tuning, copied from PlayerSpec at spawn.
        float moveSpeed = 0.0f;
        float facingOffset = 0.0f;

        // State.
        float bodyYaw = 0.0f;        // radians; where the legs face (same convention as camera yaw)
        float bodyTargetYaw = 0.0f;  // where the legs are turning to while standing still
        glm::vec3 moveDir{ 0.0f };   // camera-relative input direction for this frame (world space)
        glm::vec2 localMoveDir{ 0.0f }; // same direction for picking clips: +X right, +Y forward
        bool jump = false;
        bool sprint = false;         // sprint key is held
        bool moving = false;         // movement input is non-zero  -> AnimMoving trigger
        bool attacking = false;      // left mouse button is held   -> AnimAttacking trigger
        bool aiming = false;         // aim intent: T toggles (or holds, see kAimIsToggle); camera eases toward it
        float aimWeight = 0.0f;      // 0..1 eased aim blend, copied from the camera each frame
        glm::vec3 aimPoint{ 0.0f };  // world point under the crosshair; valid while aimWeight > 0
    };

    struct PlayerAnimationInput {
        /// +X is the character's right (see kStrafeSign), +Y is forward, relative to where the player looks
        glm::vec2 local_movement_direction{ 0.0f };
        bool is_sprinting = false;
        bool just_jumped = false;
        bool is_grounded = true;
        float look_yaw = 0.0f;                     // radians, camera yaw
        glm::vec3 aim_direction{ 0.0f, 0.0f, 1.0f }; // world space, unit length (camera forward)
        float aim_weight = 0.0f;                   // 0 = hip, 1 = fully aiming
        glm::vec3 aim_point{ 0.0f };               // world space, point under the crosshair
    };

    // ---- Animation data -----------------------------------------------------------------------

    // Clip names in the character asset.
    struct PlayerAnims {
        std::string forward = "WalkForward",
            back = "WalkBackward",
            idle = "Idle",
            left = "StrafeLeft",
            right = "StrafeRight",
            jump = "FallingIdle",
            falling = "FallingIdle",
            land = "JumpDown",
            sprint = "RifleRun";
    };

    enum class AnimationName : std::size_t {
        IdleLowerBody,
        IdleUpperBody,
        Forward,
        Back,
        Left,
        Right,
        Jump,
        Falling,
        Land,
        Sprint,
        Count,
    };

    inline constexpr std::size_t kAnimationCount = static_cast<std::size_t>(AnimationName::Count);

    enum class LowerBodyState {
        Idle,
        Forward,
        Back,
        Left,
        Right,
        Jump,
        Falling,
        Land,
    };

    // Component: added to the player once its model has loaded and its animation graph is built.
    struct PlayerAnimator {
        entt::entity rig = entt::null;                      // entity that owns the AnimationPlayer
        entt::entity spineTarget = entt::null;              // procedural node: Spine -> this -> Spine1
        entt::entity bulletPoint = entt::null;              // node whose forward axis gets aimed
        std::array<entt::id_type, kAnimationCount> nodes{}; // AnimationName -> graph node
        float landDuration = 0.0f;

        LowerBodyState lowerBody = LowerBodyState::Idle;
        bool wasGrounded = true;     // grounded state seen on the previous frame
        float jumpGrace = 0.0f;      // time left during which ground contact is ignored

        entt::id_type node(AnimationName name) const { return nodes[static_cast<std::size_t>(name)]; }
    };

    // The part of the landing animation that must play before sprinting may cancel it.
    inline constexpr float kMostlyLandedTime = 0.25f;
    // Physics may still report ground contact right after take-off (e.g. no fixed step ran yet).
    inline constexpr float kJumpGraceTime = 0.1f;

    // Procedural tuning. "Per frame" values are for 60 FPS and get scaled by dt.
    inline const float kStationaryTurnThreshold = glm::radians(45.0f);
    inline constexpr float kStationaryTurnLerp = 0.05f;                    // per frame
    inline constexpr float kSpineAimMaxAngle = 0.1f;                       // radians per frame
    inline constexpr float kSpineIntoSprintMaxAngle = 0.01f;               // radians per frame
    // How far the spine target is biased back to its neutral pose, so the character doesn't hunch
    // sideways to aim. The gun can rest up to this many radians off target; 0 aims exactly.
    inline constexpr float kSpineUpwardsPull = 0.1f;
    inline const glm::vec3 kGunForward{ 0.0f, 0.0f, 1.0f };                // in bulletPoint space

    // Aiming. Everything here is blended in by the camera's aim weight, so nothing snaps.
    inline constexpr bool kAimIsToggle = true;          // true: T toggles aim; false: aim while T is held
    inline constexpr float kAimMoveSpeedScale = 0.65f;  // walk speed multiplier while aiming (sprint is off)
    inline const float kAimTurnThreshold = glm::radians(4.0f);  // standing still: legs follow the look direction closely
    inline constexpr float kAimTurnLerp = 0.25f;                // per frame, body turn rate while aiming
    inline constexpr float kSpineAimingMaxAngle = 0.25f;        // radians per frame, spine catches up faster while aiming
    inline constexpr float kAimRange = 100.0f;                  // how far the crosshair ray looks for a target

    // Which side of the camera's right axis plays StrafeRight. -1: the character's right is the
    // opposite of the camera's +right (e.g. a model that appears mirrored after import). Flip to 1
    // if A and D play each other's strafe clips.
    inline constexpr float kStrafeSign = -1.0f;

    // "Masks out" groups: a clip with LOWER_BODY_MASK does not affect the lower body.
    inline constexpr std::uint32_t LOWER_BODY_MASK_GROUP = 1;
    inline constexpr std::uint64_t LOWER_BODY_MASK = std::uint64_t{ 1 } << LOWER_BODY_MASK_GROUP;
    inline constexpr std::uint32_t UPPER_BODY_MASK_GROUP = 2;
    inline constexpr std::uint64_t UPPER_BODY_MASK = std::uint64_t{ 1 } << UPPER_BODY_MASK_GROUP;

    // ---- Graph setup --------------------------------------------------------------------------

    inline void mixamoRig(roj::AnimationPlayer& pl, const roj::Rig& rig) {
        enum class MaskTag { Upper, Lower, Both };
        struct RigTargetMask {
            const char* name;
            bool applyDescendants;
            MaskTag mask;
        };

        static constexpr RigTargetMask masks[] = {
            { "mixamorig:Spine2",     true,  MaskTag::Upper },
            { "mixamorig:LeftUpLeg",  true,  MaskTag::Lower },
            { "mixamorig:RightUpLeg", true,  MaskTag::Lower },
            { "mixamorig:Spine",      false, MaskTag::Lower },
            { "mixamorig:Hips",       false, MaskTag::Lower },
            { "mixamorig:Spine1",     false, MaskTag::Both },
        };

        const std::size_t nodeCount = rig.nodes.size();
        std::vector<bool> inSubtree;

        for (const auto& [name, applyDescendants, maskTag] : masks) {
            const std::size_t target = roj::rigFindNode(rig, name);
            if (target >= nodeCount)
                continue; // bone not found

            inSubtree.assign(nodeCount, false);

            // descendants always have a higher index than target
            for (std::size_t node = target; node < nodeCount; ++node) {
                if (node != target) {
                    const std::size_t parent = rig.parents[node];
                    // parent < node also skips roots marked as self or out of range
                    if (parent >= node || !inSubtree[parent])
                        continue;
                }
                inSubtree[node] = true;

                if (maskTag == MaskTag::Upper || maskTag == MaskTag::Both)
                    pl.basegraph.insertMaskGroup(node, UPPER_BODY_MASK_GROUP);
                if (maskTag == MaskTag::Lower || maskTag == MaskTag::Both)
                    pl.basegraph.insertMaskGroup(node, LOWER_BODY_MASK_GROUP);

                if (!applyDescendants)
                    break;
            }
        }
    }

    // Inserts a node between Spine1 and its parent. Animation only writes to rig nodes, so this
    // node's rotation is ours: it bends the whole upper body on top of whatever clip is playing.
    inline void playerAttachProceduralTargets(entt::registry& reg, const roj::Rig& rig, PlayerAnimator& animator) {
        const std::size_t nodeCount = rig.nodes.size();
        const std::size_t spine1 = roj::rigFindNode(rig, "mixamorig:Spine1");
        const std::size_t bullet = roj::rigFindNode(rig, "BlasterN");
        if (spine1 >= nodeCount || bullet >= nodeCount) {
            std::cerr << "player aim disabled: mixamorig:Spine1 or BlasterN not found in rig\n";
            return;
        }
        const std::size_t parent = rig.parents[spine1];
        if (parent >= spine1) {
            std::cerr << "player aim disabled: mixamorig:Spine1 has no parent node\n";
            return;
        }

        const entt::entity target = reg.create();
        reg.emplace<roj::Transform>(target);
        // insert(node, child, parent): parent -> node -> child
        if (!roj::Transform::insert(reg, target, rig.nodes[spine1], rig.nodes[parent])) {
            std::cerr << "player aim disabled: could not insert the spine target\n";
            reg.destroy(target);
            return;
        }

        animator.spineTarget = target;
        animator.bulletPoint = rig.nodes[bullet];
    }

    // Builds the player's animation graph. Does nothing until the model has been instantiated.
    //
    //   root
    //   |- full_body          : Sprint
    //   |- additive
    //      |- lower_body_blend : idle (lower), walk, strafe, jump, falling, land
    //      |- upper_body_blend : idle (upper)
    inline void playerBuildAnimator(entt::registry& reg, entt::entity entity) {
        if (reg.all_of<ModelRequest>(entity)) return;   // still loading

        const auto* model = reg.try_get<roj::Transform::Node>(entity);
        if (!model) return;
        const entt::entity rigOwner = model->target;
        if (!reg.all_of<roj::Rig>(rigOwner)) return;

        auto& player = reg.get_or_emplace<roj::AnimationPlayer>(rigOwner);

        PlayerAnimator animator;
        animator.rig = rigOwner;

        const auto full_body = player.basegraph.emplaceBlend(1.0f, 0);
        const auto add_node = player.basegraph.emplaceAdditiveBlend(1.0f, 0);
        const auto lower_body_blend = player.basegraph.emplaceBlend(1.0f, add_node);
        const auto upper_body_blend = player.basegraph.emplaceBlend(1.0f, add_node);

        const PlayerAnims names;
        auto addAnim = [&](AnimationName anim, const std::string& clipName, std::uint64_t mask, entt::id_type parent) {
            const entt::entity clip = roj::animationFindClip(reg, clipName);
            animator.nodes[static_cast<std::size_t>(anim)] =
                player.basegraph.emplaceClip(clip, mask, 1.0f, parent);
            if (anim == AnimationName::Land)
                animator.landDuration = reg.get<roj::AnimationClip>(clip).duration;
            };

        addAnim(AnimationName::Forward, names.forward, UPPER_BODY_MASK, lower_body_blend);
        addAnim(AnimationName::Back, names.back, UPPER_BODY_MASK, lower_body_blend);
        addAnim(AnimationName::IdleUpperBody, names.idle, LOWER_BODY_MASK, upper_body_blend);
        addAnim(AnimationName::IdleLowerBody, names.idle, UPPER_BODY_MASK, lower_body_blend);
        addAnim(AnimationName::Left, names.left, UPPER_BODY_MASK, lower_body_blend);
        addAnim(AnimationName::Right, names.right, UPPER_BODY_MASK, lower_body_blend);
        addAnim(AnimationName::Jump, names.jump, UPPER_BODY_MASK, lower_body_blend);
        addAnim(AnimationName::Falling, names.falling, UPPER_BODY_MASK, lower_body_blend);
        addAnim(AnimationName::Land, names.land, UPPER_BODY_MASK, lower_body_blend);
        // No mask, so Sprint drives the whole body.
        addAnim(AnimationName::Sprint, names.sprint, 0, full_body);

        mixamoRig(player, reg.get<roj::Rig>(rigOwner));
        player.threadedgraph.rebuild(player.basegraph);
        playerAttachProceduralTargets(reg, reg.get<roj::Rig>(rigOwner), animator);

        reg.emplace<PlayerAnimator>(entity, animator);
    }

    // ---- Playback -----------------------------------------------------------------------------

    inline bool animationRepeats(AnimationName name) {
        return name != AnimationName::Jump && name != AnimationName::Land;
    }

    // Starts the animation if it is not active yet; an active one keeps its current time.
    inline void playAnimation(roj::AnimationPlayer& player, const PlayerAnimator& animator, AnimationName name) {
        const auto [it, inserted] = player.animations.try_emplace(animator.node(name));
        roj::ActiveAnimation& anim = it->second;
        if (inserted) anim.playing = true;   // only on start, so a finished clip stays finished
        anim.speed = (name == AnimationName::Land) ? 2.0f :1.0f;
        anim.loop = animationRepeats(name);
        anim.weight = 1.0f;
    }

    inline void stopAnimation(roj::AnimationPlayer& player, const PlayerAnimator& animator, AnimationName name) {
        player.animations.erase(animator.node(name));
    }

    inline const roj::ActiveAnimation* findAnimation(const roj::AnimationPlayer& player,
        const PlayerAnimator& animator, AnimationName name) {
        const auto it = player.animations.find(animator.node(name));
        return it == player.animations.end() ? nullptr : &it->second;
    }

    // For non-looping clips only.
    inline bool animationFinished(const roj::ActiveAnimation& anim, float duration) {
        return !anim.playing || anim.time >= duration;
    }

    // ---- State handling -----------------------------------------------------------------------

    // The cardinal direction most aligned with dir. Diagonals resolve to Forward / Back.
    inline LowerBodyState cardinalState(const glm::vec2& dir) {
        if (std::abs(dir.y) + 1e-3f >= std::abs(dir.x))
            return dir.y >= 0.0f ? LowerBodyState::Forward : LowerBodyState::Back;
        return dir.x >= 0.0f ? LowerBodyState::Right : LowerBodyState::Left;
    }

    inline void playerTransition(PlayerAnimator& animator, const roj::AnimationPlayer& player,
        const PlayerAnimationInput& input) {
        switch (animator.lowerBody) {
        case LowerBodyState::Land: {
            const auto* land = findAnimation(player, animator, AnimationName::Land);
            if (!land || animationFinished(*land, animator.landDuration))
                animator.lowerBody = LowerBodyState::Idle;
            break;
        }
        case LowerBodyState::Jump:
            // No jump anim for now as it looks slow.
            animator.lowerBody = LowerBodyState::Falling;
            break;
        case LowerBodyState::Falling:
            if (input.is_grounded)
                animator.lowerBody = LowerBodyState::Land;
            break;
        default:
            if (input.just_jumped)
                animator.lowerBody = LowerBodyState::Jump;
            else if (glm::length(input.local_movement_direction) < 0.1f)
                animator.lowerBody = LowerBodyState::Idle;
            else
                animator.lowerBody = cardinalState(input.local_movement_direction);
            break;
        }
    }

    inline AnimationName lowerBodyAnimation(LowerBodyState state) {
        switch (state) {
        case LowerBodyState::Forward: return AnimationName::Forward;
        case LowerBodyState::Back:    return AnimationName::Back;
        case LowerBodyState::Left:    return AnimationName::Left;
        case LowerBodyState::Right:   return AnimationName::Right;
        case LowerBodyState::Jump:    return AnimationName::Jump;
        case LowerBodyState::Falling: return AnimationName::Falling;
        case LowerBodyState::Land:    return AnimationName::Land;
        case LowerBodyState::Idle:    break;
        }
        return AnimationName::IdleLowerBody;
    }

    // Sprinting doesn't wait for the whole landing animation, only for its impact part.
    inline bool shouldPlaySprint(const PlayerAnimator& animator, const roj::AnimationPlayer& player,
        const PlayerAnimationInput& input) {
        if (!input.is_sprinting) return false;

        const auto* land = findAnimation(player, animator, AnimationName::Land);
        if (!land)
            // Don't sprint if we are about to start the landing animation.
            return animator.lowerBody != LowerBodyState::Land;

        return animator.lowerBody != LowerBodyState::Land
            || land->time > kMostlyLandedTime
            || animationFinished(*land, animator.landDuration);
    }

    // Makes the set of active animations match the state. Switches are immediate, so anything
    // that should not be visible is removed from the player.
    inline void playerUpdateAnimations(const PlayerAnimator& animator, roj::AnimationPlayer& player,
        const PlayerAnimationInput& input) {
        const bool sprinting = shouldPlaySprint(animator, player, input);
        const AnimationName lower = lowerBodyAnimation(animator.lowerBody);

        auto wanted = [&](AnimationName name) {
            if (sprinting) return name == AnimationName::Sprint;
            return name == lower || name == AnimationName::IdleUpperBody;
            };

        for (std::size_t i = 0; i < kAnimationCount; ++i) {
            const auto name = static_cast<AnimationName>(i);
            if (wanted(name))
                playAnimation(player, animator, name);
            else
                stopAnimation(player, animator, name);
        }
    }

    // ---- Procedural animation -----------------------------------------------------------------

    inline float wrapAngle(float radians) {
        return std::remainder(radians, glm::two_pi<float>());
    }

    // Rotates from `from` toward `to` by at most maxAngle radians.
    inline glm::quat rotateTowards(const glm::quat& from, const glm::quat& to, float maxAngle) {
        const float cosHalf = glm::min(std::abs(glm::dot(from, to)), 1.0f);
        const float angle = 2.0f * std::acos(cosHalf);
        if (angle <= maxAngle) return to;
        return glm::normalize(glm::slerp(from, to, maxAngle / angle));
    }

    // Turns the legs. Standing still, they stay planted until the player looks too far to one
    // side and then step round; otherwise they follow the look direction.
    inline void playerUpdateBodyYaw(PlayerController& p, const PlayerAnimationInput& input, float frames) {
        const bool stationary = glm::length(input.local_movement_direction) < 0.1f
            && input.is_grounded && !input.is_sprinting;
        // While aiming the legs stay close to the look direction instead of waiting for 45 degrees.
        const float threshold = glm::mix(kStationaryTurnThreshold, kAimTurnThreshold, input.aim_weight);
        const float turnLerp = glm::mix(kStationaryTurnLerp, kAimTurnLerp, input.aim_weight);

        if (stationary) {
            // Measured from the target, so a fast mouse flick can't make the target overshoot.
            const float offset = wrapAngle(input.look_yaw - p.bodyTargetYaw);
            if (offset > threshold)
                p.bodyTargetYaw = wrapAngle(p.bodyTargetYaw + threshold);
            else if (offset < -threshold)
                p.bodyTargetYaw = wrapAngle(p.bodyTargetYaw - threshold);
        }
        else {
            p.bodyTargetYaw = input.look_yaw;
        }

        const float alpha = 1.0f - std::pow(1.0f - turnLerp, frames);
        const float goal = stationary ? p.bodyTargetYaw : input.look_yaw;
        p.bodyYaw = wrapAngle(p.bodyYaw + wrapAngle(goal - p.bodyYaw) * alpha);
    }

    // False for matrices that can't be used to find a direction: all zero, collapsed or non-finite.
    inline bool isUsableBasis(const glm::mat3& m) {
        const glm::vec3 x = m * glm::vec3(1.0f, 0.0f, 0.0f);
        const glm::vec3 y = m * glm::vec3(0.0f, 1.0f, 0.0f);
        const glm::vec3 z = m * glm::vec3(0.0f, 0.0f, 1.0f);
        for (const glm::vec3& axis : { x, y, z }) {
            const float lengthSq = glm::dot(axis, axis);
            if (!std::isfinite(lengthSq) || lengthSq < 1e-12f) return false;
        }
        // Volume relative to the axis lengths, so a small model scale (0.01) is still accepted.
        const float volume = glm::dot(glm::normalize(x), glm::cross(glm::normalize(y), glm::normalize(z)));
        return std::abs(volume) > 0.5f;
    }

    inline bool isFiniteRotation(const glm::quat& q) {
        return std::isfinite(q.w) && std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z);
    }

    // Bends the spine so the gun points along aim_direction, or lets the sprint clip take over.
    // While aiming, the target blends toward the crosshair point: the gun sits beside the camera,
    // so pointing it parallel to the camera would miss the crosshair by that offset.
    // Reads last frame's global matrices, so it closes in on the target over a few frames.
    inline void playerAimSpine(entt::registry& reg, const PlayerAnimator& animator,
        const PlayerAnimationInput& input, float frames) {
        if (animator.spineTarget == entt::null) return;

        const glm::quat neutral(1.0f, 0.0f, 0.0f, 0.0f);
        glm::quat current = reg.get<roj::Transform>(animator.spineTarget).rotation;
        if (!isFiniteRotation(current)) current = neutral;
        glm::quat next = current;

        if (input.is_sprinting) {
            next = rotateTowards(current, neutral, kSpineIntoSprintMaxAngle * frames);
        }
        else {
            const auto* spineGlobal = reg.try_get<roj::Transform::GlobalMatrix>(animator.spineTarget);
            const auto* gunGlobal = reg.try_get<roj::Transform::GlobalMatrix>(animator.bulletPoint);
            if (!spineGlobal || !gunGlobal) return;

            // Not computed yet on the frame the spine target is inserted.
            const glm::mat3 spineBasis(*spineGlobal);
            const glm::mat3 gunBasis(*gunGlobal);
            if (!isUsableBasis(spineBasis) || !isUsableBasis(gunBasis)) return;

            const glm::vec3 gunForward = glm::normalize(gunBasis * kGunForward);

            glm::vec3 aimDir = input.aim_direction;
            if (input.aim_weight > 0.0f) {
                const glm::mat4 gunMatrix(*gunGlobal);
                const glm::vec3 toPoint = input.aim_point - glm::vec3(gunMatrix[3]);
                const float distSq = glm::dot(toPoint, toPoint);
                if (distSq > 1e-4f) {
                    const glm::vec3 blended = glm::mix(aimDir, toPoint * (1.0f / std::sqrt(distSq)), input.aim_weight);
                    if (glm::dot(blended, blended) > 1e-6f) aimDir = glm::normalize(blended);
                }
            }
            // No hunch-correction while aiming: the gun should rest exactly on target.
            const float upwardsPull = glm::mix(kSpineUpwardsPull, 0.0f, input.aim_weight);
            const float aimMaxAngle = glm::mix(kSpineAimMaxAngle, kSpineAimingMaxAngle, input.aim_weight);

            // Both directions in the spine target's own space, where its rotation is applied.
            const glm::mat3 toLocal = glm::inverse(spineBasis);
            const glm::quat alignment = glm::rotation(
                glm::normalize(toLocal * gunForward),
                glm::normalize(toLocal * aimDir));

            const glm::quat aimed = glm::normalize(current * alignment);
            const glm::quat pulledUp = rotateTowards(aimed, neutral, upwardsPull);
            next = rotateTowards(current, pulledUp, aimMaxAngle * frames);
        }

        if (!isFiniteRotation(next)) next = neutral;
        reg.patch<roj::Transform>(animator.spineTarget, [&](roj::Transform& t) { t.rotation = next; });
    }

    // ---- Passes -------------------------------------------------------------------------------

    // Spawns the player model, gives it a physics character, and sets up the third-person camera.
    // The camera follows the PlayerController entity, so the config supports a single player.
    inline entt::entity playerSpawn(entt::registry& reg, const PlayerSpec& spec) {
        const entt::entity entity = spawnModel(reg, spec.model);

        auto& player = reg.emplace<PlayerController>(entity);
        player.moveSpeed = spec.moveSpeed;
        player.facingOffset = spec.facingOffset;
        player.bodyYaw = glm::radians(spec.model.transform.rotationDeg.y) - spec.facingOffset;
        player.bodyTargetYaw = player.bodyYaw;

        roj::physicsAddCharacter(reg, entity);   // reads the Transform for its spawn position

        auto& tps = reg.ctx().emplace<roj::ThirdPersonController>();
        tps.probe = &roj::physicsCameraProbe;
        tps.probeUser = &reg;

        return entity;
    }

    inline void playerInput(entt::registry& reg, float /*dt*/) {
        auto& camera = reg.ctx().get<roj::Camera>();
        auto& input = reg.ctx().get<roj::Input>();

        const glm::vec3 dir = roj::thirdPersonMoveDirection(&camera, input);
        const bool jump = input.pressed & ActJump;
        const bool sprintHeld = (input.held & ActSprint) != 0;
        const bool sprintPressed = (input.pressed & ActSprint) != 0;
        // Aim keys only count while the mouse is captured, like movement, so typing in UI is safe.
        const bool aimPressed = input.mouseCaptured && (input.mousePressed & roj::MouseRight) != 0;
        const bool aimHeld = input.mouseCaptured && (input.mouseHeld & roj::MouseRight) != 0;
        const bool moving = glm::dot(dir, dir) > 1e-6f;
        const bool attacking = (input.mousePressed & roj::MouseLeft) != 0;

        // Taken now, against the same camera yaw that produced dir.
        const glm::vec2 localDir{
            kStrafeSign * glm::dot(dir, roj::cameraPlanarRight(&camera)),
            glm::dot(dir, roj::cameraPlanarForward(&camera)) };

        reg.view<PlayerController>().each([&](PlayerController& p) {
            if (kAimIsToggle) {
                if (!input.mouseCaptured) p.aiming = false;      // losing the mouse leaves aim mode
                else if (aimPressed) p.aiming = !p.aiming;
                else if (p.aiming && sprintPressed) p.aiming = false;   // starting a sprint leaves aim mode
            }
            else {
                p.aiming = aimHeld;
            }

            p.moveDir = dir;
            p.localMoveDir = localDir;
            p.jump = jump;
            p.sprint = sprintHeld && !p.aiming;
            p.moving = moving;
            p.attacking = attacking;
            });
    }

    inline void playerMove(entt::registry& reg, float physDt) {
        reg.view<PlayerController>().each([&](entt::entity entity, PlayerController& p) {
            const float speed = p.moveSpeed * glm::mix(1.0f, kAimMoveSpeedScale, p.aimWeight);
            roj::physicsCharacterMove(reg, entity,
                { p.moveDir.x * speed, 0.0f, p.moveDir.z * speed }, p.jump, physDt);
            });
    }

    // Ground query, kept in one place. Adjust to match physics/jolt.h.
    inline bool playerIsGrounded(entt::registry& reg, entt::entity entity) {
        return roj::physicsCharacterGrounded(reg, entity);
    }

    // Turns the player's intent into an animation state, plays the matching clips, then applies the
    // procedural body turn and spine aim.
    // Does nothing until the model has loaded.
    inline void playerAnimate(entt::registry& reg, float dt) {
        const auto& camera = reg.ctx().get<roj::Camera>();

        reg.view<PlayerController>().each([&](entt::entity entity, PlayerController& p) {
            if (!reg.all_of<PlayerAnimator>(entity))
                playerBuildAnimator(reg, entity);

            auto* animator = reg.try_get<PlayerAnimator>(entity);
            if (!animator) return;
            auto& player = reg.get<roj::AnimationPlayer>(animator->rig);

            animator->jumpGrace = glm::max(animator->jumpGrace - dt, 0.0f);

            PlayerAnimationInput input;
            // Based on last frame: the physics step may already have lifted us off the ground.
            input.just_jumped = p.jump && animator->wasGrounded
                && animator->lowerBody != LowerBodyState::Jump
                && animator->lowerBody != LowerBodyState::Falling
                && animator->lowerBody != LowerBodyState::Land;
            if (input.just_jumped)
                animator->jumpGrace = kJumpGraceTime;

            const bool grounded = playerIsGrounded(reg, entity);
            input.is_grounded = grounded && animator->jumpGrace <= 0.0f;
            input.local_movement_direction = p.localMoveDir;
            input.look_yaw = glm::radians(camera.yaw);
            input.aim_direction = roj::cameraRotation(&camera) * glm::vec3(0.0f, 0.0f, 1.0f);
            input.aim_weight = p.aimWeight;
            input.aim_point = p.aimPoint;
            input.is_sprinting = input.is_grounded && p.sprint && p.moving
                && cardinalState(input.local_movement_direction) == LowerBodyState::Forward;

            playerTransition(*animator, player, input);
            playerUpdateAnimations(*animator, player, input);

            const float frames = dt * 60.0f;
            playerUpdateBodyYaw(p, input, frames);
            reg.patch<roj::Transform>(entity, [&](roj::Transform& t) {
                t.rotation = glm::quat(glm::vec3(0.0f, p.bodyYaw + p.facingOffset, 0.0f));
                });
            playerAimSpine(reg, *animator, input, frames);

            animator->wasGrounded = grounded;
            });
    }

    // Jolt -> Transform, then the camera follows the new position.
    inline void playerSync(entt::registry& reg, float dt) {
        auto& camera = reg.ctx().get<roj::Camera>();
        auto& input = reg.ctx().get<roj::Input>();

        reg.view<PlayerController>().each([&](entt::entity entity, PlayerController& p) {
            const glm::vec3 position = roj::physicsCharacterPosition(reg, entity);
            reg.patch<roj::Transform>(entity, [&](roj::Transform& t) {
                t.position = position;
                });

            // Created by playerSpawn, so it exists whenever a PlayerController does.
            auto& tps = reg.ctx().get<roj::ThirdPersonController>();
            tps.aiming = p.aiming;
            roj::thirdPersonUpdate(&tps, &camera, position, input, dt);

            // The camera owns the blend; gameplay (move speed, body turn, spine) just reads it.
            p.aimWeight = tps.aimWeight;
            if (p.aimWeight > 0.0f)
                p.aimPoint = roj::thirdPersonAimPoint(&tps, &camera, kAimRange);
            });

        playerAnimate(reg, dt);   // called from here so game.h doesn't need another pass
    }

}  // namespace game