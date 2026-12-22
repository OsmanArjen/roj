#include <workbench/extend.h>

using namespace workbench;
using Graph = roj::AnimationGraph;

static std::string title(const entt::registry& reg, const Graph& graph, const Graph::NodeData& node) {
    const auto* clip = reg.try_get<roj::AnimationClip>(graph.clips[node.index].clip);
    return clip ? clip->name : "(clip is gone)";
}

static void draw(SelectedNode& at) {
    Graph::ClipNode& node = at.graph.clips[at.node.index];
    const auto* clip = at.reg.try_get<roj::AnimationClip>(node.clip);
    if (!clip) return;

    propSlider("Time", at.state.time, 0.0f, clip->duration, "%.3f s");
    ImGui::SetItemTooltip("Drag to scrub. Set the speed pin to 0 to hold it there");
    if (propCheck("Loop", node.loop))
        if (ClipChoice* choice = choiceOf(at.reg, at.rig, node.clip)) choice->loop = node.loop;
}

static const NodeView entry{ Graph::NodeData::Clip, "Clip", IM_COL32(70, 130, 180, 255), &draw, &title };
