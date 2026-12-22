#pragma once

// Entities as the windows see them: what they are called, and what hangs below what.

#include <string>
#include <vector>

#include <entt/entity/entity.hpp>
#include <entt/entity/fwd.hpp>

namespace workbench {

    struct Workbench;

    std::string entityName(const entt::registry& reg, entt::entity e);   // its std::string component, or "Entity 12"

    // A row with a link that selects `target`.
    void entityLink(Workbench& wb, const entt::registry& reg, const char* label, entt::entity target);

    // ---- the hierarchy. Only these know how Transform::Node stores it ----------------------------

    entt::entity parentOf(const entt::registry& reg, entt::entity e);   // null for a root
    entt::entity rootOf(const entt::registry& reg, entt::entity e);
    std::vector<entt::entity> withChildren(const entt::registry& reg, entt::entity e);   // `e`, then everything below it

}  // namespace workbench
