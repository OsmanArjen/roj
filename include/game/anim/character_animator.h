#pragma once

// Turns locomotion state into clip weights. Per character, per frame:
//   readMotion()  ->  transition()  ->  updatePose()

#include <array>
#include <cmath>
#include <cstddef>

#include <game/anim/blend.h>
#include <game/anim/character_graph.h>
#include <game/anim/clip_playback.h>
#include <game/anim/locomotion.h>

namespace game::anim {

    // Same order as walkBlendWeights().
    inline constexpr std::array<AnimationName, 4> kWalkAnimations{
        AnimationName::Forward, AnimationName::Back, AnimationName::Left, AnimationName::Right };

    // The other clips of the lower-body blend.
    inline constexpr std::array<AnimationName, 3> kStillAnimations{
        AnimationName::IdleLowerBody, AnimationName::Falling, AnimationName::Land };

    inline float landLeadTime(const CharacterAnimator& animator) {
        return landLeadTime(animator.tuning.locomotion, animator.duration(AnimationName::Land));
    }

    inline float clipSpeed(const CharacterAnimator& animator, AnimationName name) {
        return name == AnimationName::Land ? animator.tuning.locomotion.landPlaySpeed : 1.0f;
    }

    inline bool animationRepeats(AnimationName name) {
        return name != AnimationName::Land;
    }

    inline roj::ActiveAnimation& playAnimation(roj::AnimationPlayer& player, const CharacterAnimator& animator,
        AnimationName name, float startWeight = 1.0f) {
        return playAnimation(player, animator.node(name), clipSpeed(animator, name),
            animationRepeats(name), startWeight);
    }

    // Advances the state machine and applies what it decided to the landing clip.
    inline void transition(CharacterAnimator& animator, roj::AnimationPlayer& player,
        const LocomotionInput& input, float dt) {
        const entt::id_type landNode = animator.node(AnimationName::Land);

        LandPlayhead land;
        land.duration = animator.duration(AnimationName::Land);
        if (const roj::ActiveAnimation* anim = findAnimation(player, landNode)) {
            land.active = true;
            land.time = anim->time;
            land.finished = animationFinished(*anim, land.duration);
        }

        stepLocomotion(animator, animator.tuning.locomotion, input, land, dt);

        if (land.restart) {
            // A copy that is still fading out keeps its weight; a new one fades in.
            roj::ActiveAnimation& anim =
                playAnimation(player, animator, AnimationName::Land, kBlendThreshold);
            anim.time = land.time;
            anim.playing = true;
        }
        else if (roj::ActiveAnimation* anim = findAnimation(player, landNode)) {
            anim->time = land.time;
        }
    }

    // Step cycle position (0..1) of the most visible walk clip, or negative if none is active.
    inline float walkPhase(const roj::AnimationPlayer& player, const CharacterAnimator& animator) {
        float phase = -1.0f, bestWeight = 0.0f;
        for (const AnimationName name : kWalkAnimations) {
            const roj::ActiveAnimation* anim = findAnimation(player, animator.node(name));
            if (anim && anim->weight > bestWeight && animator.duration(name) > 0.0f) {
                bestWeight = anim->weight;
                phase = std::fmod(anim->time / animator.duration(name), 1.0f);
            }
        }
        return phase;
    }

    inline void blendWalk(const CharacterAnimator& animator, roj::AnimationPlayer& player,
        const LocomotionInput& input, float keep) {
        auto desired =
            walkBlendWeights(input.localVelocity, animator.tuning.locomotion.walkBlendDeadzone);
        if (!animator.tuning.locomotion.blendWalkDirections) {
            desired = {};
            desired[static_cast<std::size_t>(animator.walkClip)] = 1.0f;
        }
        // New clips join the current step cycle. Read it before anything is added or faded.
        const float phase = walkPhase(player, animator);

        for (const AnimationName name : kStillAnimations)
            fadeOutAnimation(player, animator.node(name), keep);

        for (std::size_t i = 0; i < kWalkAnimations.size(); ++i) {
            const AnimationName name = kWalkAnimations[i];
            if (desired[i] <= 0.0f) {
                fadeOutAnimation(player, animator.node(name), keep);
                continue;
            }
            const bool wasActive = findAnimation(player, animator.node(name)) != nullptr;
            roj::ActiveAnimation& anim = playAnimation(player, animator, name, kBlendThreshold);
            if (wasActive)
                anim.weight = approachWeight(anim.weight, desired[i], keep);
            else if (phase >= 0.0f)
                anim.time = phase * animator.duration(name);
        }

        // All walk clips, including those fading out, share the Forward clip's cycle length so
        // their steps stay together.
        const float cycle = animator.duration(AnimationName::Forward);
        if (cycle <= 0.0f) return;
        for (const AnimationName name : kWalkAnimations) {
            if (roj::ActiveAnimation* anim = findAnimation(player, animator.node(name)))
                anim->speed = input.walkRate * animator.duration(name) / cycle;
        }
    }

