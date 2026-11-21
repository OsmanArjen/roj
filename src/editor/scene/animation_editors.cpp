// Animation-related components: AnimationPlayer (editable), Rig, SkinPalette, AnimationClip (read-only).
#include <editor/scene/component_editors.h>

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include <imgui.h>
#include <entt/entity/registry.hpp>
#include <editor/scene/entity_ui.h>
#include <editor/scene/theme.h>
#include <editor/scene/widgets.h>

namespace roj::scene_ui {

	namespace {
		constexpr std::size_t kShaderJointLimit = 256; // u_joints[256] in vs_static_forward.sc

		const char* clip_name(const AnimationClip* clip) {
			if (!clip) return "(none)";
			return clip->name.empty() ? "(unnamed)" : clip->name.c_str();
		}

		// "[3] spine", or just "[3]" for a node without a name.
		std::string node_label(const Rig& rig, std::size_t i) {
			char index[24];
			std::snprintf(index, sizeof index, "[%zu]", i);
			if (i < rig.names.size() && !rig.names[i].empty())
				return std::string(index) + " " + rig.names[i];
			return index;
		}

		bool rig_has_hierarchy(const Rig& rig) {
			return rig.parents.size() == rig.nodes.size();
		}

		// Combo over every clip. Returns the clip picked this frame, or entt::null.
		// Clips for which `taken(clip)` is true are listed but can't be picked.
		template <typename Taken>
		entt::entity clip_combo(const entt::registry& reg, const char* label, const char* preview, entt::entity current, Taken taken) {
			entt::entity chosen = entt::null;
			ImGui::PushID(label);
			prop_label(label);
			if (ImGui::BeginCombo("##v", preview)) {
				for (const entt::entity c : reg.view<const AnimationClip>()) {
					const std::string& name = reg.get<AnimationClip>(c).name;
					const bool unavailable = taken(c);
					ImGui::PushID(static_cast<int>(entt::to_integral(c)));
					if (ImGui::Selectable(name.empty() ? "(unnamed)" : name.c_str(), c == current,
						unavailable ? ImGuiSelectableFlags_Disabled : ImGuiSelectableFlags_None) && !unavailable)
						chosen = c;
					ImGui::PopID();
				}
				ImGui::EndCombo();
			}
			ImGui::PopID();
			return chosen;
		}

		// Combo over the rig's named nodes. Returns the picked node index, or entt::null.
		std::size_t bone_combo(const Rig& rig, const char* label) {
			std::size_t chosen = entt::null;
			ImGui::PushID(label);
			prop_label(label);
			if (ImGui::BeginCombo("##v", "pick a bone...")) {
				for (std::size_t i = 0; i < rig.names.size(); ++i) {
					if (rig.names[i].empty())
						continue;
					ImGui::PushID(static_cast<int>(i));
					if (ImGui::Selectable(rig.names[i].c_str()))
						chosen = i;
					ImGui::PopID();
				}
				ImGui::EndCombo();
			}
			ImGui::PopID();
			return chosen;
		}

