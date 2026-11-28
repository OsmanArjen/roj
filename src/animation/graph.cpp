#include <animation/graph.h>

#include <algorithm>

AnimationGraph::AnimationGraph() {
    root = emplace({ AnimationNodeType::Blend, entt::null, 0, 1.0f });
}

std::pair<AnimationGraph, entt::id_type> AnimationGraph::fromClip(entt::entity clip) {
    AnimationGraph graph;
    const auto index = graph.emplaceClip(clip, 1.0f, graph.root);
    return { std::move(graph), index };
}

std::pair<AnimationGraph, std::vector<entt::id_type>>
AnimationGraph::fromClips(std::initializer_list<entt::entity> clips) {
    return fromClips<std::initializer_list<entt::entity>>(clips);
}

entt::id_type AnimationGraph::emplaceClip(entt::entity clip, float weight, entt::id_type parent) {
    return emplaceChild({ AnimationNodeType::Clip, clip, 0, weight }, parent);
}

entt::id_type AnimationGraph::emplaceClip(entt::entity clip, std::uint64_t mask, float weight,entt::id_type parent) {
    return emplaceChild({ AnimationNodeType::Clip, clip, mask, weight }, parent);
}

std::vector<entt::id_type> AnimationGraph::insertClips(std::initializer_list<entt::entity> clips,
    float weight, entt::id_type parent) {
    return insertClips<std::initializer_list<entt::entity>>(clips, weight, parent);
}

entt::id_type AnimationGraph::emplaceBlend(float weight, entt::id_type parent) {
    return emplaceChild({ AnimationNodeType::Blend, entt::null, 0, weight }, parent);
}

entt::id_type AnimationGraph::emplaceBlend(std::uint64_t mask, float weight,
    entt::id_type parent) {
    return emplaceChild({ AnimationNodeType::Blend, entt::null, mask, weight }, parent);
}

entt::id_type AnimationGraph::emplaceAdditiveBlend(float weight, entt::id_type parent) {
    return emplaceChild({ AnimationNodeType::Add, entt::null, 0, weight }, parent);
}

entt::id_type AnimationGraph::emplace(const AnimationGraphNode& node) {
    const auto index = static_cast<entt::id_type>(nodes_.size());
    nodes_.push_back(node);

    if (nodes_.size() > edges_.size()) {
        edges_.resize(std::max<std::size_t>(8u, edges_.size() * 2u));
    }

    return index;
}

bool AnimationGraph::insert(entt::id_type from, entt::id_type to) {
    if (!contains(from) || !contains(to) || reaches(to, from)) {
        return false;
    }
    edges_.insert(from, to);
    return true;
}

bool AnimationGraph::erase(entt::id_type from, entt::id_type to) {
    return contains(from) && contains(to) && edges_.erase(from, to) != 0u;
}

bool AnimationGraph::insertMaskGroup(entt::id_type target, entt::id_type maskGroup) {
    if (maskGroup >= maxMaskGroups) {
        return false;
    }
    maskGroups[target] |= std::uint64_t{ 1 } << maskGroup;
    return true;
}

entt::id_type AnimationGraph::emplaceChild(const AnimationGraphNode& node, entt::id_type parent) {
    if (!contains(parent)) {
        return entt::null;
    }
    const auto index = emplace(node);
    edges_.insert(parent, index);
    return index;
}

bool AnimationGraph::reaches(entt::id_type source, entt::id_type target) const {
    std::vector<bool> visited(nodes_.size(), false);
    std::vector<entt::id_type> stack{ source };

    while (!stack.empty()) {
        const auto node = stack.back();
        stack.pop_back();

        if (node == target) return true;
        if (visited[node]) continue;
        visited[node] = true;

        for (const auto& edge : edges_.out_edges(node)) {
            stack.push_back(static_cast<entt::id_type>(edge.second));
        }
    }
    return false;
}