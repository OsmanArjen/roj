#pragma once
#include <cstdint>
#include <cstring>

#include <glm/glm.hpp>

#include <entt/entity/fwd.hpp>
#include <entt/signal/delegate.hpp>

#include <app/input.h>

// Forward declarations only: no consumer of this header needs SDL headers.
struct SDL_Window;
union  SDL_Event;

// The platform system owns the window and the SDL event loop. Everyone else
// talks to it through data and events, all living on the registry:
//
//   ctx data   : NativeWindow, WindowState                (see also InputState/InputMap)
//   ctx        : entt::dispatcher                         (created by platformInit if missing)
//   events out : QuitRequested, WindowResized, WindowFocusChanged,
//                WindowMinimizedChanged, ActionPressed, ActionReleased
//   events in  : SetMouseCapture, ToggleMouseCapture, SetFullscreen, ToggleFullscreen,
//                SetWindowTitle, BindInput, UnbindAction, QuitRequested
//
// Frame order (as systems):  platformPollEvents(reg);  dispatcher.update();
//
// Events produced during a poll are only queued; handlers run on update().
// Events enqueued by a handler during update() are delivered on the next update().

namespace roj {

    struct PlatformConfig {
        const char* title = "roj";
        int32_t     width = 1280;
        int32_t     height = 720;
        bool        resizable = true;
        bool        highPixelDensity = true;
        bool        fullscreen = false;
        bool        mouseCaptured = true;
        bool        defaultBindings = true;
    };

    // ---------------------------------------------------------------- ctx data

    // What a renderer needs to create a surface. Never changes after init.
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

    // ----------------------------------------------------------- events: out

    struct QuitRequested {};   // window closed, OS quit, or any system that wants to exit
    struct WindowResized { glm::ivec2 pixelSize; };
    struct WindowFocusChanged { bool focused; };
    struct WindowMinimizedChanged { bool minimized; };

    // ------------------------------------------------------------ events: in

    struct SetMouseCapture { bool captured; };
    struct ToggleMouseCapture {};
    struct SetFullscreen { bool enabled; };
    struct ToggleFullscreen {};
    struct SetWindowTitle { char title[128] = {}; };

    // -------------------------------------------------------------------- API

    bool platformInit(entt::registry& reg, const PlatformConfig& cfg);
    void platformShutdown(entt::registry& reg);

    // Resets per-frame input, drains the SDL queue into ctx data + queued events.
    void platformPollEvents(entt::registry& reg);
    void platformSleep(uint32_t ms);

    using SdlEventTap = entt::delegate<void(const SDL_Event&)>;
    void        platformSetEventTap(entt::registry& reg, SdlEventTap tap);
    SDL_Window* platformSdlWindow(entt::registry& reg);

}