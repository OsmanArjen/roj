#pragma once
#include <algorithm>
#include <cstddef>
#include <limits>
#include <string>
#include <vector>

#include <entt/entity/entity.hpp>
#include <glm/vec3.hpp>

namespace roj::scene_ui {

    inline constexpr std::size_t kNoBone = std::numeric_limits<std::size_t>::max(); // same value as kNone in the .cpp

    enum AnimationTab : int { TabPlayback, TabMask, TabBone, TabClips, TabRig };
    enum class SkeletonTool : int { Select, Paint };
    enum class SkeletonColor : int { Mask, Share, Delta };

    // A mask the user saved to reuse on other animations of rigs with the same node count.
    struct SavedMask {
        std::string name;
        std::vector<float> weights;
    };

    // Everything one animation window remembers between frames.
    struct AnimationWindow {
        entt::entity entity = entt::null;     // the entity with the Rig / AnimationPlayer
        bool open = true;
        bool focus = false;                   // bring the window to the front next frame
        int requestTab = -1;                  // switch to this tab next frame
        std::size_t node = kNoBone;           // selected bone
        std::size_t animation = 0;            // the ActiveAnimation the viewport and mask tools act on
        std::size_t copyFrom = 0;             // source for "copy mask"
        entt::entity clip = entt::null;       // clip shown in the Clips tab

        // Viewport: orbit camera around `center`.
        float yaw = 0.6f, pitch = 0.3f, distance = 3.0f;
        glm::vec3 center{ 0.0f };
        bool frameNext = true;
        SkeletonColor colorBy = SkeletonColor::Mask;
        SkeletonTool tool = SkeletonTool::Select;
        bool showNames = false;

        // Brush and mask tools.
        float brush = 1.0f;
        bool subtree = false;
        bool symmetry = false;
        int rampBones = 3;
        char saveName[48] = "";
        std::vector<std::size_t> mirror;      // mirror[i] = left/right counterpart of bone i, or kNoBone
    };

    struct AnimationEditorState {
        std::vector<AnimationWindow> windows;
        std::vector<SavedMask> masks;
    };

    // Opens (or re-focuses) the window of an entity and asks it to show `tab`.
    inline AnimationWindow& animation_window_open(AnimationEditorState& state, entt::entity entity, int tab) {
        auto it = std::find_if(state.windows.begin(), state.windows.end(),
            [&](const AnimationWindow& w) { return w.entity == entity; });
        if (it == state.windows.end()) {
            state.windows.emplace_back();
            it = state.windows.end() - 1;
            it->entity = entity;
        }
        it->open = true;
        it->focus = true;
        it->requestTab = tab;
        return *it;
    }

}