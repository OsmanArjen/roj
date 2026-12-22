#include <workbench/extend.h>

#include <glm/gtc/quaternion.hpp>

#include <entity/transform.h>

using namespace workbench;

static bool drawTransform(SelectedEntity& at, roj::Transform& t) {
    // Rotation is edited as Euler degrees. They are only worked out again when the quaternion was changed by
    // something else, or they would jump between equal angles while you drag.
    static struct { entt::entity owner = entt::null; glm::quat from{ 1.0f, 0.0f, 0.0f, 0.0f }; glm::vec3 degrees{ 0.0f }; } euler;
    if (euler.owner != at.e || euler.from != t.rotation) euler = { at.e, t.rotation, glm::degrees(glm::eulerAngles(t.rotation)) };

    bool changed = propVec3("Position", t.position, 0.01f);
    if (propVec3("Rotation (deg)", euler.degrees, 0.5f)) {
        euler.from = t.rotation = glm::quat(glm::radians(euler.degrees));
        changed = true;
    }
    changed |= propVec3("Scale", t.scale, 0.01f);

    if (const auto* world = at.reg.try_get<roj::Transform::GlobalMatrix>(at.e)) {
        const glm::vec3 p((*world)[3]);
        ImGui::BeginDisabled();
        propValue("World position", "%.3f   %.3f   %.3f", p.x, p.y, p.z);
        ImGui::EndDisabled();
    }
    return changed;
}

// The links as they are stored, so the hierarchy can be checked by eye.
static void drawNode(SelectedEntity& at, const roj::Transform::Node& node) {
    entityLink(at.wb, at.reg, "source", node.source);
    entityLink(at.wb, at.reg, "target", node.target);
    entityLink(at.wb, at.reg, "successor", node.successor);
    entityLink(at.wb, at.reg, "predecessor", node.predecessor);
    propValue("lineage", "%u", unsigned(node.lineage));
    propValue("depth", "%u", unsigned(node.depth));
}

static const Section transform{ "Transform", &drawTransform, {}, -2 };   // these two come before everything else
static const Section node{ "Transform::Node", &drawNode, {}, -1 };
