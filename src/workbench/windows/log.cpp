#include <workbench/extend.h>

using namespace workbench;

static std::string title(Workbench& wb) {
    const std::lock_guard lock(wb.log.mutex);
    return wb.log.errors > 0 ? "Log (" + std::to_string(wb.log.errors) + " new)" : "Log";
}

static void draw(Workbench& wb, entt::registry&) {
    const std::lock_guard lock(wb.log.mutex);
    wb.log.errors = 0;
    if (ImGui::SmallButton("Clear")) wb.log.lines.clear();
    ImGui::BeginChild("##lines", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    for (const Log::Line& line : wb.log.lines) {
        const ImVec4 color = line.level == roj::LogError ? kWarn
            : line.level == roj::LogWarn ? ImVec4(0.95f, 0.80f, 0.40f, 1.0f) : ImGui::GetStyleColorVec4(ImGuiCol_Text);
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        ImGui::TextUnformatted(line.text.c_str());
        ImGui::PopStyleColor();
    }
    if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) ImGui::SetScrollHereY(1.0f);   // follow, unless scrolled up
    ImGui::EndChild();
}

static const Window entry{ "Log", &draw, Dock::Bottom, { .title = &title } };
