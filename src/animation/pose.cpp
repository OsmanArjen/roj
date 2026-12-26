#include <animation/pose.h>
#include <algorithm>
#include <cassert>
#include <numeric>
#include <type_traits>
#include <glm/glm.hpp>
namespace {

	const glm::quat kIdentityRotation(1.0f, 0.0f, 0.0f, 0.0f);

	glm::quat nlerp(const glm::quat& a, glm::quat b, float t) {
		if (glm::dot(a, b) < 0.0f)
			b = -b;  // q and -q are the same rotation; take the one on the near side
		return glm::normalize(a * (1.0f - t) + b * t);
	}

	glm::vec3 ratio(const glm::vec3& a, const glm::vec3& b) {
		return { b.x != 0.0f ? a.x / b.x : 1.0f, 
			     b.y != 0.0f ? a.y / b.y : 1.0f, 
			     b.z != 0.0f ? a.z / b.z : 1.0f };
	}

	template <typename T>
	T sampleTrack(const roj::AnimationTrack<T>& track, float time) {
		const std::vector<float>& times = track.times;
		if (time <= times.front()) return track.values.front();
		if (time >= times.back())  return track.values.back();
		const std::size_t to = static_cast<std::size_t>(std::upper_bound(times.begin(), times.end(), time) - times.begin());
		const std::size_t from = to - 1;
		const float t = (time - times[from]) / (times[to] - times[from]);  // times[from] <= time < times[to]
		if constexpr (std::is_same_v<T, glm::quat>)
			return glm::normalize(glm::slerp(track.values[from], track.values[to], t));
		else
			return glm::mix(track.values[from], track.values[to], t);
	}
}

namespace roj::detail {
	PoseBuffer::MutableView poseAt(PoseBuffer& poses, std::uint32_t slot) {
		PoseBuffer::MutableView view;
		view.positions = poses.positions.data() + slot * poses.jointCount;
		view.rotations = poses.rotations.data() + slot * poses.jointCount;
		view.scales = poses.scales.data() + slot * poses.jointCount;
		view.jointCount = poses.jointCount;
		return view;
	}

	PoseBuffer::ConstView poseAt(const PoseBuffer& poses, std::uint32_t slot) {
		PoseBuffer::ConstView view;
		view.positions = poses.positions.data() + slot * poses.jointCount;
		view.rotations = poses.rotations.data() + slot * poses.jointCount;
		view.scales = poses.scales.data() + slot * poses.jointCount;
		view.jointCount = poses.jointCount;
		return view;
	}
	void poseCopy(const PoseBuffer::MutableView& output, const PoseBuffer::ConstView& input) {
		std::copy(input.positions, input.positions + output.jointCount, output.positions);
		std::copy(input.rotations, input.rotations + output.jointCount, output.rotations);
		std::copy(input.scales, input.scales + output.jointCount, output.scales);
	}
	void poseSetRest(const PoseBuffer::MutableView& output, const Rig& rig) {
		for (std::uint32_t bone = 0; bone < output.jointCount; ++bone) {
			const bool known = bone < rig.rest.size();
			output.positions[bone] = known ? rig.rest[bone].position : glm::vec3(0.0f);
			output.rotations[bone] = known ? rig.rest[bone].rotation : kIdentityRotation;
			output.scales[bone] = known ? rig.rest[bone].scale : glm::vec3(1.0f);
		}
	}
	void poseSetIdentity(const PoseBuffer::MutableView& output) {
		std::fill(output.positions, output.positions + output.jointCount, glm::vec3(0.0f));
		std::fill(output.rotations, output.rotations + output.jointCount, kIdentityRotation);
		std::fill(output.scales, output.scales + output.jointCount, glm::vec3(1.0f));
	}

	void poseSampleClip(const PoseBuffer::MutableView& output, const Rig& rig, const AnimationClip& clip, float time) {
		poseSetRest(output, rig);
		for (const AnimationChannel& channel : clip.channels) {
			if (channel.node >= output.jointCount)
				continue;
			if (!channel.position.times.empty()) output.positions[channel.node] = sampleTrack(channel.position, time);
			if (!channel.rotation.times.empty()) output.rotations[channel.node] = sampleTrack(channel.rotation, time);
			if (!channel.scale.times.empty())    output.scales[channel.node] = sampleTrack(channel.scale, time);
		}
	}

	void poseBlend(const PoseBuffer::MutableView& output, const PoseBuffer& buffer, std::span<const uint32_t> slots, std::span<const float> weights) {
		assert(slots.size() == weights.size());
		if (slots.empty()) return;
		if (slots.size() == 1) {
			poseCopy(output, poseAt(buffer, slots.front()));
			return;
		}

		std::fill_n(output.positions, output.jointCount, glm::vec3(0.0f));
		std::fill_n(output.rotations, output.jointCount, glm::quat(0.0f, 0.0f, 0.0f, 0.0f));
		std::fill_n(output.scales, output.jointCount, glm::vec3(0.0f));

		const float total = std::accumulate(weights.begin(), weights.end(), 0.0f);
		for (std::size_t input = 0; input < slots.size(); ++input) {
			auto pose = poseAt(buffer, slots[input]);
			const float weight = weights[input] / total;
			for (std::uint32_t bone = 0; bone < output.jointCount; ++bone) {
				// q and -q are the same rotation. Add the one that points the same way as the sum so far.
				const float side = glm::dot(output.rotations[bone], pose.rotations[bone]) < 0.0f ? -weight : weight;
				output.positions[bone] += pose.positions[bone] * weight;
				output.rotations[bone] = output.rotations[bone] + pose.rotations[bone] * side;
				output.scales[bone] += pose.scales[bone] * weight;
			}
		}

		for (glm::quat& rotation : std::span(output.rotations, output.jointCount))
			rotation = glm::normalize(rotation);
	}

	void poseLayer(const PoseBuffer::MutableView& output, const PoseBuffer& buffer, uint32_t baseSlot, uint32_t overlaySlot, std::span<const float> mask, float weight) {
		assert(mask.size() == output.jointCount && "mask must have one value per joint");
		const auto base = poseAt(buffer, baseSlot);
		const auto layer = poseAt(buffer, overlaySlot);
		assert(base.jointCount == layer.jointCount && base.jointCount == output.jointCount);
		if (!(weight > 0.0f)) {
			poseCopy(output, base);
			return;
		}
		for (std::uint32_t bone = 0; bone < output.jointCount; ++bone) {
			const float alpha = mask[bone] * weight;
			output.positions[bone] = glm::mix(base.positions[bone], layer.positions[bone], alpha);
			output.rotations[bone] = nlerp(base.rotations[bone], layer.rotations[bone], alpha);
			output.scales[bone] = glm::mix(base.scales[bone], layer.scales[bone], alpha);
		}
	}
}