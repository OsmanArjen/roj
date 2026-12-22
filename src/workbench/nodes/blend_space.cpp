#include <workbench/extend.h>

using namespace workbench;
using Graph = roj::AnimationGraph;

static void draw(SelectedNode& at) {
    static PadView pad;
    const uint32_t first = at.node.inputRange.first, count = at.node.inputRange.second - first;
    const std::span<glm::vec2> points(at.graph.inputBlendPoints.data() + first, count);

    std::vector<PadPoint> labels;
    for (uint32_t i = 0; i < count; ++i)
        labels.push_back({ nodeTitle(at.reg, at.graph, at.graph.inputs[first + i]), at.instance.inputWeights[first + i] });

    // The blend point may be a named pin or a constant. Both are just floats in the instance.
    float* const pin = at.instance.pinValues.data() + at.graph.blends[at.node.index].point.offset;
    glm::vec2 cross{ pin[0], pin[1] };
    bool moved = blendPad(pad, points, labels, cross);
    pin[0] = cross.x;
    pin[1] = cross.y;

    for (uint32_t i = 0; i < count; ++i) {
        ImGui::PushID(int(i));
        propLabel(labels[i].name.c_str());
        moved |= ImGui::DragFloat2("##point", &points[i].x, 0.01f);
        ImGui::PopID();
    }
    if (!moved) return;
    for (uint32_t i = 0; i < count; ++i) {   // so the next rebuild has them too
        const Graph::NodeData& input = at.graph.nodes[at.graph.inputs[first + i]];
        if (input.type != Graph::NodeData::Clip) continue;
        if (ClipChoice* choice = choiceOf(at.reg, at.rig, at.graph.clips[input.index].clip)) choice->point = points[i];
    }
}

static const NodeView entry{ Graph::NodeData::BlendSpace, "Blend space", IM_COL32(190, 120, 50, 255), &draw };
