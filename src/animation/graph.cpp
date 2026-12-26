#include <animation/graph.h>
#include <algorithm>
#undef NDEBUG
#include <cassert>
#include <cstring>
#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>
namespace roj::detail {
	namespace {
		void blendSpaceWeights(glm::vec2 point, std::span<const glm::vec2> points, std::span<float> weights) {
			assert(points.size() == weights.size());
			float total = 0.0f;
			for (std::uint32_t i = 0; i < points.size(); ++i) {
				float weight = 1.0f;
				for (std::uint32_t j = 0; j < points.size() && weight > 0.0f; ++j) {
					const glm::vec2 edge = points[j] - points[i];
					const float lengthSquared = glm::dot(edge, edge);
					if (j != i && lengthSquared > 0.0f)
						weight = std::min(weight, 1.0f - glm::dot(point - points[i], edge) / lengthSquared);
				}
				weights[i] = std::max(weight, 0.0f);
				total += weights[i];
			}
			for (std::uint32_t i = 0; i < points.size(); ++i)
				weights[i] = total > 0.0f ? weights[i] / total : (i == 0 ? 1.0f : 0.0f);
		}
		void sizePoseBuffers(const AnimationGraph& graph, AnimationGraph::Instance& instance, uint32_t jointCount) {

			PoseBuffer& poses = instance.poses;
			const uint32_t poseCount = jointCount * graph.slotCount;
			if (poses.jointCount == jointCount && poseCount == poses.positions.size()) {
				return;
			}

			poses.jointCount = jointCount;
			poses.positions.assign(poseCount, glm::vec3(0.0f));
			poses.rotations.assign(poseCount, glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
			poses.scales.assign(poseCount, glm::vec3(1.0f));

			uint32_t maxSlot = 0;
			for (const auto& node : graph.nodes) {
				maxSlot = std::max(maxSlot, node.inputRange.second - node.inputRange.first);
			}

			instance.scratchSlots.reserve(maxSlot);
			instance.scratchWeights.reserve(maxSlot);
		}

		// Where a named pin starts in pinValues, or null if the graph has no such pin or it is of another type.
		template <typename T>
		uint32_t findPin(const AnimationGraph& graph, entt::id_type pinId) {
			const auto pin = graph.namedPins.find(pinId);
			const bool found = pin != graph.namedPins.end() && pin->second.type == valueType<T>();
			assert(found && "no pin with this id and type in the graph");
			return found ? pin->second.offset : entt::null;
		}

		template <typename T>
		bool setPin(const AnimationGraph& graph, AnimationGraph::Instance& instance, entt::id_type pinId, const T& value) {
			const uint32_t offset = findPin<T>(graph, pinId);
			if (offset == entt::null) return false;
			std::memcpy(instance.pinValues.data() + offset, &value, sizeof(T));
			return true;
		}

		template <typename T>
		bool getPin(const AnimationGraph& graph, const AnimationGraph::Instance& instance, entt::id_type pinId, T& out) {
			const uint32_t offset = findPin<T>(graph, pinId);
			if (offset == entt::null) return false;
			std::memcpy(&out, instance.pinValues.data() + offset, sizeof(T));
			return true;
		}
	}
}

namespace roj {
	void animInstanceReset(AnimationGraph::Instance& instance, const AnimationGraph& graph) {
		instance.version = graph.version;
		instance.frame = 0;
		instance.pinValues = graph.defaultPinValues;
		instance.nodes.assign(graph.nodes.size(), {});
		instance.inputWeights.assign(graph.inputs.size(), 0.0f);
		instance.poses = {};
	}

	bool animInstanceSetPin(const AnimationGraph& graph, AnimationGraph::Instance& instance, entt::id_type pinId, const float& value) { return detail::setPin(graph, instance, pinId, value); }
	bool animInstanceSetPin(const AnimationGraph& graph, AnimationGraph::Instance& instance, entt::id_type pinId, const glm::quat& value) { return detail::setPin(graph, instance, pinId, value); }
	bool animInstanceSetPin(const AnimationGraph& graph, AnimationGraph::Instance& instance, entt::id_type pinId, const glm::vec2& value) { return detail::setPin(graph, instance, pinId, value); }
	bool animInstanceSetPin(const AnimationGraph& graph, AnimationGraph::Instance& instance, entt::id_type pinId, const glm::vec3& value) { return detail::setPin(graph, instance, pinId, value); }
	bool animInstanceSetPin(const AnimationGraph& graph, AnimationGraph::Instance& instance, entt::id_type pinId, const glm::vec4& value) { return detail::setPin(graph, instance, pinId, value); }

