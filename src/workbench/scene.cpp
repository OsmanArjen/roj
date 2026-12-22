#include <workbench/scene.h>

#include <entt/entity/registry.hpp>
#include <imgui.h>

#include <entity/transform.h>
#include <workbench/ui.h>
#include <workbench/workbench.h>

namespace workbench {

    std::string entityName(const entt::registry& reg, entt::entity e) {
        if (const auto* name = reg.try_get<std::string>(e); name && !name->empty()) return *name;
        return "Entity " + std::to_string(entt::to_entity(e));
    }

    void entityLink(Workbench& wb, const entt::registry& reg, const char* label, entt::entity target) {
        ImGui::PushID(label);
        propLabel(label);
        if (target == entt::null) ImGui::TextDisabled("null");
        else if (!reg.valid(target)) ImGui::TextDisabled("Entity %u (dead)", unsigned(entt::to_entity(target)));
        else if (linkButton(entityName(reg, target).c_str())) wb.selected = target;
        ImGui::PopID();
    }

    entt::entity parentOf(const entt::registry& reg, entt::entity e) {
        const auto* node = reg.try_get<roj::Transform::Node>(e);
        // A parent that is gone is no parent: its children are shown as roots instead of not at all.
        return node && reg.valid(node->source) && node->source != e ? node->source : entt::entity{ entt::null };
    }

    entt::entity rootOf(const entt::registry& reg, entt::entity e) {
        for (entt::entity up = parentOf(reg, e); up != entt::null; up = parentOf(reg, e)) e = up;
        return e;
    }

    std::vector<entt::entity> withChildren(const entt::registry& reg, entt::entity e) {
        std::vector<entt::entity> all{ e };
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto* node = reg.try_get<roj::Transform::Node>(all[i]);
            for (entt::entity child = node ? node->target : entt::entity{ entt::null }; child != entt::null;
                child = reg.get<roj::Transform::Node>(child).successor)
                all.push_back(child);
        }
        return all;
    }

}  // namespace workbench
