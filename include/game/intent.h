#pragma once

// The shared vocabulary between whoever decides what an actor wants (player input, AI, a replay)
// and the systems that carry it out (locomotion, shooter, recoil, camera). Plain data, no logic
// beyond tiny queries.
//
//   producers   write intents    player_input.h today; an AI pass would write the same components
//   consumers   read intents     locomotion.h, shooter.h, recoil.h, ...
//
// Consumers only ever see these components, so nothing downstream knows whether an actor is the
// player, an enemy or a turret.

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>

namespace game {

    // Where the actor wants to go.
    struct MoveIntent {
        glm::vec3 dir{ 0.0f };      // world-space direction, length 0..1
        glm::vec2 local{ 0.0f };    // the same direction in the producer's frame: x sideways (right positive), y forward
        bool sprint = false;        // the raw wish to sprint; actorGateSprint decides whether it is allowed
        bool jumpHeld = false;
        bool jumpPressed = false;   // latched: producers only ever SET it; locomotionUpdate clears it once it is buffered
    };

    inline bool moveIntentActive(const MoveIntent& m) {
        return glm::dot(m.dir, m.dir) > 1e-6f;
    }

    // Aiming down sights: the wish, the blend, and the point shots converge on.
    struct AimIntent { bool aiming = false; };
    struct AimBlend { float weight = 0.0f; };       // 0 hip .. 1 aimed. Written by whoever owns the blend (the camera for the player)
    struct AimTarget { glm::vec3 point{ 0.0f }; };  // world point shots converge on

    // The trigger, as the owner sees it this frame.
    struct TriggerIntent {
        bool held = false;      // the trigger is down
        bool pressed = false;   // it went down this frame (a click shorter than a frame still counts)
        bool cancel = false;    // drop a click that has not fired yet (e.g. the mouse was released from capture)
    };

    // Archetype helper: everything an actor needs to be aimed.
    inline void aimAttach(entt::registry& reg, entt::entity e) {
        reg.emplace<AimIntent>(e);
        reg.emplace<AimBlend>(e);
        reg.emplace<AimTarget>(e);
    }

}  // namespace game