		// The mask of one animation: a summary, presets built from a bone name, and every node's weight.
		bool mask_body(const entt::registry& reg, entt::entity rigEntity, ActiveAnimation& anim) {
			const Rig* rig = reg.valid(rigEntity) ? reg.try_get<Rig>(rigEntity) : nullptr;
			if (!rig) {
				label_cell("Mask");
				ImGui::TextDisabled("entity has no Rig");
				return false;
			}

			const std::size_t count = rig->nodes.size();
			if (anim.boneWeights.empty()) {
				prop_value("Mask", "%s", "none (every node at 1)");
			}
			else {
				std::size_t open = 0;
				for (const float w : anim.boneWeights)
					open += w > 0.0f;
				prop_value("Mask", "%zu of %zu nodes", open, count);
			}

			bool edited = false;
			if (ImGui::TreeNode("Mask editor")) {
				const std::size_t below = bone_combo(*rig, "Only below");
				if (below < rig->names.size()) {
					anim.boneWeights = animationMask(reg, rigEntity, std::string_view(rig->names[below]), 1.0f, 0.0f);
					edited = true;
				}
				const std::size_t except = bone_combo(*rig, "All except below");
				if (except < rig->names.size()) {
					anim.boneWeights = animationMask(reg, rigEntity, std::string_view(rig->names[except]), 0.0f, 1.0f);
					edited = true;
				}
				if (!anim.boneWeights.empty()) {
					label_cell("Reset");
					if (ImGui::Button("Clear mask")) {
						anim.boneWeights.clear();
						edited = true;
					}
				}

				if (ImGui::TreeNode("Node weights")) {
					for (std::size_t i = 0; i < count; ++i) {
						float w = anim.boneWeights.empty() ? 1.0f : (i < anim.boneWeights.size() ? anim.boneWeights[i] : 0.0f);
						ImGui::PushID(static_cast<int>(i));
						if (prop_slider(node_label(*rig, i).c_str(), w, 0.0f, 1.0f, "%.2f")) {
							if (anim.boneWeights.empty()) anim.boneWeights.assign(count, 1.0f);
							else                          anim.boneWeights.resize(count, 0.0f);
							anim.boneWeights[i] = w;
							edited = true;
						}
						ImGui::PopID();
					}
					ImGui::TreePop();
				}
				ImGui::TreePop();
			}
			return edited;
		}

		void rig_node_tree(SceneEditor& ed, const entt::registry& reg, const Rig& rig,
			const std::vector<std::vector<std::size_t>>& children, std::size_t i) {
			const std::string label = node_label(rig, i);
			ImGui::PushID(static_cast<int>(i));
			if (children[i].empty()) {
				entity_link(ed, reg, label.c_str(), rig.nodes[i]);
			}
			else if (ImGui::TreeNode(label.c_str())) {
				entity_link(ed, reg, "Entity", rig.nodes[i]);
				for (const std::size_t child : children[i])
					rig_node_tree(ed, reg, rig, children, child);
				ImGui::TreePop();
			}
			ImGui::PopID();
		}
	}

