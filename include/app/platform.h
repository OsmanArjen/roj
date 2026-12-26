#pragma once
#include <cstdint>
#include <cstring>

#include <glm/glm.hpp>

#include <entt/entity/fwd.hpp>

#include <app/input.h>

namespace roj {

    struct PlatformInit {
        const char* title = "roj";
        int32_t     width = 1280;
        int32_t     height = 720;
        bool        resizable = true;
        bool        highPixelDensity = true;
        bool        fullscreen = false;
        bool        mouseCaptured = true;
    };

    struct NativeWindow {
        void* window = nullptr;    // HWND / NSWindow* / X11 Window / wl_surface*
        void* display = nullptr;   // X11 Display* / wl_display*; null on Windows and macOS
    };

    struct WindowState {
        glm::ivec2 pixelSize{ 0 };        // drawable size in pixels (HiDPI aware)
        float      pixelDensity = 1.0f;
        bool       focused = true;
        bool       minimized = false;     // minimized, or a zero-sized drawable
    };

    struct QuitRequested {};
    struct WindowResized { glm::ivec2 pixelSize; };
    struct WindowFocusChanged { bool focused; };
    struct WindowMinimizedChanged { bool minimized; };

    struct SetMouseCapture { bool captured; };
    struct ToggleMouseCapture {};
    struct SetFullscreen { bool enabled; };
    struct ToggleFullscreen {};
    struct SetWindowTitle { char title[128] = {}; };

    bool platformInit(entt::registry& reg, const PlatformInit& cfg);
    void platformShutdown(entt::registry& reg);
    void platformPollEvents(entt::registry& reg);

}