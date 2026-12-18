#pragma once

// Animation graph for a humanoid with a split upper and lower body.

#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include <entt/entity/registry.hpp>
#include <animation/animation.h>
#include <entity/transform.h>

#include <game/anim/locomotion.h>
#include <game/anim/tuning.h>

namespace game::anim {

    enum class AnimationName : std::size_t {
        IdleLowerBody, IdleUpperBody, Forward, Back, Left, Right, Falling, Land, Sprint, Count,
    };

    inline constexpr std::size_t kAnimationCount = static_cast<std::size_t>(AnimationName::Count);

    struct ClipNames {
        std::string idle, forward, back, left, right, falling, land, sprint;
    };

    // Everything one animated character needs. Usable as a component as it is.
    struct CharacterAnimator : Locomotion {
        AnimatorTuning tuning;
        entt::entity rig = entt::null;                       // entity that owns the AnimationPlayer
        std::array<entt::id_type, kAnimationCount> nodes{};  // AnimationName -> graph node
        std::array<float, kAnimationCount> durations{};      // AnimationName -> clip length (s)
        entt::id_type sprintBlend = 0;                       // node over Sprint
        entt::id_type splitBlend = 0;                        // additive node, lower + upper

        entt::id_type node(AnimationName name) const { return nodes[static_cast<std::size_t>(name)]; }
        float duration(AnimationName name) const { return durations[static_cast<std::size_t>(name)]; }
    };

    // ---- Bone masks ---------------------------------------------------------------------------

    // A clip whose mask has a group's bit set does not affect that group's bones.
    inline constexpr std::uint32_t kLowerBodyGroup = 1;
    inline constexpr std::uint32_t kUpperBodyGroup = 2;
    inline constexpr std::uint64_t kExcludeLowerBody = std::uint64_t{ 1 } << kLowerBodyGroup;
    inline constexpr std::uint64_t kExcludeUpperBody = std::uint64_t{ 1 } << kUpperBodyGroup;

    enum class BodyPart { Upper, Lower, Both };

    struct BoneMask {
        const char* bone;
        bool includeDescendants;
        BodyPart part;
    };

    inline const std::vector<BoneMask> kMixamoMasks{
        { "mixamorig:Spine2",     true,  BodyPart::Upper },
        { "mixamorig:LeftUpLeg",  true,  BodyPart::Lower },
        { "mixamorig:RightUpLeg", true,  BodyPart::Lower },
        { "mixamorig:Spine",      false, BodyPart::Lower },
        { "mixamorig:Hips",       false, BodyPart::Lower },
        { "mixamorig:Spine1",     false, BodyPart::Both },
    };

    inline void applyBoneMasks(roj::AnimationPlayer& player, const roj::Rig& rig,
        const std::vector<BoneMask>& masks) {
        const std::size_t nodeCount = rig.nodes.size();
        std::vector<bool> inSubtree;

        for (const auto& [bone, includeDescendants, part] : masks) {
            const std::size_t target = roj::rigFindNode(rig, bone);
            if (target >= nodeCount)
                continue;  // bone not found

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

                if (part != BodyPart::Lower)
                    player.basegraph.insertMaskGroup(node, kUpperBodyGroup);
                if (part != BodyPart::Upper)
                    player.basegraph.insertMaskGroup(node, kLowerBodyGroup);

                if (!includeDescendants)
                    break;
            }
        }
    }

    // ---- Graph setup --------------------------------------------------------------------------

    inline bool clipExists(entt::registry& reg, const std::string& name) {
        const entt::entity clip = roj::animationFindClip(reg, name);
        return clip != entt::null && reg.valid(clip) && reg.all_of<roj::AnimationClip>(clip);
    }

    // Builds the graph on rigOwner (which must have a roj::Rig) and fills in `animator`.
    // Returns false, with nothing changed, if a clip is missing.
    //
    //   root
    //   |- full body : Sprint
    //   |- additive
    //      |- lower  : idle (lower), walk, strafe, falling, land
    //      |- upper  : idle (upper)
    inline bool buildCharacterGraph(entt::registry& reg, entt::entity rigOwner, const ClipNames& clips,
        const std::vector<BoneMask>& masks, CharacterAnimator& animator) {
        bool missing = false;
        for (const std::string* name : { &clips.forward, &clips.back, &clips.idle, &clips.left,
                                         &clips.right, &clips.falling, &clips.land, &clips.sprint }) {
            if (!clipExists(reg, *name)) {
                std::cerr << "character animation disabled: clip '" << *name << "' not found in the model\n";
                missing = true;
            }
        }
        if (missing) return false;

        auto& player = reg.get_or_emplace<roj::AnimationPlayer>(rigOwner);
        animator.rig = rigOwner;

        // Start with only the split-body pose visible.
        const auto fullBody = player.basegraph.emplaceBlend(0.0f, 0);
        const auto additive = player.basegraph.emplaceAdditiveBlend(1.0f, 0);
        const auto lower = player.basegraph.emplaceBlend(1.0f, additive);
        const auto upper = player.basegraph.emplaceBlend(1.0f, additive);
        animator.sprintBlend = fullBody;
        animator.splitBlend = additive;

        auto add = [&](AnimationName name, const std::string& clipName, std::uint64_t mask, entt::id_type parent) {
            const entt::entity clip = roj::animationFindClip(reg, clipName);
            const auto index = static_cast<std::size_t>(name);
            animator.nodes[index] = player.basegraph.emplaceClip(clip, mask, 1.0f, parent);
            animator.durations[index] = reg.get<roj::AnimationClip>(clip).duration;
            };

        add(AnimationName::Forward, clips.forward, kExcludeUpperBody, lower);
        add(AnimationName::Back, clips.back, kExcludeUpperBody, lower);
        add(AnimationName::IdleUpperBody, clips.idle, kExcludeLowerBody, upper);
        add(AnimationName::IdleLowerBody, clips.idle, kExcludeUpperBody, lower);
        add(AnimationName::Left, clips.left, kExcludeUpperBody, lower);
        add(AnimationName::Right, clips.right, kExcludeUpperBody, lower);
        add(AnimationName::Falling, clips.falling, kExcludeUpperBody, lower);
        add(AnimationName::Land, clips.land, kExcludeUpperBody, lower);
        add(AnimationName::Sprint, clips.sprint, 0, fullBody);  // no mask: whole body

        applyBoneMasks(player, reg.get<roj::Rig>(rigOwner), masks);
        player.threadedgraph.rebuild(player.basegraph);
        return true;
    }

}  // namespace game::anim