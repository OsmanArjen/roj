#include <workbench/animation.h>

#include <algorithm>
#include <utility>

#include <entt/entity/registry.hpp>

#include <animation/animation.h>
#include <app/log.h>
#include <entity/transform.h>
#include <workbench/extend.h>

namespace workbench {

    namespace {

        void restPose(entt::registry& reg, const roj::Rig& rig) {
            for (std::size_t i = 0; i < rig.nodes.size(); ++i) {
                if (!reg.valid(rig.nodes[i])) continue;
                const roj::NodePose& rest = rig.rest[i];
                reg.patch<roj::Transform>(rig.nodes[i], [&](roj::Transform& t) {
                    t.position = rest.position;
                    t.rotation = rest.rotation;
                    t.scale = rest.scale;
                    });
            }
        }

    }  // namespace

    uint32_t pinWords(roj::AnimationGraph::ValueType type) {
        using Type = roj::AnimationGraph::ValueType;
        switch (type) {
        case Type::Float: return 1;
        case Type::Vec2:  return 2;
        case Type::Vec3:  return 3;
        case Type::Vec4:
        case Type::Quat:  return 4;
        }
        return 0;
    }

    const TestGraph* testGraph(const std::string& name) {
        const auto& all = entries<TestGraph>();
        for (const TestGraph* graph : all)
            if (graph->name == name) return graph;
        return all.empty() ? nullptr : all.front();
    }

    ClipChoice* choiceOf(entt::registry& reg, entt::entity rig, entt::entity clip) {
        auto* choice = reg.try_get<GraphChoice>(rig);
        if (!choice) return nullptr;
        const auto found = std::find_if(choice->clips.begin(), choice->clips.end(), [&](const ClipChoice& c) { return c.clip == clip; });
        return found != choice->clips.end() ? &*found : nullptr;
    }

    void rebuildGraph(Workbench& wb, entt::registry& reg, entt::entity rig) {
        using Graph = roj::AnimationGraph;
        const GraphChoice& choice = reg.get<GraphChoice>(rig);
        wb.animation.error.clear();
        wb.animation.node = entt::null;   // shows the root

        if (choice.clips.empty()) {
            reg.remove<Graph, Graph::Instance>(rig);
            restPose(reg, reg.get<roj::Rig>(rig));
            return;
        }

        const TestGraph* recipe = testGraph(choice.graph);
        if (!recipe) {
            wb.animation.error = "there is no file in src/workbench/graphs";
            return;
        }
        GraphBuild build{ reg.get<roj::Rig>(rig), wb.pinNames, {} };
        const uint32_t root = recipe->build(build, choice.clips);

        Graph graph;
        if (!roj::animBuilderBuild(build.builder, root, graph)) {
            wb.animation.error = build.builder.error;   // the old graph keeps running
            ROJ_LOG_ERROR("graph '%s': %s", recipe->name, build.builder.error.c_str());
            return;
        }

        Graph::Instance instance;
        instance.graph = rig;   // the graph sits next to its only instance
        roj::animInstanceReset(instance, graph);

        const auto* oldGraph = reg.try_get<Graph>(rig);
        const auto* oldInstance = reg.try_get<Graph::Instance>(rig);
        if (oldGraph && oldInstance)
            for (const auto& pin : graph.namedPins) {
                const auto old = oldGraph->namedPins.find(pin.first);
                if (old == oldGraph->namedPins.end() || old->second.type != pin.second.type) continue;
                std::copy_n(oldInstance->pinValues.begin() + old->second.offset, pinWords(pin.second.type),
                    instance.pinValues.begin() + pin.second.offset);
            }

        reg.emplace_or_replace<Graph>(rig, std::move(graph));
        reg.emplace_or_replace<Graph::Instance>(rig, std::move(instance));
    }

}  // namespace workbench
