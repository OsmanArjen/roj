#pragma once

// Shoots dynamic physics shapes from the player's gun while the attack button is held.
//
//   projectileUpdate(reg, dt)  - call once per frame AFTER playerSync (it reads the gun's global
//                                matrix and the player's aim point). Fires, and despawns old shots.
//
// Every shot is a renderable (shared mesh + material entities) with a Transform, a Projectile and a
// PhysicsBody. physicsStep writes the simulated pose back into the Transform; destroying the entity
// removes the body.

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/gtx/quaternion.hpp>
#include <app/input.h>
#include <entity/shapes.h>
#include <entity/transform.h>
#include <physics/jolt.h>

#include <game/player.h>
#include <gfx/light.h>
namespace game {

    struct Projectile {
        float timeLeft = 0.0f;  // seconds until despawn
    };

    // Registry ctx variable; created on first use, so tune it by editing the defaults or by
    // `reg.ctx().get_or_emplace<ProjectileLauncher>()` before the first frame.
    struct ProjectileLauncher {
        float fireInterval = 0.12f;   // seconds between shots while the button is held
        float speed = 40.0f;          // m/s
        float lifetime = 8.0f;        // seconds
        float muzzleOffset = 0.15f;   // pushed this far along the shot direction, clear of the gun mesh
        float killY = -100.0f;        // anything that falls below this is despawned
        std::size_t maxAlive = 256;   // firing pauses at this many live shots

        // Runtime state.
        float cooldown = 0.0f;
        std::uint32_t counter = 0;    // which shape/colour is next
        static constexpr std::size_t kColors = 5;
        std::array<entt::entity, 5> meshes{ entt::null, entt::null, entt::null, entt::null, entt::null };
        std::array<entt::entity, kColors> materials{ entt::null, entt::null, entt::null, entt::null, entt::null };
    };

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

        inline roj::GfxMeshData makeProjectileMesh(const ProjectileKind& k) {
            switch (k.shape) {
            case roj::ColliderShape::Box:      return roj::shapes::box(k.size);
            case roj::ColliderShape::Sphere:   return roj::shapes::sphere(k.size.x);
            case roj::ColliderShape::Capsule:  return roj::shapes::capsule(k.size.x, k.size.y);
            case roj::ColliderShape::Cylinder: return roj::shapes::cylinder(k.size.x, k.size.y);
            case roj::ColliderShape::Cone:     return roj::shapes::cone(k.size.x, k.size.y);
            }
            return roj::shapes::cube(0.25f);
        }

        // Mesh and material entities are created once and shared by every shot.
        inline void ensureProjectileAssets(entt::registry& reg, ProjectileLauncher& L) {
            if (L.meshes[0] != entt::null) return;
            for (std::size_t i = 0; i < kProjectileKinds.size(); ++i)
                L.meshes[i] = roj::createMesh(reg, makeProjectileMesh(kProjectileKinds[i]));

            const std::array<glm::vec4, ProjectileLauncher::kColors> colors{ {
                { 0.95f, 0.30f, 0.25f, 1.0f }, { 0.95f, 0.75f, 0.20f, 1.0f }, { 0.30f, 0.80f, 0.40f, 1.0f },
                { 0.25f, 0.55f, 0.95f, 1.0f }, { 0.75f, 0.40f, 0.90f, 1.0f },
            } };
            for (std::size_t i = 0; i < colors.size(); ++i) {
                auto mat = roj::makeColorMaterial(colors[i], 0.0f, 0.5f);
                mat.emissiveFactor = colors[i];
                mat.alphaMode = roj::GfxAlphaMode::Blend;
                
                L.materials[i] = roj::createMaterial(reg, mat);
            }
        }

