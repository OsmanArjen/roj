#include <workbench/extend.h>

#include <algorithm>
#include <cfloat>
#include <cstdio>

#include <asset/model.h>

using namespace workbench;
using Graph = roj::AnimationGraph;

// Three columns: the model's clips, the graph built from the ticked ones while it runs, and the graph's pins with
// the selected node. A graph that was made somewhere else in code shows up here too.

// Stays on a rig until another one is selected in the scene.
static void followSelection(Workbench& wb, const entt::registry& reg) {
    AnimationView& view = wb.animation;
    entt::entity rig = view.rig;
    if (!reg.valid(rig) || !reg.all_of<roj::Rig>(rig)) rig = entt::null;
    if (wb.selected != entt::null)
        if (const entt::entity selected = modelRig(reg, rootOf(reg, wb.selected)); selected != entt::null) rig = selected;
    if (rig == entt::null)
        for (const entt::entity any : reg.view<const roj::Rig>()) { rig = any; break; }
    if (rig != view.rig) view = { rig };
}

// ---- clips --------------------------------------------------------------------------------------

static void clipColumn(Workbench& wb, entt::registry& reg, entt::entity rig) {
    const auto* model = reg.try_get<Model>(rootOf(reg, rig));
    ImGui::TextColored(kAccent, "%s", model ? toUtf8(model->file.stem()).c_str() : "?");
    if (!model) return;

    static char search[64] = "";
    GraphChoice& choice = reg.get_or_emplace<GraphChoice>(rig);
    bool changed = false;

    const TestGraph* current = testGraph(choice.graph);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##graph", current ? current->name : "")) {
        for (const TestGraph* graph : entries<TestGraph>())
            if (ImGui::Selectable(graph->name, graph == current)) { choice.graph = graph->name; changed = true; }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("How the ticked clips are put together. Add your own in src/workbench/graphs");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##filter", "filter", search, sizeof search);

    const ImGuiTextFilter filter(search);
    ImGui::BeginChild("##clips");
    if (ImGui::Selectable("(rest pose)", choice.clips.empty()) && !choice.clips.empty()) { choice.clips.clear(); changed = true; }
    for (const entt::entity e : reg.get<roj::ModelScene>(model->asset).animations) {
        const auto& clip = reg.get<roj::AnimationClip>(e);
        if (!filter.PassFilter(clip.name.c_str())) continue;

        ImGui::PushID(int(entt::to_integral(e)));
        ImGui::BeginDisabled(!(clip.duration > 0.0f));   // the graph can't play a clip without a length
        const auto found = std::find_if(choice.clips.begin(), choice.clips.end(), [&](const ClipChoice& c) { return c.clip == e; });
        bool ticked = found != choice.clips.end();

        if (ImGui::Checkbox("##tick", &ticked)) {        // add it to the others, or take it out
            if (ticked) choice.clips.push_back({ clip.name, e, { float(choice.clips.size()), 0.0f }, true });
            else choice.clips.erase(found);
            changed = true;
        }
        ImGui::SameLine();
        if (ImGui::Selectable(clip.name.c_str(), ticked && choice.clips.size() == 1)) {   // only this one
            choice.clips.assign(1, { clip.name, e });
            changed = true;
        }
        char length[16];
        std::snprintf(length, sizeof length, "%.2f s", clip.duration);
        ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::CalcTextSize(length).x);
        ImGui::TextDisabled("%s", length);
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    ImGui::EndChild();
    if (changed) rebuildGraph(wb, reg, rig);
}

// ---- pins ---------------------------------------------------------------------------------------

template <typename T, typename Widget>
static void pinRow(const Graph& graph, Graph::Instance& instance, entt::id_type id, Widget widget) {
    T value;
    if (roj::animInstanceGetPin(graph, instance, id, value) && widget(value))
        roj::animInstanceSetPin(graph, instance, id, value);
}

