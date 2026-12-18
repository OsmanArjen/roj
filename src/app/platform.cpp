#include <app/platform.h>

#include <bit>
#include <cstdint>
#include <cstring>

#include <SDL3/SDL.h>

#include <entt/entity/registry.hpp>
#include <entt/signal/dispatcher.hpp>

namespace roj {

    namespace {

        // The only place an SDL_Window* lives. Private to this file.
        struct PlatformState {
            SDL_Window* window = nullptr;
            SDL_WindowID windowId = 0;
            bool         wantMouseCapture = false;   // what the app WANTS; applied only while focused
            SdlEventTap  eventTap;
            uint8_t      down[kMaxActions] = {};     // physical inputs currently holding each action
        };

        // Raw SDL values straight into the table; no translation layer.
        constexpr Binding kDefaultBindings[] = {
            { InputSource::Key, SDL_SCANCODE_ESCAPE, ActQuit },
            { InputSource::Key, SDL_SCANCODE_TAB,    ActToggleMouse },
            { InputSource::Key, SDL_SCANCODE_F1,     ActToggleHud },
            { InputSource::Key, SDL_SCANCODE_F2,     ActToggleStats },
            { InputSource::Key, SDL_SCANCODE_F3,     ActToggleWireframe },
            { InputSource::Key, SDL_SCANCODE_F4,     ActToggleVsync },
            { InputSource::Key, SDL_SCANCODE_F5,     ActCycleMsaa },
            { InputSource::Key, SDL_SCANCODE_F11,    ActToggleFullscreen },
            { InputSource::Key, SDL_SCANCODE_P,      ActTogglePause },
            { InputSource::Key, SDL_SCANCODE_W,      ActMoveForward },
            { InputSource::Key, SDL_SCANCODE_S,      ActMoveBack },
            { InputSource::Key, SDL_SCANCODE_A,      ActMoveLeft },
            { InputSource::Key, SDL_SCANCODE_D,      ActMoveRight },
            { InputSource::Key, SDL_SCANCODE_SPACE,  ActMoveUp },
            { InputSource::Key, SDL_SCANCODE_LCTRL,  ActMoveDown },
            { InputSource::Key, SDL_SCANCODE_LSHIFT, ActMoveFast },
            { InputSource::MouseButton, SDL_BUTTON_LEFT,   ActPointerPrimary },
            { InputSource::MouseButton, SDL_BUTTON_RIGHT,  ActPointerSecondary },
            { InputSource::MouseButton, SDL_BUTTON_MIDDLE, ActPointerMiddle },
        };
        static_assert(sizeof(kDefaultBindings) / sizeof(kDefaultBindings[0]) <= kMaxBindings);

        void nativeWindowHandles(SDL_Window* window, void** outWindow, void** outDisplay) {
            const SDL_PropertiesID props = SDL_GetWindowProperties(window);
            *outWindow = nullptr;
            *outDisplay = nullptr;
#if defined(_WIN32)
            *outWindow = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
#elif defined(__APPLE__)
            *outWindow = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
#elif defined(__linux__)
            const char* driver = SDL_GetCurrentVideoDriver();
            if (driver && std::strcmp(driver, "x11") == 0) {
                *outDisplay = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
                *outWindow = (void*)(uintptr_t)SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
            }
            else if (driver && std::strcmp(driver, "wayland") == 0) {
                *outDisplay = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
                *outWindow = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
            }
#else
            (void)props;
#endif
        }

        template<typename Fn>
        void forEachBit(ActionMask mask, Fn&& fn) {
            while (mask) {
                fn(uint32_t(std::countr_zero(mask)));
                mask &= mask - 1;
            }
        }

        // -------------------------------------------------------- input translation

        ActionMask actionsFor(const InputMap& map, InputSource source, uint32_t code) {
            ActionMask actions = 0;
            for (uint32_t i = 0; i < map.count; ++i)
                if (map.bindings[i].source == source && map.bindings[i].code == code)
                    actions |= map.bindings[i].action;
            return actions;
        }

        // An action is "down" while at least one physical input holds it, so two
        // keys bound to one action behave. Edges come from the event stream, so a
        // press + release inside one frame is never lost.
        void pressActions(entt::registry& reg, ActionMask actions) {
            auto& ps = reg.ctx().get<PlatformState>();
            auto& in = reg.ctx().get<InputState>();
            auto& d = reg.ctx().get<entt::dispatcher>();
            forEachBit(actions, [&](uint32_t bit) {
                if (ps.down[bit]++ == 0) {
                    const ActionMask a = ActionMask(1) << bit;
                    in.held |= a;
                    in.pressed |= a;
                    d.enqueue(ActionPressed{ a });
                }
                });
        }

