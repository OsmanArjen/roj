#pragma once

// Playing and fading clips by graph node. Knows nothing about characters, so weapons or props
// can use it too. Returned pointers and references are valid until a clip is added or removed.

#include <entt/core/fwd.hpp>
#include <animation/animation.h>

#include <game/anim/blend.h>

namespace game::anim {

    inline roj::ActiveAnimation* findAnimation(roj::AnimationPlayer& player, entt::id_type node) {
        const auto it = player.animations.find(node);
        return it == player.animations.end() ? nullptr : &it->second;
    }

    inline const roj::ActiveAnimation* findAnimation(const roj::AnimationPlayer& player, entt::id_type node) {
        const auto it = player.animations.find(node);
        return it == player.animations.end() ? nullptr : &it->second;
    }

    // Starts the clip at startWeight if inactive; an active one keeps its time and weight.
    inline roj::ActiveAnimation& playAnimation(roj::AnimationPlayer& player, entt::id_type node,
        float speed, bool loop, float startWeight = 1.0f) {
        const auto [it, inserted] = player.animations.try_emplace(node);
        roj::ActiveAnimation& anim = it->second;
        if (inserted) {
            anim.playing = true;  // only on start, so a finished clip stays finished
            anim.weight = startWeight;
        }
        anim.speed = speed;
        anim.loop = loop;
        return anim;
    }

    inline void stopAnimation(roj::AnimationPlayer& player, entt::id_type node) {
        player.animations.erase(node);
    }

    inline void fadeInAnimation(roj::AnimationPlayer& player, entt::id_type node,
        float speed, bool loop, float keep) {
        const bool wasActive = findAnimation(player, node) != nullptr;
        roj::ActiveAnimation& anim = playAnimation(player, node, speed, loop, kBlendThreshold);
        if (wasActive)
            anim.weight = fadedIn(anim.weight, keep);
    }

    // The clip is removed once it has faded away.
    inline void fadeOutAnimation(roj::AnimationPlayer& player, entt::id_type node, float keep) {
        const auto it = player.animations.find(node);
        if (it == player.animations.end()) return;
        it->second.weight = fadedOut(it->second.weight, keep);
        if (it->second.weight == 0.0f)
            player.animations.erase(it);
    }

    // For non-looping clips only.
    inline bool animationFinished(const roj::ActiveAnimation& anim, float duration) {
        return !anim.playing || anim.time >= duration;
    }

}  // namespace game::anim