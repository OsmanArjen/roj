#pragma once

// The player's intent producer: raw input in, MoveIntent / AimIntent / TriggerIntent out. This is
// the only place that knows about keys, mouse buttons and the capture state; every system after it
// reads intents. An AI producer would write the same components.

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>
#include <app/input.h>
#include <entity/camera.h>
#include <game/tps_camera.h>

#include <game/controls.h>
#include <game/intent.h>
#include <game/player_components.h>

namespace game {

    // Registry ctx variable; created on first use. Change it at runtime from a settings menu.
    struct PlayerInputConfig {
        bool aimIsToggle = true;    // true: right mouse toggles aim; false: aim while right mouse is held
    };

    inline void playerReadInput(entt::registry& reg) {
        auto& camera = reg.ctx().get<roj::Camera>();
        auto& input = reg.ctx().get<roj::InputState>();
        const PlayerInputConfig cfg = reg.ctx().emplace<PlayerInputConfig>();   // copied: ctx entries can move when the ctx grows

        const glm::vec3 dir = roj::thirdPersonMoveDirection(camera, input);
        // The same direction in the camera's frame, so locomotion can tell "forward" without a camera.
        const glm::vec2 local{ glm::dot(dir, roj::cameraPlanarRight(camera)), glm::dot(dir, roj::cameraPlanarForward(camera)) };
        const bool sprintHeld = (input.held & ActSprint) != 0;
        const bool sprintPressed = (input.pressed & ActSprint) != 0;
        const bool jumpPressed = (input.pressed & ActJump) != 0;
        const bool jumpHeld = (input.held & ActJump) != 0;

        // Mouse buttons only count while the mouse is captured, like movement, so clicking in UI is
        // safe. This is the one place that decides whether input is live: nothing downstream
        // re-checks it.
        const bool captured = input.mouseCaptured;
        const bool aimPressed = captured && roj::inputPressed(input, roj::ActPointerSecondary);
        const bool aimHeld = captured && roj::inputHeld(input, roj::ActPointerSecondary);
        const bool firePressed = captured && roj::inputPressed(input, roj::ActPointerPrimary);
        const bool fireHeld = captured && roj::inputHeld(input, roj::ActPointerPrimary);

        reg.view<const Player, MoveIntent, AimIntent, TriggerIntent>().each(
            [&](const Player&, MoveIntent& move, AimIntent& aim, TriggerIntent& trigger) {
                move.dir = dir;
                move.local = local;
                move.sprint = sprintHeld;
                move.jumpHeld = jumpHeld;
                if (jumpPressed) move.jumpPressed = true;   // latched; locomotion clears it

                if (!cfg.aimIsToggle)
                    aim.aiming = aimHeld;
                else if (!captured)
                    aim.aiming = false;                     // losing the mouse leaves aim mode
                else if (aimPressed)
                    aim.aiming = !aim.aiming;
                else if (aim.aiming && sprintPressed)
                    aim.aiming = false;                     // starting a sprint leaves aim mode

                trigger.held = firePressed || fireHeld;
                trigger.pressed = firePressed;
                trigger.cancel = !captured;                 // losing the mouse cancels a click that hasn't fired
            });
    }

}  // namespace game
