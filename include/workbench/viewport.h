#pragma once

// The scene view: its camera, clicking on things, and what is drawn over the scene. All of it works on the
// engine's one Camera, so the workbench camera and the player hand over by leaving it where it is.

#include <entt/entity/entity.hpp>
#include <entt/entity/fwd.hpp>
#include <glm/glm.hpp>
#include <imgui.h>

namespace roj { struct GfxView; }

namespace workbench {

    struct Workbench;

    // The part of the window no other window covers.
    struct Viewport {
        glm::ivec2 origin{ 0 }, size{ 0 };   // pixels
        bool       hovered = false;

        enum class Drag { None, Fly, Orbit, Pan } drag = Drag::None;
        float      flySpeed = 4.0f;          // m/s
        float      focus = 4.0f;             // metres ahead of the camera; what it orbits around

        enum class Tool { Move, Rotate, Scale } tool = Tool::Move;
        bool       toolLocal = false;        // the gizmo follows the object's own axes
        bool       showBones = true;
        bool       showLights = true;
    };

    // ---- camera.cpp. Right mouse: look, WASD Space Ctrl fly, Shift faster, wheel speed. Alt + left: orbit.
    //      Middle: pan. Wheel: closer.
    void cameraUpdate(Workbench& wb, entt::registry& reg);
    void cameraFrame(Workbench& wb, entt::registry& reg, entt::entity e);   // moves back until all of `e` is in view

    // ---- pick.cpp
    struct Ray { glm::vec3 origin, dir; };
    // The nearest entity whose mesh the ray hits, or null. Skinned meshes are hit where they are drawn.
    entt::entity pickMesh(entt::registry& reg, const Ray& ray);
    // Box around every mesh of `e` and below it, in the world. False if there is none.
    bool worldBounds(entt::registry& reg, entt::entity e, glm::vec3& lo, glm::vec3& hi);

    // ---- overlay.cpp. Draws on top of the scene and below the windows: bones, lights, the gizmo. Also where a
    //      click selects something.
    void overlayDraw(Workbench& wb, entt::registry& reg);
    // World position to the screen. False behind the camera.
    bool project(const roj::GfxView& view, const glm::vec3& world, ImVec2& out);

}  // namespace workbench