	bool animation_player_body(SceneEditor& ed, entt::registry& reg, entt::entity e, AnimationPlayer& p) {
		// Anything that adds, removes, restarts or scrubs goes through the module's own entry points instead of
		// poking fields. It is chosen during the UI pass and carried out after it, because it modifies the
		// component and registry we are iterating. Plain field edits are returned as `edited`.
		enum class Do { Nothing, Play, Blend, Remove, Seek, Stop };
		Do todo = Do::Nothing;
		entt::entity target = entt::null;
		float phase = 0.0f;
		bool edited = false;

		const bool primaryLoop = p.animations.empty() || p.animations.front().loop;
		const auto isActive = [&](entt::entity clip) {
			for (const ActiveAnimation& anim : p.animations)
				if (anim.clip == clip)
					return true;
			return false;
			};

		// --- the whole rig ---
		label_cell("All");
		if (ImGui::Button("Pause all")) {
			for (ActiveAnimation& anim : p.animations)
				anim.playing = false;
			edited = true;
		}
		ImGui::SameLine();
		if (ImGui::Button("Resume all")) {
			for (ActiveAnimation& anim : p.animations)
				anim.playing = reg.valid(anim.clip);
			edited = true;
		}
		ImGui::SameLine();
		if (ImGui::Button("Stop")) todo = Do::Stop;         // back to the rest pose, nothing active
		ImGui::SameLine();
		ImGui::TextDisabled("(%zu active)", p.animations.size());

		if (const entt::entity c = clip_combo(reg, "Play clip", "replace everything...", entt::null, [](entt::entity) { return false; });
			c != entt::null) {
			todo = Do::Play;
			target = c;
		}
		if (const entt::entity c = clip_combo(reg, "Blend in clip", "add alongside...", entt::null, isActive);
			c != entt::null) {
			todo = Do::Blend;
			target = c;
		}

		if (p.animations.empty())
			ImGui::TextDisabled("no active animations");

		// --- one section per active animation ---
		for (std::size_t i = 0; i < p.animations.size(); ++i) {
			ActiveAnimation& anim = p.animations[i];
			const AnimationClip* clip = reg.valid(anim.clip) ? reg.try_get<AnimationClip>(anim.clip) : nullptr;

			const char* state = anim.playing ? "" : (animationFinished(reg, e, anim.clip) ? "  (finished)" : "  (paused)");
			const std::string header = std::string(i == 0 ? "primary: " : "") + clip_name(clip) + state + "###animation";

			ImGui::PushID(static_cast<int>(entt::to_integral(anim.clip)));
			if (ImGui::TreeNodeEx(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
				if (const entt::entity c = clip_combo(reg, "Clip", clip_name(clip), anim.clip,
					[&](entt::entity other) { return other != anim.clip && isActive(other); });
					c != entt::null) {
					anim.clip = c;
					anim.time = 0.0f;
					edited = true;
				}
				entity_link(ed, reg, "Clip entity", anim.clip);

				label_cell("Playback");
				if (ImGui::Button(anim.playing ? "Pause" : "Play", ImVec2(ImGui::GetFontSize() * 4.5f, 0.0f))) {
					anim.playing = !anim.playing;
					edited = true;
				}
				ImGui::SameLine();
				if (ImGui::Button("Restart")) {
					todo = Do::Seek;
					target = anim.clip;
					phase = 0.0f;
				}
				ImGui::SameLine();
				edited |= ImGui::Checkbox("Loop", &anim.loop);
				ImGui::SameLine();
				if (ImGui::Button("Remove")) {
					todo = Do::Remove;
					target = anim.clip;
				}

				edited |= prop_float("Speed", anim.speed, 0.01f, 0.0f, 4.0f, "%.2fx");

				// Scrubbing seeks, so the blended pose is applied even while nothing is playing.
				if (clip && clip->duration > 0.0f) {
					float time = anim.time;
					if (prop_slider("Time", time, 0.0f, clip->duration, "%.3f s")) {
						todo = Do::Seek;
						target = anim.clip;
						phase = time / clip->duration;
					}
				}
				else {
					label_cell("Time");
					ImGui::TextDisabled("no clip duration to scrub");
				}

				edited |= prop_float("Weight", anim.weight, 0.01f, 0.0f, 8.0f, "%.2f");
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Relative to the other animations on the same node. A lone animation looks the same at any weight above 0.");

				label_cell("Rotation blend");
				edited |= ImGui::Checkbox("Mesh space", &anim.meshSpaceRotation);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Keep this animation's own orientation relative to the rig's top-level node,\ninstead of inheriting what other animations do to the parents.\nSet it on the masked-in upper body, not on the lower body.");

				edited |= mask_body(reg, e, anim);
				ImGui::TreePop();
			}
			ImGui::PopID();
		}

		switch (todo) {
		case Do::Play:   animationPlay(reg, e, target, primaryLoop); return false;  // these wrote the component;
		case Do::Blend:  animationBlend(reg, e, target);             return false;  // don't overwrite it with our copy
		case Do::Remove: animationRemove(reg, e, target);            return false;
		case Do::Seek:   animationSeek(reg, e, phase, target);       return false;
		case Do::Stop:   animationStop(reg, e);                      return false;
		case Do::Nothing: break;
		}
		return edited;
	}

	void rig_body(SceneEditor& ed, const entt::registry& reg, entt::entity, const Rig& rig) {
		prop_value("Nodes", "%zu", rig.nodes.size());
		prop_value("Joints", "%zu", rig.joints.size());

		const bool hierarchy = rig_has_hierarchy(rig);
		if (!hierarchy)
			ImGui::TextColored(kWarn, "no hierarchy: build the rig with makeRig (mesh-space blending is off)");

		if (ImGui::TreeNode("Nodes")) {
			if (hierarchy) {
				std::vector<std::vector<std::size_t>> children(rig.nodes.size());
				std::vector<std::size_t> roots;
				for (std::size_t i = 0; i < rig.nodes.size(); ++i) {
					if (rig.parents[i] == entt::null) roots.push_back(i);
					else                             children[rig.parents[i]].push_back(i);
				}
				for (const std::size_t root : roots)
					rig_node_tree(ed, reg, rig, children, root);
			}
			else {
				for (std::size_t i = 0; i < rig.nodes.size(); ++i)
					entity_link(ed, reg, node_label(rig, i).c_str(), rig.nodes[i]);
			}
			ImGui::TreePop();
		}

		if (ImGui::TreeNode("Joints")) {
			for (std::size_t i = 0; i < rig.joints.size(); ++i) {
				char index[24];
				std::snprintf(index, sizeof index, "[%zu]", i);
				const RigJoint& joint = rig.joints[i];
				if (joint.node >= rig.nodes.size()) {
					ImGui::TextColored(kWarn, "%s node %u is out of range", index, static_cast<unsigned>(joint.node));
					continue;
				}
				const std::string name = joint.node < rig.names.size() ? rig.names[joint.node] : std::string();
				const std::string label = name.empty() ? std::string(index) : std::string(index) + " " + name;
				entity_link(ed, reg, label.c_str(), rig.nodes[joint.node]);
			}
			ImGui::TreePop();
		}
	}

	void skin_palette_body(SceneEditor& ed, const entt::registry& reg, entt::entity, const SkinPalette& skin) {
		entity_link(ed, reg, "Rig", skin.rig);
		prop_value("Matrices", "%zu", skin.matrices.size());

		if (skin.matrices.size() > kShaderJointLimit) {
			ImGui::TextColored(kWarn, "exceeds the shader's %zu-joint uniform array", kShaderJointLimit);
		}
		if (reg.valid(skin.rig)) {
			if (const Rig* rig = reg.try_get<Rig>(skin.rig); rig && rig->joints.size() != skin.matrices.size()) {
				ImGui::TextColored(kWarn, "palette size differs from the rig's %zu joints", rig->joints.size());
			}
		}
	}

	void clip_body(SceneEditor&, const entt::registry&, entt::entity, const AnimationClip& clip) {
		prop_value("Name", "%s", clip.name.c_str());
		prop_value("Duration", "%.3f s", clip.duration);
		prop_value("Channels", "%zu", clip.channels.size());

		// Keys are sorted, so the first and last of every track bound the clip's keyed range.
		float firstKey = 0.0f, lastKey = 0.0f;
		bool any = false;
		const auto span = [&](const std::vector<float>& times) {
			if (times.empty())
				return;
			firstKey = any ? std::min(firstKey, times.front()) : times.front();
			lastKey = any ? std::max(lastKey, times.back()) : times.back();
			any = true;
			};
		for (const AnimationChannel& ch : clip.channels) {
			span(ch.position.times);
			span(ch.rotation.times);
			span(ch.scale.times);
		}
		if (any) {
			prop_value("Key range", "%.3f - %.3f s", firstKey, lastKey);
			if (lastKey > clip.duration)
				ImGui::TextColored(kWarn, "keys run past the clip duration");
		}

		if (ImGui::TreeNode("Channel list")) {
			for (const AnimationChannel& ch : clip.channels) {
				ImGui::BulletText("node %u   keys: pos %zu, rot %zu, scale %zu",
					static_cast<unsigned>(ch.node),
					ch.position.times.size(), ch.rotation.times.size(), ch.scale.times.size());
			}
			ImGui::TreePop();
		}
	}

}