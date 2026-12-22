#pragma once

// The workbench: a place to load things, look at them and change values. No game rules in it.
//
//   main.cpp      calls workbenchInit and workbenchShutdown once, workbenchUpdate and workbenchDraw every frame
//   extend.h      what you include to add a graph, a node type, an inspector section or a window
//
//   world.h       the map and the models in it
//   setup.h       what is open, as data: this is what gets saved and reopened
//   player.h      walking around
//   animation.h   the graph on a rig: building it and drawing it
//   viewport.h    the scene view: its camera, clicking on things, the gizmo, the drawn bones
//   scene.h       entities: their names and what hangs below what
//   ui.h          colours, and the rows windows are made of
//
// A window draws, and calls the engine. If it needs something the engine can't do, that belongs in the engine.
// The engine doesn't know about any of this: only main.cpp includes this file.

#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <entt/entity/entity.hpp>
#include <entt/entity/fwd.hpp>

#include <app/log.h>
#include <workbench/animation.h>
#include <workbench/player.h>
#include <workbench/setup.h>
#include <workbench/viewport.h>
#include <workbench/world.h>

namespace workbench {

    struct Log {
        struct Line { roj::LogLevel level; std::string text; };
        std::mutex        mutex;      // importer threads write to it
        std::vector<Line> lines;
        int               errors = 0; // not looked at yet
    };

    struct Workbench {
        fs::path assets;                     // has maps/, models/, textures/, and workbench/ with the saved setups
        std::vector<std::string> maps, models, setups;   // what is in there
        std::string mapName;                 // the open one; empty = the test floor

        World         world;
        entt::entity  selected = entt::null; // in every window
        Viewport      viewport;
        AnimationView animation;
        PinNames      pinNames;
        Log           log;

        // Asked for by a window, done at the start of the next frame: a window can't pull something away while
        // others are still drawing it.
        std::optional<Setup> openNext;
        bool forgetFiles = false;            // ... and read everything from disk again
        std::vector<entt::entity> removeNext;   // models
        enum class Walk { No, Here, FromStart, Stop } walk = Walk::No;
        bool step = false;                   // advance one tick while paused

        bool         playing = false;        // walking around
        WalkSettings walking;

        // Between frames.
        std::set<std::string> closedWindows; // by name
        char        setupName[64] = "";      // typed in the Setup menu
        std::string layoutFile;              // where ImGui keeps the window layout
        std::vector<std::string> dropped;    // files dropped on the window
        bool        focused = true;          // the window, last frame: coming back to it looks at the folder again
    };

    void workbenchInit(Workbench& wb, entt::registry& reg, const fs::path& assets);
    void workbenchShutdown(Workbench& wb, entt::registry& reg);   // before the renderer and the platform

    void workbenchUpdate(Workbench& wb, entt::registry& reg);     // before animationUpdate: opens, walks, steps physics
    void workbenchDraw(Workbench& wb, entt::registry& reg);       // after skinUpdate, before gfxSubmit; fills GfxView

    void scanAssets(Workbench& wb);

    // ---- menu.cpp ---------------------------------------------------------------------------------

    void menuBar(Workbench& wb, entt::registry& reg, ImGuiID dock);
    void drawWindows(Workbench& wb, entt::registry& reg);   // every one that isn't closed
    void defaultLayout(Workbench& wb, ImGuiID dock);        // every window where its Dock says, and open

}  // namespace workbench
