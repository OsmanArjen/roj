#pragma once
#include <cstdint>

#include <glm/glm.hpp>

// Input data + input events. Nothing in here knows about SDL or the platform
// system: consumers include this header, read InputState from the registry
// ctx and/or listen to the events on the entt::dispatcher.
//
//   ctx data   : InputMap (bindings), InputState (per-frame snapshot)
//   events     : ActionPressed / ActionReleased   (platform -> everyone)
//                BindInput / UnbindAction         (anyone   -> platform)

namespace roj {

    using ActionMask = uint64_t;

    enum Action : ActionMask {
        ActNone = 0,
        ActQuit = ActionMask(1) << 0,
        ActToggleMouse = ActionMask(1) << 1,
        ActToggleHud = ActionMask(1) << 2,
        ActToggleStats = ActionMask(1) << 3,
        ActToggleWireframe = ActionMask(1) << 4,
        ActToggleVsync = ActionMask(1) << 5,
        ActCycleMsaa = ActionMask(1) << 6,
        ActToggleFullscreen = ActionMask(1) << 7,
        ActMoveForward = ActionMask(1) << 8,
        ActMoveBack = ActionMask(1) << 9,
        ActMoveLeft = ActionMask(1) << 10,
        ActMoveRight = ActionMask(1) << 11,
        ActMoveUp = ActionMask(1) << 12,
        ActMoveDown = ActionMask(1) << 13,
        ActMoveFast = ActionMask(1) << 14,
        ActTogglePause = ActionMask(1) << 15,
        ActPointerPrimary = ActionMask(1) << 16,
        ActPointerSecondary = ActionMask(1) << 17,
        ActPointerMiddle = ActionMask(1) << 18,
        ActUser = ActionMask(1) << 19,   // first app-defined bit
    };

    inline constexpr uint32_t kMaxActions = 64;     // bits in ActionMask
    inline constexpr uint32_t kMaxBindings = 128;

    // ---------------------------------------------------------------- bindings

    enum class InputSource : uint8_t {
        Key,           // code is a raw SDL_Scancode value
        MouseButton,   // code is a raw SDL mouse button value (SDL_BUTTON_LEFT == 1, ...)
    };

    // No translation layer: `code` is exactly what SDL reports. Several bindings
    // may share a code (one key -> several actions) or an action (several keys
    // -> one action). `action` may itself carry more than one bit.
    struct Binding {
        InputSource source;
        uint32_t    code;
        ActionMask  action;
    };

    struct InputMap {
        Binding  bindings[kMaxBindings] = {};
        uint32_t count = 0;
    };

    // ------------------------------------------------------------------- state

    // Written once per frame by the platform poll, read by everyone else.
    // `held` is level state and survives across frames; everything else is
    // cleared at the start of each poll.
    struct InputState {
        ActionMask held = 0;
        ActionMask pressed = 0;     // went down this frame
        ActionMask released = 0;    // went up this frame

        glm::vec2  lookDelta{ 0.0f };   // relative motion; only while the mouse is captured
        float      wheel = 0.0f;
        glm::vec2  mousePos{ 0.0f };    // pixels, HiDPI aware

        bool       mouseCaptured = false;   // effective: wanted && window focused
    };

    // ------------------------------------------------------------------ events
    // Plain structs. Edge events carry exactly one action bit.

    struct ActionPressed { ActionMask action; };
    struct ActionReleased { ActionMask action; };

    // Commands for the platform system; handled when the dispatcher is updated.
    struct BindInput { Binding binding; };
    struct UnbindAction { ActionMask action; };   // drops every binding that carries these bits

    // ----------------------------------------------------------------- queries

    inline bool inputPressed(const InputState& in, ActionMask mask) { return (in.pressed & mask) != 0; }
    inline bool inputReleased(const InputState& in, ActionMask mask) { return (in.released & mask) != 0; }
    inline bool inputHeld(const InputState& in, ActionMask mask) { return (in.held & mask) != 0; }

    inline float inputAxis(const InputState& in, ActionMask negative, ActionMask positive) {
        return (inputHeld(in, positive) ? 1.0f : 0.0f) - (inputHeld(in, negative) ? 1.0f : 0.0f);
    }

    inline glm::vec3 inputMoveAxes(const InputState& in) {
        return glm::vec3(inputAxis(in, ActMoveLeft, ActMoveRight),
            inputAxis(in, ActMoveDown, ActMoveUp),
            inputAxis(in, ActMoveBack, ActMoveForward));
    }

}