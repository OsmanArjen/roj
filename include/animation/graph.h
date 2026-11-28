#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <utility>
#include <vector>

#include <entt/container/dense_map.hpp>
#include <entt/core/fwd.hpp>
#include <entt/entity/entity.hpp>
#include <entt/graph/adjacency_matrix.hpp>

enum class AnimationNodeType : std::uint8_t {Blend, Add, Clip};

struct AnimationGraphNode {
    AnimationNodeType type = AnimationNodeType::Blend;
    entt::entity clip = entt::null;
    std::uint64_t mask = 0;
    float weight = 1.0f;
};

struct AnimationGraph {
    static constexpr entt::id_type maxMaskGroups = 64;

    entt::id_type root = 0;

    entt::dense_map<entt::id_type, std::uint64_t> maskGroups;

    AnimationGraph();

    static std::pair<AnimationGraph, entt::id_type> fromClip(entt::entity clip);

    template<typename Range>
    static std::pair<AnimationGraph, std::vector<entt::id_type>> fromClips(const Range& clips);

    static std::pair<AnimationGraph, std::vector<entt::id_type>>
        fromClips(std::initializer_list<entt::entity> clips);

    entt::id_type emplaceClip(entt::entity clip, float weight, entt::id_type parent);
    entt::id_type emplaceClip(entt::entity clip, std::uint64_t mask, float weight, entt::id_type parent);

    template<typename Range>
    std::vector<entt::id_type> insertClips(const Range& clips, float weight, entt::id_type parent);

    std::vector<entt::id_type> insertClips(std::initializer_list<entt::entity> clips, float weight,
        entt::id_type parent);

    entt::id_type emplaceBlend(float weight, entt::id_type parent);
    entt::id_type emplaceBlend(std::uint64_t mask, float weight, entt::id_type parent);
    entt::id_type emplaceAdditiveBlend(float weight, entt::id_type parent);

    entt::id_type emplace(const AnimationGraphNode& node);

    bool insert(entt::id_type from, entt::id_type to);
    bool erase(entt::id_type from, entt::id_type to);

    [[nodiscard]] bool contains(entt::id_type from, entt::id_type to) const;

    template<typename Func>
    void eachChild(entt::id_type node, Func&& func) const;

    template<typename Func>
    void eachParent(entt::id_type node, Func&& func) const;

    [[nodiscard]] entt::id_type size() const;

    [[nodiscard]] bool contains(entt::id_type node) const;

    [[nodiscard]] AnimationGraphNode* tryGet(entt::id_type node);

    [[nodiscard]] const AnimationGraphNode* tryGet(entt::id_type node) const;

    bool insertMaskGroup(entt::id_type target, entt::id_type maskGroup);

    [[nodiscard]] std::uint64_t targetMask(entt::id_type target) const;

private:
    entt::id_type emplaceChild(const AnimationGraphNode& node, entt::id_type parent);

    [[nodiscard]] bool reaches(entt::id_type source, entt::id_type target) const;

    std::vector<AnimationGraphNode> nodes_;
    entt::adjacency_matrix<entt::directed_tag> edges_;
};

template<typename Range>
std::pair<AnimationGraph, std::vector<entt::id_type>> AnimationGraph::fromClips(const Range& clips) {
    AnimationGraph graph;
    auto indices = graph.insertClips(clips, 1.0f, graph.root);
    return { std::move(graph), std::move(indices) };
}

template<typename Range>
std::vector<entt::id_type> AnimationGraph::insertClips(const Range& clips, float weight,
    entt::id_type parent) {
    std::vector<entt::id_type> indices;
    for (const entt::entity clip : clips) {
        indices.push_back(emplaceClip(clip, weight, parent));
    }
    return indices;
}

inline bool AnimationGraph::contains(entt::id_type from, entt::id_type to) const {
    return contains(from) && contains(to) && edges_.contains(from, to);
}

template<typename Func>
void AnimationGraph::eachChild(entt::id_type node, Func&& func) const {
    if (!contains(node)) return;
    for (const auto& edge : edges_.out_edges(node)) {
        func(static_cast<entt::id_type>(edge.second));
    }
}

template<typename Func>
void AnimationGraph::eachParent(entt::id_type node, Func&& func) const {
    if (!contains(node)) return;
    for (const auto& edge : edges_.in_edges(node)) {
        func(static_cast<entt::id_type>(edge.first));
    }
}

inline entt::id_type AnimationGraph::size() const {
    return static_cast<entt::id_type>(nodes_.size());
}

inline bool AnimationGraph::contains(entt::id_type node) const {
    return node < nodes_.size();
}

inline AnimationGraphNode* AnimationGraph::tryGet(entt::id_type node) {
    return contains(node) ? &nodes_[node] : nullptr;
}

inline const AnimationGraphNode* AnimationGraph::tryGet(entt::id_type node) const {
    return contains(node) ? &nodes_[node] : nullptr;
}

inline std::uint64_t AnimationGraph::targetMask(entt::id_type target) const {
    const auto it = maskGroups.find(target);
    return it == maskGroups.cend() ? std::uint64_t{ 0 } : it->second;
}