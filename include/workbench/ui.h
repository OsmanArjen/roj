#pragma once

// How the workbench looks, and the rows its windows are made of. Knows ImGui and glm, nothing else.

#include <glm/glm.hpp>
#include <imgui.h>

namespace workbench {

    inline const ImVec4 kAccent(0.45f, 0.70f, 1.00f, 1.00f);
    inline const ImVec4 kWarn(1.00f, 0.45f, 0.30f, 1.00f);
    inline constexpr ImGuiChildFlags kPanelBorder = ImGuiChildFlags_Borders;

    void uiStyle(float scale);   // once, after ImGui::CreateContext

    // ---- rows: a label on the left, a value on the right ----------------------------------------
    // Every label has the same width, so the values line up. The bool is "changed".

    void propLabel(const char* label);   // the next item fills the rest of the row
    void propValue(const char* label, const char* fmt, ...);   // only shows it

    bool propFloat(const char* label, float& v, float speed, float lo, float hi, const char* fmt = "%.3f", ImGuiSliderFlags flags = 0);
    bool propSlider(const char* label, float& v, float lo, float hi, const char* fmt);
    bool propAngle(const char* label, float& radians, float lo, float hi);   // limits in degrees
    bool propCheck(const char* label, bool& v);
    bool propVec3(const char* label, glm::vec3& v, float speed);
    bool propColor(const char* label, glm::vec3& color);

    // ---- small things ---------------------------------------------------------------------------

    bool linkButton(const char* label);
    ImU32 faded(ImU32 color, float alpha);

    // The coloured tag behind an entity's name. Without text there is none.
    struct Badge { const char* text = nullptr; ImU32 color = 0; };
    ImVec2 badgeSize(const Badge& badge);
    void   drawBadge(ImVec2 pos, const Badge& badge);

}  // namespace workbench
