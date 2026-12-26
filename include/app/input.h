#pragma once
#include <cstdint>
#include <glm/glm.hpp>

namespace roj {

    using action_mask_t = uint64_t;
    inline constexpr uint32_t kMaxActions = 64;     // bits in action_mask_t
    inline constexpr uint32_t kMaxBindings = 128;


    enum class InputSource : uint8_t {
        Key,           // code is a raw SDL_Scancode value
        MouseButton,   // code is a raw SDL mouse button value (SDL_BUTTON_LEFT == 1, ...)
    };

    struct Binding {
        InputSource source;
        uint32_t    code;
        action_mask_t action;
    };

    struct InputMap {
        Binding  bindings[kMaxBindings] = {};
        uint32_t count = 0;
    };

    struct InputState {
        action_mask_t held = 0;
        action_mask_t pressed = 0;     // went down this frame
        action_mask_t released = 0;    // went up this frame

        glm::vec2  lookDelta{ 0.0f };   // relative motion; only while the mouse is captured
        float      wheel = 0.0f;
        glm::vec2  mousePos{ 0.0f };    // pixels, HiDPI aware

        bool       mouseCaptured = false;   // effective: wanted && window focused
    };

    struct ActionPressed { action_mask_t action; };
    struct ActionReleased { action_mask_t action; };

    struct BindInput { Binding binding; };
    struct UnbindAction { action_mask_t action; };

    inline bool inputPressed(const InputState& in, action_mask_t mask) { return (in.pressed & mask) != 0; }
    inline bool inputReleased(const InputState& in, action_mask_t mask) { return (in.released & mask) != 0; }
    inline bool inputHeld(const InputState& in, action_mask_t mask) { return (in.held & mask) != 0; }

    inline float inputAxis(const InputState& in, action_mask_t negative, action_mask_t positive) {
        return (inputHeld(in, positive) ? 1.0f : 0.0f) - (inputHeld(in, negative) ? 1.0f : 0.0f);
    }

}