        void releaseActions(entt::registry& reg, ActionMask actions) {
            auto& ps = reg.ctx().get<PlatformState>();
            auto& in = reg.ctx().get<InputState>();
            auto& d = reg.ctx().get<entt::dispatcher>();
            forEachBit(actions, [&](uint32_t bit) {
                if (ps.down[bit] > 0 && --ps.down[bit] == 0) {
                    const ActionMask a = ActionMask(1) << bit;
                    in.held &= ~a;
                    in.released |= a;
                    d.enqueue(ActionReleased{ a });
                }
                });
        }

        void feedInput(entt::registry& reg, InputSource source, uint32_t code, bool isDown) {
            const ActionMask actions = actionsFor(reg.ctx().get<InputMap>(), source, code);
            if (isDown)
                pressActions(reg, actions);
            else
                releaseActions(reg, actions);
        }

        // Nothing is "held" in an unfocused window.
        void releaseAll(entt::registry& reg) {
            auto& ps = reg.ctx().get<PlatformState>();
            auto& in = reg.ctx().get<InputState>();
            auto& d = reg.ctx().get<entt::dispatcher>();
            const ActionMask held = in.held;
            std::memset(ps.down, 0, sizeof(ps.down));
            in.held = 0;
            in.released |= held;
            forEachBit(held, [&](uint32_t bit) { d.enqueue(ActionReleased{ ActionMask(1) << bit }); });
        }

        // ------------------------------------------------------------- window state

        void applyMouseMode(entt::registry& reg) {
            auto& ps = reg.ctx().get<PlatformState>();
            const bool capture = ps.wantMouseCapture && reg.ctx().get<WindowState>().focused;
            SDL_SetWindowRelativeMouseMode(ps.window, capture);
            reg.ctx().get<InputState>().mouseCaptured = capture;
        }

        void setFocused(entt::registry& reg, bool focused) {
            auto& win = reg.ctx().get<WindowState>();
            if (win.focused == focused)
                return;
            win.focused = focused;
            if (!focused)
                releaseAll(reg);
            applyMouseMode(reg);
            reg.ctx().get<entt::dispatcher>().enqueue(WindowFocusChanged{ focused });
        }

        // ----------------------------------------------------- command handlers
        // Connected to the dispatcher with the registry as payload.

        void onSetMouseCapture(entt::registry& reg, const SetMouseCapture& ev) {
            reg.ctx().get<PlatformState>().wantMouseCapture = ev.captured;
            applyMouseMode(reg);
        }

        void onToggleMouseCapture(entt::registry& reg, const ToggleMouseCapture&) {
            auto& ps = reg.ctx().get<PlatformState>();
            ps.wantMouseCapture = !ps.wantMouseCapture;
            applyMouseMode(reg);
        }

        void onSetFullscreen(entt::registry& reg, const SetFullscreen& ev) {
            SDL_SetWindowFullscreen(reg.ctx().get<PlatformState>().window, ev.enabled);   // size change arrives as an event
        }

        void onToggleFullscreen(entt::registry& reg, const ToggleFullscreen&) {
            SDL_Window* window = reg.ctx().get<PlatformState>().window;
            const bool fullscreen = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
            SDL_SetWindowFullscreen(window, !fullscreen);
        }

        void onSetWindowTitle(entt::registry& reg, const SetWindowTitle& ev) {
            SDL_SetWindowTitle(reg.ctx().get<PlatformState>().window, ev.title);
        }

        void onBindInput(entt::registry& reg, const BindInput& ev) {
            auto& map = reg.ctx().get<InputMap>();
            for (uint32_t i = 0; i < map.count; ++i) {
                const Binding& b = map.bindings[i];
                if (b.source == ev.binding.source && b.code == ev.binding.code && b.action == ev.binding.action)
                    return;   // already bound
            }
            if (map.count >= kMaxBindings) {
                SDL_LogWarn(SDL_LOG_CATEGORY_INPUT, "input binding table is full (%u)", kMaxBindings);
                return;
            }
            map.bindings[map.count++] = ev.binding;
        }

