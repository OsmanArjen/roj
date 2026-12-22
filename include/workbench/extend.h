#pragma once

// The only header you need to add something to the workbench. Write one .cpp in the right folder; its last line
// is an object of one of the types below, and creating that object is what registers it:
//
//   src/workbench/graphs     TestGraph   a graph for the list in the Animation window
//   src/workbench/nodes      NodeView    how a node type looks in the graph view, and its values when it is selected
//   src/workbench/sections   Section     a component in the inspector, and its badge in the tree
//   src/workbench/windows    Window      a window, with its place in the layout and its line in the Windows menu
//
// No other file has to change. CMake finds new files by itself. To remove something, delete its file.

#include <algorithm>
#include <cfloat>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <entt/core/hashed_string.hpp>
#include <entt/core/type_info.hpp>
#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>
#include <imgui.h>

#include <animation/animation.h>
#include <animation/graph.h>
#include <workbench/animation.h>
#include <workbench/scene.h>
#include <workbench/ui.h>
#include <workbench/workbench.h>

namespace workbench {

    // Every entry of one type, sorted by `order` and then by name. The order is 0 unless a file says otherwise.
    // Files are started in no particular order, so the list must not depend on it.
    template <typename Entry>
    std::vector<const Entry*>& entries() {
        static std::vector<const Entry*> list;   // in a function, so it exists before the first entry does
        return list;
    }

    template <typename Entry>
    void addEntry(const Entry* entry) {
        auto& list = entries<Entry>();
        auto at = list.begin();
        while (at != list.end() && ((*at)->order < entry->order
            || ((*at)->order == entry->order && std::string_view((*at)->name) < entry->name))) ++at;
        list.insert(at, entry);
    }

    // ---- a test graph -----------------------------------------------------------------------------

    struct GraphBuild {
        const roj::Rig& rig;                       // the model's bones: roj::rigFindNode(build.rig, "spine")
        PinNames& names;
        roj::AnimationGraph::Builder builder;
    };
    using Clips = std::span<const ClipChoice>;     // the ticked ones, in the order they were ticked. Never empty

    // Use this one instead of animBuilderAddPin: the graph only keeps a hash of the name, and the window shows it.
    template <typename T>
    roj::AnimationGraph::Value<T> addPin(GraphBuild& build, const char* name, const T& value) {
        const entt::id_type id = entt::hashed_string(name).value();
        build.names[id] = name;
        return roj::animBuilderAddPin(build.builder, id, value);
    }

    struct TestGraph {
        using Build = uint32_t (*)(GraphBuild&, Clips);   // adds pins and nodes, returns the root

        const char* name;                          // saved in setups
        Build       build;
        int         order;                         // the first graph in the list is what a model starts with

        TestGraph(const char* name, Build build, int order = 0) : name(name), build(build), order(order) { addEntry(this); }
        TestGraph(const TestGraph&) = delete;
    };

    // ---- a node type ------------------------------------------------------------------------------

    // The node that is selected in the graph view. All of it may be changed.
    struct SelectedNode {
        Workbench&      wb;
        entt::registry& reg;
        entt::entity    rig;                                  // has the GraphChoice, if the workbench built the graph
        roj::AnimationGraph& graph;
        roj::AnimationGraph::Instance& instance;
        const roj::AnimationGraph::NodeData& node;            // its type, and where its data and inputs are
        roj::AnimationGraph::Instance::NodeData& state;       // its weight and time
    };

    // Without one a node is a grey box named after its number, which is enough to see it run.
    struct NodeView {
        using Type = roj::AnimationGraph::NodeData::Type;
        using Title = std::string (*)(const entt::registry&, const roj::AnimationGraph&, const roj::AnimationGraph::NodeData&);

        Type        type;
        const char* name;
        ImU32       color;
        void (*draw)(SelectedNode&);               // its values, right of the graph. Null = it has none
        Title       title;                         // the text on the box. Null = the name
        int         order = 0;

        NodeView(Type type, const char* name, ImU32 color, void (*draw)(SelectedNode&) = nullptr, Title title = nullptr)
            : type(type), name(name), color(color), draw(draw), title(title) { addEntry(this); }
        NodeView(const NodeView&) = delete;
    };

    // ---- a section in the inspector ---------------------------------------------------------------

    struct SelectedEntity {
        Workbench&      wb;
        entt::registry& reg;
        entt::entity    e;
    };

    // `draw` gets one component of the selected entity. Which component is read from its second parameter:
    //
    //   bool draw(SelectedEntity& at, T& value)         gets a copy. Return true if you changed it; it is then put
    //                                                   back with reg.patch, so on_update signals fire
    //   void draw(SelectedEntity& at, const T& value)   only shows it
    struct Section {
        const char*   name;
        Badge         badge;
        int           order;
        entt::id_type component;

        template <typename T>
        Section(const char* name, bool (*draw)(SelectedEntity&, T&), Badge badge = {}, int order = 0)
            : name(name), badge(badge), order(order), component(entt::type_hash<T>::value()), body_(reinterpret_cast<Body>(draw)),
            run_([](Body body, SelectedEntity& at) {
                T copy = at.reg.get<T>(at.e);
                if (reinterpret_cast<bool (*)(SelectedEntity&, T&)>(body)(at, copy)) at.reg.patch<T>(at.e, [&](T& value) { value = copy; });
                }) { addEntry(this); }

        template <typename T>
        Section(const char* name, void (*draw)(SelectedEntity&, const T&), Badge badge = {}, int order = 0)
            : name(name), badge(badge), order(order), component(entt::type_hash<T>::value()), body_(reinterpret_cast<Body>(draw)),
            run_([](Body body, SelectedEntity& at) {
                reinterpret_cast<void (*)(SelectedEntity&, const T&)>(body)(at, std::as_const(at.reg).get<T>(at.e));
                }) { addEntry(this); }

        Section(const Section&) = delete;

        void draw(SelectedEntity& at) const { run_(body_, at); }
        bool isOn(const entt::registry& reg, entt::entity e) const {
            const auto* storage = reg.storage(component);
            return storage && storage->contains(e);
        }

    private:
        using Body = void (*)();                   // `draw` without its type, which only run_ knows
        Body body_;
        void (*run_)(Body, SelectedEntity&);
    };

    // ---- a window ---------------------------------------------------------------------------------

    // Where a window is until you move it.
    enum class Dock { Left, LeftBottom, Right, Bottom, Floating };

    struct WindowOptions {
        ImGuiWindowFlags flags = 0;
        int              order = 0;                // ImGui puts the last of all windows in front at the start: Animation, with 1
        std::string (*title)(Workbench&) = nullptr;   // for a title that changes. Null = the name
    };

    // `draw` only draws what is inside; ImGui::Begin and End are called for it. If the window needs to remember
    // something, a static in its file is fine.
    struct Window {
        const char* name;
        void (*draw)(Workbench&, entt::registry&);
        Dock             dock;
        ImGuiWindowFlags flags;
        int              order;
        std::string (*title)(Workbench&);

        Window(const char* name, void (*draw)(Workbench&, entt::registry&), Dock dock, WindowOptions options = {})
            : name(name), draw(draw), dock(dock), flags(options.flags), order(options.order), title(options.title) { addEntry(this); }
        Window(const Window&) = delete;
    };

}  // namespace workbench