        // Spawns one shot at `pos` flying along unit `dir`.
        inline entt::entity spawnProjectile(entt::registry& reg, ProjectileLauncher& L,
            const glm::vec3& pos, const glm::vec3& dir) {
            ensureProjectileAssets(reg, L);

            const std::size_t kindIndex = L.counter % kProjectileKinds.size();
            const std::size_t colorIndex = (L.counter / kProjectileKinds.size() + kindIndex) % ProjectileLauncher::kColors;
            ++L.counter;
            const ProjectileKind& kind = kProjectileKinds[kindIndex];

            const entt::entity e = roj::createRenderable(reg, L.meshes[kindIndex], L.materials[colorIndex]);
            auto& light = reg.emplace<roj::GfxPointLight>(e);
            light.castShadows = true;
            light.range = 10.0f;
            light.color = reg.get<roj::GfxPbrMaterial>(e).baseColor;
            // Long axis (Y) points along the flight direction, so capsules and cones fly point-first.
            const glm::quat orientation = glm::rotation(glm::vec3(0.0f, 1.0f, 0.0f), dir);
            reg.emplace<roj::Transform>(e);
            reg.patch<roj::Transform>(e, [&](roj::Transform& t) {
                t.position = pos;
                t.rotation = orientation;
                t.scale = glm::vec3(1.0f);
                });
            reg.emplace<Projectile>(e, Projectile{ L.lifetime });

            roj::PhysicsBodyDesc desc;
            desc.shape = kind.shape;
            desc.size = kind.size;
            desc.mass = kind.mass;
            desc.restitution = 0.35f;
            desc.linearVelocity = dir * L.speed;
            desc.continuousCollision = true;   // small and fast: would tunnel through thin geometry otherwise
            if (!roj::physicsAddBody(reg, e, desc)) {

                reg.destroy(e);
                return entt::null;
            }
            return e;
        }

    }  // namespace detail

    inline void projectileUpdate(entt::registry& reg, float dt) {
        auto& L = reg.ctx().emplace<ProjectileLauncher>();

        // ---- Despawn ----
        // Destroying the entity removes its physics body (on_destroy listener in physics/jolt.cpp).
        std::size_t alive = 0;
        reg.view<Projectile, roj::Transform>().each([&](entt::entity e, Projectile& p, const roj::Transform& t) {
            p.timeLeft -= dt;
            if (p.timeLeft <= 0.0f || t.position.y < L.killY) reg.destroy(e);
            else ++alive;
            });

        // ---- Fire ----
        L.cooldown = std::max(L.cooldown - dt, 0.0f);
        if (L.cooldown > 0.0f || alive >= L.maxAlive) return;

        // Same rule as the player's other mouse actions: only while the mouse is captured.
        const auto* input = reg.ctx().find<roj::Input>();
        if (input && !input->mouseCaptured) return;

        reg.view<PlayerController, PlayerAnimator>().each([&](const PlayerController& p, const PlayerAnimator& animator) {
            if (!p.attacking || animator.bulletPoint == entt::null) return;
            if (L.cooldown > 0.0f) return;

            const auto* gunGlobal = reg.try_get<roj::Transform::GlobalMatrix>(animator.bulletPoint);
            if (!gunGlobal) return;
            const glm::mat4 gun(*gunGlobal);
            const glm::mat3 gunBasis(*gunGlobal);
            if (!isUsableBasis(gunBasis)) return;

            const glm::vec3 muzzle(gun[3]);
            glm::vec3 dir = glm::normalize(gunBasis * kGunForward);

            // While aiming, fly at the crosshair point rather than parallel to the gun: the gun sits
            // beside the camera, so its own forward would miss the crosshair by that offset. Blended by
            // the aim weight like the spine aim, so hip fire shoots along the gun.
            if (p.aimWeight > 0.0f) {
                const glm::vec3 toPoint = p.aimPoint - muzzle;
                const float distSq = glm::dot(toPoint, toPoint);
                if (distSq > 1e-4f) {
                    const glm::vec3 blended = glm::mix(dir, toPoint * (1.0f / std::sqrt(distSq)), p.aimWeight);
                    if (glm::dot(blended, blended) > 1e-6f) dir = glm::normalize(blended);
                }
            }

            if (detail::spawnProjectile(reg, L, muzzle + dir * L.muzzleOffset, dir) != entt::null)
                L.cooldown = L.fireInterval;
            });
    }

}  // namespace game
