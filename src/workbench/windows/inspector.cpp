#include <workbench/extend.h>

#include <algorithm>

#include <entt/locator/locator.hpp>
#include <entt/meta/context.hpp>
#include <entt/meta/resolve.hpp>
#include <entt/tools/davey.hpp>

#include <entity/transform.h>

using namespace workbench;

// The selected entity: one Section per component that has one (src/workbench/sections), then the rest by name.

static void header(Workbench& wb, const entt::registry& reg, entt::entity e) {
    ImGui::TextColored(kAccent, "%s", entityName(reg, e).c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("#%u  v%u", unsigned(entt::to_entity(e)), unsigned(entt::to_version(e)));
    for (const Section* section : entries<Section>()) {
        if (!section->badge.text || !section->isOn(reg, e)) continue;
        ImGui::SameLine();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        drawBadge(ImVec2(at.x, at.y - 1.0f), section->badge);
        ImGui::Dummy(ImVec2(badgeSize(section->badge).x, ImGui::GetTextLineHeight()));
    }

    // What it hangs below, nearest last. Each one is a link.
    std::vector<entt::entity> above;
    for (entt::entity up = parentOf(reg, e); up != entt::null; up = parentOf(reg, up)) above.push_back(up);
    constexpr std::size_t kMost = 3;
    if (above.size() > kMost) ImGui::TextDisabled("...");
    for (std::size_t i = std::min(above.size(), kMost); i-- > 0;) {
        if (i + 1 < above.size()) {   // not the first on the line
            ImGui::SameLine(0.0f, 2.0f);
            ImGui::TextDisabled(">");
            ImGui::SameLine(0.0f, 2.0f);
        }
        ImGui::PushID(int(i));
        if (linkButton(entityName(reg, above[i]).c_str())) wb.selected = above[i];
        ImGui::PopID();
    }
    ImGui::Separator();
}

// Not worth a line: the name is the title, and the matrix is part of the Transform section.
static bool isHidden(entt::id_type component) {
    return component == entt::type_hash<std::string>::value() || component == entt::type_hash<roj::Transform::GlobalMatrix>::value();
}

// Components without a section. One that is registered with entt::meta shows its fields, any other its type.
static void otherComponents(Workbench& wb, const entt::registry& reg, entt::entity e) {
    const entt::meta_ctx& meta = entt::locator<entt::meta_ctx>::value_or();
    const auto& sections = entries<Section>();

    for (const auto item : reg.storage()) {
        const auto& storage = item.second;
        const entt::type_info& info = storage.info();
        if (!storage.contains(e) || isHidden(info.hash())) continue;
        if (std::any_of(sections.begin(), sections.end(), [&](const Section* s) { return s->component == info.hash(); })) continue;

        const std::string type(info.name());
        const auto reflected = entt::resolve(meta, info);
        if (!reflected) {
            ImGui::BulletText("%s", type.c_str());
            continue;
        }
        ImGui::PushID(int(info.hash()));
        const std::string name(reflected.name());
        if (ImGui::CollapsingHeader(name.empty() ? type.c_str() : name.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            if (const auto value = reflected.from_void(storage.value(e)); value)
                entt::internal::present_element<entt::entity>(value, [&](const char* field, entt::entity other) { entityLink(wb, reg, field, other); });
            ImGui::Spacing();
        }
        ImGui::PopID();
    }
}

static void draw(Workbench& wb, entt::registry& reg) {
    if (wb.selected == entt::null) {
        const char* text = "Select an entity";
        const ImVec2 room = ImGui::GetContentRegionAvail();
        ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + std::max(0.0f, (room.x - ImGui::CalcTextSize(text).x) * 0.5f),
            ImGui::GetCursorPosY() + room.y * 0.4f));
        ImGui::TextDisabled("%s", text);
        return;
    }
    SelectedEntity at{ wb, reg, wb.selected };   // a link below may select something else; that is for the next frame
    header(wb, reg, at.e);

    // Quieter than the selection in the tree.
    ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.19f, 0.21f, 0.26f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0.24f, 0.27f, 0.33f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(0.28f, 0.31f, 0.38f, 1.0f));
    for (const Section* section : entries<Section>()) {
        if (!section->isOn(reg, at.e)) continue;
        ImGui::PushID(section);
        const bool open = ImGui::CollapsingHeader(section->name, ImGuiTreeNodeFlags_DefaultOpen);
        if (section->badge.text) {   // on the right end of the line
            const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax(), size = badgeSize(section->badge);
            drawBadge(ImVec2(hi.x - size.x - 8.0f, (lo.y + hi.y - size.y) * 0.5f), section->badge);
        }
        if (open) {
            section->draw(at);
            ImGui::Spacing();
        }
        ImGui::PopID();
    }
    otherComponents(wb, reg, at.e);
    ImGui::PopStyleColor(3);
}

static const Window entry{ "Inspector", &draw, Dock::Right };
