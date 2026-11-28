// Animation-related components: AnimationPlayer (editable), Rig, SkinPalette, AnimationClip (read-only).
#include <editor/scene/component_editors.h>
#include <editor/scene/animation_editor.h>
#include <glm/gtc/matrix_transform.hpp>
#include <unordered_map>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <imgui.h>
#include <entt/entity/registry.hpp>
#include <entity/animation.h>
#include <entity/transform.h>
#include <editor/scene/entity_ui.h>
#include <editor/scene/theme.h>
#include <editor/scene/widgets.h>

namespace roj::scene_ui {

    namespace {

        // ------------------------------------------------------------------------------------------------
        // Constants and small helpers
        // ------------------------------------------------------------------------------------------------

        constexpr std::size_t kShaderJointLimit = 256; // u_joints[256] in vs_static_forward.sc
        constexpr std::size_t kNone = std::numeric_limits<std::size_t>::max();
        constexpr float kStepSeconds = 1.0f / 30.0f;   // one "frame" for the step buttons
        constexpr ImU32 kLaneColor[3] = { IM_COL32(90, 160, 255, 255), IM_COL32(255, 170, 60, 255), IM_COL32(120, 210, 120, 255) };
        constexpr const char* kLaneName[3] = { "position", "rotation", "scale" };
        const ImVec4 kGood(0.45f, 0.85f, 0.45f, 1.0f);

        void tip(const char* text) {
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", text);
        }

        const AnimationClip* clip_of(const entt::registry& reg, entt::entity clip) {
            return reg.valid(clip) ? reg.try_get<AnimationClip>(clip) : nullptr;
        }

        // dense_map is keyed by clip, so animations[i] no longer means "the i-th animation".
        // Iterating the packed storage gives the same order the old vector had, until an erase swaps the last element in.
        ActiveAnimation* animation_at(AnimationPlayer& p, std::size_t i) {
            if (i >= p.animations.size()) return nullptr;
            auto&& [key, anim] = *(p.animations.begin() + static_cast<std::ptrdiff_t>(i));
            (void)key;
            return &anim;
        }

        const ActiveAnimation* animation_at(const AnimationPlayer& p, std::size_t i) {
            if (i >= p.animations.size()) return nullptr;
            auto&& [key, anim] = *(p.animations.begin() + static_cast<std::ptrdiff_t>(i));
            (void)key;
            return &anim;
        }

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

        std::string channel_label(const Rig* rig, std::size_t node) {
            if (rig) return node_label(*rig, node);
            char index[24];
            std::snprintf(index, sizeof index, "[%zu]", node);
            return index;
        }

        bool rig_has_hierarchy(const Rig& rig) {
            return rig.parents.size() == rig.nodes.size();
        }

        // children[i] lists the nodes whose parent is i; roots are the nodes with no usable parent.
        // Without a hierarchy every node is a root, so the same code draws a flat list.
        struct RigTree {
            std::vector<std::vector<std::size_t>> children;
            std::vector<std::size_t> roots;
        };

        RigTree build_tree(const Rig& rig) {
            const std::size_t count = rig.nodes.size();
            const bool hierarchy = rig_has_hierarchy(rig);
            RigTree tree;
            tree.children.resize(count);
            for (std::size_t i = 0; i < count; ++i) {
                const std::size_t parent = hierarchy ? static_cast<std::size_t>(rig.parents[i]) : kNone;
                if (parent >= count || parent == i) tree.roots.push_back(i);
                else                                tree.children[parent].push_back(i);
            }
            return tree;
        }

        // The weight the animation's mask gives `node`. Matches maskWeight() in animation.cpp.
        float mask_of(const std::vector<float>& weights, std::size_t node) {
            if (weights.empty()) return 1.0f;
            return node < weights.size() ? weights[node] : 0.0f;
        }

        // Makes the mask editable: an empty mask means "every node at 1", a short one means "the rest at 0".
        void ensure_mask(std::vector<float>& weights, std::size_t count) {
            if (weights.empty()) weights.assign(count, 1.0f);
            else                 weights.resize(count, 0.0f);
        }

        void set_subtree(const RigTree& tree, std::size_t node, std::vector<float>& weights, float value) {
            weights[node] = value;
            for (const std::size_t child : tree.children[node])
                set_subtree(tree, child, weights, value);
        }

        // UI-only state lives in ImGui's per-window storage, not in the components or in statics.
        std::size_t stored_node(const char* key) {
            const int v = ImGui::GetStateStorage()->GetInt(ImGui::GetID(key), -1);
            return v < 0 ? kNone : static_cast<std::size_t>(v);
        }

        void store_node(const char* key, std::size_t node) {
            ImGui::GetStateStorage()->SetInt(ImGui::GetID(key), node == kNone ? -1 : static_cast<int>(node));
        }

        bool differs_from_rest(const entt::registry& reg, const Rig& rig, std::size_t i) {
            if (i >= rig.rest.size() || !reg.valid(rig.nodes[i]))
                return false;
            const Transform* t = reg.try_get<Transform>(rig.nodes[i]);
            if (!t)
                return false;
            const NodePose& rest = rig.rest[i];
            return glm::distance(t->position, rest.position) > 1e-4f
                || std::abs(glm::dot(t->rotation, rest.rotation)) < 1.0f - 1e-6f
                || glm::distance(t->scale, rest.scale) > 1e-4f;
        }

        // Angle of the shortest rotation taking a to b (q and -q are the same rotation).
        float rotation_delta_degrees(const glm::quat& a, const glm::quat& b) {
            const float d = std::min(1.0f, std::abs(glm::dot(a, b)));
            return glm::degrees(2.0f * std::acos(d));
        }

        // Calls fn(lane, times) for position (0), rotation (1) and scale (2).
        template <typename Fn>
        void for_each_track(const AnimationChannel& ch, Fn fn) {
            fn(0, ch.position.times);
            fn(1, ch.rotation.times);
            fn(2, ch.scale.times);
        }

        // The closest key time strictly after (forward) or before `time` over every track of the clip.
        bool neighbour_key(const AnimationClip& clip, float time, bool forward, float& out) {
            constexpr float eps = 1e-5f;
            bool found = false;
            for (const AnimationChannel& ch : clip.channels) {
                for_each_track(ch, [&](int, const std::vector<float>& times) {
                    if (times.empty()) return;
                    if (forward) {
                        const auto it = std::upper_bound(times.begin(), times.end(), time + eps);
                        if (it != times.end() && (!found || *it < out)) { out = *it; found = true; }
                    }
                    else {
                        auto it = std::lower_bound(times.begin(), times.end(), time - eps);
                        if (it != times.begin()) {
                            --it;
                            if (!found || *it > out) { out = *it; found = true; }
                        }
                    }
                    });
            }
            return found;
        }

        // ------------------------------------------------------------------------------------------------
        // Diagnostics: every check mirrors an assumption the animation module makes.
        // ------------------------------------------------------------------------------------------------

        struct Issues {
            std::vector<std::string> items;
            void add(const char* fmt, ...) {
                char text[256];
                va_list args;
                va_start(args, fmt);
                std::vsnprintf(text, sizeof text, fmt, args);
                va_end(args);
                items.emplace_back(text);
            }
        };

        void show_issues(const Issues& issues, const char* okText) {
            if (issues.items.empty()) {
                ImGui::TextColored(kGood, "%s", okText);
                return;
            }
            ImGui::PushStyleColor(ImGuiCol_Text, kWarn);
            for (const std::string& item : issues.items)
                ImGui::TextWrapped("! %s", item.c_str());
            ImGui::PopStyleColor();
        }

        Issues validate_rig(const entt::registry& reg, const Rig& rig) {
            Issues out;
            const std::size_t n = rig.nodes.size();
            if (n == 0)
                out.add("the rig has no nodes");
            if (!rig.names.empty() && rig.names.size() != n)
                out.add("names has %zu entries for %zu nodes: name lookups and masks by name are unreliable", rig.names.size(), n);
            if (rig.rest.size() != n)
                out.add("the rest pose has %zu entries for %zu nodes: nodes without one are never reset", rig.rest.size(), n);

            if (!rig_has_hierarchy(rig)) {
                out.add("parents has %zu entries for %zu nodes: mesh-space blending cannot run", rig.parents.size(), n);
            }
            else {
                std::size_t outOfRange = 0, unordered = 0;
                for (std::size_t i = 0; i < n; ++i) {
                    if (rig.parents[i] == entt::null) continue;
                    const std::size_t parent = rig.parents[i];
                    if (parent >= n)       ++outOfRange;
                    else if (parent >= i)  ++unordered;
                }
                if (outOfRange)
                    out.add("%zu nodes have a parent index outside the rig", outOfRange);
                if (unordered)
                    out.add("%zu nodes come at or before their parent: mesh-space blending needs parents first", unordered);
            }

            std::size_t invalid = 0, noTransform = 0;
            for (const entt::entity node : rig.nodes) {
                if (!reg.valid(node))                   ++invalid;
                else if (!reg.all_of<Transform>(node))  ++noTransform;
            }
            if (invalid)
                out.add("%zu node entities no longer exist: they are skipped", invalid);
            if (noTransform)
                out.add("%zu node entities have no Transform: writing a pose to them fails", noTransform);

            std::size_t badJoints = 0;
            for (const RigJoint& joint : rig.joints)
                if (joint.node >= n) ++badJoints;
            if (badJoints)
                out.add("%zu joints point at a node outside the rig", badJoints);

            std::vector<std::string_view> names;
            for (const std::string& name : rig.names)
                if (!name.empty()) names.push_back(name);
            std::sort(names.begin(), names.end());
            const std::size_t unique = std::unique(names.begin(), names.end()) - names.begin();
            if (unique != names.size())
                out.add("%zu node names are duplicates: lookups by name only find the first", names.size() - unique);
            return out;
        }

        Issues validate_clip(const AnimationClip& clip, const Rig* rig) {
            Issues out;
            std::size_t emptyChannels = 0, unsorted = 0, mismatched = 0, pastEnd = 0, nonFinite = 0, nonUnit = 0, outsideRig = 0;
            std::vector<std::size_t> nodes;
            bool anyKeys = false;

            const auto check = [&](const auto& track) {
                const std::vector<float>& t = track.times;
                if (t.size() != track.values.size()) ++mismatched;
                if (!std::is_sorted(t.begin(), t.end())) ++unsorted;
                if (std::any_of(t.begin(), t.end(), [](float x) { return !std::isfinite(x); })) ++nonFinite;
                if (!t.empty()) {
                    anyKeys = true;
                    if (t.back() > clip.duration) ++pastEnd;
                }
                };

            for (const AnimationChannel& ch : clip.channels) {
                if (ch.position.times.empty() && ch.rotation.times.empty() && ch.scale.times.empty())
                    ++emptyChannels;
                check(ch.position);
                check(ch.rotation);
                check(ch.scale);
                for (const glm::quat& q : ch.rotation.values)
                    if (std::abs(glm::length(q) - 1.0f) > 1e-3f) { ++nonUnit; break; }
                if (rig && ch.node >= rig->nodes.size()) ++outsideRig;
                nodes.push_back(ch.node);
            }
            std::sort(nodes.begin(), nodes.end());
            const std::size_t duplicates = nodes.size() - (std::unique(nodes.begin(), nodes.end()) - nodes.begin());

            if (!(clip.duration > 0.0f) && anyKeys)
                out.add("duration is %.3f but the clip has keys: it always plays at time 0", clip.duration);
            if (mismatched)
                out.add("%zu tracks have different numbers of times and values: sampling reads out of bounds", mismatched);
            if (unsorted)
                out.add("%zu tracks have unsorted times: the key search picks the wrong spans", unsorted);
            if (nonFinite)
                out.add("%zu tracks contain NaN or infinite times", nonFinite);
            if (pastEnd)
                out.add("%zu tracks have keys after the clip duration: those keys are never reached", pastEnd);
            if (nonUnit)
                out.add("%zu rotation tracks contain non-unit quaternions: slerp gives wrong results", nonUnit);
            if (duplicates)
                out.add("%zu nodes have more than one channel: those channels are blended with each other", duplicates);
            if (emptyChannels)
                out.add("%zu channels have no keys at all", emptyChannels);
            if (outsideRig)
                out.add("%zu channels target nodes the rig does not have: they are ignored", outsideRig);
            return out;
        }

