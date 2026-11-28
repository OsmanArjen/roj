#pragma once

#include <SDL3/SDL_scancode.h>
#include <app/input.h>

namespace game {

    enum ControlAction : roj::ActionMask {
        ActNudgeUp = roj::ActUser << 0,   // R
        ActNudgeDown = roj::ActUser << 1,   // F
        ActToggleCapture = roj::ActUser << 2,   // P
        ActJump = roj::ActUser << 3,   // Space
        ActToggleView = roj::ActUser << 4,   // V
        ActSprint = roj::ActUser << 5,       // Left Shift (held)
        ActAim = roj::ActUser << 6           // T (toggle, or hold: see kAimIsToggle in player.h)
    };

    inline const roj::KeyBinding kControlBindings[] = {
        { SDL_SCANCODE_R,     ActNudgeUp },
        { SDL_SCANCODE_F,     ActNudgeDown },
        { SDL_SCANCODE_P,     ActToggleCapture },
        { SDL_SCANCODE_SPACE, ActJump },
        { SDL_SCANCODE_V,     ActToggleView },
        { SDL_SCANCODE_LSHIFT, ActSprint },
        { SDL_SCANCODE_T,     ActAim },
    };
}  // namespace game