static void pins(const Workbench& wb, const Graph& graph, Graph::Instance& instance) {
    using Type = Graph::ValueType;
    for (const auto& pin : graph.namedPins) {
        const entt::id_type id = pin.first;
        ImGui::PushID(int(id));
        const auto name = wb.pinNames.find(id);
        char number[32];
        std::snprintf(number, sizeof number, "pin %u", unsigned(id));   // made elsewhere: only the hash is left
        propLabel(name != wb.pinNames.end() ? name->second.c_str() : number);

        switch (pin.second.type) {
        case Type::Float: pinRow<float>(graph, instance, id, [](float& v) { return ImGui::DragFloat("##v", &v, 0.01f); }); break;
        case Type::Vec2:  pinRow<glm::vec2>(graph, instance, id, [](glm::vec2& v) { return ImGui::DragFloat2("##v", &v.x, 0.01f); }); break;
        case Type::Vec3:  pinRow<glm::vec3>(graph, instance, id, [](glm::vec3& v) { return ImGui::DragFloat3("##v", &v.x, 0.01f); }); break;
        case Type::Vec4:  pinRow<glm::vec4>(graph, instance, id, [](glm::vec4& v) { return ImGui::DragFloat4("##v", &v.x, 0.01f); }); break;
        case Type::Quat:  // edited as degrees
            pinRow<glm::quat>(graph, instance, id, [](glm::quat& v) {
                glm::vec3 degrees = glm::degrees(glm::eulerAngles(v));
                const bool edited = ImGui::DragFloat3("##v", &degrees.x, 0.5f, 0.0f, 0.0f, "%.1f deg");
                if (edited) v = glm::quat(glm::radians(degrees));
                return edited;
                });
            break;
        }
        ImGui::PopID();
    }
}

// ---- the window ---------------------------------------------------------------------------------

static void draw(Workbench& wb, entt::registry& reg) {
    followSelection(wb, reg);
    AnimationView& view = wb.animation;
    if (view.rig == entt::null) {
        ImGui::TextDisabled("Add a model with animations from the Open window");
        return;
    }

    const float side = std::max(ImGui::GetFontSize() * 16.0f, ImGui::GetContentRegionAvail().x * 0.2f);
    ImGui::BeginChild("##left", ImVec2(side, 0.0f), kPanelBorder);
    clipColumn(wb, reg, view.rig);
    ImGui::EndChild();
    ImGui::SameLine();

    auto* graph = reg.try_get<Graph>(view.rig);
    auto* instance = reg.try_get<Graph::Instance>(view.rig);
    if (instance && !graph && reg.valid(instance->graph)) graph = reg.try_get<Graph>(instance->graph);   // shared by several rigs
    const bool running = graph && instance && !graph->order.empty() && instance->nodes.size() == graph->nodes.size();

    ImGui::BeginGroup();
    if (!view.error.empty()) ImGui::TextColored(kWarn, "%s", view.error.c_str());
    if (!running) ImGui::TextDisabled("Click a clip to play it. Tick several to blend them");
    else {
        if (std::find(graph->order.begin(), graph->order.end(), view.node) == graph->order.end()) view.node = graph->order.back();   // the root

        const float middle = ImGui::GetContentRegionAvail().x - side * 1.6f - ImGui::GetStyle().ItemSpacing.x;
        ImGui::BeginChild("##middle", ImVec2(middle, 0.0f));
        graphView(reg, *graph, *instance, view.node);
        ImGui::EndChild();
        ImGui::SameLine();

        ImGui::BeginChild("##right", ImVec2(0.0f, 0.0f), kPanelBorder);
        ImGui::SeparatorText("Pins");
        pins(wb, *graph, *instance);
        const Graph::NodeData& node = graph->nodes[view.node];
        if (const NodeView* nodes = nodeView(node); nodes && nodes->draw) {
            ImGui::SeparatorText(nodes->name);
            SelectedNode at{ wb, reg, view.rig, *graph, *instance, node, instance->nodes[view.node] };
            nodes->draw(at);
        }
        ImGui::EndChild();
    }
    ImGui::EndGroup();
}

static const Window entry{ "Animation", &draw, Dock::Bottom, { .order = 1 } };   // last, so it is in front when the program starts
