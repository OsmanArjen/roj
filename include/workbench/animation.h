#pragma once

// The rig's graph in the workbench: which clips you ticked, the graph that is built from them, and the two ways it
// is drawn. The Animation window is in windows/animation.cpp.

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <entt/container/dense_map.hpp>
#include <entt/entity/entity.hpp>
#include <entt/entity/fwd.hpp>
#include <glm/glm.hpp>

#include <animation/graph.h>

namespace workbench {

    struct Workbench;
    struct TestGraph;
    struct NodeView;

    // One ticked clip.
    struct ClipChoice {
        std::string  name;                 // how a saved setup finds it again
        entt::entity clip = entt::null;    // has the AnimationClip
        glm::vec2    point{ 0.0f };        // where it sits in a blend space
        bool         loop = true;
    };

    // Component, on a rig: what its graph is built from. The AnimationGraph and its Instance sit next to it.
    struct GraphChoice {
        std::string graph;                 // a TestGraph's name. Unknown or empty = the first one
        std::vector<ClipChoice> clips;
    };

    using PinNames = entt::dense_map<entt::id_type, std::string>;   // the graph only keeps the hashes

    // What the Animation window shows.
    struct AnimationView {
        entt::entity rig = entt::null;
        uint32_t     node = entt::null;    // selected node of its graph
        std::string  error;                // why the last graph couldn't be built
    };

    // ---- build.cpp --------------------------------------------------------------------------------

    const TestGraph* testGraph(const std::string& name);   // the first one if there is none with that name

    // Builds the rig's graph from its GraphChoice. Pins that exist before and after keep their values. Without
    // clips there is no graph, and the rig goes back to its rest pose.
    void rebuildGraph(Workbench& wb, entt::registry& reg, entt::entity rig);
    uint32_t pinWords(roj::AnimationGraph::ValueType type);   // floats in a pin

    // The ticked clip a clip node was made from, or null. Values you change in a running graph are copied there,
    // so the next rebuild and the saved setup have them.
    ClipChoice* choiceOf(entt::registry& reg, entt::entity rig, entt::entity clip);

    // ---- graph_view.cpp: the graph as boxes and lines, left to right into the root. Click to select ----

    void graphView(const entt::registry& reg, const roj::AnimationGraph& graph,
        const roj::AnimationGraph::Instance& instance, uint32_t& selected);
    const NodeView* nodeView(const roj::AnimationGraph::NodeData& node);   // null if its type has none
    std::string nodeTitle(const entt::registry& reg, const roj::AnimationGraph& graph, uint32_t node);

    // ---- blend_pad.cpp: points in a plane, seen from above. Drag them or the cross; Ctrl snaps to whole numbers ----

    struct PadPoint { std::string name; float weight; };
    struct PadView {
        glm::vec2 min{ -1.0f }, max{ 1.0f };   // what it shows
        int       held = -1;                   // the point being dragged; -2 = the cross
    };
    // True if anything moved.
    bool blendPad(PadView& view, std::span<glm::vec2> points, std::span<const PadPoint> labels, glm::vec2& cross);

}  // namespace workbench
