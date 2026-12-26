#pragma once

// Physics. You put one of two components on an entity that has a Transform. Jolt itself stays inside jolt.cpp.
//
//   PhysicsBody        a wall, a door, a crate, a trigger
//   PhysicsCharacter   something that walks: the player, a guard
//
// The body exists as long as the component does. reg.patch on the component builds it again with the new values.
//
// Every Transform has one owner. Who that is depends on the component next to it:
//
//   Motion::Static      nobody moves it. If you do anyway, the collider goes along
//   Motion::Kinematic   you: write the Transform in a tick. The collider follows, pushes crates and carries who stands on it
//   Motion::Dynamic     physics. If you write the Transform, that is a teleport
//   PhysicsCharacter    physics, as fast as its `velocity` says. Writing the position is a teleport; the rotation is yours
//
// Physics runs in ticks of the same length, and there are more or fewer pictures than ticks:
//
//   physicsRestore                    every Transform back to where its last tick left it
//   your code, physicsStep, events    for every tick that is due
//   physicsShow                       every Transform between its last two ticks, for the picture

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <entt/entity/entity.hpp>
#include <entt/entity/fwd.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace roj {

    enum class Motion : uint8_t { Static, Kinematic, Dynamic };

    // What a body is. That decides what it collides with: the table is at the top of jolt.cpp.
    enum class Layer : uint8_t {
        World,       // walls, doors, lifts
        Prop,        // crates. Everything collides with them. A dynamic body in World counts as one
        Character,   // every PhysicsCharacter
        Debris,      // falls on the world and on props, but nobody bumps into it: shells, splinters
        Trigger,     // stops nothing, but sends Entered and Left
        Count
    };

    // The numbers mean the same as in roj::shapes, so a collider fits the mesh that was made with them. The origin is in
    // the middle, the long axis is Y.
    enum class ShapeType : uint8_t {
        Box,         // size = all of it                        shapes::box(size)
        Sphere,      // size.x = radius                         shapes::sphere(radius)
        Capsule,     // size.x = radius, size.y = the middle    shapes::capsule(radius, cylinderHeight)
        Cylinder,    // size.x = radius, size.y = height        shapes::cylinder(radius, height)
        Cone,        // size.x = radius, size.y = height        shapes::cone(radius, height)
        Mesh,        // what physicsBuildMesh made for the entity `mesh`
    };

    struct PhysicsShape {
        ShapeType    type = ShapeType::Box;
        glm::vec3    size{ 1.0f };
        entt::entity mesh = entt::null;
    };


    struct PhysicsBody {
        PhysicsShape shape;
        Motion       motion = Motion::Static;
        Layer        layer = Layer::World;

        // The rest is for Motion::Dynamic.
        float mass = 1.0f;              // kg
        float friction = 0.5f;
        float restitution = 0.2f;       // how much it bounces, 0 to 1
        float linearDamping = 0.05f;
        float angularDamping = 0.05f;
        bool  continuous = false;       // for small, fast things. Without it they can jump through a thin wall
        bool  reportTouches = false;    // send Touched whenever it hits something
        entt::entity ignore = entt::null;   // passes through this one, e.g. through who threw it

        static void on_construct(entt::registry& reg, entt::entity e);
        static void on_update(entt::registry& reg, entt::entity e);
        static void on_destroy(entt::registry& reg, entt::entity e);
    };

    struct PhysicsCharacter {
        float height = 1.8f;            // to change it (crouching), use reg.patch
        float radius = 0.35f;
        float maxSlopeDeg = 50.0f;      // it slides down steeper ones
        float stepHeight = 0.4f;
        float mass = 70.0f;             // kg, what it weighs on a crate
        float strength = 500.0f;        // N, how hard it pushes

        glm::vec3 velocity{ 0.0f };     // m/s, seen from the ground it stands on. Physics adds gravity and takes away what
                                        // a wall stopped, so after a tick this is how fast it really was. Jump: set y
        float     gravityScale = 1.0f;

        // Written by physicsStep.
        bool         grounded = false;
        entt::entity ground = entt::null;   // what it stands on

        static void on_construct(entt::registry& reg, entt::entity e);
        static void on_update(entt::registry& reg, entt::entity e);
        static void on_destroy(entt::registry& reg, entt::entity e);
    };


    struct Touched { entt::entity entity, other; glm::vec3 point; float speed; };
    struct Entered { entt::entity trigger, other; };
    struct Left { entt::entity trigger, other; };

    // ---- once per program, once per tick, once per frame ----------------------------------------------------------------

    void physicsInit(entt::registry& reg);
    void physicsShutdown(entt::registry& reg);
    void physicsStep(entt::registry& reg, float dt);

    void physicsRestore(entt::registry& reg);             // before the ticks of a frame
    void physicsShow(entt::registry& reg, float alpha);   // after them. alpha: how far on the way to the next tick, 0 to 1


    struct CollisionPart { entt::entity mesh; glm::mat4 at; };

    bool physicsBuildMesh(entt::registry& reg, entt::entity owner, std::span<const CollisionPart> parts);
    bool physicsHasMesh(const entt::registry& reg, entt::entity owner);



    struct RayHit { entt::entity entity; glm::vec3 point, normal; float distance; };

    std::optional<RayHit> physicsRaycast(const entt::registry& reg, const glm::vec3& from, const glm::vec3& direction,
        float range, entt::entity ignore = entt::null);

    std::optional<RayHit> physicsSweep(const entt::registry& reg, const glm::vec3& from, const glm::vec3& direction,
        float range, float radius, entt::entity ignore = entt::null);
    // Everything that is at least partly inside a ball. Each entity once.
    std::vector<entt::entity> physicsOverlap(const entt::registry& reg, const glm::vec3& center, float radius);

    glm::vec3 physicsVelocity(const entt::registry& reg, entt::entity e);
    void physicsSetVelocity(entt::registry& reg, entt::entity e, const glm::vec3& velocity, const glm::vec3& spin = glm::vec3(0.0f));
    void physicsPush(entt::registry& reg, entt::entity e, const glm::vec3& impulse);   // kg m/s, at its centre of mass

    // The box around a body or a character, to draw it.
    struct PhysicsBox { glm::vec3 center, size; glm::quat rotation; };
    std::optional<PhysicsBox> physicsBox(const entt::registry& reg, entt::entity e);

}  // namespace roj
