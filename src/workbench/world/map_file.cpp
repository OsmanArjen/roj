#include <workbench/world.h>

#include <algorithm>
#include <fstream>
#include <map>
#include <sstream>
#include <system_error>
#include <type_traits>
#include <utility>

#include <json.hpp>

#include <app/log.h>

namespace workbench {

    namespace {

        using json = nlohmann::json;

        // Editors write numbers and vectors as text ("0 3 0"), as numbers or as arrays. All of it becomes text.
        std::string textOf(const json& value) {
            if (value.is_string()) return value.get<std::string>();
            if (!value.is_array()) return value.dump();
            std::string out;
            for (const json& item : value) out += (out.empty() ? "" : " ") + textOf(item);
            return out;
        }

        // One entity of the file. It remembers which keys were asked for; the rest is what nothing reads.
        class Entity {
        public:
            explicit Entity(const json& values) : values_(values) {}

            // False, and `out` as it was, if the key is missing or holds something else.
            template <typename T>
            bool read(const char* key, T& out) {
                asked_.push_back(key);
                const auto found = values_.find(key);
                if (found == values_.end()) return false;
                std::istringstream in(textOf(*found));
                if constexpr (std::is_same_v<T, std::string>) out = in.str();
                else if constexpr (std::is_same_v<T, glm::vec3>) {
                    glm::vec3 v;
                    if (!(in >> v.x >> v.y >> v.z)) return false;
                    out = v;
                }
                else if constexpr (std::is_same_v<T, bool>) {   // 0 or 1
                    int flag;
                    if (!(in >> flag)) return false;
                    out = flag != 0;
                }
                else {
                    T v;
                    if (!(in >> v)) return false;
                    out = v;
                }
                return true;
            }
            template <typename T>
            void read(const char* key, std::optional<T>& out) {
                T value;
                if (read(key, value)) out = value;
            }

            void countUnread(const std::string& classname, std::map<std::string, int>& unread) const {
                for (const auto& item : values_.items())
                    if (std::find(asked_.begin(), asked_.end(), item.key()) == asked_.end()) ++unread[classname + "." + item.key()];
            }

        private:
            const json& values_;
            std::vector<std::string> asked_;
        };

    }  // namespace

    std::optional<Map> mapLoad(const fs::path& assets, const std::string& name) {
        const fs::path file = assets / "maps" / fromUtf8(name + ".json");
        std::ifstream in(file);
        if (!in) {
            ROJ_LOG_ERROR("cannot open map: %s", toUtf8(file).c_str());
            return std::nullopt;
        }
        // Either a list of entities, or an object that has one.
        const json doc = json::parse(in, nullptr, false);
        const json& entities = doc.is_object() && doc.contains("entities") ? doc["entities"] : doc;
        if (!entities.is_array() || entities.empty()) {
            ROJ_LOG_ERROR("map has no entities (malformed json?): %s", toUtf8(file).c_str());
            return std::nullopt;
        }

        Map map;
        Map::Mesh geometry;
        geometry.file = assets / "maps" / fromUtf8(name + ".obj");
        geometry.textures = assets / "textures";
        geometry.isGeometry = true;

        std::map<std::string, int> unread;   // "light_point.radius" -> how often
        for (const json& values : entities) {
            if (!values.is_object()) continue;
            Entity entity(values);
            std::string classname;
            entity.read("classname", classname);

            if (classname == "worldspawn") {
                entity.read("physics_max_step_hz", map.physicsMaxStepHz);
                entity.read("solid", geometry.solid);
            }
            else if (classname == "info_player_start") {
                Map::Start start;
                glm::vec3 rotation{ 0.0f };
                std::string viewmodel;   // the game's
                entity.read("origin", start.feet);
                entity.read("rotation_vec", rotation);
                entity.read("move_speed", start.moveSpeed);
                entity.read("viewmodel_path", viewmodel);
                start.yaw = rotation.y;
                if (map.start) ROJ_LOG_WARN("more than one info_player_start, using the first");
                else map.start = start;
            }
            else if (classname == "light_point") {
                Map::Light& light = map.lights.emplace_back();
                entity.read("origin", light.position);
                entity.read("brightness", light.intensity);
                entity.read("color", light.color);
                entity.read("cast_shadows", light.castShadows);
            }
            else if (classname == "static_mesh") {
                Map::Mesh mesh;
                std::string path;
                entity.read("model_path", path);
                entity.read("origin", mesh.at.position);
                entity.read("rotation_vec", mesh.at.rotationDeg);
                entity.read("modelscale_vec", mesh.at.scale);
                entity.read("solid", mesh.solid);
                mesh.file = assets / fromUtf8(path);
                mesh.textures = assets;
                if (path.empty()) ROJ_LOG_WARN("static_mesh: missing 'model_path', skipped");
                else map.meshes.push_back(std::move(mesh));
            }
            else {
                ++unread[classname];
                continue;
            }
            entity.countUnread(classname, unread);
        }

        std::error_code ec;
        if (fs::is_regular_file(geometry.file, ec)) map.meshes.insert(map.meshes.begin(), std::move(geometry));
        else ROJ_LOG_ERROR("map geometry not found: %s", toUtf8(geometry.file).c_str());

        ROJ_LOG_INFO("map '%s': %zu static model(s), %zu light(s), player start: %s", name.c_str(),
            map.meshes.size(), map.lights.size(), map.start ? "yes" : "no");
        for (const auto& entry : unread)
            ROJ_LOG_WARN("map '%s' has %s (%d x), which nothing reads", name.c_str(), entry.first.c_str(), entry.second);
        return map;
    }

}  // namespace workbench