	bool animInstanceGetPin(const AnimationGraph& graph, const AnimationGraph::Instance& instance, entt::id_type pinId, float& out) { return detail::getPin(graph, instance, pinId, out); }
	bool animInstanceGetPin(const AnimationGraph& graph, const AnimationGraph::Instance& instance, entt::id_type pinId, glm::quat& out) { return detail::getPin(graph, instance, pinId, out); }
	bool animInstanceGetPin(const AnimationGraph& graph, const AnimationGraph::Instance& instance, entt::id_type pinId, glm::vec2& out) { return detail::getPin(graph, instance, pinId, out); }
	bool animInstanceGetPin(const AnimationGraph& graph, const AnimationGraph::Instance& instance, entt::id_type pinId, glm::vec3& out) { return detail::getPin(graph, instance, pinId, out); }
	bool animInstanceGetPin(const AnimationGraph& graph, const AnimationGraph::Instance& instance, entt::id_type pinId, glm::vec4& out) { return detail::getPin(graph, instance, pinId, out); }

	void animInstanceAdvance(entt::registry& reg, const AnimationGraph& graph, AnimationGraph::Instance& instance, float deltaTime) {
		for (const std::uint32_t index : graph.order)
			instance.nodes[index].weight = 0.0f;
		instance.nodes[graph.order.back()].weight = 1.0f;

		for (auto position = graph.order.rbegin(); position != graph.order.rend(); ++position) {
			const auto& nodeData = graph.nodes[*position];
			auto& nodeState = instance.nodes[*position];
			if (!(nodeState.weight > 0.0f)) continue;
			std::span<float> inputWeights = std::span(instance.inputWeights.data() + nodeData.inputRange.first, nodeData.inputRange.second - nodeData.inputRange.first);
			switch (nodeData.type) {
			case AnimationGraph::NodeData::Clip: {
				float duration = reg.get<AnimationClip>(graph.clips[nodeData.index].clip).duration;
				auto& clip = graph.clips[nodeData.index];
				const float step = deltaTime * detail::readValue(instance, clip.rate);
				assert(duration > 0.0f && "clip has no duration");
				if (clip.loop)
					nodeState.time = std::fmod(nodeState.time + step, duration);
				else
					nodeState.time = std::clamp(nodeState.time + step, 0.0f, duration);
			} break;
			case AnimationGraph::NodeData::BlendSpace: {
				auto& blend = graph.blends[nodeData.index];
				std::span<const glm::vec2> points = std::span(graph.inputBlendPoints.data() + nodeData.inputRange.first, nodeData.inputRange.second - nodeData.inputRange.first);
				detail::blendSpaceWeights(detail::readValue(instance, blend.point), points, inputWeights);

			} break;
			case AnimationGraph::NodeData::Layer: {
				auto& layer = graph.layers[nodeData.index];
				float weight = std::clamp(detail::readValue(instance, layer.weight), 0.0f, 1.0f);
				inputWeights[0] = 1.0f;
				inputWeights[1] = weight;
			} break;
			}

			for (std::size_t i = 0; i < nodeData.inputRange.second - nodeData.inputRange.first; ++i) {
				instance.nodes[graph.inputs[nodeData.inputRange.first + i]].weight += nodeState.weight * std::min(std::abs(inputWeights[i]), 1.0f);
			}
		}
	}

	void animInstanceEvaluate(entt::registry& reg, const AnimationGraph& graph, AnimationGraph::Instance& instance, const Rig& rig) {
		detail::sizePoseBuffers(graph, instance, static_cast<uint32_t>(rig.nodes.size()));
		for (const uint32_t idx : graph.order) {
			const auto& nodeData = graph.nodes[idx];
			const auto& nodeState = instance.nodes[idx];
			if (!(nodeState.weight > 0.0f)) continue;

			detail::PoseBuffer::MutableView output = detail::poseAt(instance.poses, nodeData.slot);
			switch (nodeData.type) {
			case AnimationGraph::NodeData::Clip: {
				const auto& clipNode = graph.clips[nodeData.index];
				const auto& clip = reg.get<AnimationClip>(clipNode.clip);
				detail::poseSampleClip(output, rig, clip, nodeState.time);
			} break;
			case AnimationGraph::NodeData::BlendSpace: {
				// graph.inputs holds nodes, poseBlend wants the slots their poses are in.
				instance.scratchSlots.clear();
				instance.scratchWeights.clear();
				for (uint32_t input = nodeData.inputRange.first; input < nodeData.inputRange.second; ++input) {
					if (!(instance.inputWeights[input] > 0.0f)) continue;
					instance.scratchSlots.push_back(graph.nodes[graph.inputs[input]].slot);
					instance.scratchWeights.push_back(instance.inputWeights[input]);
				}
				if (instance.scratchSlots.empty()) detail::poseSetRest(output, rig);	// nothing has set the weights
				else detail::poseBlend(output, instance.poses, instance.scratchSlots, instance.scratchWeights);
			} break;
			case AnimationGraph::NodeData::Layer: {
				const float weight = instance.inputWeights[nodeData.inputRange.first + 1];
				const auto& layerNode = graph.layers[nodeData.index];
				const std::vector<float>& mask = graph.masks[layerNode.mask];
				detail::poseLayer(output, instance.poses, graph.nodes[graph.inputs[nodeData.inputRange.first]].slot, graph.nodes[graph.inputs[nodeData.inputRange.first + 1]].slot, mask, weight);
			} break;
			}
		}
	}


}