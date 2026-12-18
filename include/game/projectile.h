#pragma once

// Shoots dynamic physics shapes from every Shooter that has a Muzzle and a ProjectileGun, while
// its `fire` flag is set. Anything with those components (player, enemy, turret) fires through the
// same code.
//
//   ProjectileGun     per weapon: what a shot is like (speed, lifetime, glow)       - component
//   ProjectileWorld   shared limits: the despawn floor and the live-shot cap        - registry ctx
//   ProjectileAssets  shared meshes and materials, and the shape/colour cycle       - registry ctx
//
//   projectileDespawn(reg, dt)  ages shots and removes old ones
//   projectileFire(reg)         shoots; reads the muzzle's global matrix, so run it AFTER animation
//   projectileUpdate(reg, dt)   both, in that order
//
// Every shot is a renderable (shared mesh + material entities) with a Transform, a Projectile and a
// PhysicsBody. physicsStep writes the simulated pose back into the Transform; destroying the entity
// removes the body.
//
// This file depends on shooter.h and aim_math.h only: not on the player, not on recoil.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/gtx/quaternion.hpp>
#include <entity/shapes.h>
#include <entity/transform.h>
#include <gfx/light.h>
#include <physics/jolt.h>

#include <game/aim_math.h>
#include <game/intent.h>
#include <game/shooter.h>

namespace game {

    struct Projectile {
        float timeLeft = 0.0f;           // seconds until despawn
    };

    // What a shot from this gun is like. How often it fires is ShooterSpec::fireInterval.
    struct ProjectileGun {
        float speed = 100.0f;            // m/s
        float lifetime = 1.0f;           // seconds
        float muzzleOffset = 0.15f;      // pushed this far along the shot direction, clear of the gun mesh
        float lightIntensity = 1.5f;     // every shot carries a point light; 0 = none
        float lightRange = 20.0f;
        bool lightCastsShadows = true;   // up to ProjectileWorld::maxAlive shadow-casting lights: turn off if that costs too much
    };

    // Shared limits. Edit the defaults, or `reg.ctx().emplace<ProjectileWorld>()` before the first frame.
    struct ProjectileWorld {
        float killY = -100.0f;           // anything that falls below this is despawned
        std::size_t maxAlive = 20;       // firing pauses at this many live shots
    };

    // Shared mesh and material entities, created on first use, and the cycle through them.
    struct ProjectileAssets {
        static constexpr std::size_t kKinds = 5;
        static constexpr std::size_t kColors = 5;
        std::uint32_t counter = 0;       // which shape/colour is next
        std::array<entt::entity, kKinds> meshes{ entt::null, entt::null, entt::null, entt::null, entt::null };
        std::array<entt::entity, kColors> materials{ entt::null, entt::null, entt::null, entt::null, entt::null };
    };

    inline void projectileGunAttach(entt::registry& reg, entt::entity e, const ProjectileGun& gun = {}) {
        reg.emplace<ProjectileGun>(e, gun);
    }

    // A frame that took long may owe several shots; this caps how many bodies one frame creates.
    inline constexpr int kMaxShotsPerFrame = 4;

    namespace detail {

        struct ProjectileKind {
            roj::ColliderShape shape;
            glm::vec3 size;   // see roj::ColliderShape for what each field means
            float mass;
        };

        // The shot cycles through these. Sizes feed both the mesh and the collider, so they always match.
        inline constexpr std::array<ProjectileKind, 5> kProjectileKinds{ {
            { roj::ColliderShape::Sphere,   { 0.12f, 0.0f, 0.0f },   0.5f },
            { roj::ColliderShape::Box,      { 0.25f, 0.25f, 0.25f }, 1.0f },
            { roj::ColliderShape::Capsule,  { 0.10f, 0.20f, 0.0f },  0.6f },
            { roj::ColliderShape::Cylinder, { 0.12f, 0.30f, 0.0f },  0.8f },
            { roj::ColliderShape::Cone,     { 0.15f, 0.30f, 0.0f },  0.5f },
        } };
        static_assert(kProjectileKinds.size() == ProjectileAssets::kKinds,
            "ProjectileAssets::meshes needs one entry per projectile kind");

        inline roj::GfxMeshData makeProjectileMesh(const ProjectileKind& k) {
            switch (k.shape) {
            case roj::ColliderShape::Box:      return roj::shapes::box(k.size / 2.f);
            case roj::ColliderShape::Sphere:   return roj::shapes::sphere(k.size.x / 2.f);
            case roj::ColliderShape::Capsule:  return roj::shapes::capsule(k.size.x / 2.f, k.size.y / 2.f);
            case roj::ColliderShape::Cylinder: return roj::shapes::cylinder(k.size.x / 2.f, k.size.y / 2.f);
            case roj::ColliderShape::Cone:     return roj::shapes::cone(k.size.x / 2.f, k.size.y / 2.f);
            }
            return roj::shapes::cube(0.25f);
        }

