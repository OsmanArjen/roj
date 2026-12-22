#include <workbench/viewport.h>

#include <algorithm>
#include <cmath>

#include <entt/entity/registry.hpp>
#include <entt/signal/dispatcher.hpp>
#include <imgui.h>

#include <app/clock.h>
#include <app/input.h>
#include <app/platform.h>
#include <entity/camera.h>
#include <entity/transform.h>
#include <workbench/workbench.h>

namespace workbench {

    namespace {

        constexpr float kLookSpeed = 0.12f;      // degrees per pixel
        constexpr float kWheelStep = 0.85f;      // distance kept per notch
        constexpr float kMinFocus = 0.05f, kMaxFocus = 500.0f;

        roj::ActionMask dragButton(Viewport::Drag drag) {
            switch (drag) {
            case Viewport::Drag::Fly:   return roj::ActPointerSecondary;
            case Viewport::Drag::Orbit: return roj::ActPointerPrimary;
            case Viewport::Drag::Pan:   return roj::ActPointerMiddle;
            default:                    return roj::ActNone;
            }
        }

        // A drag captures the mouse, so it can go on past the edge of the screen.
        void updateDrag(Viewport& v, entt::registry& reg, const roj::InputState& input) {
            using Drag = Viewport::Drag;
            auto& events = reg.ctx().get<entt::dispatcher>();

            if (v.drag != Drag::None) {
                if (roj::inputHeld(input, dragButton(v.drag))) return;
                v.drag = Drag::None;
                events.trigger(roj::SetMouseCapture{ false });
                return;
            }
            if (!v.hovered) return;
            if (roj::inputPressed(input, roj::ActPointerSecondary)) v.drag = Drag::Fly;
            else if (roj::inputPressed(input, roj::ActPointerMiddle)) v.drag = Drag::Pan;
            else if (roj::inputPressed(input, roj::ActPointerPrimary) && ImGui::GetIO().KeyAlt) v.drag = Drag::Orbit;
            if (v.drag != Drag::None) events.trigger(roj::SetMouseCapture{ true });
        }

    }  // namespace

    void cameraUpdate(Workbench& wb, entt::registry& reg) {
        using Drag = Viewport::Drag;
        Viewport& v = wb.viewport;
        const auto& input = reg.ctx().get<roj::InputState>();
        auto& camera = reg.ctx().get<roj::Camera>();
        const float dt = reg.ctx().get<roj::Clock>().dtReal;   // also moves while the scene is paused

        updateDrag(v, reg, input);

        const glm::vec3 focusPoint = camera.position + roj::cameraForward(camera) * v.focus;
        const glm::vec2 look = input.lookDelta * kLookSpeed;

        switch (v.drag) {
        case Drag::Fly: {
            roj::cameraRotate(camera, look.x, -look.y);
            if (input.wheel != 0.0f) v.flySpeed = std::clamp(v.flySpeed * std::pow(1.25f, input.wheel), 0.1f, 200.0f);
            const float speed = v.flySpeed * (roj::inputHeld(input, roj::ActMoveFast) ? 4.0f : 1.0f);
            const glm::vec3 axes = roj::inputMoveAxes(input);
            camera.position += speed * dt * (roj::cameraRight(camera) * axes.x + glm::vec3(0.0f, axes.y, 0.0f)
                + roj::cameraForward(camera) * axes.z);
        } break;
        case Drag::Orbit:
            roj::cameraRotate(camera, look.x * 2.0f, -look.y * 2.0f);
            camera.position = focusPoint - roj::cameraForward(camera) * v.focus;
            break;
        case Drag::Pan: {
            // What is at the focus distance follows the mouse exactly.
            const float metresPerPixel = 2.0f * v.focus * std::tan(glm::radians(camera.fovY) * 0.5f) / float(std::max(v.size.y, 1));
            camera.position += metresPerPixel * (-roj::cameraRight(camera) * input.lookDelta.x + roj::cameraUp(camera) * input.lookDelta.y);
        } break;
        case Drag::None:
            if (v.hovered && input.wheel != 0.0f) {
                v.focus = std::clamp(v.focus * std::pow(kWheelStep, input.wheel), kMinFocus, kMaxFocus);
                camera.position = focusPoint - roj::cameraForward(camera) * v.focus;
            }
            break;
        }
    }

    void cameraFrame(Workbench& wb, entt::registry& reg, entt::entity e) {
        auto& camera = reg.ctx().get<roj::Camera>();
        glm::vec3 lo, hi;
        if (!worldBounds(reg, e, lo, hi)) {
            const auto* global = reg.try_get<roj::Transform::GlobalMatrix>(e);
            if (!global) return;
            lo = hi = glm::vec3((*global)[3]);
        }
        const float radius = std::max(glm::length(hi - lo) * 0.5f, 0.25f);
        wb.viewport.focus = std::clamp(1.1f * radius / std::sin(glm::radians(camera.fovY) * 0.5f), kMinFocus, kMaxFocus);
        camera.position = (lo + hi) * 0.5f - roj::cameraForward(camera) * wb.viewport.focus;
    }

}  // namespace workbench
