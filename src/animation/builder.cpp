#include <animation/graph.h>
#include <cstring>
#include <entt/entity/registry.hpp>

namespace roj::detail {
	namespace {
		void setError(AnimationGraph::Builder& builder, std::string message) {
			if (builder.error.empty()) builder.error = std::move(message);
		}

		// The index the next node will get.
		uint32_t nodeCount(const AnimationGraph::Builder& builder) {
			return static_cast<uint32_t>(builder.graph.nodes.size());
		}

		// Appends a value's words to defaultPinValues and returns where it starts.
		template <typename T>
		AnimationGraph::Value<T> addConstant(AnimationGraph::Builder& builder, const T& value) {
			static_assert(sizeof(T) % sizeof(float) == 0, "pins are stored as 32-bit words");
			std::vector<float>& values = builder.graph.defaultPinValues;
			const uint32_t offset = static_cast<uint32_t>(values.size());
			values.resize(values.size() + sizeof(T) / sizeof(float));
			std::memcpy(values.data() + offset, &value, sizeof(T));
			return { offset };
		}

		template <typename T>
		AnimationGraph::Value<T> addPin(AnimationGraph::Builder& builder, entt::id_type pinId, const T& value) {
			AnimationGraph& graph = builder.graph;
			if (const auto pin = graph.namedPins.find(pinId); pin != graph.namedPins.end()) {
				setError(builder, "pin " + std::to_string(pinId) + " was added twice");
				return { pin->second.offset };
			}
			const AnimationGraph::Value<T> added = addConstant(builder, value);
			graph.namedPins.emplace(pinId, AnimationGraph::PinInfo{ added.offset, valueType<T>() });
			return added;
		}

		template <typename T>
		void checkValue(AnimationGraph::Builder& builder, AnimationGraph::Value<T> value) {
			if (value.offset + sizeof(T) / sizeof(float) > builder.graph.defaultPinValues.size())
				setError(builder, "node " + std::to_string(nodeCount(builder)) + " reads a pin that was never added");
		}
	}
}

namespace roj {
	AnimationGraph::Value<float> animBuilderAddPin(AnimationGraph::Builder& builder, entt::id_type pinId, const float& value) { return detail::addPin(builder, pinId, value); }
	AnimationGraph::Value<glm::quat> animBuilderAddPin(AnimationGraph::Builder& builder, entt::id_type pinId, const glm::quat& value) { return detail::addPin(builder, pinId, value); }
	AnimationGraph::Value<glm::vec2> animBuilderAddPin(AnimationGraph::Builder& builder, entt::id_type pinId, const glm::vec2& value) { return detail::addPin(builder, pinId, value); }
	AnimationGraph::Value<glm::vec3> animBuilderAddPin(AnimationGraph::Builder& builder, entt::id_type pinId, const glm::vec3& value) { return detail::addPin(builder, pinId, value); }
	AnimationGraph::Value<glm::vec4> animBuilderAddPin(AnimationGraph::Builder& builder, entt::id_type pinId, const glm::vec4& value) { return detail::addPin(builder, pinId, value); }

	AnimationGraph::Value<float> animBuilderAddConstant(AnimationGraph::Builder& builder, const float& value) { return detail::addConstant(builder, value); }
	AnimationGraph::Value<glm::quat> animBuilderAddConstant(AnimationGraph::Builder& builder, const glm::quat& value) { return detail::addConstant(builder, value); }
	AnimationGraph::Value<glm::vec2> animBuilderAddConstant(AnimationGraph::Builder& builder, const glm::vec2& value) { return detail::addConstant(builder, value); }
	AnimationGraph::Value<glm::vec3> animBuilderAddConstant(AnimationGraph::Builder& builder, const glm::vec3& value) { return detail::addConstant(builder, value); }
	AnimationGraph::Value<glm::vec4> animBuilderAddConstant(AnimationGraph::Builder& builder, const glm::vec4& value) { return detail::addConstant(builder, value); }

	uint32_t animBuilderAddClip(AnimationGraph::Builder& builder, entt::entity clip, bool loop) {
		return animBuilderAddClip(builder, clip, detail::addConstant(builder, 1.0f), loop);
	}