        Issues validate_player(const entt::registry& reg, const AnimationPlayer& player, const Rig* rig) {
            Issues out;
            if (!rig)
                out.add("this entity has no Rig: playing or blending is refused");
            std::size_t i = 0;
            for (const auto& [_, anim] : player.animations) {
                if (!clip_of(reg, anim.clip))
                    out.add("animation %zu: its clip is gone or has no AnimationClip, so it is skipped", i);
                if (!(anim.weight > 0.0f))
                    out.add("animation %zu: weight is %.2f, so it contributes nothing", i, anim.weight);
                if (rig && !anim.boneWeights.empty() && anim.boneWeights.size() != rig->nodes.size())
                    out.add("animation %zu: the mask has %zu entries for %zu nodes; missing ones count as 0", i, anim.boneWeights.size(), rig->nodes.size());
                if (rig && anim.meshSpaceRotation && !rig_has_hierarchy(*rig))
                    out.add("animation %zu: mesh-space rotation needs a rig hierarchy", i);
                ++i;
            }
            return out;
        }

        // ------------------------------------------------------------------------------------------------
        // Widgets
        // ------------------------------------------------------------------------------------------------

        // Combo over every clip with a search box. Returns the clip picked this frame, or entt::null.
        // Clips for which `taken(clip)` is true are listed but can't be picked.
        template <typename Taken>
        entt::entity clip_combo(const entt::registry& reg, const char* label, const char* preview, entt::entity current, Taken taken) {
            entt::entity chosen = entt::null;
            ImGui::PushID(label);
            prop_label(label);
            if (ImGui::BeginCombo("##v", preview)) {
                static ImGuiTextFilter filter;
                if (ImGui::IsWindowAppearing()) {
                    filter.Clear();
                    ImGui::SetKeyboardFocusHere();
                }
                filter.Draw("##filter", -FLT_MIN);
                for (const entt::entity c : reg.view<const AnimationClip>()) {
                    const std::string& name = reg.get<AnimationClip>(c).name;
                    const char* text = name.empty() ? "(unnamed)" : name.c_str();
                    if (!filter.PassFilter(text))
                        continue;
                    const bool unavailable = taken(c);
                    ImGui::PushID(static_cast<int>(entt::to_integral(c)));
                    if (ImGui::Selectable(text, c == current,
                        unavailable ? ImGuiSelectableFlags_Disabled : ImGuiSelectableFlags_None) && !unavailable)
                        chosen = c;
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::PopID();
            return chosen;
        }

        // Combo over the rig's nodes with a search box. Returns the picked node index, or kNone.
        std::size_t node_combo(const Rig& rig, const char* label, const char* preview, bool namedOnly) {
            std::size_t chosen = kNone;
            ImGui::PushID(label);
            prop_label(label);
            if (ImGui::BeginCombo("##v", preview)) {
                static ImGuiTextFilter filter;
                if (ImGui::IsWindowAppearing()) {
                    filter.Clear();
                    ImGui::SetKeyboardFocusHere();
                }
                filter.Draw("##filter", -FLT_MIN);
                for (std::size_t i = 0; i < rig.nodes.size(); ++i) {
                    if (namedOnly && (i >= rig.names.size() || rig.names[i].empty()))
                        continue;
                    const std::string text = node_label(rig, i);
                    if (!filter.PassFilter(text.c_str()))
                        continue;
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable(text.c_str()))
                        chosen = i;
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::PopID();
            return chosen;
        }

        struct Scrub {
            bool active = false;   // the user is dragging on the timeline
            float time = 0.0f;     // the time under the mouse, in seconds
        };

        // A strip showing every key of the clip in three lanes (position / rotation / scale) and a playhead.
        // Keys are bucketed per pixel column first, so a clip with tens of thousands of keys costs a few hundred
        // rectangles. `playhead` < 0 hides the playhead; `interactive` enables scrubbing.
        Scrub key_timeline(const char* id, const AnimationClip& clip, float playhead, bool interactive) {
            Scrub scrub;
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const float width = std::max(ImGui::GetContentRegionAvail().x, 64.0f);
            const float ruler = ImGui::GetTextLineHeight() + 2.0f;
            const float laneHeight = 6.0f;
            const float height = ruler + 3.0f * (laneHeight + 2.0f) + 2.0f;

            ImGui::InvisibleButton(id, ImVec2(width, height));
            const bool hovered = ImGui::IsItemHovered();
            const bool dragging = interactive && ImGui::IsItemActive();

            ImDrawList* draw = ImGui::GetWindowDrawList();
            const ImVec2 end(origin.x + width, origin.y + height);
            draw->AddRectFilled(origin, end, IM_COL32(24, 24, 28, 255), 3.0f);

            const float duration = clip.duration;
            if (!(duration > 0.0f)) {
                draw->AddText(ImVec2(origin.x + 6.0f, origin.y + 2.0f), IM_COL32(160, 160, 160, 255), "no duration");
                return scrub;
            }
            draw->PushClipRect(origin, end, true);
            const auto toX = [&](float t) { return origin.x + std::clamp(t / duration, 0.0f, 1.0f) * width; };

            // Ruler: pick the first "nice" step (1, 2, 5, 10 x 10^n) that leaves about 70 px between ticks.
            const float rawStep = duration * 70.0f / width;
            const float magnitude = std::pow(10.0f, std::floor(std::log10(rawStep)));
            float step = magnitude;
            for (const float m : { 1.0f, 2.0f, 5.0f, 10.0f }) {
                step = m * magnitude;
                if (step >= rawStep) break;
            }
            for (float t = 0.0f; t <= duration + 1e-4f; t += step) {
                const float x = toX(t);
                char text[24];
                std::snprintf(text, sizeof text, "%.2f", t);
                draw->AddLine(ImVec2(x, origin.y), ImVec2(x, origin.y + ruler), IM_COL32(110, 110, 120, 255));
                draw->AddText(ImVec2(x + 3.0f, origin.y), IM_COL32(150, 150, 160, 255), text);
            }

            // Key marks, one bit per pixel column per lane.
            const int pixels = static_cast<int>(width) + 1;
            std::vector<unsigned char> marks(3 * static_cast<std::size_t>(pixels), 0);
            for (const AnimationChannel& ch : clip.channels)
                for_each_track(ch, [&](int lane, const std::vector<float>& times) {
                for (const float t : times) {
                    if (!std::isfinite(t)) continue;
                    const int px = static_cast<int>(std::clamp(t / duration, 0.0f, 1.0f) * width);
                    marks[static_cast<std::size_t>(lane * pixels + px)] = 1;
                }
                    });
            for (int lane = 0; lane < 3; ++lane) {
                const float y = origin.y + ruler + 2.0f + lane * (laneHeight + 2.0f);
                for (int px = 0; px < pixels; ++px)
                    if (marks[static_cast<std::size_t>(lane * pixels + px)])
                        draw->AddRectFilled(ImVec2(origin.x + px - 0.5f, y), ImVec2(origin.x + px + 1.5f, y + laneHeight), kLaneColor[lane]);
            }

            if (playhead >= 0.0f) {
                const float x = toX(playhead);
                draw->AddLine(ImVec2(x, origin.y), ImVec2(x, end.y), IM_COL32(255, 70, 70, 255), 2.0f);
                draw->AddTriangleFilled(ImVec2(x - 4.0f, origin.y), ImVec2(x + 4.0f, origin.y), ImVec2(x, origin.y + 6.0f), IM_COL32(255, 70, 70, 255));
            }

            if (hovered || dragging) {
                const float mouseX = ImGui::GetIO().MousePos.x;
                const float t = std::clamp((mouseX - origin.x) / width, 0.0f, 1.0f) * duration;
                draw->AddLine(ImVec2(mouseX, origin.y), ImVec2(mouseX, end.y), IM_COL32(255, 255, 255, 70));
                if (hovered)
                    ImGui::SetTooltip("%.3f s  (phase %.2f)", t, t / duration);
                if (dragging) {
                    scrub.active = true;
                    scrub.time = t;
                }
            }
            draw->PopClipRect();

            for (int lane = 0; lane < 3; ++lane) {
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kLaneColor[lane]), "%s", kLaneName[lane]);
                if (lane < 2) ImGui::SameLine();
            }
            return scrub;
        }

        // How the active animations blend on one node: each animation's share of every property it drives.
        // Shares are weight * mask normalised per property, exactly what accumulate()/resolvePose() compute.
        void blend_table(const entt::registry& reg, const AnimationPlayer& player, std::size_t node) {
            struct Row { const AnimationClip* clip; float weight; bool drives[3]; bool meshSpace; };
            std::vector<Row> rows;
            float total[3] = { 0.0f, 0.0f, 0.0f };

            for (const auto& [_, anim] : player.animations) {
                Row row{ clip_of(reg, anim.clip), 0.0f, { false, false, false }, anim.meshSpaceRotation };
                if (row.clip && anim.weight > 0.0f) {
                    row.weight = anim.weight * mask_of(anim.boneWeights, node);
                    for (const AnimationChannel& ch : row.clip->channels)
                        if (ch.node == node)
                            for_each_track(ch, [&](int lane, const std::vector<float>& times) {
                            if (!times.empty()) row.drives[lane] = true;
                                });
                }
                for (int lane = 0; lane < 3; ++lane)
                    if (row.drives[lane] && row.weight > 0.0f)
                        total[lane] += row.weight;
                rows.push_back(row);
            }

            if (ImGui::BeginTable("##blend", 6, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("Animation");
                ImGui::TableSetupColumn("Weight x mask");
                ImGui::TableSetupColumn("Position");
                ImGui::TableSetupColumn("Rotation");
                ImGui::TableSetupColumn("Scale");
                ImGui::TableSetupColumn("Rotation in");
                ImGui::TableHeadersRow();
                for (const Row& row : rows) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(clip_name(row.clip));
                    ImGui::TableNextColumn();
                    ImGui::Text("%.2f", row.weight);
                    for (int lane = 0; lane < 3; ++lane) {
                        ImGui::TableNextColumn();
                        if (!row.drives[lane])        ImGui::TextDisabled("-");
                        else if (row.weight <= 0.0f)  ImGui::TextDisabled("masked");
                        else                          ImGui::Text("%.0f%%", 100.0f * row.weight / total[lane]);
                    }
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(row.meshSpace ? "mesh space" : "local space");
                }
                ImGui::EndTable();
            }

            std::string undriven;
            for (int lane = 0; lane < 3; ++lane)
                if (total[lane] <= 0.0f)
                    undriven += (undriven.empty() ? "" : ", ") + std::string(kLaneName[lane]);
            if (!undriven.empty())
                ImGui::TextDisabled("not driven: %s (keeps its current value, or the rest pose when resetting)", undriven.c_str());
        }

        // Everything about one rig node: entity, parent, joint, pose against rest, and how animations blend on it.
        void node_inspector(SceneEditor& ed, const entt::registry& reg, const Rig& rig, const AnimationPlayer* player, std::size_t node) {
            const entt::entity entity = rig.nodes[node];
            entity_link(ed, reg, "Entity", entity);

            if (rig_has_hierarchy(rig) && rig.parents[node] != entt::null && static_cast<std::size_t>(rig.parents[node]) < rig.nodes.size())
                prop_value("Parent", "%s", node_label(rig, rig.parents[node]).c_str());
            else
                prop_value("Parent", "%s", "none");

            std::size_t joint = kNone;
            for (std::size_t j = 0; j < rig.joints.size(); ++j)
                if (rig.joints[j].node == node) { joint = j; break; }
            if (joint != kNone) prop_value("Joint", "%zu", joint);
            else                prop_value("Joint", "%s", "not skinned");

            const Transform* current = reg.valid(entity) ? reg.try_get<Transform>(entity) : nullptr;
            if (current && node < rig.rest.size()) {
                const NodePose& rest = rig.rest[node];
                const glm::vec3 euler = glm::degrees(glm::eulerAngles(current->rotation));
                prop_value("Position", "%.3f  %.3f  %.3f", current->position.x, current->position.y, current->position.z);
                prop_value("Position delta", "%.4f", glm::distance(current->position, rest.position));
                prop_value("Rotation", "%.1f  %.1f  %.1f deg", euler.x, euler.y, euler.z);
                prop_value("Rotation delta", "%.2f deg", rotation_delta_degrees(current->rotation, rest.rotation));
                prop_value("Scale", "%.3f  %.3f  %.3f", current->scale.x, current->scale.y, current->scale.z);
                prop_value("Scale delta", "%.4f", glm::distance(current->scale, rest.scale));
            }
            if (player && !player->animations.empty())
                blend_table(reg, *player, node);
        }

        // One mask row: a checkbox, a weight, and the node's children below it. Shift applies a change to the subtree.
        bool mask_node(const Rig& rig, const RigTree& tree, std::vector<float>& weights, std::size_t i) {
            bool edited = false;
            const std::size_t count = rig.nodes.size();
            const float weight = mask_of(weights, i);
            const bool leaf = tree.children[i].empty();

            ImGui::PushID(static_cast<int>(i));
            bool on = weight > 0.0f;
            if (ImGui::Checkbox("##on", &on)) {
                ensure_mask(weights, count);
                if (ImGui::GetIO().KeyShift) set_subtree(tree, i, weights, on ? 1.0f : 0.0f);
                else                         weights[i] = on ? 1.0f : 0.0f;
                edited = true;
            }
            ImGui::SameLine();

            const std::string label = node_label(rig, i);
            if (!on) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            const bool open = ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_DefaultOpen | (leaf ? (ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen) : 0));
            if (!on) ImGui::PopStyleColor();

            ImGui::SameLine();
            float w = weight;
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.5f);
            if (ImGui::DragFloat("##w", &w, 0.01f, 0.0f, 1.0f, "%.2f")) {
                ensure_mask(weights, count);
                if (ImGui::GetIO().KeyShift) set_subtree(tree, i, weights, w);
                else                         weights[i] = w;
                edited = true;
            }

