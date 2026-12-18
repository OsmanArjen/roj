#pragma once

#include <SDL3/SDL_scancode.h>   // only for the scancode constants in the table below
#include <entt/entity/registry.hpp>
#include <entt/signal/dispatcher.hpp>
#include <app/input.h>

namespace game {

    enum ControlAction : roj::ActionMask {
        ActNudgeUp = roj::ActUser << 0,   // R
        ActNudgeDown = roj::ActUser << 1,   // F
        ActToggleCapture = roj::ActUser << 2,   // P
        ActJump = roj::ActUser << 3,   // Space
        ActToggleView = roj::ActUser << 4,   // V
        ActSprint = roj::ActUser << 5,       // Left Shift (held)
        ActAim = roj::ActUser << 6           // T. Not read by the game code in this folder: aiming is the
        // secondary pointer action (right mouse, roj::ActPointerSecondary;
        // see playerInput and kAimIsToggle in player_controller.h).
        // Wire it into playerInput or delete it.
    };

    // Raw SDL values, no translation layer. Fire (left mouse) and aim (right mouse) come from the
    // engine's default bindings as roj::ActPointerPrimary / roj::ActPointerSecondary.
    inline constexpr roj::Binding kControlBindings[] = {
        { roj::InputSource::Key, SDL_SCANCODE_R,      ActNudgeUp },
        { roj::InputSource::Key, SDL_SCANCODE_F,      ActNudgeDown },
        { roj::InputSource::Key, SDL_SCANCODE_P,      ActToggleCapture },
        { roj::InputSource::Key, SDL_SCANCODE_SPACE,  ActJump },
        { roj::InputSource::Key, SDL_SCANCODE_V,      ActToggleView },
        { roj::InputSource::Key, SDL_SCANCODE_LSHIFT, ActSprint },
        { roj::InputSource::Key, SDL_SCANCODE_T,      ActAim },
    };

    // Call after platformInit (it creates the dispatcher and handles BindInput). trigger() runs the
    // handler immediately, so the bindings are live before the first poll.
    inline void bindControls(entt::registry& reg) {
        auto& events = reg.ctx().get<entt::dispatcher>();
        for (const roj::Binding& b : kControlBindings)
            events.trigger(roj::BindInput{ b });
    }

}  // namespace game