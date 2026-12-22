#include <workbench/player.h>

#include <cmath>

#include <entt/entity/registry.hpp>

// How walking and jumping feel. Speeds are m/s, `dt` is one physics step.

namespace workbench {

    namespace {

        // True in the step that starts a jump. The press is remembered (jumpBuffer) and so is the ground (coyote);
        // it jumps when the two overlap.
        bool startsJump(const WalkSettings& s, Player& p, bool grounded, float dt) {
            if (p.jumpPressed) p.jumpBuffer = s.jumpBufferTime;
            p.jumpPressed = false;
            p.jumpBuffer = glm::max(p.jumpBuffer - dt, 0.0f);
            p.jumpLockout = glm::max(p.jumpLockout - dt, 0.0f);
            const bool onGround = grounded && p.jumpLockout <= 0.0f && !p.jumpRising;
            p.coyote = onGround ? s.coyoteTime : glm::max(p.coyote - dt, 0.0f);

            if (p.jumpBuffer <= 0.0f || p.coyote <= 0.0f || p.jumpLockout > 0.0f) return false;
            p.jumpBuffer = p.coyote = 0.0f;
            p.jumpLockout = s.jumpLockoutTime;
            p.jumpRising = true;
            return true;
        }

        // The vertical speed with the short hop and the heavier fall. Not in the step that starts a jump: physics
        // sets that speed.
        float shapeVertical(const WalkSettings& s, Player& p, float vy, bool grounded, float gravity, float dt) {
            if (p.jumpRising) {
                if (vy <= 0.0f) p.jumpRising = false;   // past the top, or it never left the ground
                else if (!p.jumpHeld) {
                    vy *= s.jumpCutFactor;
                    p.jumpRising = false;
                }
            }
            if (!grounded && vy < 0.0f) vy -= gravity * (s.fallGravityScale - 1.0f) * dt;
            return vy;
        }

        glm::vec3 wantedVelocity(const WalkSettings& s, const Player& p) {
            const float yaw = glm::radians(p.yaw);
            const glm::vec3 right{ std::cos(yaw), 0.0f, -std::sin(yaw) }, forward{ std::sin(yaw), 0.0f, std::cos(yaw) };
            const bool mostlyForward = p.move.y > 0.0f && p.move.y + 1e-3f >= std::abs(p.move.x);
            const float aim = glm::smoothstep(0.0f, 1.0f, p.aim);
            const float speed = s.moveSpeed * glm::mix(1.0f, s.aimSpeedScale, aim)
                * (p.sprint && !p.aiming && mostlyForward ? s.sprintSpeedScale : 1.0f);
            return (right * p.move.x + forward * p.move.y) * speed;
        }

        // From `current` toward `wanted`, by as much as one step allows. Both horizontal.
        glm::vec3 approach(const WalkSettings& s, const glm::vec3& current, const glm::vec3& wanted, bool airborne, float dt) {
            const bool braking = glm::length(wanted) < glm::length(current) || glm::dot(wanted, current) < 0.0f;
            const float time = airborne ? (braking ? s.airBrakeTime : s.airAccelTime) : (braking ? s.groundBrakeTime : s.groundAccelTime);
            if (time <= 0.0f) return wanted;

            const glm::vec3 delta = wanted - current;
            const float distance = glm::length(delta), most = glm::max(s.moveSpeed, 0.01f) / time * dt;
            return distance <= most ? wanted : current + delta * (most / distance);
        }

    }  // namespace

    glm::vec3 characterVelocity(const roj::PhysicsCharacter& character) {
        const JPH::Vec3 v = character.body->GetLinearVelocity();
        return { v.GetX(), v.GetY(), v.GetZ() };
    }

    void playerMove(entt::registry& reg, const WalkSettings& settings, float dt) {
        const float gravity = -reg.ctx().get<roj::PhysicsWorld>().system->GetGravity().GetY();

        for (const auto [e, p, character] : reg.view<Player, roj::PhysicsCharacter>().each()) {
            character.jumpSpeed = settings.body.jumpSpeed;
            const bool grounded = roj::physicsCharacterGrounded(reg, e);
            const glm::vec3 velocity = characterVelocity(character);   // after the last step, so with walls and slopes in it

            const bool jump = startsJump(settings, p, grounded, dt);
            if (!jump) {
                const float vy = shapeVertical(settings, p, velocity.y, grounded, gravity, dt);
                if (vy != velocity.y) character.body->SetLinearVelocity(JPH::Vec3(velocity.x, vy, velocity.z));
            }

            // Still counts as on the ground for the coyote time after a ledge, so control doesn't drop at once.
            const bool airborne = p.coyote <= 0.0f;
            const glm::vec3 horizontal = approach(settings, { velocity.x, 0.0f, velocity.z }, wantedVelocity(settings, p), airborne, dt);
            roj::physicsCharacterMove(reg, e, horizontal, jump, dt);
        }
    }

}  // namespace workbench
