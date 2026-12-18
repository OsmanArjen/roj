#pragma once

#include <memory>

#include <Jolt/Jolt.h>  // must be the first Jolt include
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Character/Character.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <Jolt/Physics/Ragdoll/Ragdoll.h>
#include <Jolt/Skeleton/Skeleton.h>
#include <Jolt/Skeleton/SkeletonPose.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>

namespace roj {

    inline constexpr JPH::ObjectLayer     kLayerStatic = 0;
    inline constexpr JPH::ObjectLayer     kLayerMoving = 1;  // characters
    inline constexpr JPH::ObjectLayer     kLayerProp = 2;    // dynamic bodies (projectiles, debris, ...)
    inline constexpr JPH::BroadPhaseLayer kBroadStatic{ 0 };

    // Props always collide with static geometry and with each other. Whether they also collide with
    // characters is a choice: false means shots can't hit (or get stuck inside) the player that fired
    // them, but the player can't push props around either. Flip to true once spawn points are
    // guaranteed to be outside the character capsule.
    inline constexpr bool kPropsCollideWithCharacters = false;
    inline constexpr JPH::BroadPhaseLayer kBroadMoving{ 1 };

    // Jolt requires these three small virtual interfaces; they are the only virtuals in the module.
    // Rules encoded: static never collides with static; everything else collides, except that
    // props vs characters is controlled by kPropsCollideWithCharacters.
    struct PhysicsLayers {
        struct Pair final : JPH::ObjectLayerPairFilter {
            bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
                if (a == kLayerStatic) return b != kLayerStatic;
                if (b == kLayerStatic) return true;
                if (a == b) return true;  // character-character, prop-prop
                return kPropsCollideWithCharacters;
            }
        } pair;

        struct Broad final : JPH::BroadPhaseLayerInterface {
            JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
            JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer l) const override {
                return l == kLayerStatic ? kBroadStatic : kBroadMoving;
            }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
            const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer) const override { return "layer"; }
#endif
        } broad;

        struct ObjVsBroad final : JPH::ObjectVsBroadPhaseLayerFilter {
            bool ShouldCollide(JPH::ObjectLayer l, JPH::BroadPhaseLayer b) const override {
                return l == kLayerStatic ? b == kBroadMoving : true;
            }
        } objVsBroad;
    };

    // Registry ctx variable. Jolt keeps pointers into these, so they are heap-owned and stable.
    struct PhysicsWorld {
        std::unique_ptr<PhysicsLayers>            layers;
        std::unique_ptr<JPH::TempAllocatorImpl>   temp;
        std::unique_ptr<JPH::JobSystemThreadPool> jobs;
        std::unique_ptr<JPH::PhysicsSystem>       system;  // declared last => destroyed first
    };

    // Component: marks an entity as a physics-driven character.
    struct PhysicsCharacter {
        JPH::Ref<JPH::Character> body;
        float jumpSpeed = 15.0f;  // m/s, about 1.3 m of height at 9.81 gravity
    };

    struct CharacterDesc {
        float height = 1.8f;   // feet to top of head
        float radius = 0.35f;
        float maxSlopeDeg = 50.0f;
        float mass = 70.0f;
        float jumpSpeed = 15.0f;
    };
    struct StaticMeshCollider {};

    // ---- Dynamic bodies --------------------------------------------------------------------------
    // Parameters of `size` follow roj::shapes so a collider can be built from the same numbers as
    // its visual mesh:
    //   Box      size = full extents (x, y, z)           shapes::box(size)
    //   Sphere   size.x = radius                         shapes::sphere(radius)
    //   Capsule  size.x = radius, size.y = cylinder h    shapes::capsule(radius, cylinderHeight)
    //   Cylinder size.x = radius, size.y = height        shapes::cylinder(radius, height)
    //   Cone     size.x = radius, size.y = height        shapes::cone(radius, height)
    // All shapes are centered on the entity's origin, long axis along Y.
    enum class ColliderShape { Box, Sphere, Capsule, Cylinder, Cone };

    struct PhysicsBodyDesc {
        ColliderShape shape = ColliderShape::Box;
        glm::vec3 size{ 1.0f };
        float mass = 1.0f;  // kg; inertia is derived from the shape
        float friction = 0.5f;
        float restitution = 0.2f;
        float linearDamping = 0.05f;
        float angularDamping = 0.05f;
        glm::vec3 linearVelocity{ 0.0f };
        glm::vec3 angularVelocity{ 0.0f };
        bool continuousCollision = false;  // sweep against static geometry; use for fast, small bodies
    };

    // Component: the entity's Transform is driven by this Jolt body. Destroying the entity (or
    // removing the component) removes the body from the world.
    struct PhysicsBody {
        JPH::BodyID id;
    };

    // Creates a dynamic body at the entity's Transform (position + rotation) and adds PhysicsBody.
    // Replaces an existing body. False if the shape is invalid or the world is out of bodies.
    bool physicsAddBody(entt::registry& reg, entt::entity e, const PhysicsBodyDesc& desc);
    void physicsRemoveBody(entt::registry& reg, entt::entity e);

    void physicsInit(entt::registry& reg);      // also creates the ground plane
    void physicsShutdown(entt::registry& reg);  // call before the registry is destroyed
    void physicsStep(entt::registry& reg, float dt);
    std::size_t physicsBuildStaticColliders(entt::registry& reg);

    void physicsAddCharacter(entt::registry& reg, entt::entity e, const CharacterDesc& desc = {});
    void physicsCharacterMove(entt::registry& reg, entt::entity e, const glm::vec3& velocity, bool jump, float dt);
    glm::vec3 physicsCharacterPosition(const entt::registry& reg, entt::entity e);
    bool physicsCharacterGrounded(entt::registry& reg, entt::entity e);
    float physicsCameraProbe(void* user, const glm::vec3& from, const glm::vec3& to);

}  // namespace roj