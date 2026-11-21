#pragma once

#include <memory>

#include <Jolt/Jolt.h>  // must be the first Jolt include
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>

namespace roj {

    inline constexpr JPH::ObjectLayer     kLayerStatic = 0;
    inline constexpr JPH::ObjectLayer     kLayerMoving = 1;
    inline constexpr JPH::BroadPhaseLayer kBroadStatic{ 0 };
    inline constexpr JPH::BroadPhaseLayer kBroadMoving{ 1 };

    // Jolt requires these three small virtual interfaces; they are the only virtuals in the module.
    // Rule encoded: static never collides with static, everything else collides.
    struct PhysicsLayers {
        struct Pair final : JPH::ObjectLayerPairFilter {
            bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
                return a == kLayerMoving || b == kLayerMoving;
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
        JPH::Ref<JPH::CharacterVirtual> body;
        float jumpSpeed = 5.0f;  // m/s, about 1.3 m of height at 9.81 gravity
    };

    struct CharacterDesc {
        float height = 1.8f;   // feet to top of head
        float radius = 0.35f;
        float maxSlopeDeg = 50.0f;
        float mass = 70.0f;
        float jumpSpeed = 15.0f;
    };
    struct StaticMeshCollider {};
    void physicsInit(entt::registry& reg);      // also creates the ground plane
    void physicsShutdown(entt::registry& reg);  // call before the registry is destroyed
    void physicsStep(entt::registry& reg, float dt);
    std::size_t physicsBuildStaticColliders(entt::registry& reg);

    void physicsAddCharacter(entt::registry& reg, entt::entity e, const CharacterDesc& desc = {});
    void physicsCharacterMove(entt::registry& reg, entt::entity e, const glm::vec3& velocity, bool jump, float dt);
    glm::vec3 physicsCharacterPosition(const entt::registry& reg, entt::entity e);

    float physicsCameraProbe(void* user, const glm::vec3& from, const glm::vec3& to);

}  // namespace roj