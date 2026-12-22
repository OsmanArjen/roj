#include <workbench/ui.h>

#include <cfloat>
#include <cstdarg>
#include <filesystem>
#include <system_error>

namespace workbench {

    void uiStyle(float scale) {
        ImGui::StyleColorsDark();
        ImGuiStyle& style = ImGui::GetStyle();
        style.WindowPadding = ImVec2(6.0f, 6.0f);
        style.FramePadding = ImVec2(6.0f, 3.0f);
        style.ItemSpacing = ImVec2(6.0f, 5.0f);
        style.IndentSpacing = 14.0f;
        style.WindowRounding = 0.0f;
        style.FrameRounding = style.ChildRounding = style.GrabRounding = 4.0f;
        style.ScrollbarRounding = 6.0f;
        style.ScaleAllSizes(scale);

        ImVec4* colors = style.Colors;
        colors[ImGuiCol_WindowBg].w = 1.0f;   // the scene is only drawn where no window is
        colors[ImGuiCol_PopupBg].w = 1.0f;
        colors[ImGuiCol_ChildBg] = ImVec4(0.085f, 0.090f, 0.105f, 1.0f);
        colors[ImGuiCol_FrameBg] = ImVec4(0.160f, 0.170f, 0.200f, 1.0f);
        colors[ImGuiCol_FrameBgHovered] = ImVec4(0.210f, 0.230f, 0.270f, 1.0f);
        colors[ImGuiCol_Header] = ImVec4(0.220f, 0.380f, 0.600f, 0.55f);
        colors[ImGuiCol_HeaderHovered] = ImVec4(0.280f, 0.470f, 0.720f, 0.70f);
        colors[ImGuiCol_HeaderActive] = ImVec4(0.320f, 0.520f, 0.800f, 0.85f);
        colors[ImGuiCol_Border] = ImVec4(0.240f, 0.260f, 0.310f, 1.0f);

        constexpr const char* kFont = "C:/Windows/Fonts/segoeui.ttf";
        static const ImWchar kLatin[] = { 0x20, 0x17F, 0 };   // with Turkish
        std::error_code ec;
        ImFontAtlas& fonts = *ImGui::GetIO().Fonts;
        if (!std::filesystem::is_regular_file(kFont, ec) || !fonts.AddFontFromFileTTF(kFont, 17.0f * scale, nullptr, kLatin))
            fonts.AddFontDefault();
    }

    // ---- rows -----------------------------------------------------------------------------------

    namespace {

        void labelCell(const char* label) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            ImGui::SameLine(ImGui::GetFontSize() * 9.0f);
        }

    }  // namespace

    void propLabel(const char* label) {
        labelCell(label);
        ImGui::SetNextItemWidth(-FLT_MIN);
    }

    void propValue(const char* label, const char* fmt, ...) {
        labelCell(label);
        va_list args;
        va_start(args, fmt);
        ImGui::TextV(fmt, args);
        va_end(args);
    }

    bool propFloat(const char* label, float& v, float speed, float lo, float hi, const char* fmt, ImGuiSliderFlags flags) {
        ImGui::PushID(label);
        propLabel(label);
        const bool changed = ImGui::DragFloat("##v", &v, speed, lo, hi, fmt, flags | ImGuiSliderFlags_AlwaysClamp);
        ImGui::PopID();
        return changed;
    }

    bool propSlider(const char* label, float& v, float lo, float hi, const char* fmt) {
        ImGui::PushID(label);
        propLabel(label);
        const bool changed = ImGui::SliderFloat("##v", &v, lo, hi, fmt);
        ImGui::PopID();
        return changed;
    }

    bool propAngle(const char* label, float& radians, float lo, float hi) {
        float degrees = glm::degrees(radians);
        if (!propSlider(label, degrees, lo, hi, "%.1f deg")) return false;
        radians = glm::radians(degrees);
        return true;
    }

    bool propCheck(const char* label, bool& v) {
        ImGui::PushID(label);
        labelCell(label);
        const bool changed = ImGui::Checkbox("##v", &v);
        ImGui::PopID();
        return changed;
    }

    bool propVec3(const char* label, glm::vec3& v, float speed) {
        constexpr const char* kFormat[] = { "X %.3f", "Y %.3f", "Z %.3f" };
        constexpr ImU32 kTint[] = { IM_COL32(150, 55, 55, 110), IM_COL32(65, 125, 55, 110), IM_COL32(55, 95, 155, 110) };

        ImGui::PushID(label);
        labelCell(label);
        const float width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
        bool changed = false;
        for (int i = 0; i < 3; ++i) {
            if (i > 0) ImGui::SameLine();
            ImGui::PushID(i);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, kTint[i]);
            ImGui::SetNextItemWidth(width);
            changed |= ImGui::DragFloat("##v", &v[i], speed, 0.0f, 0.0f, kFormat[i]);
            ImGui::PopStyleColor();
            ImGui::PopID();
        }
        ImGui::PopID();
        return changed;
    }

    bool propColor(const char* label, glm::vec3& color) {
        ImGui::PushID(label);
        propLabel(label);
        const bool changed = ImGui::ColorEdit3("##v", &color.x, ImGuiColorEditFlags_Float);
        ImGui::PopID();
        return changed;
    }

    // ---- small things ---------------------------------------------------------------------------

    bool linkButton(const char* label) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, kAccent);
        const bool clicked = ImGui::SmallButton(label);
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        return clicked;
    }

    ImU32 faded(ImU32 color, float alpha) {
        ImVec4 c = ImGui::ColorConvertU32ToFloat4(color);
        c.w *= alpha;
        return ImGui::ColorConvertFloat4ToU32(c);
    }

    ImVec2 badgeSize(const Badge& badge) {
        return ImVec2(ImGui::CalcTextSize(badge.text).x + 8.0f, ImGui::GetTextLineHeight() + 2.0f);
    }

    void drawBadge(ImVec2 pos, const Badge& badge) {
        const ImVec2 size = badgeSize(badge);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), badge.color, 3.0f);
        draw->AddText(ImVec2(pos.x + 4.0f, pos.y + 1.0f), IM_COL32(255, 255, 255, 235), badge.text);
    }

}  // namespace workbench
