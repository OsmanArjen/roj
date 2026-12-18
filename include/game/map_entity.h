#pragma once

// A map file read as data: a list of entities, each a bag of key -> text value, exactly as authored.
// Knows the JSON layout of the file and nothing about what any classname means (that is map_load.h).

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <json.hpp>

namespace game {

    // One map entity exactly as authored: key -> text value.
    using MapEntity = std::unordered_map<std::string, std::string>;

    // `key` read as T (std::string, int, float, glm::vec3 "x y z"), or `fallback` if absent/malformed.
    template <class T>
    T entityGet(const MapEntity& entity, const std::string& key, T fallback = T{}) {
        const auto it = entity.find(key);
        if (it == entity.end()) return fallback;

        if constexpr (std::is_same_v<T, std::string>) {
            return it->second;
        }
        else {
            std::istringstream in(it->second);
            if constexpr (std::is_same_v<T, glm::vec3>) {
                glm::vec3 v;
                return (in >> v.x >> v.y >> v.z) ? v : fallback;
            }
            else {
                T v{};
                return (in >> v) ? v : fallback;
            }
        }
    }

    // Strings pass through, arrays become "a b c", everything else uses its JSON text.
    inline std::string mapJsonText(const nlohmann::json& value) {
        if (value.is_string()) return value.get<std::string>();
        if (!value.is_array()) return value.dump();

        std::string out;
        bool first = true;
        for (const auto& item : value) {
            if (!first) out += ' ';
            first = false;
            out += mapJsonText(item);
        }
        return out;
    }

    // Accepts a top-level array of objects or {"entities": [...]}. Returns {} on any problem.
    inline std::vector<MapEntity> mapEntitiesLoad(const std::filesystem::path& path) {
        std::ifstream file(path);
        const nlohmann::json doc = nlohmann::json::parse(file, nullptr, /*allow_exceptions=*/false);
        const nlohmann::json& list = doc.is_object() && doc.contains("entities") ? doc["entities"] : doc;

        std::vector<MapEntity> entities;
        if (!list.is_array()) return entities;

        for (const auto& item : list) {
            if (!item.is_object()) continue;
            MapEntity& entity = entities.emplace_back();
            for (const auto& [key, value] : item.items())
                entity.emplace(key, mapJsonText(value));
        }
        return entities;
    }

}  // namespace game
