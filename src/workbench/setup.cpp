#include <workbench/setup.h>

#include <algorithm>
#include <fstream>
#include <system_error>
#include <utility>

#include <entt/entity/registry.hpp>
#include <entt/signal/dispatcher.hpp>
#include <json.hpp>

#include <animation/animation.h>
#include <app/log.h>
#include <app/platform.h>
#include <asset/model.h>
#include <entity/transform.h>
#include <workbench/extend.h>

namespace workbench {

    namespace {

        using json = nlohmann::json;
        using Graph = roj::AnimationGraph;

        json toJson(const glm::vec3& v) { return { v.x, v.y, v.z }; }

        // `out` keeps its value if the key is missing or holds something else.
        void read(const json& from, const char* key, glm::vec3& out) {
            if (const auto it = from.find(key); it != from.end() && it->is_array() && it->size() == 3)
                for (int i = 0; i < 3; ++i) out[i] = (*it)[i].get<float>();
        }

        void captureGraph(const Workbench& wb, const entt::registry& reg, entt::entity rig, ModelSetup& out) {
            const auto* choice = reg.try_get<GraphChoice>(rig);
            if (!choice || choice->clips.empty()) return;
            out.choice = *choice;

            const auto* graph = reg.try_get<Graph>(rig);
            const auto* instance = reg.try_get<Graph::Instance>(rig);
            if (!graph || !instance) return;
            for (const auto& pin : graph->namedPins) {
                const auto name = wb.pinNames.find(pin.first);
                if (name == wb.pinNames.end()) continue;
                const auto first = instance->pinValues.begin() + pin.second.offset;
                out.pins.emplace_back(name->second, std::vector<float>(first, first + pinWords(pin.second.type)));
            }
        }

        void applyGraph(Workbench& wb, entt::registry& reg, entt::entity root, entt::entity rig, const ModelSetup& saved) {
            GraphChoice choice;
            choice.graph = saved.choice.graph;
            const TestGraph* found = testGraph(choice.graph);
            if (found && found->name != choice.graph) {
                if (!choice.graph.empty()) ROJ_LOG_WARN("there is no graph '%s' any more, using '%s'", choice.graph.c_str(), found->name);
                choice.graph = found->name;
            }

            const auto& scene = reg.get<roj::ModelScene>(reg.get<Model>(root).asset);
            for (ClipChoice clip : saved.choice.clips) {
                clip.clip = entt::null;
                for (const entt::entity e : scene.animations)
                    if (reg.get<roj::AnimationClip>(e).name == clip.name) clip.clip = e;
                if (clip.clip != entt::null) choice.clips.push_back(clip);
                else ROJ_LOG_WARN("%s has no clip '%s' any more", saved.file.c_str(), clip.name.c_str());
            }
            if (choice.clips.empty()) return;

            reg.emplace_or_replace<GraphChoice>(rig, std::move(choice));
            rebuildGraph(wb, reg, rig);

            const auto* graph = reg.try_get<Graph>(rig);
            auto* instance = reg.try_get<Graph::Instance>(rig);
            if (!graph || !instance) return;
            for (const auto& saved_pin : saved.pins) {
                const auto pin = graph->namedPins.find(entt::hashed_string(saved_pin.first.c_str()).value());
                if (pin == graph->namedPins.end() || pinWords(pin->second.type) != saved_pin.second.size()) continue;
                std::copy(saved_pin.second.begin(), saved_pin.second.end(), instance->pinValues.begin() + pin->second.offset);
            }
        }

    }  // namespace

    // ---- world <-> setup ------------------------------------------------------------------------

    Setup setupCapture(const Workbench& wb, const entt::registry& reg) {
        Setup setup;
        setup.map = wb.mapName;
        setup.camera = reg.ctx().get<roj::Camera>();

        for (const auto [root, added, transform] : reg.view<const AddedModel, const roj::Transform>().each()) {
            ModelSetup model;
            if (added.waiting) model = *added.waiting;   // not built yet, so there is only the wish
            else if (const entt::entity rig = modelRig(reg, root); rig != entt::null)
                captureGraph(wb, reg, rig, model);
            model.file = added.file;
            model.at = { transform.position, glm::degrees(glm::eulerAngles(transform.rotation)), transform.scale };
            setup.models.push_back(std::move(model));
        }
        std::reverse(setup.models.begin(), setup.models.end());   // a view starts with the newest
        return setup;
    }

    void setupOpen(Workbench& wb, entt::registry& reg, const Setup& setup) {
        std::optional<Map> map;
        if (!setup.map.empty()) map = mapLoad(wb.assets, setup.map);
        wb.mapName = map ? setup.map : std::string{};   // the log says why
        if (!map) map.emplace();

        walkStop(wb, reg);
        wb.viewport.drag = Viewport::Drag::None;
        reg.ctx().get<entt::dispatcher>().trigger(roj::SetMouseCapture{ false });
        wb.selected = entt::null;
        wb.animation.rig = entt::null;

        worldClear(reg);
        if (std::exchange(wb.forgetFiles, false)) worldForgetFiles(wb.world, reg, wb.assets);

        roj::Camera camera;
        if (setup.camera)
            camera = *setup.camera;
        else if (map->start) {
            camera.position = map->start->feet + glm::vec3(0.0f, WalkSettings{}.eyeHeight, 0.0f);
            camera.yaw = map->start->yaw;
        }
        else {
            camera.position = { 0.0f, 1.7f, -4.0f };
            camera.pitch = -12.0f;
        }
        reg.ctx().get<roj::Camera>() = camera;
        if (map->start) wb.walking.moveSpeed = map->start->moveSpeed;

        worldOpen(wb.world, reg, std::move(*map));
        for (const ModelSetup& model : setup.models) addModel(wb, reg, model);
    }