            if (open && !leaf) {
                for (const std::size_t child : tree.children[i])
                    edited |= mask_node(rig, tree, weights, child);
                ImGui::TreePop();
            }
            ImGui::PopID();
            return edited;
        }

        // The mask of one animation: a summary, presets, and a tree of every node's weight.
        /*
        bool mask_body(const entt::registry& reg, entt::entity rigEntity, ActiveAnimation& anim) {
            const Rig* rig = reg.valid(rigEntity) ? reg.try_get<Rig>(rigEntity) : nullptr;
            if (!rig) {
                label_cell("Mask");
                ImGui::TextDisabled("entity has no Rig");
                return false;
            }

            const std::size_t count = rig->nodes.size();
            bool edited = false;
            if (anim.boneWeights.empty()) {
                prop_value("Mask", "%s", "none (every node at 1)");
            }
            else {
                std::size_t open = 0;
                for (const float w : anim.boneWeights)
                    open += w > 0.0f;
                prop_value("Mask", "%zu of %zu nodes", open, count);
            }
            if (!anim.boneWeights.empty() && anim.boneWeights.size() != count) {
                ImGui::TextColored(kWarn, "mask has %zu entries for %zu nodes", anim.boneWeights.size(), count);
                ImGui::SameLine();
                if (ImGui::Button("Resize to rig")) {
                    anim.boneWeights.resize(count, 0.0f);
                    edited = true;
                }
            }

            if (ImGui::TreeNode("Mask editor")) {
                const std::size_t below = node_combo(*rig, "Only below", "pick a bone...", true);
                if (below != kNone) {
                    anim.boneWeights = animationMask(reg, rigEntity, std::string_view(rig->names[below]), 1.0f, 0.0f);
                    edited = true;
                }
                const std::size_t except = node_combo(*rig, "All except below", "pick a bone...", true);
                if (except != kNone) {
                    anim.boneWeights = animationMask(reg, rigEntity, std::string_view(rig->names[except]), 0.0f, 1.0f);
                    edited = true;
                }

                label_cell("Presets");
                if (ImGui::Button("All on")) { anim.boneWeights.assign(count, 1.0f); edited = true; }
                ImGui::SameLine();
                if (ImGui::Button("All off")) { anim.boneWeights.assign(count, 0.0f); edited = true; }
                ImGui::SameLine();
                if (ImGui::Button("Invert")) {
                    ensure_mask(anim.boneWeights, count);
                    for (float& w : anim.boneWeights)
                        w = w > 0.0f ? 0.0f : 1.0f;
                    edited = true;
                }
                if (!anim.boneWeights.empty()) {
                    ImGui::SameLine();
                    if (ImGui::Button("Clear mask")) {
                        anim.boneWeights.clear();
                        edited = true;
                    }
                }

                ImGui::TextDisabled("Shift-click or shift-drag applies a change to the whole subtree.");
                const RigTree tree = build_tree(*rig);
                for (const std::size_t root : tree.roots)
                    edited |= mask_node(*rig, tree, anim.boneWeights, root);
                ImGui::TreePop();
            }
            return edited;
        }
        */
        // Settings for the next Play / Blend, kept in ImGui storage so they survive between frames.
        struct PlayDefaults {
            float speed = 1.0f;
            float weight = 1.0f;
            float phase = 0.0f;
            bool loop = true;
            bool meshSpace = false;
            std::size_t maskRoot = kNone;   // node whose subtree the new animation is limited to
        };

        PlayDefaults load_defaults() {
            ImGuiStorage* s = ImGui::GetStateStorage();
            PlayDefaults d;
            d.speed = s->GetFloat(ImGui::GetID("##dSpeed"), 1.0f);
            d.weight = s->GetFloat(ImGui::GetID("##dWeight"), 1.0f);
            d.phase = s->GetFloat(ImGui::GetID("##dPhase"), 0.0f);
            d.loop = s->GetBool(ImGui::GetID("##dLoop"), true);
            d.meshSpace = s->GetBool(ImGui::GetID("##dMesh"), false);
            d.maskRoot = stored_node("##dMask");
            return d;
        }

