#include <workbench/player.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

#include <SDL3/SDL_scancode.h>
#include <entt/entity/registry.hpp>
#include <entt/signal/dispatcher.hpp>

#include <app/input.h>
#include <app/log.h>
#include <app/platform.h>
#include <entity/camera.h>
#include <entity/transform.h>
#include <workbench/workbench.h>

namespace workbench {

    namespace {

        void walkStart(Workbench& wb, entt::registry& reg, bool fromStart) {
            if (wb.playing) return;
            if (!wb.world.collisionReady) {
                ROJ_LOG_WARN("can't walk yet: the map's collision is still loading");
                return;
            }
            const WalkSettings& settings = wb.walking;
            const auto& camera = reg.ctx().get<roj::Camera>();
            const auto& start = wb.world.map.start;

            Player player;
            player.hipFovY = camera.fovY;
            glm::vec3 feet = camera.position - glm::vec3(0.0f, settings.eyeHeight, 0.0f);
            if (fromStart && start) {
                feet = start->feet;
                player.yaw = start->yaw;
            }
            else {   // the camera may be closer to the ground than a person's eyes
                player.yaw = camera.yaw;
                player.pitch = camera.pitch;
                feet.y = std::max(feet.y, camera.position.y - rayDistance(reg, camera.position, { 0.0f, -1.0f, 0.0f }, settings.eyeHeight));
            }

            const entt::entity e = reg.create();
            reg.emplace<std::string>(e, "Player");
            reg.emplace<roj::Transform>(e).position = feet;
            reg.emplace<Player>(e, player);
            roj::physicsAddCharacter(reg, e, settings.body);   // where the Transform is

            wb.playing = true;
            wb.viewport.drag = Viewport::Drag::None;
            reg.ctx().get<entt::dispatcher>().trigger(roj::SetMouseCapture{ true });
        }

    }  // namespace

    void walkStop(Workbench& wb, entt::registry& reg) {
        if (!std::exchange(wb.playing, false)) return;
        entt::entity player = entt::null;
        for (const auto [e, p] : reg.view<const Player>().each()) {
            player = e;
            reg.ctx().get<roj::Camera>().fovY = p.hipFovY;   // it may be zoomed in
        }
        if (player != entt::null) {
            reg.get<roj::PhysicsCharacter>(player).body->RemoveFromPhysicsSystem();   // Jolt wants this before it is destroyed
            reg.destroy(player);
        }
        reg.ctx().get<entt::dispatcher>().trigger(roj::SetMouseCapture{ false });
    }

    void walkUpdate(Workbench& wb, entt::registry& reg) {
        using Walk = Workbench::Walk;
        const auto& input = reg.ctx().get<roj::InputState>();
        if (roj::inputPressed(input, ActWalk)) wb.walk = wb.playing ? Walk::Stop : Walk::Here;
        if (roj::inputPressed(input, ActStopWalking)) wb.walk = Walk::Stop;

        const Walk wanted = std::exchange(wb.walk, Walk::No);
        if (wanted == Walk::Stop) walkStop(wb, reg);
        else if (wanted != Walk::No) walkStart(wb, reg, wanted == Walk::FromStart);
    }

    void playerReadInput(entt::registry& reg) {
        const auto& input = reg.ctx().get<roj::InputState>();
        const bool live = input.mouseCaptured;   // otherwise you are typing or clicking in a window
        const auto held = [&](roj::ActionMask action) { return live && roj::inputHeld(input, action); };

        for (const auto [e, p] : reg.view<Player>().each()) {
            const glm::vec3 axes = live ? roj::inputMoveAxes(input) : glm::vec3(0.0f);
            const glm::vec2 move{ axes.x, axes.z };
            p.move = move == glm::vec2(0.0f) ? move : glm::normalize(move);
            p.sprint = held(ActSprint);
            p.aiming = held(roj::ActPointerSecondary);
            p.jumpHeld = held(ActJump);
            p.jumpPressed |= live && roj::inputPressed(input, ActJump);
        }
    }

    void playerLook(entt::registry& reg, const WalkSettings& s, float dt) {
        const auto& input = reg.ctx().get<roj::InputState>();
        auto& camera = reg.ctx().get<roj::Camera>();

        for (const auto [e, p] : reg.view<Player>().each()) {
            const float time = p.aiming ? s.aimInTime : s.aimOutTime;
            const float step = time > 1e-4f ? dt / time : 1.0f;
            p.aim = glm::clamp(p.aim + (p.aiming ? step : -step), 0.0f, 1.0f);
            const float aim = glm::smoothstep(0.0f, 1.0f, p.aim);

            if (input.mouseCaptured) {
                const float look = s.lookSpeed * glm::mix(1.0f, s.aimLookScale, aim);
                p.yaw = std::fmod(p.yaw + input.lookDelta.x * look, 360.0f);   // stays precise however often you turn around
                p.pitch = glm::clamp(p.pitch - input.lookDelta.y * look, -89.0f, 89.0f);
            }
            camera.position = roj::physicsCharacterPosition(reg, e) + glm::vec3(0.0f, s.eyeHeight, 0.0f);
            camera.yaw = p.yaw;
            camera.pitch = p.pitch;
            camera.fovY = p.hipFovY * glm::mix(1.0f, s.aimFovScale, aim);
        }
    }

}  // namespace workbench