        void onUnbindAction(entt::registry& reg, const UnbindAction& ev) {
            auto& map = reg.ctx().get<InputMap>();
            auto& ps = reg.ctx().get<PlatformState>();
            auto& in = reg.ctx().get<InputState>();
            auto& d = reg.ctx().get<entt::dispatcher>();

            uint32_t out = 0;
            for (uint32_t i = 0; i < map.count; ++i) {
                Binding b = map.bindings[i];
                b.action &= ~ev.action;
                if (b.action != 0)
                    map.bindings[out++] = b;
            }
            map.count = out;

            // Whatever was holding the unbound actions no longer counts.
            const ActionMask wasHeld = in.held & ev.action;
            forEachBit(ev.action, [&](uint32_t bit) { ps.down[bit] = 0; });
            in.held &= ~ev.action;
            in.released |= wasHeld;
            forEachBit(wasHeld, [&](uint32_t bit) { d.enqueue(ActionReleased{ ActionMask(1) << bit }); });
        }

        // Actions the platform itself reacts to. Rebind or unbind them to change
        // the keys; handle the resulting events elsewhere to change the behaviour.
        void onActionPressed(entt::registry& reg, const ActionPressed& ev) {
            auto& d = reg.ctx().get<entt::dispatcher>();
            switch (ev.action) {
            case ActQuit:             d.enqueue(QuitRequested{});      break;
            case ActToggleMouse:      d.enqueue(ToggleMouseCapture{}); break;
            case ActToggleFullscreen: d.enqueue(ToggleFullscreen{});   break;
            default: break;
            }
        }

        template<typename Event, auto Handler>
        void listen(entt::dispatcher& d, entt::registry& reg, bool connect) {
            auto sink = d.sink<Event>();
            if (connect)
                sink.template connect<Handler>(reg);
            else
                sink.template disconnect<Handler>(reg);
        }

        void wireHandlers(entt::registry& reg, bool connect) {
            auto& d = reg.ctx().get<entt::dispatcher>();
            listen<ActionPressed, &onActionPressed>(d, reg, connect);
            listen<SetMouseCapture, &onSetMouseCapture>(d, reg, connect);
            listen<ToggleMouseCapture, &onToggleMouseCapture>(d, reg, connect);
            listen<SetFullscreen, &onSetFullscreen>(d, reg, connect);
            listen<ToggleFullscreen, &onToggleFullscreen>(d, reg, connect);
            listen<SetWindowTitle, &onSetWindowTitle>(d, reg, connect);
            listen<BindInput, &onBindInput>(d, reg, connect);
            listen<UnbindAction, &onUnbindAction>(d, reg, connect);
        }

    }

    // ------------------------------------------------------------------ lifecycle

    bool platformInit(entt::registry& reg, const PlatformConfig& cfg) {
        auto& ctx = reg.ctx();
        if (ctx.contains<PlatformState>())
            return false;   // already initialised

        if (!SDL_Init(SDL_INIT_VIDEO))
            return false;

        SDL_WindowFlags flags = 0;
        if (cfg.resizable)         flags |= SDL_WINDOW_RESIZABLE;
        if (cfg.highPixelDensity)  flags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;
        if (cfg.fullscreen)        flags |= SDL_WINDOW_FULLSCREEN;

        SDL_Window* window = SDL_CreateWindow(cfg.title, cfg.width, cfg.height, flags);
        if (!window) {
            SDL_Quit();
            return false;
        }

        NativeWindow native;
        nativeWindowHandles(window, &native.window, &native.display);
        if (!native.window) {
            SDL_DestroyWindow(window);
            SDL_Quit();
            return false;
        }

        if (!ctx.contains<entt::dispatcher>())
            ctx.emplace<entt::dispatcher>();

        auto& ps = ctx.emplace<PlatformState>();
        ps.window = window;
        ps.windowId = SDL_GetWindowID(window);
        ps.wantMouseCapture = cfg.mouseCaptured;

        ctx.emplace<NativeWindow>(native);

        auto& win = ctx.emplace<WindowState>();
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(window, &pw, &ph);
        win.pixelSize = { pw, ph };
        win.pixelDensity = SDL_GetWindowPixelDensity(window) > 0.0f ? SDL_GetWindowPixelDensity(window) : 1.0f;
        win.minimized = pw <= 0 || ph <= 0;

        ctx.emplace<InputState>();

        auto& map = ctx.emplace<InputMap>();
        if (cfg.defaultBindings)
            for (const Binding& b : kDefaultBindings)
                map.bindings[map.count++] = b;

        applyMouseMode(reg);
        wireHandlers(reg, true);
        return true;
    }