        void save_defaults(const PlayDefaults& d) {
            ImGuiStorage* s = ImGui::GetStateStorage();
            s->SetFloat(ImGui::GetID("##dSpeed"), d.speed);
            s->SetFloat(ImGui::GetID("##dWeight"), d.weight);
            s->SetFloat(ImGui::GetID("##dPhase"), d.phase);
            s->SetBool(ImGui::GetID("##dLoop"), d.loop);
            s->SetBool(ImGui::GetID("##dMesh"), d.meshSpace);
            store_node("##dMask", d.maskRoot);
        }
        bool player_controls(SceneEditor& ed, entt::registry& reg, entt::entity e, AnimationPlayer& p) {
            // Anything that adds, removes, restarts or scrubs goes through the module's own entry points instead of
            // poking fields. It is chosen during the UI pass and carried out after it, because it modifies the
            // component and registry we are iterating. Plain field edits are returned as `edited`.
            enum class Do { Nothing, Play, Blend, Remove, Seek, Stop, RestartAll, Replace };
            Do todo = Do::Nothing;
            entt::entity target = entt::null;
            entt::entity replacement = entt::null;
            float phase = 0.0f;
            bool edited = false;

            const Rig* rig = reg.valid(e) ? reg.try_get<Rig>(e) : nullptr;
            const bool hierarchy = rig && rig_has_hierarchy(*rig);
            PlayDefaults defaults = load_defaults();

            const auto isActive = [&](entt::entity clip) {
                for (const auto& [_, anim] : p.animations)
                    if (anim.clip == clip)
                        return true;
                return false;
                };

            // --- problems first, so they are the first thing you see ---
            const Issues issues = validate_player(reg, p, rig);
            if (!issues.items.empty())
                show_issues(issues, "");

            // --- the whole rig ---
            std::size_t playing = 0;
            for (const auto& [_, anim] : p.animations)
                playing += anim.playing;

            label_cell("All");
            if (ImGui::Button("Pause all")) {
                for (const auto& [_, anim] : p.animations)
                    anim.playing = false;
                edited = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Resume all")) {
                for (const auto& [_, anim] : p.animations)
                    anim.playing = reg.valid(anim.clip);
                edited = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Restart all")) todo = Do::RestartAll;
            ImGui::SameLine();
            if (ImGui::Button("Stop")) todo = Do::Stop;         // back to the rest pose, nothing active
            ImGui::SameLine();
            ImGui::TextDisabled("(%zu active, %zu playing)", p.animations.size(), playing);

            // --- settings used by the next Play / Blend ---
            if (ImGui::TreeNode("New animation settings")) {
                prop_float("Speed", defaults.speed, 0.01f, -4.0f, 4.0f, "%.2fx");
                prop_float("Weight", defaults.weight, 0.01f, 0.0f, 8.0f, "%.2f");
                prop_slider("Start phase", defaults.phase, 0.0f, 1.0f, "%.2f");
                label_cell("Options");
                ImGui::Checkbox("Loop", &defaults.loop);
                ImGui::SameLine();
                ImGui::BeginDisabled(!hierarchy);
                ImGui::Checkbox("Mesh space", &defaults.meshSpace);
                ImGui::EndDisabled();
                if (rig) {
                    const std::string preview = defaults.maskRoot < rig->nodes.size() ? "only below " + node_label(*rig, defaults.maskRoot) : "none";
                    const std::size_t picked = node_combo(*rig, "Mask", preview.c_str(), true);
                    if (picked != kNone)
                        defaults.maskRoot = picked;
                    if (defaults.maskRoot != kNone) {
                        label_cell("Mask reset");
                        if (ImGui::Button("No mask"))
                            defaults.maskRoot = kNone;
                    }
                }
                ImGui::TreePop();
            }
            save_defaults(defaults);

            const auto makeDesc = [&] {
                AnimationPlayDesc desc;
                desc.speed = defaults.speed;
                desc.weight = defaults.weight;
                desc.phase = defaults.phase;
                desc.loop = defaults.loop;
                desc.meshSpaceRotation = defaults.meshSpace;
                if (rig && defaults.maskRoot < rig->names.size() && !rig->names[defaults.maskRoot].empty())
                    desc.boneWeights = animationMask(reg, e, std::string_view(rig->names[defaults.maskRoot]), 1.0f, 0.0f);
                return desc;
                };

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
            std::size_t animIndex = 0;
            for (const auto& [_, anim] : p.animations) {
                const std::size_t i = animIndex++;
                const AnimationClip* clip = clip_of(reg, anim.clip);
                const bool canScrub = clip && clip->duration > 0.0f;

                const char* state = anim.playing ? "" : (animationFinished(reg, e, anim.clip) ? "  (finished)" : "  (paused)");
                char weightText[32];
                std::snprintf(weightText, sizeof weightText, "  w %.2f", anim.weight);
                const std::string header = std::string(i == 0 ? "primary: " : "") + clip_name(clip) + weightText + state
                    + (anim.meshSpaceRotation ? "  [mesh]" : "") + "###animation";

                ImGui::PushID(static_cast<int>(entt::to_integral(anim.clip)));
                if (ImGui::TreeNodeEx(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
                    if (const entt::entity c = clip_combo(reg, "Clip", clip_name(clip), anim.clip,
                        [&](entt::entity other) { return other != anim.clip && isActive(other); });
                        c != entt::null) {
                        // The map is keyed by clip, so swapping the clip means re-inserting under the new key.
                        todo = Do::Replace;
                        target = anim.clip;
                        replacement = c;
                    }
                    entity_link(ed, reg, "Clip entity", anim.clip);

                    // Transport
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

                    // Frame / key stepping. Disabled while playing: stepping a moving animation means nothing.
                    float previousKey = 0.0f, nextKey = 0.0f;
                    const bool hasPrevious = clip && neighbour_key(*clip, anim.time, false, previousKey);
                    const bool hasNext = clip && neighbour_key(*clip, anim.time, true, nextKey);
                    const auto seekTo = [&](float seconds) {
                        if (!canScrub) return;
                        todo = Do::Seek;
                        target = anim.clip;
                        phase = seconds / clip->duration;
                        };
                    label_cell("Step");
                    ImGui::BeginDisabled(anim.playing || !canScrub);
                    ImGui::BeginDisabled(!hasPrevious);
                    if (ImGui::Button("|<")) seekTo(previousKey);
                    ImGui::EndDisabled();
                    tip("previous key");
                    ImGui::SameLine();
                    if (ImGui::Button("<")) seekTo(anim.time - kStepSeconds);
                    tip("back one frame (1/30 s)");
                    ImGui::SameLine();
                    if (ImGui::Button(">")) seekTo(anim.time + kStepSeconds);
                    tip("forward one frame (1/30 s)");
                    ImGui::SameLine();
                    ImGui::BeginDisabled(!hasNext);
                    if (ImGui::Button(">|")) seekTo(nextKey);
                    ImGui::EndDisabled();
                    tip("next key");
                    ImGui::EndDisabled();

                    // Speed, with presets. Negative speed plays backwards.
                    edited |= prop_float("Speed", anim.speed, 0.01f, -4.0f, 4.0f, "%.2fx");
                    label_cell("Presets");
                    const float presets[] = { -1.0f, 0.25f, 0.5f, 1.0f, 2.0f };
                    for (std::size_t k = 0; k < std::size(presets); ++k) {
                        char text[16];
                        std::snprintf(text, sizeof text, "%gx", presets[k]);
                        if (ImGui::Button(text)) {
                            anim.speed = presets[k];
                            edited = true;
                        }
                        if (k + 1 < std::size(presets)) ImGui::SameLine();
                    }

                    // Timeline and time. Scrubbing seeks, so the blended pose is applied even while nothing is playing.
                    if (canScrub) {
                        label_cell("Timeline");
                        const Scrub scrub = key_timeline("##timeline", *clip, anim.time, true);
                        if (scrub.active) {
                            todo = Do::Seek;
                            target = anim.clip;
                            phase = scrub.time / clip->duration;
                        }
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
                    ImGui::BeginDisabled(!hierarchy);
                    edited |= ImGui::Checkbox("Mesh space", &anim.meshSpaceRotation);
                    ImGui::EndDisabled();
                    tip(hierarchy
                        ? "Keep this animation's own orientation relative to the rig's top-level node,\ninstead of inheriting what other animations do to the parents.\nSet it on the masked-in upper body, not on the lower body."
                        : "The rig has no hierarchy (see the Rig inspector), so mesh-space blending is unavailable.");

                    if (rig) {
                        if (anim.boneWeights.empty()) {
                            prop_value("Mask", "%s", "none (every node at 1)");
                        }
                        else {
                            std::size_t on = 0;
                            for (const float x : anim.boneWeights)
                                on += x > 0.0f;
                            prop_value("Mask", "%zu of %zu nodes", on, rig->nodes.size());
                        }
                        label_cell("Mask editor");
                        if (ImGui::Button("Edit mask in skeleton viewer")) {
                            AnimationWindow& win = animation_window_open(ed.animation, e, TabMask);
                            win.animation = i;
                        }
                    }
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }

            // --- how the animations combine on a chosen node ---
            if (rig && !p.animations.empty() && ImGui::TreeNode("Blend inspector")) {
                std::size_t node = stored_node("##blendNode");
                const std::string preview = node < rig->nodes.size() ? node_label(*rig, node) : "pick a node...";
                const std::size_t picked = node_combo(*rig, "Node", preview.c_str(), false);
                if (picked != kNone) {
                    node = picked;
                    store_node("##blendNode", node);
                }
                if (node < rig->nodes.size()) blend_table(reg, p, node);
                else                          ImGui::TextDisabled("pick a node to see how the active animations blend on it");
                ImGui::TreePop();
            }

            switch (todo) {
            case Do::Play:       animationPlay(reg, e, target, makeDesc());   return false;  // these wrote the component;
            case Do::Blend:      animationBlend(reg, e, target, makeDesc());  return false;  // don't overwrite it with our copy
            case Do::Remove:     animationRemove(reg, e, target);             return false;
            case Do::Seek:       animationSeek(reg, e, phase, target);        return false;
            case Do::Stop:       animationStop(reg, e);                       return false;
            case Do::RestartAll: {
                std::vector<entt::entity> clips;
                for (const auto& [_, anim] : p.animations)
                    clips.push_back(anim.clip);
                for (const entt::entity clip : clips)
                    animationSeek(reg, e, 0.0f, clip);
                return false;
            }
            case Do::Replace: {
                const auto it = p.animations.find(target);
                if (it == p.animations.end()) return false;
                ActiveAnimation moved = it->second;
                p.animations.erase(it);
                moved.clip = replacement;
                moved.time = 0.0f;
                p.animations.insert_or_assign(replacement, std::move(moved));
                return true;   // we wrote the component ourselves, so patch it
            }
            case Do::Nothing: break;
            }
            return edited;
        }

    } // namespace

    // ====================================================================================================
    // AnimationPlayer
    // ====================================================================================================


    // ====================================================================================================
    // Rig
    // ====================================================================================================

    namespace {

        void rig_node_tree(const entt::registry& reg, const Rig& rig, const RigTree& tree, std::size_t i, int depth, std::size_t& selected) {
            const std::string label = node_label(rig, i) + (differs_from_rest(reg, rig, i) ? "  *" : "");
            const bool leaf = tree.children[i].empty();

            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick;
            if (depth < 2)      flags |= ImGuiTreeNodeFlags_DefaultOpen;
            if (i == selected)  flags |= ImGuiTreeNodeFlags_Selected;
            if (leaf)           flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;

            ImGui::PushID(static_cast<int>(i));
            const bool open = ImGui::TreeNodeEx(label.c_str(), flags);
            if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
                selected = i;
            if (open && !leaf) {
                for (const std::size_t child : tree.children[i])
                    rig_node_tree(reg, rig, tree, child, depth + 1, selected);
                ImGui::TreePop();
            }
            ImGui::PopID();
        }

    } // namespace

    // ====================================================================================================
    // SkinPalette
    // ====================================================================================================

    void skin_palette_body(SceneEditor& ed, const entt::registry& reg, entt::entity, const SkinPalette& skin) {
        entity_link(ed, reg, "Rig", skin.rig);
        const Rig* rig = reg.valid(skin.rig) ? reg.try_get<Rig>(skin.rig) : nullptr;
        const std::size_t count = skin.matrices.size();

        prop_value("Matrices", "%zu", count);
        if (rig)
            prop_value("Rig joints", "%zu", rig->joints.size());

        label_cell("Uniform usage");
        char overlay[32];
        std::snprintf(overlay, sizeof overlay, "%zu / %zu", count, kShaderJointLimit);
        ImGui::ProgressBar(std::min(1.0f, static_cast<float>(count) / static_cast<float>(kShaderJointLimit)), ImVec2(-FLT_MIN, 0.0f), overlay);

        Issues issues;
        if (!reg.valid(skin.rig))  issues.add("the rig entity is invalid: the palette is not updated");
        else if (!rig)             issues.add("the rig entity has no Rig component: the palette is not updated");
        if (count > kShaderJointLimit)
            issues.add("exceeds the shader's %zu-joint uniform array", kShaderJointLimit);
        if (rig && rig->joints.size() != count)
            issues.add("palette has %zu matrices for the rig's %zu joints", count, rig->joints.size());
        if (rig) {
            std::size_t badNode = 0, deadNode = 0;
            for (const RigJoint& joint : rig->joints) {
                if (joint.node >= rig->nodes.size())      ++badNode;
                else if (!reg.valid(rig->nodes[joint.node])) ++deadNode;
            }
            if (badNode) issues.add("%zu joints point at a node outside the rig", badNode);
            if (deadNode) issues.add("%zu joints point at a node entity that no longer exists", deadNode);
        }
        std::size_t nonFinite = 0, collapsed = 0;
        for (const glm::mat4& m : skin.matrices) {
            const float* f = &m[0][0];
            bool finite = true;
            for (int k = 0; k < 16; ++k)
                finite = finite && std::isfinite(f[k]);
            if (!finite)                                       ++nonFinite;
            else if (std::abs(glm::determinant(m)) < 1e-9f)   ++collapsed;
        }
        if (nonFinite) issues.add("%zu matrices contain NaN or infinity: the mesh will vanish or explode", nonFinite);
        if (collapsed) issues.add("%zu matrices are collapsed (zero determinant)", collapsed);
        show_issues(issues, "palette is consistent");

        if (count > 0 && ImGui::TreeNode("Matrices")) {
            if (ImGui::BeginTable("##palette", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("Joint");
                ImGui::TableSetupColumn("Translation");
                ImGui::TableSetupColumn("Axis scale");
                ImGui::TableHeadersRow();
                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(count));
                while (clipper.Step()) {
                    for (int j = clipper.DisplayStart; j < clipper.DisplayEnd; ++j) {
                        const glm::mat4& m = skin.matrices[static_cast<std::size_t>(j)];
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        if (rig && static_cast<std::size_t>(j) < rig->joints.size())
                            ImGui::TextUnformatted(node_label(*rig, rig->joints[static_cast<std::size_t>(j)].node).c_str());
                        else
                            ImGui::Text("[%d]", j);
                        ImGui::TableNextColumn();
                        ImGui::Text("%.3f  %.3f  %.3f", m[3].x, m[3].y, m[3].z);
                        ImGui::TableNextColumn();
                        ImGui::Text("%.3f  %.3f  %.3f", glm::length(glm::vec3(m[0])), glm::length(glm::vec3(m[1])), glm::length(glm::vec3(m[2])));
                    }
                }
                ImGui::EndTable();
            }
            ImGui::TreePop();
        }
    }

    // ====================================================================================================
    // AnimationClip
    // ====================================================================================================

    void clip_body(SceneEditor& ed, const entt::registry& reg, entt::entity clipEntity, const AnimationClip& clip) {
        prop_value("Name", "%s", clip.name.c_str());
        prop_value("Duration", "%.3f s", clip.duration);
        prop_value("Channels", "%zu", clip.channels.size());

        // Keys are sorted, so the first and last of every track bound the clip's keyed range.
        std::size_t keys[3] = { 0, 0, 0 };
        float firstKey = 0.0f, lastKey = 0.0f, finestSpacing = FLT_MAX;
        bool any = false;
        for (const AnimationChannel& ch : clip.channels)
            for_each_track(ch, [&](int lane, const std::vector<float>& times) {
            keys[lane] += times.size();
            if (times.empty())
                return;
            firstKey = any ? std::min(firstKey, times.front()) : times.front();
            lastKey = any ? std::max(lastKey, times.back()) : times.back();
            any = true;
            for (std::size_t k = 1; k < times.size(); ++k) {
                const float gap = times[k] - times[k - 1];
                if (gap > 1e-6f) finestSpacing = std::min(finestSpacing, gap);
            }
                });
        prop_value("Keys", "position %zu   rotation %zu   scale %zu", keys[0], keys[1], keys[2]);
        if (any) {
            prop_value("Key range", "%.3f - %.3f s", firstKey, lastKey);
            if (finestSpacing < FLT_MAX)
                prop_value("Finest key spacing", "%.4f s (about %.1f fps)", finestSpacing, 1.0f / finestSpacing);
        }

        // Who plays this clip. The first such rig also supplies node names for the tables below.
        const Rig* namingRig = nullptr;
        std::size_t users = 0;
        for (const auto [entity, rig, player] : reg.view<const Rig, const AnimationPlayer>().each()) {
            const bool plays = std::any_of(player.animations.begin(), player.animations.end(),
                [&](const auto& entry) { return entry.second.clip == clipEntity; });
            if (!plays)
                continue;
            if (!namingRig) namingRig = &rig;
            ImGui::PushID(static_cast<int>(entt::to_integral(entity)));
            entity_link(ed, reg, "Played by", entity);
            ImGui::PopID();
            ++users;
        }
        if (users == 0)
            prop_value("Played by", "%s", "no rig right now");

        label_cell("Keys");
        key_timeline("##clipTimeline", clip, -1.0f, false);

        // Walks every key of the clip, so it is only paid for while this section is open.
        if (ImGui::TreeNodeEx("Diagnostics", ImGuiTreeNodeFlags_DefaultOpen)) {
            show_issues(validate_clip(clip, namingRig), "no problems found");
            ImGui::TreePop();
        }

        if (ImGui::TreeNode("Channels")) {
            static ImGuiTextFilter filter;
            filter.Draw("##channelFilter", -FLT_MIN);

            std::vector<std::size_t> shown;
            for (std::size_t c = 0; c < clip.channels.size(); ++c)
                if (filter.PassFilter(channel_label(namingRig, clip.channels[c].node).c_str()))
                    shown.push_back(c);

            if (ImGui::BeginTable("##channels", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("Node");
                ImGui::TableSetupColumn("Position");
                ImGui::TableSetupColumn("Rotation");
                ImGui::TableSetupColumn("Scale");
                ImGui::TableSetupColumn("Key range");
                ImGui::TableHeadersRow();
                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(shown.size()));
                while (clipper.Step()) {
                    for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                        const AnimationChannel& ch = clip.channels[shown[static_cast<std::size_t>(row)]];
                        float lo = FLT_MAX, hi = -FLT_MAX;
                        for_each_track(ch, [&](int, const std::vector<float>& times) {
                            if (times.empty()) return;
                            lo = std::min(lo, times.front());
                            hi = std::max(hi, times.back());
                            });
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(channel_label(namingRig, ch.node).c_str());
                        ImGui::TableNextColumn();
                        ImGui::Text("%zu", ch.position.times.size());
                        ImGui::TableNextColumn();
                        ImGui::Text("%zu", ch.rotation.times.size());
                        ImGui::TableNextColumn();
                        ImGui::Text("%zu", ch.scale.times.size());
                        ImGui::TableNextColumn();
                        if (lo <= hi) ImGui::Text("%.3f - %.3f", lo, hi);
                        else          ImGui::TextDisabled("-");
                    }
                }
                ImGui::EndTable();
            }
            ImGui::TreePop();
        }
    }

}
namespace roj::scene_ui {

    namespace {

        constexpr float kFovDegrees = 40.0f;
        constexpr float kPickRadius = 12.0f;   // pixels

        // ------------------------------------------------------------------------------------------------
        // Rig space: where every bone is, relative to the rig's own top-level nodes
        // ------------------------------------------------------------------------------------------------

        std::size_t parent_of(const Rig& rig, std::size_t i) {
            if (!rig_has_hierarchy(rig)) return kNone;
            const std::size_t parent = static_cast<std::size_t>(rig.parents[i]);
            return parent < rig.nodes.size() && parent != i ? parent : kNone;
        }

        // Matrices come from the live Transforms (the rest pose stands in for a node whose entity is gone).
        // Parents come first in a valid rig, so one forward pass is enough.
        std::vector<glm::mat4> rig_space_pose(const entt::registry& reg, const Rig& rig) {
            const std::size_t n = rig.nodes.size();
            std::vector<glm::mat4> out(n, glm::mat4(1.0f));
            for (std::size_t i = 0; i < n; ++i) {
                glm::vec3 position(0.0f), scale(1.0f);
                glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
                const Transform* t = reg.valid(rig.nodes[i]) ? reg.try_get<Transform>(rig.nodes[i]) : nullptr;
                if (t) {
                    position = t->position;
                    rotation = t->rotation;
                    scale = t->scale;
                }
                else if (i < rig.rest.size()) {
                    position = rig.rest[i].position;
                    rotation = rig.rest[i].rotation;
                    scale = rig.rest[i].scale;
                }
                const glm::mat4 local = glm::translate(glm::mat4(1.0f), position) * glm::mat4_cast(rotation) * glm::scale(glm::mat4(1.0f), scale);
                const std::size_t parent = parent_of(rig, i);
                out[i] = parent < i ? out[parent] * local : local;
            }
            return out;
        }

        // Centres the orbit camera on the skeleton and backs off until its bounding sphere fits the field of view.
        void frame_skeleton(AnimationWindow& w, const std::vector<glm::mat4>& pose) {
            glm::vec3 lo(FLT_MAX), hi(-FLT_MAX);
            bool any = false;
            for (const glm::mat4& m : pose) {
                const glm::vec3 p(m[3]);
                if (!std::isfinite(p.x + p.y + p.z)) continue;
                lo = glm::min(lo, p);
                hi = glm::max(hi, p);
                any = true;
            }
            if (!any) return;
            w.center = (lo + hi) * 0.5f;
            const float radius = std::max(0.5f * glm::length(hi - lo), 1e-3f);
            w.distance = radius / std::sin(glm::radians(kFovDegrees) * 0.5f) * 1.15f;
        }

        void mark_subtree(const RigTree& tree, std::size_t node, std::vector<char>& marks) {
            if (marks[node]) return;
            marks[node] = 1;
            for (const std::size_t child : tree.children[node])
                mark_subtree(tree, child, marks);
        }

        float distance_to_segment(ImVec2 p, ImVec2 a, ImVec2 b) {
            const ImVec2 ab(b.x - a.x, b.y - a.y);
            const float length2 = ab.x * ab.x + ab.y * ab.y;
            float t = length2 > 0.0f ? ((p.x - a.x) * ab.x + (p.y - a.y) * ab.y) / length2 : 0.0f;
            t = std::clamp(t, 0.0f, 1.0f);
            const float dx = p.x - (a.x + ab.x * t), dy = p.y - (a.y + ab.y * t);
            return std::sqrt(dx * dx + dy * dy);
        }

        ImU32 blend_color(ImU32 a, ImU32 b, float t) {
            const auto channel = [&](int shift) {
                const float x = static_cast<float>((a >> shift) & 0xFF);
                const float y = static_cast<float>((b >> shift) & 0xFF);
                return static_cast<ImU32>(x + (y - x) * t + 0.5f) << shift;
                };
            return channel(IM_COL32_R_SHIFT) | channel(IM_COL32_G_SHIFT) | channel(IM_COL32_B_SHIFT) | channel(IM_COL32_A_SHIFT);
        }

        // A button that continues the current line when it fits and wraps to the next one when it doesn't.
        bool flow_button(const char* label, bool& first) {
            const float needed = ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f;
            if (!first) {
                ImGui::SameLine();
                if (ImGui::GetContentRegionAvail().x < needed)
                    ImGui::NewLine();
            }
            first = false;
            return ImGui::Button(label);
        }

        // ------------------------------------------------------------------------------------------------
        // What the bones are coloured by
        // ------------------------------------------------------------------------------------------------

        struct Heat {
            std::vector<float> value;                 // per node; 0..1 is the colour range (may exceed 1)
            ImU32 cold = IM_COL32(70, 70, 80, 255);
            ImU32 hot = IM_COL32(110, 220, 110, 255);
            const char* what = "mask";
            float unitScale = 1.0f;                   // value * unitScale is what the tooltip shows
            const char* unit = "";
        };

        // Each animation's share of the rotation on every node: weight * mask, normalised over the animations
        // that drive the node. Same arithmetic as blend_table().
        std::vector<float> rotation_shares(const entt::registry& reg, const AnimationPlayer& player, std::size_t selected, std::size_t count) {
            std::vector<float> own(count, 0.0f), total(count, 0.0f);
            for (std::size_t a = 0; a < player.animations.size(); ++a) {
                const ActiveAnimation& anim = *animation_at(player, a);
                const AnimationClip* clip = clip_of(reg, anim.clip);
                if (!clip || !(anim.weight > 0.0f)) continue;
                for (const AnimationChannel& ch : clip->channels) {
                    if (ch.node >= count || ch.rotation.times.empty()) continue;
                    const float weight = anim.weight * mask_of(anim.boneWeights, ch.node);
                    total[ch.node] += weight;
                    if (a == selected) own[ch.node] += weight;
                }
            }
            for (std::size_t i = 0; i < count; ++i)
                own[i] = total[i] > 0.0f ? own[i] / total[i] : 0.0f;
            return own;
        }

        Heat make_heat(SkeletonColor mode, const entt::registry& reg, const Rig& rig, const AnimationPlayer* player, std::size_t selected) {
            const std::size_t n = rig.nodes.size();
            Heat heat;
            heat.value.assign(n, 0.0f);
            const bool hasAnimation = player && selected < player->animations.size();
            switch (mode) {
            case SkeletonColor::Mask: {
                const ActiveAnimation* anim = hasAnimation ? animation_at(*player, selected) : nullptr;
                for (std::size_t i = 0; i < n; ++i)
                    heat.value[i] = anim ? std::clamp(mask_of(anim->boneWeights, i), 0.0f, 1.0f) : 1.0f;
                break;
            }
            case SkeletonColor::Share:
                heat.hot = IM_COL32(255, 170, 60, 255);
                heat.what = "rotation share";
                heat.unitScale = 100.0f;
                heat.unit = "%";
                if (hasAnimation)
                    heat.value = rotation_shares(reg, *player, selected, n);
                break;
            case SkeletonColor::Delta:
                heat.hot = IM_COL32(255, 90, 90, 255);
                heat.what = "rotation vs rest";
                heat.unitScale = 30.0f;
                heat.unit = " deg";
                for (std::size_t i = 0; i < n && i < rig.rest.size(); ++i) {
                    const Transform* t = reg.valid(rig.nodes[i]) ? reg.try_get<Transform>(rig.nodes[i]) : nullptr;
                    if (t) heat.value[i] = rotation_delta_degrees(t->rotation, rig.rest[i].rotation) / heat.unitScale;
                }
                break;
            }
            return heat;
        }

        // ------------------------------------------------------------------------------------------------
        // Mask construction
        // ------------------------------------------------------------------------------------------------

        // Finds each bone's left/right counterpart from its name ("hand_L" <-> "hand_R", "LeftArm" <-> "RightArm").
        // A heuristic over the usual conventions: a pair counts only if both names exist in the rig.
        std::vector<std::size_t> mirror_table(const Rig& rig) {
            static constexpr std::pair<std::string_view, std::string_view> kSides[] = {
                { "Left", "Right" }, { "left", "right" }, { "_L", "_R" }, { "_l", "_r" },
                { ".L", ".R" }, { ".l", ".r" }, { "L_", "R_" }, { "l_", "r_" },
            };
            const std::size_t n = rig.nodes.size();
            std::unordered_map<std::string_view, std::size_t> byName;
            for (std::size_t i = 0; i < rig.names.size(); ++i)
                if (!rig.names[i].empty()) byName.emplace(rig.names[i], i);

            std::vector<std::size_t> out(n, kNone);
            for (std::size_t i = 0; i < rig.names.size() && i < n; ++i) {
                const std::string& name = rig.names[i];
                for (const auto& [a, b] : kSides) {
                    for (const bool flip : { false, true }) {
                        const std::string_view from = flip ? b : a, to = flip ? a : b;
                        const std::size_t at = name.find(from);
                        if (at == std::string::npos) continue;
                        std::string other = name;
                        other.replace(at, from.size(), to);
                        const auto found = byName.find(std::string_view(other));
                        if (found != byName.end() && found->second != i && found->second < n) {
                            out[i] = found->second;
                            break;
                        }
                    }
                    if (out[i] != kNone) break;
                }
            }
            return out;
        }

        // The brush only ever sets a weight, so painting the same bone for many frames gives the same result.
        void paint_bone(const Rig& rig, const RigTree& tree, const std::vector<std::size_t>& mirror, bool subtree, bool symmetry,
            std::vector<float>& weights, std::size_t node, float value) {
            ensure_mask(weights, rig.nodes.size());
            const auto apply = [&](std::size_t i) {
                if (subtree) set_subtree(tree, i, weights, value);
                else         weights[i] = value;
                };
            apply(node);
            if (symmetry && node < mirror.size() && mirror[node] != kNone)
                apply(mirror[node]);
        }

        // One step of dilation (grow) or erosion (shrink) over the hierarchy. A bone is "on" when its weight is above 0.
        // Grow turns on the off bones that touch an on bone (at `value`); shrink turns off the on bones that touch an off bone.
        void step_mask(const Rig& rig, const RigTree& tree, std::vector<float>& weights, bool grow, float value) {
            const std::size_t n = rig.nodes.size();
            ensure_mask(weights, n);
            std::vector<float> next = weights;
            const auto matches = [&](std::size_t other) { return other != kNone && (weights[other] > 0.0f) == grow; };
            for (std::size_t i = 0; i < n; ++i) {
                if ((weights[i] > 0.0f) == grow) continue;   // grow only changes off bones, shrink only on bones
                bool touches = matches(parent_of(rig, i));
                for (const std::size_t child : tree.children[i])
                    touches = touches || matches(child);
                if (touches) next[i] = grow ? value : 0.0f;
            }
            weights = std::move(next);
        }

        // Weight rises linearly from 0 at `pivot` to `value` over `levels` bones below it.
        void ramp_below(const RigTree& tree, std::vector<float>& weights, std::size_t pivot, int levels, float value) {
            const float span = static_cast<float>(std::max(levels, 1));
            const auto visit = [&](auto&& self, std::size_t node, int depth) -> void {
                weights[node] = value * std::min(1.0f, static_cast<float>(depth) / span);
                for (const std::size_t child : tree.children[node])
                    self(self, child, depth + 1);
                };
            visit(visit, pivot, 0);
        }

        // Both bones of a left/right pair get the larger of the two weights.
        void symmetrize(const Rig& rig, const std::vector<std::size_t>& mirror, std::vector<float>& weights) {
            ensure_mask(weights, rig.nodes.size());
            for (std::size_t i = 0; i < mirror.size(); ++i)
                if (mirror[i] != kNone) {
                    const float larger = std::max(weights[i], weights[mirror[i]]);
                    weights[i] = weights[mirror[i]] = larger;
                }
        }

        std::size_t pair_count(const std::vector<std::size_t>& mirror) {
            return static_cast<std::size_t>(std::count_if(mirror.begin(), mirror.end(), [](std::size_t m) { return m != kNone; })) / 2;
        }

        // ------------------------------------------------------------------------------------------------
        // Skeleton viewport
        // ------------------------------------------------------------------------------------------------

        struct SkeletonInput {
            std::size_t hovered = kNone;   // bone under the mouse
            bool pressed = false;          // left button went down this frame
            bool painting = false;         // left button is held
        };

        // LMB picks/paints, RMB orbits, MMB pans, the wheel zooms. Bones are drawn far to near.
        SkeletonInput skeleton_viewport(AnimationWindow& w, const Rig& rig, const RigTree& tree,
            const std::vector<glm::mat4>& pose, const Heat& heat) {
            SkeletonInput input;
            const std::size_t n = rig.nodes.size();
            ImGuiIO& io = ImGui::GetIO();

            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const float width = std::max(ImGui::GetContentRegionAvail().x, 64.0f);
            const ImVec2 size(width, width * 0.8f);
            const ImVec2 end(origin.x + size.x, origin.y + size.y);

            ImGui::InvisibleButton("##skeleton", size,
                ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
            const bool hovered = ImGui::IsItemHovered();
            const bool active = ImGui::IsItemActive();
            input.pressed = ImGui::IsItemClicked(ImGuiMouseButton_Left);
            input.painting = active && ImGui::IsMouseDown(ImGuiMouseButton_Left);
            const bool orbiting = active && ImGui::IsMouseDown(ImGuiMouseButton_Right);
            const bool panning = active && ImGui::IsMouseDown(ImGuiMouseButton_Middle);

            // Camera. Dragging "grabs" the skeleton: the eye moves opposite to the cursor.
            if (orbiting) {
                w.yaw -= io.MouseDelta.x * 0.01f;
                w.pitch = std::clamp(w.pitch + io.MouseDelta.y * 0.01f, -1.5f, 1.5f);
            }
            if (hovered && io.MouseWheel != 0.0f)
                w.distance = std::max(1e-3f, w.distance * std::pow(0.9f, io.MouseWheel));

            const glm::vec3 dir(std::cos(w.pitch) * std::sin(w.yaw), std::sin(w.pitch), std::cos(w.pitch) * std::cos(w.yaw));
            const glm::vec3 forward = -dir;
            const glm::vec3 right = glm::normalize(glm::cross(forward, glm::vec3(0.0f, 1.0f, 0.0f)));
            const glm::vec3 up = glm::cross(right, forward);
            if (panning) {
                // World units per pixel at the orbit target, so the point under the cursor follows it.
                const float perPixel = w.distance * 2.0f * std::tan(glm::radians(kFovDegrees) * 0.5f) / size.y;
                w.center += (-right * io.MouseDelta.x + up * io.MouseDelta.y) * perPixel;
            }

            const glm::vec3 eye = w.center + dir * w.distance;
            const glm::mat4 view = glm::lookAt(eye, w.center, glm::vec3(0.0f, 1.0f, 0.0f));
            const glm::mat4 proj = glm::perspective(glm::radians(kFovDegrees), size.x / size.y, w.distance * 0.01f, w.distance * 100.0f);
            const glm::mat4 viewProj = proj * view;   // only x/y/w are used, so the depth convention doesn't matter

            const auto project = [&](const glm::vec3& p, ImVec2& out, float& depth) {
                const glm::vec4 c = viewProj * glm::vec4(p, 1.0f);
                if (!(c.w > 1e-4f)) return false;
                out = ImVec2(origin.x + (c.x / c.w * 0.5f + 0.5f) * size.x, origin.y + (0.5f - c.y / c.w * 0.5f) * size.y);
                depth = c.w;
                return true;
                };

            std::vector<ImVec2> screen(n);
            std::vector<float> depth(n, 0.0f);
            std::vector<char> visible(n, 0), skinned(n, 0);
            std::vector<std::size_t> order;
            for (std::size_t i = 0; i < n; ++i)
                if ((visible[i] = project(glm::vec3(pose[i][3]), screen[i], depth[i])))
                    order.push_back(i);
            std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return depth[a] > depth[b]; });
            for (const RigJoint& joint : rig.joints)
                if (joint.node < n) skinned[joint.node] = 1;

            // Picking: a bone is the segment parent -> bone. The small pull toward the bone's own joint only breaks ties.
            if (hovered && !orbiting && !panning) {
                float best = kPickRadius;
                for (std::size_t i = 0; i < n; ++i) {
                    if (!visible[i]) continue;
                    const std::size_t parent = parent_of(rig, i);
                    const float toJoint = std::hypot(io.MousePos.x - screen[i].x, io.MousePos.y - screen[i].y);
                    const float toBone = parent != kNone && visible[parent] ? distance_to_segment(io.MousePos, screen[parent], screen[i]) : toJoint;
                    if (toBone + 0.02f * toJoint < best) {
                        best = toBone + 0.02f * toJoint;
                        input.hovered = i;
                    }
                }
            }

            // With Shift (or the Subtree option) a click affects the whole subtree, so show which bones those are.
            std::vector<char> preview;
            if (input.hovered != kNone && (io.KeyShift || (w.tool == SkeletonTool::Paint && w.subtree))) {
                preview.assign(n, 0);
                mark_subtree(tree, input.hovered, preview);
            }

            ImDrawList* draw = ImGui::GetWindowDrawList();
            draw->AddRectFilled(origin, end, IM_COL32(20, 20, 24, 255), 3.0f);
            draw->PushClipRect(origin, end, true);

            {   // the rig's origin axes
                ImVec2 o, a;
                float d;
                if (project(glm::vec3(0.0f), o, d)) {
                    const ImU32 axisColor[3] = { IM_COL32(200, 70, 70, 140), IM_COL32(70, 200, 70, 140), IM_COL32(70, 70, 200, 140) };
                    for (int k = 0; k < 3; ++k) {
                        glm::vec3 axis(0.0f);
                        axis[k] = w.distance * 0.12f;
                        if (project(axis, a, d)) draw->AddLine(o, a, axisColor[k], 1.5f);
                    }
                }
            }

            const auto colorOf = [&](std::size_t i) {
                return blend_color(heat.cold, heat.hot, std::clamp(heat.value[i], 0.0f, 1.0f));
                };
            for (const std::size_t i : order) {
                const std::size_t parent = parent_of(rig, i);
                if (parent != kNone && visible[parent])
                    draw->AddLine(screen[parent], screen[i], colorOf(i), 3.0f);
            }
            for (const std::size_t i : order) {
                const float radius = skinned[i] ? 4.5f : 3.0f;   // joints that skin vertices are drawn larger
                draw->AddCircleFilled(screen[i], radius, colorOf(i));
                draw->AddCircle(screen[i], radius, IM_COL32(0, 0, 0, 200));
                if (!preview.empty() && preview[i])
                    draw->AddCircle(screen[i], radius + 2.0f, IM_COL32(255, 200, 80, 220), 0, 1.5f);
            }
            if (w.node < n && visible[w.node])
                draw->AddCircle(screen[w.node], 8.0f, IM_COL32(255, 255, 255, 255), 0, 2.0f);
            if (input.hovered != kNone)
                draw->AddCircle(screen[input.hovered], 8.0f, IM_COL32(255, 220, 90, 255), 0, 2.0f);
            for (const std::size_t i : order)
                if (w.showNames || i == w.node || i == input.hovered)
                    draw->AddText(ImVec2(screen[i].x + 7.0f, screen[i].y - 7.0f), IM_COL32(230, 230, 235, 255), node_label(rig, i).c_str());
            draw->AddText(ImVec2(origin.x + 6.0f, end.y - ImGui::GetTextLineHeight() - 3.0f), IM_COL32(120, 120, 130, 255),
                "LMB pick   RMB orbit   MMB pan   wheel zoom");
            draw->PopClipRect();

            if (input.hovered != kNone)
                ImGui::SetTooltip("%s\n%s %.2f%s", node_label(rig, input.hovered).c_str(), heat.what,
                    heat.value[input.hovered] * heat.unitScale, heat.unit);
            return input;
        }

        // The left half of the window: viewport controls, the viewport and the bone list. Returns true if a mask was painted.
        bool skeleton_pane(AnimationWindow& w, const entt::registry& reg, const Rig& rig, AnimationPlayer* player) {
            bool edited = false;
            const std::size_t n = rig.nodes.size();
            const float em = ImGui::GetFontSize();
            ImGuiIO& io = ImGui::GetIO();

            const RigTree tree = build_tree(rig);
            if (w.mirror.size() != n) w.mirror = mirror_table(rig);
            if (w.node >= n) w.node = kNone;
            const bool hasAnimations = player && !player->animations.empty();
            w.animation = hasAnimations ? std::min(w.animation, player->animations.size() - 1) : 0;
            ActiveAnimation* anim = hasAnimations ? animation_at(*player, w.animation) : nullptr;

            // Which animation's mask the viewport shows and the brush edits.
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (hasAnimations) {
                char preview[96];
                std::snprintf(preview, sizeof preview, "%zu: %s", w.animation, clip_name(clip_of(reg, anim->clip)));
                if (ImGui::BeginCombo("##animation", preview)) {
                    for (std::size_t i = 0; i < player->animations.size(); ++i) {
                        char text[96];
                        std::snprintf(text, sizeof text, "%zu: %s", i, clip_name(clip_of(reg, animation_at(*player, i)->clip)));
                        ImGui::PushID(static_cast<int>(i));
                        if (ImGui::Selectable(text, i == w.animation))
                            w.animation = i;
                        ImGui::PopID();
                    }
                    ImGui::EndCombo();
                }
                tip("The animation whose mask the viewport shows and edits");
            }
            else {
                ImGui::TextDisabled("no active animations");
            }

            int color = static_cast<int>(w.colorBy);
            ImGui::SetNextItemWidth(em * 11.0f);
            if (ImGui::Combo("##color", &color, "Mask weight\0Rotation share\0Pose vs rest\0"))
                w.colorBy = static_cast<SkeletonColor>(color);
            tip("What the bones are coloured by");
            ImGui::SameLine();
            if (ImGui::Button("Frame")) w.frameNext = true;
            ImGui::SameLine();
            ImGui::Checkbox("Names", &w.showNames);

            int tool = static_cast<int>(w.tool);
            ImGui::RadioButton("Select", &tool, 0);
            ImGui::SameLine();
            ImGui::BeginDisabled(!anim);
            ImGui::RadioButton("Paint mask", &tool, 1);
            ImGui::EndDisabled();
            w.tool = anim ? static_cast<SkeletonTool>(tool) : SkeletonTool::Select;
            if (w.tool == SkeletonTool::Paint) {
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::SliderFloat("##brush", &w.brush, 0.0f, 1.0f, "brush weight %.2f");
                ImGui::Checkbox("Subtree", &w.subtree);
                tip("Paint the whole subtree of the bone under the cursor. Holding Shift does the same.\nCtrl paints weight 0.");
                ImGui::SameLine();
                const std::size_t pairs = pair_count(w.mirror);
                ImGui::BeginDisabled(pairs == 0);
                ImGui::Checkbox("Mirror L/R", &w.symmetry);
                ImGui::EndDisabled();
                tip(pairs ? "Also paint the bone's left/right counterpart" : "No left/right pairs were found in the node names");
            }

            const std::vector<glm::mat4> pose = rig_space_pose(reg, rig);
            if (w.frameNext) {
                frame_skeleton(w, pose);
                w.frameNext = false;
            }
            const Heat heat = make_heat(w.colorBy, reg, rig, player, w.animation);
            const SkeletonInput in = skeleton_viewport(w, rig, tree, pose, heat);

            if (in.pressed && in.hovered != kNone)
                w.node = in.hovered;
            if (w.tool == SkeletonTool::Paint && anim && in.painting && in.hovered != kNone) {
                paint_bone(rig, tree, w.mirror, io.KeyShift || w.subtree, w.symmetry, anim->boneWeights, in.hovered, io.KeyCtrl ? 0.0f : w.brush);
                edited = true;
            }

            ImGui::TextUnformatted(w.node < n ? node_label(rig, w.node).c_str() : "no bone selected");

            ImGui::BeginChild("##bone_list", ImVec2(0.0f, 0.0f), true);
            ImGui::TextDisabled("* = pose differs from the rest pose");
            for (const std::size_t root : tree.roots)
                rig_node_tree(reg, rig, tree, root, 0, w.node);
            ImGui::EndChild();
            return edited;
        }

        // ------------------------------------------------------------------------------------------------
        // Tabs
        // ------------------------------------------------------------------------------------------------

        bool mask_workbench(AnimationWindow& w, const entt::registry& reg, const Rig& rig, const RigTree& tree,
            AnimationPlayer& player, std::vector<SavedMask>& library) {
            if (w.animation >= player.animations.size()) {
                ImGui::TextDisabled("no animation to mask: play or blend one in first");
                return false;
            }
            const std::size_t count = rig.nodes.size();
            const float em = ImGui::GetFontSize();
            ActiveAnimation& anim = *animation_at(player, w.animation);
            std::vector<float>& weights = anim.boneWeights;
            const bool hasBone = w.node < count;
            const float brush = w.brush;
            bool edited = false;

            ImGui::Text("Mask of animation %zu: %s", w.animation, clip_name(clip_of(reg, anim.clip)));
            ImGui::TextDisabled("Paint it in the viewport (brush settings are under it) or use the tools below.");
            if (weights.empty()) {
                prop_value("Mask", "%s", "none (every node at 1)");
            }
            else {
                std::size_t on = 0, partial = 0;
                for (const float x : weights) {
                    on += x > 0.0f;
                    partial += x > 0.0f && x < 1.0f;
                }
                prop_value("Mask", "%zu of %zu nodes on, %zu partial", on, count, partial);
                if (weights.size() != count) {
                    ImGui::TextColored(kWarn, "mask has %zu entries for %zu nodes", weights.size(), count);
                    ImGui::SameLine();
                    if (ImGui::Button("Resize to rig")) {
                        weights.resize(count, 0.0f);
                        edited = true;
                    }
                }
            }

            // --- from the selected bone ---
            ImGui::SeparatorText("From the selected bone");
            ImGui::BeginDisabled(!hasBone);
            bool first = true;
            if (flow_button("Only this subtree", first)) {
                weights.assign(count, 0.0f);
                set_subtree(tree, w.node, weights, brush);
                edited = true;
            }
            tip("Everything off, then this bone and everything below it at the brush weight");
            if (flow_button("All except this subtree", first)) {
                weights.assign(count, brush);
                set_subtree(tree, w.node, weights, 0.0f);
                edited = true;
            }
            if (flow_button("Add subtree", first)) {
                ensure_mask(weights, count);
                set_subtree(tree, w.node, weights, brush);
                edited = true;
            }
            tip("This bone and everything below it at the brush weight; the rest is untouched");
            if (flow_button("Remove subtree", first)) {
                ensure_mask(weights, count);
                set_subtree(tree, w.node, weights, 0.0f);
                edited = true;
            }
            ImGui::SetNextItemWidth(em * 6.5f);
            ImGui::DragInt("##ramp", &w.rampBones, 0.1f, 1, 32, "%d bones");
            ImGui::SameLine();
            if (ImGui::Button("Ramp below")) {
                ensure_mask(weights, count);
                ramp_below(tree, weights, w.node, w.rampBones, brush);
                edited = true;
            }
            tip("Weight rises from 0 at the selected bone to the brush weight this many bones further down.\n"
                "Use it to fade an upper-body layer in over the spine instead of cutting at one bone.");
            ImGui::EndDisabled();

            // --- whole mask ---
            ImGui::SeparatorText("Whole mask");
            first = true;
            if (flow_button("All on", first)) { weights.assign(count, 1.0f); edited = true; }
            if (flow_button("All off", first)) { weights.assign(count, 0.0f); edited = true; }
            if (flow_button("Invert", first)) {
                ensure_mask(weights, count);
                for (float& x : weights)
                    x = 1.0f - std::clamp(x, 0.0f, 1.0f);
                edited = true;
            }
            tip("1 - weight, so a mask and its inverse add up to 1 on every bone");
            if (flow_button("Grow", first)) { step_mask(rig, tree, weights, true, brush); edited = true; }
            tip("Every off bone next to an on bone turns on at the brush weight");
            if (flow_button("Shrink", first)) { step_mask(rig, tree, weights, false, brush); edited = true; }
            tip("Every on bone next to an off bone turns off");
            const std::size_t pairs = pair_count(w.mirror);
            ImGui::BeginDisabled(pairs == 0);
            if (flow_button("Symmetrize", first)) { symmetrize(rig, w.mirror, weights); edited = true; }
            ImGui::EndDisabled();
            tip(pairs ? "Both bones of every left/right pair take the larger of their two weights" : "No left/right pairs were found in the node names");
            if (!weights.empty() && flow_button("Clear mask", first)) { weights.clear(); edited = true; }
            tip("No mask: every node at 1");

            // --- from another animation ---
            if (player.animations.size() > 1) {
                ImGui::SeparatorText("From another animation");
                if (w.copyFrom >= player.animations.size() || w.copyFrom == w.animation)
                    w.copyFrom = (w.animation + 1) % player.animations.size();
                char preview[96];
                std::snprintf(preview, sizeof preview, "%zu: %s", w.copyFrom, clip_name(clip_of(reg, animation_at(player, w.copyFrom)->clip)));
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::BeginCombo("##copyFrom", preview)) {
                    for (std::size_t i = 0; i < player.animations.size(); ++i) {
                        if (i == w.animation) continue;
                        char text[96];
                        std::snprintf(text, sizeof text, "%zu: %s", i, clip_name(clip_of(reg, animation_at(player, i)->clip)));
                        ImGui::PushID(static_cast<int>(i));
                        if (ImGui::Selectable(text, i == w.copyFrom))
                            w.copyFrom = i;
                        ImGui::PopID();
                    }
                    ImGui::EndCombo();
                }
                first = true;
                if (flow_button("Copy mask", first)) {
                    weights = animation_at(player, w.copyFrom)->boneWeights;
                    edited = true;
                }
                if (flow_button("Copy inverted", first)) {
                    const std::vector<float> source = animation_at(player, w.copyFrom)->boneWeights;
                    weights.resize(count);
                    for (std::size_t i = 0; i < count; ++i)
                        weights[i] = 1.0f - std::clamp(mask_of(source, i), 0.0f, 1.0f);
                    edited = true;
                }
                tip("The complement: for the lower body, invert the upper body's mask");
            }

            // --- saved masks ---
            ImGui::SeparatorText("Saved masks");
            ImGui::SetNextItemWidth(em * 12.0f);
            ImGui::InputTextWithHint("##maskName", "name", w.saveName, sizeof w.saveName);
            ImGui::SameLine();
            ImGui::BeginDisabled(w.saveName[0] == '\0' || weights.empty());
            if (ImGui::Button("Save current")) {
                SavedMask saved{ w.saveName, weights };
                saved.weights.resize(count, 0.0f);
                const auto same = std::find_if(library.begin(), library.end(), [&](const SavedMask& m) { return m.name == saved.name; });
                if (same != library.end()) *same = std::move(saved);
                else                       library.push_back(std::move(saved));
                w.saveName[0] = '\0';
            }
            ImGui::EndDisabled();
            std::size_t remove = kNone;
            for (std::size_t k = 0; k < library.size(); ++k) {
                const SavedMask& saved = library[k];
                if (saved.weights.size() != count) continue;   // made for a different rig
                ImGui::PushID(static_cast<int>(k));
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(saved.name.c_str());
                ImGui::SameLine();
                if (ImGui::Button("Apply")) {
                    weights = saved.weights;
                    edited = true;
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("Delete")) remove = k;
                ImGui::PopID();
            }
            if (remove != kNone)
                library.erase(library.begin() + static_cast<std::ptrdiff_t>(remove));
            ImGui::TextDisabled("Saved masks last for this editor session and fit rigs with the same node count.");

            // --- per-bone weights ---
            if (ImGui::TreeNode("Per-bone weights")) {
                ImGui::TextDisabled("Shift-click or shift-drag applies a change to the whole subtree.");
                for (const std::size_t root : tree.roots)
                    edited |= mask_node(rig, tree, weights, root);
                ImGui::TreePop();
            }
            return edited;
        }

        bool bone_tab(SceneEditor& ed, const entt::registry& reg, const Rig& rig, AnimationPlayer* player, const AnimationWindow& w) {
            bool edited = false;
            if (w.node >= rig.nodes.size()) {
                ImGui::TextDisabled("select a bone in the viewport or in the list");
                return false;
            }
            ImGui::TextUnformatted(node_label(rig, w.node).c_str());
            if (player && w.animation < player->animations.size()) {
                ActiveAnimation& anim = *animation_at(*player, w.animation);
                float weight = mask_of(anim.boneWeights, w.node);
                if (prop_float("Mask weight", weight, 0.01f, 0.0f, 1.0f, "%.2f")) {
                    ensure_mask(anim.boneWeights, rig.nodes.size());
                    anim.boneWeights[w.node] = weight;
                    edited = true;
                }
            }
            node_inspector(ed, reg, rig, player, w.node);
            return edited;
        }

        void rig_tab(SceneEditor& ed, const entt::registry& reg, const Rig& rig, const AnimationWindow& w) {
            prop_value("Nodes", "%zu", rig.nodes.size());
            prop_value("Joints", "%zu", rig.joints.size());
            prop_value("Mirror pairs", "%zu  (from node names)", pair_count(w.mirror));
            show_issues(validate_rig(reg, rig), "rig is consistent");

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

        // ------------------------------------------------------------------------------------------------
        // The window
        // ------------------------------------------------------------------------------------------------

        void animation_window(SceneEditor& ed, entt::registry& reg, AnimationWindow& w, std::vector<SavedMask>& library) {
            const entt::entity e = w.entity;
            const unsigned id = static_cast<unsigned>(entt::to_integral(e));
            const float em = ImGui::GetFontSize();

            char title[64];
            std::snprintf(title, sizeof title, "Animation - entity %u###animation_window_%u", id, id);   // use your editor's entity label here
            ImGui::SetNextWindowSize(ImVec2(em * 62.0f, em * 42.0f), ImGuiCond_FirstUseEver);
            if (w.focus) {
                ImGui::SetNextWindowFocus();
                w.focus = false;
            }
            if (!ImGui::Begin(title, &w.open)) {
                ImGui::End();
                return;
            }

            const Rig* rig = reg.try_get<Rig>(e);
            AnimationPlayer* player = reg.try_get<AnimationPlayer>(e);
            const bool hasRig = rig && !rig->nodes.empty();
            bool edited = false;

            ImGui::BeginChild("##skeleton_pane", ImVec2(em * 24.0f, 0.0f), true);
            if (hasRig) edited |= skeleton_pane(w, reg, *rig, player);
            else        ImGui::TextDisabled(rig ? "the rig has no nodes" : "this entity has no Rig");
            ImGui::EndChild();

            ImGui::SameLine();
            ImGui::BeginChild("##detail_pane");
            if (ImGui::BeginTabBar("##animation_tabs")) {
                const auto tab = [&](const char* label, int which) {
                    return ImGui::BeginTabItem(label, nullptr, w.requestTab == which ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None);
                    };

                if (tab("Playback", TabPlayback)) {
                    if (player) edited |= player_controls(ed, reg, e, *player);
                    else        ImGui::TextDisabled("this entity has no AnimationPlayer");
                    ImGui::EndTabItem();
                }
                if (tab("Mask", TabMask)) {
                    if (hasRig && player) edited |= mask_workbench(w, reg, *rig, build_tree(*rig), *player, library);
                    else                  ImGui::TextDisabled("masks need a Rig and an AnimationPlayer on this entity");
                    ImGui::EndTabItem();
                }
                if (tab("Bone", TabBone)) {
                    if (hasRig) edited |= bone_tab(ed, reg, *rig, player, w);
                    else        ImGui::TextDisabled("this entity has no Rig");
                    ImGui::EndTabItem();
                }
                if (tab("Clips", TabClips)) {
                    if (!clip_of(reg, w.clip) && player && w.animation < player->animations.size())
                        w.clip = animation_at(*player, w.animation)->clip;
                    const entt::entity picked = clip_combo(reg, "Clip", clip_name(clip_of(reg, w.clip)), w.clip, [](entt::entity) { return false; });
                    if (picked != entt::null) w.clip = picked;
                    if (const AnimationClip* clip = clip_of(reg, w.clip))
                        clip_body(ed, reg, w.clip, *clip);
                    ImGui::EndTabItem();
                }
                if (tab("Rig", TabRig)) {
                    if (rig) rig_tab(ed, reg, *rig, w);
                    else     ImGui::TextDisabled("this entity has no Rig");
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
                w.requestTab = -1;
            }
            ImGui::EndChild();
            ImGui::End();

            if (edited && player)
                reg.patch<AnimationPlayer>(e);   // same notification your inspector sends for an edited component
        }

    } // namespace

    // Call once per frame, after the hierarchy/inspector. Windows of destroyed entities close themselves.
    void animation_windows(SceneEditor& ed, entt::registry& reg) {
        AnimationEditorState& state = ed.animation;
        for (std::size_t k = 0; k < state.windows.size(); ++k) {
            AnimationWindow& w = state.windows[k];
            if (!reg.valid(w.entity)) {
                w.open = false;
                continue;
            }
            animation_window(ed, reg, w, state.masks);
        }
        state.windows.erase(std::remove_if(state.windows.begin(), state.windows.end(),
            [](const AnimationWindow& w) { return !w.open; }), state.windows.end());
    }

    // ----- inspector summaries: details live in the window -----

    bool animation_player_body(SceneEditor& ed, entt::registry& reg, entt::entity e, AnimationPlayer& p) {
        const Rig* rig = reg.valid(e) ? reg.try_get<Rig>(e) : nullptr;
        bool edited = false;

        std::size_t playing = 0;
        for (const auto& [_, anim] : p.animations)
            playing += anim.playing;
        prop_value("Animations", "%zu active, %zu playing", p.animations.size(), playing);
        for (std::size_t i = 0; i < p.animations.size(); ++i) {
            const ActiveAnimation& anim = *animation_at(p, i);
            prop_value(i == 0 ? "Primary" : "Blended", "%s  w %.2f", clip_name(clip_of(reg, anim.clip)), anim.weight);
        }

        const Issues issues = validate_player(reg, p, rig);
        if (!issues.items.empty())
            ImGui::TextColored(kWarn, "! %zu problems (see the window)", issues.items.size());

        label_cell("All");
        if (ImGui::Button("Pause all")) {
            for (const auto& [_, anim] : p.animations)
                anim.playing = false;
            edited = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Resume all")) {
            for (const auto& [_, anim] : p.animations)
                anim.playing = reg.valid(anim.clip);
            edited = true;
        }

        label_cell("Editor");
        if (ImGui::Button("Open animation editor"))
            animation_window_open(ed.animation, e, TabPlayback);
        return edited;
    }

    void rig_body(SceneEditor& ed, const entt::registry& reg, entt::entity e, const Rig& rig) {
        prop_value("Nodes", "%zu", rig.nodes.size());
        prop_value("Joints", "%zu", rig.joints.size());
        show_issues(validate_rig(reg, rig), "rig is consistent");
        label_cell("Skeleton");
        if (ImGui::Button("Open skeleton viewer"))
            animation_window_open(ed.animation, e, TabBone);
    }

}