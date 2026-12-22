#include <workbench/animation.h>

#include <algorithm>
#include <cstdio>
#include <vector>

#include <entt/entity/registry.hpp>
#include <imgui.h>

#include <workbench/extend.h>

namespace workbench {

    namespace {

        using Graph = roj::AnimationGraph;

        // Top-left corner of every node, in boxes: x counts columns from the left, y rows from the top.
        // The root is in the last column, a node is left of everything that reads it, and next to its inputs.
        std::vector<ImVec2> placeNodes(const Graph& graph, ImVec2& extent) {
            std::vector<uint32_t> depth(graph.nodes.size(), 0);   // steps to the root, the longest way
            uint32_t deepest = 0;
            for (auto it = graph.order.rbegin(); it != graph.order.rend(); ++it) {
                const auto& range = graph.nodes[*it].inputRange;
                for (uint32_t i = range.first; i < range.second; ++i) {
                    uint32_t& below = depth[graph.inputs[i]];
                    below = std::max(below, depth[*it] + 1);
                    deepest = std::max(deepest, below);
                }
            }

            std::vector<ImVec2> place(graph.nodes.size());
            std::vector<float> nextFree(deepest + 1, 0.0f);       // per column
            extent = ImVec2(float(deepest + 1), 0.0f);
            for (const uint32_t node : graph.order) {             // inputs come before what reads them
                const auto& range = graph.nodes[node].inputRange;
                float y = nextFree[depth[node]];
                if (range.second > range.first)
                    y = std::max(y, 0.5f * (place[graph.inputs[range.first]].y + place[graph.inputs[range.second - 1]].y));
                place[node] = ImVec2(float(deepest - depth[node]), y);
                nextFree[depth[node]] = y + 1.0f;
                extent.y = std::max(extent.y, y + 1.0f);
            }
            return place;
        }

    }  // namespace

    const NodeView* nodeView(const Graph::NodeData& node) {
        for (const NodeView* view : entries<NodeView>())
            if (view->type == node.type) return view;
        return nullptr;
    }

    std::string nodeTitle(const entt::registry& reg, const Graph& graph, uint32_t node) {
        const Graph::NodeData& data = graph.nodes[node];
        const NodeView* view = nodeView(data);
        if (!view) return "Node type " + std::to_string(int(data.type));
        return view->title ? view->title(reg, graph, data) : view->name;
    }

    void graphView(const entt::registry& reg, const Graph& graph, const Graph::Instance& instance, uint32_t& selected) {
        const float line = ImGui::GetTextLineHeight();
        const ImVec2 box(line * 11.0f, line * 2.1f);
        const ImVec2 step(box.x + line * 3.5f, box.y + line * 0.5f);

        ImVec2 extent;
        const std::vector<ImVec2> place = placeNodes(graph, extent);

        ImGui::BeginChild("##graph", ImVec2(0.0f, 0.0f), kPanelBorder, ImGuiWindowFlags_HorizontalScrollbar);
        const ImVec2 size(extent.x * step.x, extent.y * step.y), room = ImGui::GetContentRegionAvail();
        const ImVec2 start = ImGui::GetCursorScreenPos();
        const ImVec2 origin(start.x + std::max(0.0f, (room.x - size.x) * 0.5f), start.y + std::max(0.0f, (room.y - size.y) * 0.5f));
        const auto corner = [&](uint32_t node) { return ImVec2(origin.x + place[node].x * step.x, origin.y + place[node].y * step.y); };
        ImDrawList* draw = ImGui::GetWindowDrawList();

        // Lines first, so the boxes cover their ends. A line is as thick as its input counts.
        for (const uint32_t node : graph.order) {
            const auto& range = graph.nodes[node].inputRange;
            for (uint32_t i = range.first; i < range.second; ++i) {
                const float weight = std::clamp(instance.inputWeights[i], 0.0f, 1.0f);
                const ImVec2 from = corner(graph.inputs[i]), to = corner(node);
                const ImVec2 a(from.x + box.x, from.y + box.y * 0.5f), b(to.x, to.y + box.y * 0.5f);
                const float bend = (b.x - a.x) * 0.5f;
                draw->AddBezierCubic(a, ImVec2(a.x + bend, a.y), ImVec2(b.x - bend, b.y), b,
                    faded(IM_COL32(230, 230, 230, 255), 0.18f + 0.82f * weight), 1.0f + 3.0f * weight);
            }
        }

        for (const uint32_t node : graph.order) {
            const Graph::NodeData& data = graph.nodes[node];
            const Graph::Instance::NodeData& state = instance.nodes[node];
            const ImVec2 lo = corner(node), hi(lo.x + box.x, lo.y + box.y);
            const NodeView* view = nodeView(data);
            const ImU32 color = view ? view->color : IM_COL32(120, 120, 120, 255);
            const float alpha = state.weight > 0.0f ? 1.0f : 0.45f;

            ImGui::SetCursorScreenPos(lo);
            ImGui::PushID(int(node));
            if (ImGui::InvisibleButton("##node", box)) selected = node;
            const bool hovered = ImGui::IsItemHovered();
            ImGui::PopID();

            draw->AddRectFilled(lo, hi, IM_COL32(38, 41, 50, 255), 4.0f);
            draw->AddRectFilled(lo, ImVec2(lo.x + 4.0f, hi.y), faded(color, alpha), 4.0f, ImDrawFlags_RoundCornersLeft);

            // How much it counts, as the bar along the bottom and as a number.
            const float barTop = hi.y - line * 0.28f;
            draw->AddRectFilled(ImVec2(lo.x + 4.0f, barTop), ImVec2(lo.x + 4.0f + (box.x - 4.0f) * std::clamp(state.weight, 0.0f, 1.0f), hi.y),
                faded(color, alpha), 0.0f);
            char weight[16];
            std::snprintf(weight, sizeof weight, "%.2f", state.weight);
            const float weightWidth = ImGui::CalcTextSize(weight).x;
            const float textY = lo.y + line * 0.4f;
            draw->AddText(ImVec2(hi.x - weightWidth - 6.0f, textY), ImGui::GetColorU32(ImGuiCol_Text, alpha), weight);

            draw->PushClipRect(lo, ImVec2(hi.x - weightWidth - 12.0f, hi.y), true);
            draw->AddText(ImVec2(lo.x + 10.0f, textY), ImGui::GetColorU32(ImGuiCol_Text, alpha), nodeTitle(reg, graph, node).c_str());
            draw->PopClipRect();

            if (node == selected || hovered)
                draw->AddRect(lo, hi, ImGui::GetColorU32(node == selected ? kAccent : ImVec4(1.0f, 1.0f, 1.0f, 0.35f)), 4.0f, 0, 1.5f);
        }

        ImGui::SetCursorScreenPos(start);
        ImGui::Dummy(size);   // so the view scrolls
        ImGui::EndChild();
    }

}  // namespace workbench
