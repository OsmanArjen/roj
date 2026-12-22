#include <workbench/viewport.h>

#include <cmath>

#include <entt/entity/registry.hpp>
#include <glm/gtc/type_ptr.hpp>
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/gtx/matrix_decompose.hpp>
#include <imgui.h>
#include <ImGuizmo.h>

#include <animation/animation.h>
#include <app/input.h>
#include <entity/camera.h>
#include <entity/transform.h>
#include <gfx/light.h>
#include <gfx/renderer.h>
#include <workbench/scene.h>
#include <workbench/workbench.h>

namespace workbench {

    namespace {

        constexpr float kPickRadius = 8.0f;   // pixels around a bone or a light that still count as on it

        // The nearest thing under the mouse among those drawn as a dot.
        struct Hover { entt::entity entity = entt::null; float distance = kPickRadius; };

        void consider(Hover& hover, entt::entity e, ImVec2 at) {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            const float distance = std::hypot(at.x - mouse.x, at.y - mouse.y);
            if (distance < hover.distance) hover = { e, distance };
        }

        void drawBones(entt::registry& reg, const roj::GfxView& view, ImDrawList* draw, entt::entity selected, Hover& hover) {
            const auto position = [&](entt::entity e) { return glm::vec3(reg.get<roj::Transform::GlobalMatrix>(e)[3]); };

            reg.view<const roj::Rig>().each([&](const roj::Rig& rig) {
                for (std::size_t i = 0; i < rig.nodes.size(); ++i) {
                    if (!reg.valid(rig.nodes[i])) continue;
                    ImVec2 at, from;
                    if (!project(view, position(rig.nodes[i]), at)) continue;

                    const bool isSelected = rig.nodes[i] == selected;
                    const ImU32 color = isSelected ? IM_COL32(255, 190, 60, 255) : IM_COL32(120, 200, 255, 200);
                    const bool hasParent = i < rig.parents.size() && rig.parents[i] < rig.nodes.size();
                    if (hasParent && project(view, position(rig.nodes[rig.parents[i]]), from))
                        draw->AddLine(from, at, IM_COL32(120, 200, 255, 110), 1.5f);
                    draw->AddCircleFilled(at, isSelected ? 4.5f : 2.5f, color);
                    consider(hover, rig.nodes[i], at);
                }
                });
        }

        template <typename Light>
        void drawLights(entt::registry& reg, const roj::GfxView& view, ImDrawList* draw, entt::entity selected, Hover& hover) {
            reg.view<const Light, const roj::Transform::GlobalMatrix>().each(
                [&](entt::entity e, const Light& light, const roj::Transform::GlobalMatrix& global) {
                    ImVec2 at;
                    if (!project(view, glm::vec3(global[3]), at)) return;
                    const glm::vec3 c = glm::clamp(light.color, 0.0f, 1.0f);
                    draw->AddCircleFilled(at, 5.0f, ImGui::GetColorU32(ImVec4(c.r, c.g, c.b, 1.0f)));
                    draw->AddCircle(at, 6.5f, e == selected ? IM_COL32(255, 190, 60, 255) : IM_COL32(0, 0, 0, 200), 0, 2.0f);
                    consider(hover, e, at);
                });
        }

        void gizmo(const Workbench& wb, entt::registry& reg, const roj::GfxView& view, ImDrawList* draw) {
            const entt::entity e = wb.selected;
            if (e == entt::null || !reg.all_of<roj::Transform, roj::Transform::GlobalMatrix>(e)) return;

            constexpr ImGuizmo::OPERATION kTools[] = { ImGuizmo::TRANSLATE, ImGuizmo::ROTATE, ImGuizmo::SCALE };
            const ImGuizmo::MODE mode = wb.viewport.toolLocal || wb.viewport.tool == Viewport::Tool::Scale ? ImGuizmo::LOCAL : ImGuizmo::WORLD;

            const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
            ImGuizmo::SetDrawlist(draw);
            ImGuizmo::SetRect(view.origin.x / scale.x, view.origin.y / scale.y, view.size.x / scale.x, view.size.y / scale.y);

            glm::mat4 world = reg.get<roj::Transform::GlobalMatrix>(e);
            if (!ImGuizmo::Manipulate(glm::value_ptr(view.view), glm::value_ptr(view.projection), kTools[int(wb.viewport.tool)],
                mode, glm::value_ptr(world)))
                return;

            const entt::entity parent = parentOf(reg, e);
            const glm::mat4 parentWorld = parent != entt::null ? glm::mat4(reg.get<roj::Transform::GlobalMatrix>(parent)) : glm::mat4(1.0f);
            roj::Transform local;
            glm::vec3 skew;
            glm::vec4 perspective;
            glm::decompose(glm::inverse(parentWorld) * world, local.scale, local.rotation, local.position, skew, perspective);
            reg.patch<roj::Transform>(e, [&](roj::Transform& t) { t = local; });
        }

