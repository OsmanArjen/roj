#include <workbench/extend.h>

#include <entity/camera.h>

using namespace workbench;

static bool draw(SelectedEntity&, roj::Camera& c) {
    bool changed = propVec3("Position", c.position, 0.05f);
    changed |= propFloat("Yaw", c.yaw, 0.25f, -360.0f, 360.0f, "%.1f deg");
    changed |= propFloat("Pitch", c.pitch, 0.25f, -89.0f, 89.0f, "%.1f deg");
    changed |= propSlider("FOV (Y)", c.fovY, 10.0f, 120.0f, "%.1f deg");
    changed |= propFloat("Near", c.nearPlane, 0.01f, 0.001f, c.farPlane * 0.999f, "%.3f", ImGuiSliderFlags_Logarithmic);
    changed |= propFloat("Far", c.farPlane, 1.0f, c.nearPlane * 1.001f, 1.0e6f, "%.1f", ImGuiSliderFlags_Logarithmic);
    return changed;
}

static const Section entry{ "Camera", &draw, { "CAM", IM_COL32(190, 120, 40, 255) } };
