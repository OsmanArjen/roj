#pragma once

// Components that only the player carries. Everything an AI actor could share (movement, weapon,
// aim, recoil) lives in its own module; what is left here is the player-specific glue data:
// who is the player, how the model is turned, which rig to animate, and the camera kick.
//
// Plain data on purpose: the animation headers (player_animator.h, player_aim.h) can include this
// file to take BodyFacing / PlayerRig without pulling in any system.

#include <cstdint>

#include <glm/glm.hpp>

#include <game/map_spec.h>

namespace game {

    // Marks the entity that reads local input and that the third-person camera follows. The camera
    // supports a single player, so only one entity carries it. Not an empty tag on purpose: EnTT's
    // each() skips empty components, and a marker with a payload is passed like any other.
    struct Player {
        std::uint32_t slot = 0;     // reserved for local multiplayer
    };

    // Where the model faces, apart from where the camera looks.
    struct BodyFacing {
        float yaw = 0.0f;           // radians; where the legs face (same convention as camera yaw)
        float targetYaw = 0.0f;     // where the legs are turning to while standing still
        float modelOffset = 0.0f;   // the model's own forward axis relative to yaw (PlayerSpec::facingOffset)
    };

    // The clip and bone names the animation code looks up, and whether building the graph failed
    // (so it is not retried every frame).
    struct PlayerRig {
        PlayerRigSpec spec;
        bool failed = false;
    };

    // The part of the camera's yaw/pitch that is recoil kick rather than mouse look (degrees), so it
    // can be taken out again next frame.
    struct CameraKick {
        glm::vec2 applied{ 0.0f };  // (yaw, pitch)
    };

}  // namespace game