    void platformShutdown(entt::registry& reg) {
        auto& ctx = reg.ctx();
        if (!ctx.contains<PlatformState>())
            return;

        wireHandlers(reg, false);
        if (SDL_Window* window = ctx.get<PlatformState>().window)
            SDL_DestroyWindow(window);

        ctx.erase<PlatformState>();
        ctx.erase<NativeWindow>();
        ctx.erase<WindowState>();
        ctx.erase<InputState>();
        ctx.erase<InputMap>();
        SDL_Quit();
    }

    void platformSleep(uint32_t ms) {
        SDL_Delay(ms);
    }

    void platformSetEventTap(entt::registry& reg, SdlEventTap tap) {
        reg.ctx().get<PlatformState>().eventTap = tap;
    }

    SDL_Window* platformSdlWindow(entt::registry& reg) {
        return reg.ctx().get<PlatformState>().window;
    }

    // ----------------------------------------------------------------------- poll

    void platformPollEvents(entt::registry& reg) {
        auto& ps = reg.ctx().get<PlatformState>();
        auto& win = reg.ctx().get<WindowState>();
        auto& in = reg.ctx().get<InputState>();
        auto& d = reg.ctx().get<entt::dispatcher>();

        // Edges and deltas are per-frame; `held` persists (it is event-derived).
        in.pressed = 0;
        in.released = 0;
        in.lookDelta = glm::vec2(0.0f);
        in.wheel = 0.0f;

        bool sizeDirty = false;

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ps.eventTap)
                ps.eventTap(ev);

            switch (ev.type) {
            case SDL_EVENT_QUIT:
                d.enqueue(QuitRequested{});
                break;
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                if (ev.window.windowID == ps.windowId)
                    d.enqueue(QuitRequested{});
                break;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                if (ev.window.windowID == ps.windowId)
                    sizeDirty = true;
                break;
            case SDL_EVENT_WINDOW_FOCUS_GAINED:
                if (ev.window.windowID == ps.windowId)
                    setFocused(reg, true);
                break;
            case SDL_EVENT_WINDOW_FOCUS_LOST:
                if (ev.window.windowID == ps.windowId)
                    setFocused(reg, false);
                break;
            case SDL_EVENT_KEY_DOWN:
                if (ev.key.windowID == ps.windowId && !ev.key.repeat)
                    feedInput(reg, InputSource::Key, uint32_t(ev.key.scancode), true);
                break;
            case SDL_EVENT_KEY_UP:
                if (ev.key.windowID == ps.windowId)
                    feedInput(reg, InputSource::Key, uint32_t(ev.key.scancode), false);
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                if (ev.button.windowID == ps.windowId)
                    feedInput(reg, InputSource::MouseButton, uint32_t(ev.button.button), true);
                break;
            case SDL_EVENT_MOUSE_BUTTON_UP:
                if (ev.button.windowID == ps.windowId)
                    feedInput(reg, InputSource::MouseButton, uint32_t(ev.button.button), false);
                break;
            case SDL_EVENT_MOUSE_MOTION:
                if (ev.motion.windowID == ps.windowId && in.mouseCaptured)
                    in.lookDelta += glm::vec2(ev.motion.xrel, ev.motion.yrel);
                break;
            case SDL_EVENT_MOUSE_WHEEL:
                if (ev.wheel.windowID == ps.windowId)
                    in.wheel += ev.wheel.y;
                break;
            default:
                break;
            }
        }

        const float density = SDL_GetWindowPixelDensity(ps.window);
        win.pixelDensity = density > 0.0f ? density : 1.0f;

        if (sizeDirty) {
            int pw = 0, ph = 0;
            SDL_GetWindowSizeInPixels(ps.window, &pw, &ph);
            const glm::ivec2 size{ pw, ph };
            if (size != win.pixelSize) {
                win.pixelSize = size;
                d.enqueue(WindowResized{ size });
            }
        }

        const bool minimized = (SDL_GetWindowFlags(ps.window) & SDL_WINDOW_MINIMIZED) != 0
            || win.pixelSize.x <= 0 || win.pixelSize.y <= 0;
        if (minimized != win.minimized) {
            win.minimized = minimized;
            d.enqueue(WindowMinimizedChanged{ minimized });
        }

        float mx = 0.0f, my = 0.0f;
        SDL_GetMouseState(&mx, &my);
        in.mousePos = glm::vec2(mx, my) * win.pixelDensity;
    }

}