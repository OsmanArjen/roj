#pragma once

// The one gameplay header that talks to Jolt. Locomotion, animation glue and the camera ask these
// functions instead of reaching into roj::PhysicsCharacter / JPH directly, so a change in
// physics/jolt.h (or a different physics backend) is fixed here and nowhere else.

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>
#include <entity/transform.h>
#include <physics/jolt.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/RayCast.h>

namespace game {

    inline bool characterGrounded(entt::registry& reg, entt::entity e) {
        return roj::physicsCharacterGrounded(reg, e);
    }

    inline glm::vec3 characterPosition(entt::registry& reg, entt::entity e) {
        return roj::physicsCharacterPosition(reg, e);
    }

    // The velocity after the physics step, so walls and slopes are already accounted for.
    inline glm::vec3 characterVelocity(entt::registry& reg, entt::entity e) {
        const JPH::Vec3 v = reg.get<roj::PhysicsCharacter>(e).body->GetLinearVelocity();
        return { v.GetX(), v.GetY(), v.GetZ() };
    }

    // Overwrites the vertical speed (up is positive) and keeps the horizontal speed. Used for the
    // jump cut and the extra fall gravity. This writes to the character's body directly; if jolt.cpp
    // owns vertical motion in another way, do these two things there instead.
    inline void characterSetVerticalVelocity(entt::registry& reg, entt::entity e, float y) {
        auto& character = reg.get<roj::PhysicsCharacter>(e);
        const JPH::Vec3 v = character.body->GetLinearVelocity();
        character.body->SetLinearVelocity(JPH::Vec3(v.GetX(), y, v.GetZ()));
    }

    // Asks physics to move the character with this horizontal velocity (y is ignored), and to jump.
    inline void characterMove(entt::registry& reg, entt::entity e, const glm::vec3& horizontal, bool jump, float dt) {
        roj::physicsCharacterMove(reg, e, { horizontal.x, 0.0f, horizontal.z }, jump, dt);
    }

    // Gravity as a positive number, m/s^2.
    inline float worldGravity(entt::registry& reg) {
        return -reg.ctx().get<roj::PhysicsWorld>().system->GetGravity().GetY();
    }

    // Distance from the feet to static geometry straight below, or negative if none is in range.
    inline float groundDistance(entt::registry& reg, const glm::vec3& feet, float range) {
        constexpr float lift = 0.2f;   // start a little above, in case the feet are touching
        const auto& world = reg.ctx().get<roj::PhysicsWorld>();
        const JPH::RRayCast ray{ JPH::RVec3(feet.x, feet.y + lift, feet.z), JPH::Vec3(0.0f, -(range + lift), 0.0f) };
        JPH::RayCastResult hit;
        if (!world.system->GetNarrowPhaseQuery().CastRay(ray, hit,
            JPH::SpecifiedBroadPhaseLayerFilter(roj::kBroadStatic),
            JPH::SpecifiedObjectLayerFilter(roj::kLayerStatic)))
            return -1.0f;
        return glm::max(hit.mFraction * (range + lift) - lift, 0.0f);
    }

    // System: Jolt -> Transform for every physics character (not only the player).
    inline void characterSyncTransforms(entt::registry& reg) {
        reg.view<roj::PhysicsCharacter, roj::Transform>().each(
            [&](const entt::entity e, const roj::PhysicsCharacter&, const roj::Transform&) {
                const glm::vec3 position = characterPosition(reg, e);
                reg.patch<roj::Transform>(e, [&](roj::Transform& t) {
                    t.position = position;
                    });
            });
    }

}  // namespace game
