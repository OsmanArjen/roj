#pragma once

// JSON -> GameConfig. The only file that touches the JSON library; swapping the file format
// means rewriting this header and nothing else.

#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include <glm/glm.hpp>
#include <json.hpp>

#include <game/config.h>

namespace game {

    namespace detail {

        using Json = nlohmann::json;

        inline glm::vec3 readVec3(const Json& j, const char* key, const glm::vec3& fallback) {
            const auto it = j.find(key);
            if (it == j.end()) return fallback;
            return { it->at(0).get<float>(), it->at(1).get<float>(), it->at(2).get<float>() };
        }

        template <typename T>
        inline std::optional<T> readOpt(const Json& j, const char* key) {
            const auto it = j.find(key);
            if (it == j.end() || it->is_null()) return std::nullopt;
            return it->get<T>();
        }

        inline TransformSpec readTransform(const Json& j) {
            TransformSpec t;
            t.position = readVec3(j, "position", t.position);
            t.rotationDeg = readVec3(j, "rotationDeg", t.rotationDeg);
            t.scale = readVec3(j, "scale", t.scale);
            return t;
        }

        inline AnimTrigger readTrigger(const std::string& name) {
            if (name == "moving")    return AnimMoving;
            if (name == "attacking") return AnimAttacking;
            throw std::runtime_error("unknown animation trigger '" + name + "' (expected \"moving\" or \"attacking\")");
        }

        inline AnimLayer readAnimLayer(const Json& j) {
            AnimLayer layer;
            layer.clip = j.at("clip").get<std::string>();
            layer.meshSpaceRotation = readOpt<bool>(j, "meshSpaceRotation");

            if (const auto sw = j.find("switch"); sw != j.end()) {
                layer.trigger = readTrigger(sw->at("when").get<std::string>());
                layer.activeClip = sw->at("clip").get<std::string>();
            }

            if (const auto mask = j.find("mask"); mask != j.end()) {
                layer.maskBone = mask->at("bone").get<std::string>();
                layer.maskBoneWeight = readOpt<float>(*mask, "boneWeight");
                if (mask->contains("subtree") || mask->contains("rest"))
                    layer.maskWeights = glm::vec2(mask->value("subtree", 1.0f), mask->value("rest", 0.0f));
            }
            return layer;
        }

        inline ModelSpec readModel(const Json& j, const fs::path& base, const fs::path& defaultAssetPath) {
            ModelSpec m;
            m.assetPath = j.contains("assetPath") ? fs::path(base / j.at("assetPath").get<std::string>())
                : defaultAssetPath;
            m.model = m.assetPath / j.at("model").get<std::string>();
            m.transform = readTransform(j);
            m.solid = j.value("solid", false);
            if (const auto anim = j.find("animation"); anim != j.end())
                for (const Json& layer : *anim) m.animation.push_back(readAnimLayer(layer));
            return m;
        }

        inline PlayerSpec readPlayer(const Json& j, const fs::path& base, const fs::path& defaultAssetPath) {
            PlayerSpec p;
            p.model = readModel(j, base, defaultAssetPath);
            p.moveSpeed = j.value("moveSpeed", p.moveSpeed);
            p.turnRateDeg = j.value("turnRateDeg", p.turnRateDeg);
            p.facingOffset = j.value("facingOffset", p.facingOffset);
            return p;
        }

        inline LightSpec readLight(const Json& j) {
            LightSpec l;
            l.transform = readTransform(j);
            l.intensity = readOpt<float>(j, "intensity");
            l.castShadows = readOpt<bool>(j, "castShadows");
            return l;
        }

    }  // namespace detail

    // Returns false (and leaves `out` untouched) if the file is missing or malformed.
    // Relative paths in the file are resolved against the file's own directory.
    inline bool loadGameConfig(const fs::path& path, GameConfig& out) {
        std::ifstream file(path);
        if (!file) {
            std::cerr << "[game] cannot open config: " << fs::absolute(path).string() << '\n';
            return false;
        }

        try {
            const detail::Json j = detail::Json::parse(file);
            const fs::path base = path.parent_path();
            const fs::path assets = base / j.value("assetPath", std::string{});

            GameConfig cfg;
            cfg.physicsMaxStepHz = j.value("physicsMaxStepHz", 0.0f);

            if (const auto it = j.find("levels"); it != j.end())
                for (const detail::Json& l : *it) cfg.levels.push_back(detail::readModel(l, base, assets));

            if (const auto it = j.find("player"); it != j.end())
                cfg.player = detail::readPlayer(*it, base, assets);

            if (const auto it = j.find("lights"); it != j.end())
                for (const detail::Json& l : *it) cfg.lights.push_back(detail::readLight(l));

            out = std::move(cfg);
            return true;
        }
        catch (const std::exception& e) {
            std::cerr << "[game] bad config " << path.string() << ": " << e.what() << '\n';
            return false;
        }
    }

}  // namespace game