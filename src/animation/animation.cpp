#include <animation/animation.h>
#include <animation/graph.h>

#include <utility>

#include <entt/entity/registry.hpp>
#include <entity/transform.h>

namespace {
    glm::mat4 globalMatrixOf(const entt::registry& reg, entt::entity entity) {
        const auto* global = reg.try_get<roj::Transform::GlobalMatrix>(entity);
        return global ? glm::mat4(*global) : glm::mat4(1.0f);
    }
}
namespace roj {

    Rig makeRig(const entt::registry& reg, std::vector<entt::entity> nodes, std::vector<entt::id_type> parents, std::vector<std::string> names, std::vector<SkinJoint> skinJoints) {
        Rig rig;
        rig.rest.reserve(nodes.size());
        for (const entt::entity entity : nodes) {
            const Transform& transform = reg.get<Transform>(entity);
            rig.rest.push_back({ transform.position, transform.rotation, transform.scale });
        }
        rig.parents = std::move(parents);
        rig.nodes = std::move(nodes);
        rig.names = std::move(names);
        rig.skinJoints = std::move(skinJoints);
        return rig;
    }
    size_t rigFindNode(const Rig& rig, std::string_view name) {
        for (size_t i = 0; i < rig.names.size(); i++)
            if (rig.names[i] == name)
                return i;
        return entt::null;
    }

	std::vector<float> rigCreateMask(const Rig& rig, size_t targetNode, float maskedWeight, float unmaskedWeight) {
		std::vector<float> mask(rig.nodes.size(), unmaskedWeight);
		if (targetNode >= rig.nodes.size()) return mask;
		mask[targetNode] = maskedWeight;
		for (size_t i = targetNode + 1; i < rig.nodes.size(); ++i) {
			const auto parent = rig.parents[i];
			if (parent < rig.nodes.size() && mask[parent] == maskedWeight)
				mask[i] = maskedWeight;
		}
		return mask;
	}

	std::vector<float> rigCreateMask(const Rig& rig, std::string_view targetNode, float maskedWeight, float unmaskedWeight) {
		size_t index = rigFindNode(rig, targetNode);
		return rigCreateMask(rig, index, maskedWeight, unmaskedWeight);
	}

    entt::entity animationFindClip(const entt::registry& reg, std::string_view name) {
        for (const auto [entity, clip] : reg.view<const AnimationClip>().each())
            if (clip.name == name)
                return entity;
        return entt::null;
    }
	void animationUpdate(entt::registry& reg, float dt) {
		reg.view<AnimationGraph::Instance, const Rig>().each([&](AnimationGraph::Instance& instance, const Rig& rig) {
			const auto* graph = reg.valid(instance.graph) ? reg.try_get<AnimationGraph>(instance.graph) : nullptr;
			if (!graph || graph->order.empty()) return;

			if (instance.version != graph->version) animInstanceReset(instance, *graph);
			animInstanceAdvance(reg, *graph, instance, dt);
			animInstanceEvaluate(reg, *graph, instance, rig);

			const auto pose = detail::poseAt(std::as_const(instance.poses), graph->nodes[graph->order.back()].slot);
			for (uint32_t joint = 0; joint < pose.jointCount; ++joint) {
				if (!reg.valid(rig.nodes[joint])) continue;
				reg.patch<roj::Transform>(rig.nodes[joint], [&](roj::Transform& t) {
					t.position = pose.positions[joint];
					t.rotation = pose.rotations[joint];
					t.scale = pose.scales[joint];
					});
			}
			});
	}
	void skinUpdate(entt::registry& reg) {
		reg.view<SkinPalette>().each([&](entt::entity entity, SkinPalette& skin) {
			if (!reg.valid(skin.rig))
				return;
			const Rig* rig = reg.try_get<Rig>(skin.rig);
			if (!rig)
				return;

			const glm::mat4 meshFromWorld = glm::inverse(globalMatrixOf(reg, entity));

			skin.matrices.resize(rig->skinJoints.size());
			for (size_t j = 0; j < rig->skinJoints.size(); j++) {
				const SkinJoint& joint = rig->skinJoints[j];
				const glm::mat4 jointWorld = globalMatrixOf(reg, rig->nodes[joint.node]);
				skin.matrices[j] = meshFromWorld * jointWorld * joint.inverseBind;
			}
			});
	}

} // namespace roj