    inline float blendRateFor(const BlendRates& rates, LowerBodyState state) {
        switch (state) {
        case LowerBodyState::Idle:    return rates.idle;
        case LowerBodyState::Walk:    return rates.walk;
        case LowerBodyState::Falling: return rates.falling;
        case LowerBodyState::Land:    return rates.land;
        }
        return rates.walk;
    }

    inline void updateLowerBody(const CharacterAnimator& animator, roj::AnimationPlayer& player,
        const LocomotionInput& input, float frames) {
        const LowerBodyState state = animator.lowerBody;
        const float keep = blendKeep(blendRateFor(animator.tuning.blend, state), frames);

        if (state == LowerBodyState::Walk) {
            blendWalk(animator, player, input, keep);
            return;
        }

        const AnimationName target = state == LowerBodyState::Falling ? AnimationName::Falling
            : state == LowerBodyState::Land ? AnimationName::Land
            : AnimationName::IdleLowerBody;

        for (const AnimationName name : kWalkAnimations)
            fadeOutAnimation(player, animator.node(name), keep);
        for (const AnimationName name : kStillAnimations) {
            if (name != target)
                fadeOutAnimation(player, animator.node(name), keep);
        }
        fadeInAnimation(player, animator.node(target), clipSpeed(animator, target),
            animationRepeats(target), keep);
    }

    // Moves the blend one frame toward the current state. `frames` is elapsed time in 60 FPS
    // frames. Returns the sprint weight; 0 means none of the sprint pose is left.
    inline float updatePose(const CharacterAnimator& animator, roj::AnimationPlayer& player,
        const LocomotionInput& input, float frames) {
        auto* sprintNode = player.basegraph.tryGet(animator.sprintBlend);
        auto* splitNode = player.basegraph.tryGet(animator.splitBlend);
        if (!sprintNode || !splitNode) return 0.0f;

        const BlendRates& rates = animator.tuning.blend;
        const LowerBodyState state = animator.lowerBody;
        const bool jumpOrLand = state == LowerBodyState::Falling || state == LowerBodyState::Land;

        // Leaving sprint for a jump or landing has to be as quick as the leg clips; so does firing.
        const float rate = jumpOrLand ? blendRateFor(rates, state)
            : input.firing ? rates.sprintFiring : rates.sprint;
        const float keep = blendKeep(rate, frames);

        if (input.isSprinting && !jumpOrLand) {
            playAnimation(player, animator, AnimationName::Sprint).speed = input.sprintRate;
            sprintNode->weight = fadedIn(sprintNode->weight, keep);
            splitNode->weight = fadedOut(splitNode->weight, keep);

            // The split-body clips keep playing until they can no longer be seen.
            if (splitNode->weight == 0.0f) {
                for (std::size_t i = 0; i < kAnimationCount; ++i) {
                    const auto name = static_cast<AnimationName>(i);
                    if (name != AnimationName::Sprint)
                        stopAnimation(player, animator.node(name));
                }
            }
        }
        else {
            splitNode->weight = fadedIn(splitNode->weight, keep);
            sprintNode->weight = fadedOut(sprintNode->weight, keep);
            if (sprintNode->weight == 0.0f)
                stopAnimation(player, animator.node(AnimationName::Sprint));

            updateLowerBody(animator, player, input, frames);
            playAnimation(player, animator, AnimationName::IdleUpperBody).weight = 1.0f;
        }
        return sprintNode->weight;
    }

}  // namespace game::anim