	uint32_t animBuilderAddClip(AnimationGraph::Builder& builder, entt::entity clip, AnimationGraph::Value<float> rate, bool loop) {
		AnimationGraph& graph = builder.graph;
		const uint32_t node = detail::nodeCount(builder);
		const uint32_t inputs = static_cast<uint32_t>(graph.inputs.size());

		detail::checkValue(builder, rate);
		if (clip == entt::null) detail::setError(builder, "node " + std::to_string(node) + " has no clip");

		graph.nodes.push_back({ AnimationGraph::NodeData::Clip, static_cast<uint32_t>(graph.clips.size()), entt::null, { inputs, inputs } });
		graph.clips.push_back({ rate, clip, loop});
		return node;
	}

	uint32_t animBuilderAddBlend(AnimationGraph::Builder& builder, AnimationGraph::Value<glm::vec2> point,
		const std::vector<AnimationGraph::Builder::Input>& inputs, float smoothing) {
		AnimationGraph& graph = builder.graph;
		const uint32_t node = detail::nodeCount(builder);
		const uint32_t first = static_cast<uint32_t>(graph.inputs.size());

		detail::checkValue(builder, point);
		if (inputs.empty()) detail::setError(builder, "blend node " + std::to_string(node) + " has no inputs");
		for (const auto& input : inputs) {
			if (input.node >= node) detail::setError(builder, "blend node " + std::to_string(node) + " reads a node that wasn't added before it");
			graph.inputs.push_back(input.node);
			graph.inputBlendPoints.push_back(input.point);
		}

		graph.nodes.push_back({ AnimationGraph::NodeData::BlendSpace, static_cast<uint32_t>(graph.blends.size()), entt::null,
			{ first, static_cast<uint32_t>(graph.inputs.size()) } });
		graph.blends.push_back({ point, smoothing });
		return node;
	}
	
	uint32_t animBuilderAddMask(AnimationGraph::Builder& builder, std::vector<float> boneWeights) {
		AnimationGraph& graph = builder.graph;
		graph.masks.push_back(std::move(boneWeights));
		return static_cast<uint32_t>(graph.masks.size() - 1);
	}

	uint32_t animBuilderAddLayer(AnimationGraph::Builder& builder, uint32_t base, uint32_t overlay,
		uint32_t mask, AnimationGraph::Value<float> weight) {
		AnimationGraph& graph = builder.graph;
		const uint32_t node = detail::nodeCount(builder);
		const uint32_t first = static_cast<uint32_t>(graph.inputs.size());

		// 1. refuse what evaluate can't handle
		detail::checkValue(builder, weight);
		if (base >= node || overlay >= node) detail::setError(builder, "layer node " + std::to_string(node) + " reads a node that wasn't added before it");
		if (mask >= graph.masks.size()) detail::setError(builder, "layer node " + std::to_string(node) + " has no mask");

		// 2. inputs: always base first, then overlay
		for (const uint32_t input : { base, overlay }) {
			graph.inputs.push_back(input);
			graph.inputBlendPoints.push_back({});   // unused, but must stay as long as inputs
		}

		// 3. the node, and its own data
		graph.nodes.push_back({ AnimationGraph::NodeData::Layer, static_cast<uint32_t>(graph.layers.size()), entt::null,
			{ first, static_cast<uint32_t>(graph.inputs.size()) } });
		graph.layers.push_back({ weight, mask });
		return node;
	}

	bool animBuilderBuild(AnimationGraph::Builder& builder, uint32_t root, AnimationGraph& graph) {
		if (root >= detail::nodeCount(builder)) detail::setError(builder, "the root was never added");
		if (!builder.error.empty()) return false;

		AnimationGraph built = builder.graph;

		// A node's inputs have lower indices than the node. So going down from the root, every node that reads
		// this one has already been seen, and going up, inputs come before the nodes that read them.
		std::vector<uint8_t> used(root + 1, 0);
		used[root] = 1;
		for (std::size_t step = 0; step <= root; ++step) {
			const std::size_t node = root - step;
			if (!used[node]) continue;
			const auto& range = built.nodes[node].inputRange;
			for (uint32_t input = range.first; input < range.second; ++input) used[built.inputs[input]] = 1;
		}
		for (uint32_t node = 0; node <= root; ++node) {
			if (!used[node]) continue;
			built.nodes[node].slot = built.slotCount++;
			built.order.push_back(node);
		}

		// Never 0, so a new instance always differs from its graph and gets reset.
		static uint32_t version = 0;
		built.version = ++version;

		graph = std::move(built);
		return true;
	}

}