    void setupFinishModels(Workbench& wb, entt::registry& reg) {
        std::vector<entt::entity> loaded;
        for (const auto [root, added, model] : reg.view<AddedModel, const Model>().each())
            if (added.waiting && model.placed) loaded.push_back(root);

        for (const entt::entity root : loaded) {
            auto& added = reg.get<AddedModel>(root);
            const ModelSetup saved = std::move(*added.waiting);
            added.waiting.reset();

            glm::vec3 lo, hi;
            if (added.standUp && worldBounds(reg, root, lo, hi))
                reg.patch<roj::Transform>(root, [&](roj::Transform& t) { t.position.y += std::max(t.position.y - lo.y, 0.0f); });

            const entt::entity rig = modelRig(reg, root);
            if (rig == entt::null) continue;
            applyGraph(wb, reg, root, rig, saved);
            if (wb.animation.rig == entt::null) wb.animation.rig = rig;
        }
    }

    entt::entity addModel(Workbench& wb, entt::registry& reg, const ModelSetup& model) {
        Map::Mesh mesh;
        mesh.file = wb.assets / fromUtf8(model.file);   // an absolute path replaces wb.assets
        mesh.textures = mesh.file.parent_path();
        mesh.at = model.at;
        mesh.solid = false;
        const entt::entity root = spawnModel(wb.world, reg, mesh);
        reg.emplace<AddedModel>(root, AddedModel{ model.file, model, false });
        return root;
    }

    entt::entity addModelInView(Workbench& wb, entt::registry& reg, const std::string& file) {
        const auto& camera = reg.ctx().get<roj::Camera>();
        const glm::vec3 forward = roj::cameraForward(camera);
        constexpr float kFar = 30.0f;
        const float ground = rayDistance(reg, camera.position, forward, kFar);

        ModelSetup model;
        model.file = file;
        model.at.position = camera.position + forward * (ground < kFar ? ground : wb.viewport.focus);
        const entt::entity root = addModel(wb, reg, model);
        reg.get<AddedModel>(root).standUp = ground < kFar;   // or a model whose root isn't at its feet is under the floor
        wb.selected = root;
        return root;
    }

    // ---- setup <-> file -------------------------------------------------------------------------

    fs::path setupFile(const Workbench& wb, const std::string& name) {
        return wb.assets / "workbench" / fromUtf8(name + ".json");
    }

    bool setupSave(const Setup& setup, const fs::path& file) {
        json doc;
        doc["map"] = setup.map;
        if (setup.camera) {
            const roj::Camera& c = *setup.camera;
            doc["camera"] = { { "position", toJson(c.position) }, { "yaw", c.yaw }, { "pitch", c.pitch }, { "fov", c.fovY } };
        }
        doc["models"] = json::array();
        for (const ModelSetup& m : setup.models) {
            json model = { { "file", m.file }, { "position", toJson(m.at.position) }, { "rotation", toJson(m.at.rotationDeg) },
                { "scale", toJson(m.at.scale) } };
            if (!m.choice.clips.empty()) {
                model["graph"] = m.choice.graph;
                for (const ClipChoice& c : m.choice.clips)
                    model["clips"].push_back({ { "name", c.name }, { "point", { c.point.x, c.point.y } }, { "loop", c.loop } });
                for (const auto& pin : m.pins) model["pins"][pin.first] = pin.second;
            }
            doc["models"].push_back(std::move(model));
        }

        std::error_code ec;
        fs::create_directories(file.parent_path(), ec);
        std::ofstream out(file);
        out << doc.dump(2, ' ', false, json::error_handler_t::replace) << '\n';
        if (!out) ROJ_LOG_ERROR("can't write %s", toUtf8(file).c_str());
        return bool(out);
    }

    std::optional<Setup> setupLoad(const fs::path& file) {
        std::ifstream in(file);
        if (!in) return std::nullopt;
        try {
            const json doc = json::parse(in);
            Setup setup;
            setup.map = doc.value("map", std::string{});
            if (const auto c = doc.find("camera"); c != doc.end()) {
                roj::Camera camera;
                read(*c, "position", camera.position);
                camera.yaw = c->value("yaw", camera.yaw);
                camera.pitch = c->value("pitch", camera.pitch);
                camera.fovY = c->value("fov", camera.fovY);
                setup.camera = camera;
            }
            for (const json& m : doc.value("models", json::array())) {
                ModelSetup model;
                model.file = m.value("file", std::string{});
                read(m, "position", model.at.position);
                read(m, "rotation", model.at.rotationDeg);
                read(m, "scale", model.at.scale);
                model.choice.graph = m.value("graph", std::string{});
                for (const json& c : m.value("clips", json::array())) {
                    ClipChoice clip;
                    clip.name = c.value("name", std::string{});
                    const auto point = c.value("point", std::vector<float>{});
                    if (point.size() == 2) clip.point = { point[0], point[1] };
                    clip.loop = c.value("loop", true);
                    model.choice.clips.push_back(std::move(clip));
                }
                const json pins = m.value("pins", json::object());
                for (const auto& pin : pins.items())
                    model.pins.emplace_back(pin.key(), pin.value().get<std::vector<float>>());
                setup.models.push_back(std::move(model));
            }
            return setup;
        }
        catch (const json::exception& problem) {
            ROJ_LOG_ERROR("can't read %s: %s", toUtf8(file).c_str(), problem.what());
            return std::nullopt;
        }
    }

}  // namespace workbench