        // Mesh and material entities are created once and shared by every shot.
        inline void ensureProjectileAssets(entt::registry& reg, ProjectileAssets& assets) {
            if (assets.meshes[0] != entt::null) return;
            for (std::size_t i = 0; i < kProjectileKinds.size(); ++i)
                assets.meshes[i] = roj::createMesh(reg, makeProjectileMesh(kProjectileKinds[i]));

            const std::array<glm::vec4, ProjectileAssets::kColors> colors{ {
                { 0.95f, 0.30f, 0.25f, 1.0f }, { 0.95f, 0.75f, 0.20f, 1.0f }, { 0.30f, 0.80f, 0.40f, 1.0f },
                { 0.25f, 0.55f, 0.95f, 1.0f }, { 0.75f, 0.40f, 0.90f, 1.0f },
            } };
            for (std::size_t i = 0; i < colors.size(); ++i) {
                auto mat = roj::makeColorMaterial(colors[i], 0.0f, 0.5f);
                mat.emissiveFactor = colors[i] * glm::vec4(2.f);
                mat.alphaMode = roj::GfxAlphaMode::Blend;

                assets.materials[i] = roj::createMaterial(reg, mat);
            }
        }

        // Spawns one shot at `pos` flying along unit `dir`.
        inline entt::entity spawnProjectile(entt::registry& reg, ProjectileAssets& assets, const ProjectileGun& gun,
            const glm::vec3& pos, const glm::vec3& dir) {
            ensureProjectileAssets(reg, assets);

            const std::size_t kindIndex = assets.counter % kProjectileKinds.size();
            const std::size_t colorIndex = (assets.counter / kProjectileKinds.size() + kindIndex) % ProjectileAssets::kColors;
            ++assets.counter;
            const ProjectileKind& kind = kProjectileKinds[kindIndex];

            const entt::entity e = roj::createRenderable(reg, assets.meshes[kindIndex], assets.materials[colorIndex]);
            if (gun.lightIntensity > 0.0f) {
                auto& light = reg.emplace<roj::GfxPointLight>(e);
                light.castShadows = gun.lightCastsShadows;
                light.intensity = gun.lightIntensity;
                light.range = gun.lightRange;
                light.color = reg.get<roj::GfxPbrMaterial>(e).baseColor;
            }
            // Long axis (Y) points along the flight direction, so capsules and cones fly point-first.
            const glm::quat orientation = glm::rotation(glm::vec3(0.0f, 1.0f, 0.0f), dir);
            reg.emplace<roj::Transform>(e, pos, orientation, glm::vec3(1.f));
            reg.emplace<Projectile>(e, Projectile{ gun.lifetime });

            roj::PhysicsBodyDesc desc;
            desc.shape = kind.shape;
            desc.size = kind.size / 2.f;
            desc.mass = kind.mass;
            desc.restitution = 0.35f;
            desc.linearVelocity = dir * gun.speed;
            desc.continuousCollision = true;   // small and fast: would tunnel through thin geometry otherwise
            if (!roj::physicsAddBody(reg, e, desc)) {
                reg.destroy(e);
                return entt::null;
            }
            return e;
        }

    }  // namespace detail

    // ---- Systems ------------------------------------------------------------------------------

    // Destroying the entity removes its physics body (on_destroy listener in physics/jolt.cpp).
    inline void projectileDespawn(entt::registry& reg, float dt) {
        const float killY = reg.ctx().emplace<ProjectileWorld>().killY;   // copied: ctx entries can move when the ctx grows
        reg.view<Projectile, const roj::Transform>().each(
            [&](entt::entity e, Projectile& p, const roj::Transform& t) {
                p.timeLeft -= dt;
                if (p.timeLeft <= 0.0f || t.position.y < killY) reg.destroy(e);
            });
    }

    // `fire` already means "the trigger is live and the gun is ready" (see shooterResolve), so there
    // is nothing else to check here besides the cooldown.
    inline void projectileFire(entt::registry& reg) {
        const std::size_t maxAlive = reg.ctx().emplace<ProjectileWorld>().maxAlive;
        auto& assets = reg.ctx().emplace<ProjectileAssets>();
        std::size_t alive = reg.view<Projectile>().size();

        reg.view<Shooter, const ShooterSpec, const Muzzle, const ProjectileGun>().each(
            [&](entt::entity e, Shooter& s, const ShooterSpec& spec, const Muzzle& muzzle, const ProjectileGun& gun) {
                if (!s.fire) return;

                const auto* gunGlobal = reg.try_get<roj::Transform::GlobalMatrix>(muzzle.node);
                if (!gunGlobal) return;
                const glm::mat3 gunBasis(*gunGlobal);
                if (!isUsableBasis(gunBasis)) return;

                const glm::vec3 origin{ glm::mat4(*gunGlobal)[3] };
                const glm::vec3 gunForward = glm::normalize(gunBasis * kGunForward);
                // The same blend the spine aim uses: while aiming or firing, the shot flies at the
                // aim point rather than parallel to the gun (which sits beside the camera).
                const auto* target = reg.try_get<AimTarget>(e);
                const glm::vec3 dir = target ? aimTowardPoint(gunForward, origin, target->point, s.stanceWeight) : gunForward;

                for (int i = 0; i < kMaxShotsPerFrame && shooterCanShoot(s) && alive < maxAlive; ++i) {
                    if (detail::spawnProjectile(reg, assets, gun, origin + dir * gun.muzzleOffset, dir) == entt::null) break;
                    shooterOnShot(s, spec);
                    ++alive;
                }
            });
    }

    // Call once per frame AFTER animation (it reads the muzzle's global matrix and the Shooter's
    // aim point and `fire` flag).
    inline void projectileUpdate(entt::registry& reg, float dt) {
        projectileDespawn(reg, dt);
        projectileFire(reg);
    }

}  // namespace game
