#include <workbench/extend.h>

#include <entity/transform.h>

using namespace workbench;

// Another map, with the models you added still there.
static void openMap(Workbench& wb, const entt::registry& reg, const std::string& name) {
    Setup setup = setupCapture(wb, reg);
    setup.map = name;
    setup.camera.reset();
    wb.openNext = std::move(setup);
}

static void modelRow(Workbench& wb, const entt::registry& reg, entt::entity root, const std::string& file) {
    const auto& model = reg.get<Model>(root);
    const bool isEmpty = model.placed && reg.get<roj::Transform::Node>(root).target == entt::null;

    ImGui::PushID(int(entt::to_integral(root)));
    if (ImGui::SmallButton("x")) wb.removeNext.push_back(root);
    ImGui::SetItemTooltip("Take it out of the scene");
    ImGui::SameLine();
    if (isEmpty) ImGui::PushStyleColor(ImGuiCol_Text, kWarn);
    const std::string label = file + (isEmpty ? "  (failed, see Log)" : model.placed ? "" : "  (loading)");
    if (ImGui::Selectable(label.c_str(), wb.selected == root)) wb.selected = root;
    if (isEmpty) ImGui::PopStyleColor();
    ImGui::PopID();
}

static void draw(Workbench& wb, entt::registry& reg) {
    if (ImGui::Button("Reload files", ImVec2(-FLT_MIN, 0.0f))) {
        wb.openNext = setupCapture(wb, reg);
        wb.forgetFiles = true;
    }
    ImGui::SetItemTooltip("Reads the map, models and textures from disk again and puts everything back");

    ImGui::SeparatorText("Map");
    if (ImGui::Selectable("(test floor)", wb.mapName.empty())) openMap(wb, reg, "");
    for (const std::string& map : wb.maps)
        if (ImGui::Selectable(map.c_str(), wb.mapName == map)) openMap(wb, reg, map);

    ImGui::SeparatorText("Add a model");
    for (const std::string& file : wb.models) {
        if (ImGui::Selectable(file.c_str())) addModelInView(wb, reg, file);
        ImGui::SetItemTooltip("Puts it where the camera looks. You can also drop a file on the window");
    }

    ImGui::SeparatorText("Added");
    for (const auto [root, added] : reg.view<const AddedModel>().each()) modelRow(wb, reg, root, added.file);
}

static const Window entry{ "Open", &draw, Dock::Left };
