#pragma once

#include <cstdint>
#include <vector>

#include <entt/core/fwd.hpp>
#include <entt/core/iterator.hpp>

struct AnimationGraph;

// A cached, flattened view of an AnimationGraph that is cheap to evaluate every frame.
//
// Evaluating an AnimationGraph directly means chasing edges through the adjacency matrix
// and sorting children each time. This type does that work once (in rebuild()) and stores
// the result in flat arrays, so an evaluator can run a single linear pass over postorder()
// using a stack. Rebuild it whenever the source graph's topology, node masks, or root change.
//
// The node indices in postorder() are stored in postorder, and siblings are visited in
// *descending* index order. Consider this graph:
//
//              0
//        +-----+-----+
//        1     2     3
//      +-+-+
//      4   5
//
// The postorder is (3, 2, 5, 4, 1, 0).
//
// Descending sibling order is deliberate. An evaluator pushes each node's result onto a
// stack as it walks the list, so by the time a parent is reached its children's results sit
// on top of the stack with the *lowest* index on top. Popping them therefore blends the
// children in ascending index order, which is the order AnimationGraph promises:
//
//   walk 3 -> push 3            stack: 3
//   walk 2 -> push 2            stack: 3 2
//   walk 5 -> push 5            stack: 3 2 5
//   walk 4 -> push 4            stack: 3 2 5 4
//   walk 1 -> pop 4, pop 5      blend 4 + 5, push result   stack: 3 2 [1]
//   walk 0 -> pop 1, 2, 3       blend 1 + 2 + 3, commit
//
// A node with several parents appears once in postorder() per parent. Each parent expects
// to pop its own copy of that child's result, so the shared subtree is effectively
// duplicated in the traversal.
struct ThreadedAnimationGraph {
    // Half-open range [begin, end) into the shared sorted-edge array.
    struct EdgeRange {
        std::uint32_t begin = 0;
        std::uint32_t end = 0;
    };

    using ChildRange = entt::iterable_adaptor<std::vector<entt::id_type>::const_iterator>;

    ThreadedAnimationGraph() = default;

    // Builds the traversal from `graph`, starting at graph.root.
    explicit ThreadedAnimationGraph(const AnimationGraph& graph);

    // Discards the current contents and rebuilds from `graph`. Memory is reused.
    void rebuild(const AnimationGraph& graph);

    // Empties the traversal but keeps allocated memory for later reuse.
    void clear();

    // Node indices in postorder, siblings in descending order. Empty if the graph has no
    // valid root.
    [[nodiscard]] const std::vector<entt::id_type>& postorder() const noexcept {
        return postorder_;
    }

    // Children of `node` in *ascending* index order (the blend order). This is available for
    // every node in the source graph, including ones not reachable from the root. Returns an
    // empty range for out-of-range indices.
    [[nodiscard]] ChildRange children(entt::id_type node) const noexcept;

    [[nodiscard]] std::uint32_t childCount(entt::id_type node) const noexcept;

    // Mask groups that `node` masks *out* (does not animate): bit N set means targets in mask
    // group N are skipped. This is the node's own mask OR'd with the masks of all of its
    // ancestors, and is 0 for nodes not reachable from the root. If a node is reachable
    // through several parents, the result is the union over every path.
    [[nodiscard]] std::uint64_t computedMask(entt::id_type node) const noexcept;

    // True if `node` must not animate a target belonging to the mask groups in `targetMask`
    // (see AnimationGraph::targetMask).
    [[nodiscard]] bool masksOut(entt::id_type node, std::uint64_t targetMask) const noexcept {
        return (computedMask(node) & targetMask) != 0u;
    }

    [[nodiscard]] bool empty() const noexcept {
        return postorder_.empty();
    }

private:
    // Node indices in postorder, siblings descending.
    std::vector<entt::id_type> postorder_;

    // For each node, the slice of sortedEdges_ holding its children (ascending).
    std::vector<EdgeRange> edgeRanges_;

    // All children lists, concatenated.
    std::vector<entt::id_type> sortedEdges_;

    // For each node, the accumulated mask (own | ancestors).
    std::vector<std::uint64_t> computedMasks_;
};