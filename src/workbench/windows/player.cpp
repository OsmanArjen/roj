#include <workbench/extend.h>

#include <entity/camera.h>

using namespace workbench;

// To try a value while you walk: press Escape, change it, press F5 again. The capsule's size is only read when a
// walk starts.
static void draw(Workbench& wb, entt::registry& reg) {
    WalkSettings& walk = wb.walking;

    if (ImGui::Button("Walk from here (F5)")) wb.walk = Workbench::Walk::Here;
    ImGui::SameLine();
    ImGui::BeginDisabled(!wb.world.map.start);
    if (ImGui::Button("From the map's start")) wb.walk = Workbench::Walk::FromStart;
    ImGui::EndDisabled();
    if (!wb.world.collisionReady) ImGui::TextDisabled("Waiting for the map's collision");

    float* fovY = &reg.ctx().get<roj::Camera>().fovY;
    for (const auto [e, player, character] : reg.view<Player, const roj::PhysicsCharacter>().each()) {
        const glm::vec3 v = characterVelocity(character);
        propValue("Speed", "%.2f m/s, vertical %.2f", glm::length(glm::vec2(v.x, v.z)), v.y);
        propValue("On the ground", "%s", roj::physicsCharacterGrounded(reg, e) ? "yes" : "no");
        fovY = &player.hipFovY;   // the camera's own follows it
    }

    ImGui::SeparatorText("Walking");
    propSlider("Speed (m/s)", walk.moveSpeed, 0.1f, 15.0f, "%.2f");
    propSlider("Sprint", walk.sprintSpeedScale, 1.0f, 3.0f, "x %.2f");
    propSlider("While aiming", walk.aimSpeedScale, 0.1f, 1.0f, "x %.2f");
    propSlider("Time to speed up", walk.groundAccelTime, 0.0f, 1.0f, "%.2f s");
    propSlider("Time to stop", walk.groundBrakeTime, 0.0f, 1.0f, "%.2f s");
    propSlider("... in the air", walk.airAccelTime, 0.0f, 1.0f, "%.2f s");
    propSlider("... to stop there", walk.airBrakeTime, 0.0f, 1.0f, "%.2f s");

    ImGui::SeparatorText("Jumping");
    propSlider("Jump (m/s)", walk.body.jumpSpeed, 0.0f, 25.0f, "%.1f");
    propSlider("Fall gravity", walk.fallGravityScale, 1.0f, 4.0f, "x %.2f");
    propSlider("Released early", walk.jumpCutFactor, 0.0f, 1.0f, "keeps %.2f");
    propSlider("Buffer", walk.jumpBufferTime, 0.0f, 0.5f, "%.2f s");
    propSlider("Coyote time", walk.coyoteTime, 0.0f, 0.5f, "%.2f s");

    ImGui::SeparatorText("Looking");
    propSlider("Mouse speed", walk.lookSpeed, 0.01f, 0.5f, "%.3f deg/px");
    propSlider("Eye height", walk.eyeHeight, 0.2f, 2.5f, "%.2f m");
    propSlider("Aim zoom", walk.aimFovScale, 0.3f, 1.0f, "fov x %.2f");
    propSlider("Field of view", *fovY, 30.0f, 110.0f, "%.0f deg");

    ImGui::SeparatorText("Capsule (next walk)");
    propSlider("Height", walk.body.height, 0.5f, 3.0f, "%.2f m");
    propSlider("Radius", walk.body.radius, 0.1f, 1.0f, "%.2f m");
    propSlider("Steepest slope", walk.body.maxSlopeDeg, 0.0f, 89.0f, "%.0f deg");
}

static const Window entry{ "Player", &draw, Dock::Right };
