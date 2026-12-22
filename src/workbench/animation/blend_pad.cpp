#include <workbench/animation.h>

#include <algorithm>
#include <cmath>

#include <imgui.h>

namespace workbench {

    bool blendPad(PadView& view, std::span<glm::vec2> points, std::span<const PadPoint> labels, glm::vec2& cross) {
        constexpr int kNothing = -1, kCross = -2;
        constexpr float kGrab = 10.0f;

        const ImVec2 room = ImGui::GetContentRegionAvail();
        const ImVec2 size(std::max(room.x, 80.0f), std::clamp(room.y, ImGui::GetTextLineHeight() * 8.0f, ImGui::GetTextLineHeight() * 16.0f));
        const ImVec2 lo = ImGui::GetCursorScreenPos(), hi(lo.x + size.x, lo.y + size.y);
        ImGui::InvisibleButton("##pad", size);
        const bool held = ImGui::IsItemActive();

        // What the pad shows: every point, the cross and the origin. It must not change under the mouse, so it is
        // only worked out while nothing is being dragged.
        if (!held) {
            view.held = kNothing;
            glm::vec2 a(-1.0f), b(1.0f);
            for (const glm::vec2& p : points) { a = glm::min(a, p); b = glm::max(b, p); }
            a = glm::min(a, cross);
            b = glm::max(b, cross);
            const glm::vec2 margin = (b - a) * 0.12f;
            view.min = a - margin;
            view.max = b + margin;
        }
        const glm::vec2 range = view.max - view.min;
        const auto toScreen = [&](const glm::vec2& p) {
            return ImVec2(lo.x + (p.x - view.min.x) / range.x * size.x, hi.y - (p.y - view.min.y) / range.y * size.y);
            };

        const ImVec2 mouse = ImGui::GetIO().MousePos;
        if (ImGui::IsItemActivated()) {   // a point if the mouse is on one, otherwise the cross jumps here
            view.held = kCross;
            const ImVec2 at = toScreen(cross);
            float nearest = std::min(std::hypot(at.x - mouse.x, at.y - mouse.y), kGrab);   // the cross wins when it covers a point
            for (int i = 0; i < int(points.size()); ++i) {
                const ImVec2 p = toScreen(points[i]);
                const float distance = std::hypot(p.x - mouse.x, p.y - mouse.y);
                if (distance < nearest) { nearest = distance; view.held = i; }
            }
        }

        bool changed = false;
        if (held && view.held != kNothing) {
            glm::vec2 p{ view.min.x + (mouse.x - lo.x) / size.x * range.x, view.min.y + (hi.y - mouse.y) / size.y * range.y };
            p = glm::clamp(p, view.min, view.max);
            if (ImGui::GetIO().KeyCtrl) p = glm::round(p);
            glm::vec2& dragged = view.held == kCross ? cross : points[view.held];
            changed = dragged != p;
            dragged = p;
        }

        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(lo, hi, true);
        draw->AddRectFilled(lo, hi, IM_COL32(24, 26, 32, 255), 4.0f);
        const ImVec2 origin = toScreen(glm::vec2(0.0f));
        draw->AddLine(ImVec2(origin.x, lo.y), ImVec2(origin.x, hi.y), IM_COL32(255, 255, 255, 40));
        draw->AddLine(ImVec2(lo.x, origin.y), ImVec2(hi.x, origin.y), IM_COL32(255, 255, 255, 40));

        for (std::size_t i = 0; i < points.size(); ++i) {   // a point's circle fills up with its weight
            const ImVec2 p = toScreen(points[i]);
            const float weight = std::clamp(labels[i].weight, 0.0f, 1.0f);
            draw->AddCircleFilled(p, 3.0f + 6.0f * weight, IM_COL32(70, 130, 180, 255));
            draw->AddCircle(p, 9.0f, IM_COL32(120, 170, 210, 255), 0, 1.0f);
            draw->AddText(ImVec2(p.x + 12.0f, p.y - ImGui::GetTextLineHeight() * 0.5f), ImGui::GetColorU32(ImGuiCol_Text, 0.5f + 0.5f * weight), labels[i].name.c_str());
        }
        const ImVec2 at = toScreen(cross);
        const ImU32 orange = IM_COL32(255, 170, 60, 255);
        draw->AddLine(ImVec2(at.x - 8.0f, at.y), ImVec2(at.x + 8.0f, at.y), orange, 2.0f);
        draw->AddLine(ImVec2(at.x, at.y - 8.0f), ImVec2(at.x, at.y + 8.0f), orange, 2.0f);
        draw->PopClipRect();
        return changed;
    }

}  // namespace workbench