        Ray mouseRay(const roj::Camera& camera, const roj::GfxView& view) {
            const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale, mouse = ImGui::GetIO().MousePos;
            const float x = 2.0f * (mouse.x * scale.x - view.origin.x) / view.size.x - 1.0f;
            const float y = 1.0f - 2.0f * (mouse.y * scale.y - view.origin.y) / view.size.y;
            const float halfHeight = std::tan(glm::radians(camera.fovY) * 0.5f);
            const float halfWidth = halfHeight * view.size.x / view.size.y;
            return { camera.position, glm::normalize(roj::cameraForward(camera) + roj::cameraRight(camera) * (x * halfWidth)
                + roj::cameraUp(camera) * (y * halfHeight)) };
        }

        // The buttons in the corner of the view, and their keys.
        void toolbar(Workbench& wb, const roj::GfxView& view) {
            using Tool = Viewport::Tool;
            Viewport& v = wb.viewport;
            const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
            ImGui::SetNextWindowPos(ImVec2(view.origin.x / scale.x + 8.0f, view.origin.y / scale.y + 8.0f));
            ImGui::SetNextWindowBgAlpha(0.65f);
            constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_AlwaysAutoResize
                | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;
            if (ImGui::Begin("##tools", nullptr, kFlags)) {
                const auto button = [&](const char* label, Tool tool) {
                    if (ImGui::RadioButton(label, v.tool == tool)) v.tool = tool;
                    ImGui::SameLine();
                    };
                button("Move (W)", Tool::Move);
                button("Rotate (E)", Tool::Rotate);
                button("Scale (R)", Tool::Scale);
                ImGui::Checkbox("Local", &v.toolLocal);
                ImGui::SameLine();
                ImGui::Checkbox("Bones", &v.showBones);
                ImGui::SameLine();
                ImGui::Checkbox("Lights", &v.showLights);
            }
            ImGui::End();

            if (ImGui::GetIO().WantTextInput || v.drag != Viewport::Drag::None) return;
            if (ImGui::IsKeyPressed(ImGuiKey_W, false)) v.tool = Tool::Move;
            if (ImGui::IsKeyPressed(ImGuiKey_E, false)) v.tool = Tool::Rotate;
            if (ImGui::IsKeyPressed(ImGuiKey_R, false)) v.tool = Tool::Scale;
        }

    }  // namespace

    bool project(const roj::GfxView& view, const glm::vec3& world, ImVec2& out) {
        const glm::vec4 clip = view.projection * view.view * glm::vec4(world, 1.0f);
        if (clip.w < 1e-4f) return false;
        const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
        out.x = (view.origin.x + (0.5f + 0.5f * clip.x / clip.w) * view.size.x) / scale.x;
        out.y = (view.origin.y + (0.5f - 0.5f * clip.y / clip.w) * view.size.y) / scale.y;
        return true;
    }

    void overlayDraw(Workbench& wb, entt::registry& reg) {
        const auto& view = reg.ctx().get<roj::GfxView>();
        const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
        const ImVec2 lo(view.origin.x / scale.x, view.origin.y / scale.y);
        const ImVec2 hi(lo.x + view.size.x / scale.x, lo.y + view.size.y / scale.y);

        ImDrawList* draw = ImGui::GetBackgroundDrawList();
        draw->PushClipRect(lo, hi);

        if (wb.playing) {   // hands off: just a dot in the middle
            draw->AddCircleFilled(ImVec2((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f), 2.0f, IM_COL32(255, 255, 255, 180));
            draw->PopClipRect();
            return;
        }

        Hover hover;
        entt::entity& selected = wb.selected;
        if (wb.viewport.showBones) drawBones(reg, view, draw, selected, hover);
        if (wb.viewport.showLights) {
            drawLights<roj::GfxPointLight>(reg, view, draw, selected, hover);
            drawLights<roj::GfxSpotLight>(reg, view, draw, selected, hover);
            drawLights<roj::GfxDirectionalLight>(reg, view, draw, selected, hover);
        }

        gizmo(wb, reg, view, draw);
        draw->PopClipRect();
        toolbar(wb, view);

        const bool overGizmo = selected != entt::null && (ImGuizmo::IsOver() || ImGuizmo::IsUsing());
        if (!wb.viewport.hovered || wb.viewport.drag != Viewport::Drag::None || overGizmo) return;

        if (hover.entity != entt::null) ImGui::SetTooltip("%s", entityName(reg, hover.entity).c_str());
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::GetIO().KeyAlt) {
            if (hover.entity != entt::null) selected = hover.entity;
            else {
                // The whole model first; a click on a model that is already selected picks the part.
                const entt::entity part = pickMesh(reg, mouseRay(reg.ctx().get<roj::Camera>(), view));
                const entt::entity whole = part != entt::null ? rootOf(reg, part) : part;
                selected = whole != entt::null && whole == selected ? part : whole;
            }
        }
        if (ImGui::IsKeyPressed(ImGuiKey_F, false) && selected != entt::null) cameraFrame(wb, reg, selected);
    }

}  // namespace workbench
