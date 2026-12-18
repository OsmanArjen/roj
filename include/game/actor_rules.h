#pragma once

// Rules that span modules. Locomotion does not know about weapons and the shooter does not know
// about movement, so the policies that connect them live here, one small system each, where they
// are easy to find and to change.

#include <entt/entity/registry.hpp>

#include <game/intent.h>
#include <game/locomotion.h>
#include <game/shooter.h>

namespace game {

    // Sprint is the raw wish (MoveIntent::sprint) minus whatever forbids it: aiming and firing stop
    // a sprint. Run after the trigger has been read (shooterReadTrigger), because it reads the
    // stance timer. Anything without an AimIntent or a Shooter is simply not blocked by it.
    inline void actorGateSprint(entt::registry& reg) {
        reg.view<const MoveIntent, Locomotion>().each(
            [&](entt::entity e, const MoveIntent& in, Locomotion& loco) {
                const auto* aim = reg.try_get<AimIntent>(e);
                const auto* shooter = reg.try_get<Shooter>(e);
                const bool aiming = aim && aim->aiming;
                const bool firing = shooter && shooter->stanceTime > 0.0f;
                loco.sprint = in.sprint && !aiming && !firing;
            });
    }

}  // namespace game
