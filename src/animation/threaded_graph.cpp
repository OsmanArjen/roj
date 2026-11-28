#include <animation/threaded_graph.h>

#include <algorithm>
#include <cassert>
#include <cstddef>

#include "animation/graph.h"

ThreadedAnimationGraph::ThreadedAnimationGraph(const AnimationGraph& graph) {
    rebuild(graph);
}

void ThreadedAnimationGraph::clear() {
    postorder_.clear();
    edgeRanges_.clear();
    sortedEdges_.clear();
    computedMasks_.clear();
}

void ThreadedAnimationGraph::rebuild(const AnimationGraph& graph) {
    clear();

    if (!graph.contains(graph.root)) {
        return;
    }

    const std::size_t count = graph.size();
    postorder_.reserve(count);
    edgeRanges_.resize(count);
    sortedEdges_.reserve(count);
    computedMasks_.resize(count, 0u);

    // Pass 1: gather every node's children into one flat array, each slice sorted ascending.
    // Sorting explicitly keeps this independent of the order the adjacency matrix iterates in.
    for (entt::id_type node = 0; node < graph.size(); ++node) {
        const auto first = sortedEdges_.size();
        graph.eachChild(node, [this](entt::id_type child) { sortedEdges_.push_back(child); });
        std::sort(sortedEdges_.begin() + static_cast<std::ptrdiff_t>(first), sortedEdges_.end());
        edgeRanges_[node] = { static_cast<std::uint32_t>(first),
                              static_cast<std::uint32_t>(sortedEdges_.size()) };
    }

    // Pass 2: iterative depth-first walk that emits nodes in postorder. Children are visited
    // from the highest index down, so the lowest-indexed sibling is emitted last.
    struct Frame {
        entt::id_type node;
        std::uint64_t mask;        // own mask | ancestors' masks
        std::uint32_t remaining;   // children not yet visited
    };

    std::vector<Frame> stack;
    stack.reserve(count);

    const auto enter = [&](entt::id_type node, std::uint64_t inherited) {
        const AnimationGraphNode* data = graph.tryGet(node);
        const std::uint64_t mask = inherited | (data != nullptr ? data->mask : std::uint64_t{ 0 });
        computedMasks_[node] |= mask;

        const EdgeRange range = edgeRanges_[node];
        stack.push_back({ node, mask, range.end - range.begin });
        };

    enter(graph.root, 0u);

    while (!stack.empty()) {
        // Copy: `enter` below may reallocate the stack.
        const Frame frame = stack.back();

        if (frame.remaining == 0u) {
            postorder_.push_back(frame.node);
            stack.pop_back();
            continue;
        }

        --stack.back().remaining;
        const entt::id_type child = sortedEdges_[edgeRanges_[frame.node].begin + frame.remaining - 1u];

        // AnimationGraph::insert rejects cycles, so depth can never exceed the node count.
        assert(stack.size() <= count);
        enter(child, frame.mask);
    }
}

ThreadedAnimationGraph::ChildRange ThreadedAnimationGraph::children(entt::id_type node) const noexcept {
    if (node >= edgeRanges_.size()) {
        return { sortedEdges_.cend(), sortedEdges_.cend() };
    }

    const EdgeRange range = edgeRanges_[node];
    return { sortedEdges_.cbegin() + range.begin, sortedEdges_.cbegin() + range.end };
}

std::uint32_t ThreadedAnimationGraph::childCount(entt::id_type node) const noexcept {
    if (node >= edgeRanges_.size()) {
        return 0u;
    }

    const EdgeRange range = edgeRanges_[node];
    return range.end - range.begin;
}

std::uint64_t ThreadedAnimationGraph::computedMask(entt::id_type node) const noexcept {
    return node < computedMasks_.size() ? computedMasks_[node] : std::uint64_t{ 0 };
}