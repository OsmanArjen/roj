#pragma once

// Map file -> MapSpec. Reads the entity list through map_entity.h and interprets it by classname.
//
// Asset folder layout (the asset root is passed in, see game.h):
//
//   <root>/maps/<name>.json    the entity list
//   <root>/maps/<name>.obj     the map geometry (solid), materials bound from <root>/textures
//   <root>/models/...          static_mesh / player models, referenced as "models/foo.glb"
//   <root>/textures/...        see map_texture.h
//
// Entities:
//
//   worldspawn         physics_max_step_hz, solid (map geometry collision, default 1)
//   info_player_start  origin, rotation_vec, model_path, move_speed, facing_offset,
//                      rig_forward rig_back rig_idle rig_left rig_right rig_falling rig_land rig_sprint
//                      rig_spine_bone rig_gun_bone
//   light_point        origin, intensity, cast_shadows
//   static_mesh        model_path, origin, rotation_vec (degrees XYZ), modelscale_vec, solid (default 1)
//
// Flags are 0 / 1. Unknown classnames and unknown keys are reported on stderr and ignored.

#include <initializer_list>
#include <iostream>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <game/map_entity.h>
#include <game/map_spec.h>

namespace game {

    inline constexpr const char* kDefaultPlayerModel = "models/character.glb";

    namespace detail {

        inline bool entityHas(const MapEntity& entity, const char* key) { return entity.find(key) != entity.end(); }

        inline bool entityFlag(const MapEntity& entity, const char* key, bool fallback) {
            return entityGet<int>(entity, key, fallback ? 1 : 0) != 0;
        }

        inline void warnUnknownKeys(const MapEntity& entity, const char* classname, std::initializer_list<const char*> known) {
            for (const auto& kv : entity) {
                bool isKnown = kv.first == "classname";
                for (const char* k : known) isKnown = isKnown || kv.first == k;
                if (!isKnown)
                    std::cerr << "[game] " << classname << ": ignoring unknown key '" << kv.first << "'\n";
            }
        }

        inline TransformSpec readTransform(const MapEntity& entity) {
            TransformSpec t;
            t.position = entityGet(entity, "origin", t.position);
            t.rotationDeg = entityGet(entity, "rotation_vec", t.rotationDeg);
            t.scale = entityGet(entity, "modelscale_vec", t.scale);
            return t;
        }

        inline PlayerRigSpec readRig(const MapEntity& entity) {
            PlayerRigSpec r;
            r.forward = entityGet(entity, "rig_forward", r.forward);
            r.back = entityGet(entity, "rig_back", r.back);
            r.idle = entityGet(entity, "rig_idle", r.idle);
            r.left = entityGet(entity, "rig_left", r.left);
            r.right = entityGet(entity, "rig_right", r.right);
            r.falling = entityGet(entity, "rig_falling", r.falling);
            r.land = entityGet(entity, "rig_land", r.land);
            r.sprint = entityGet(entity, "rig_sprint", r.sprint);
            r.spineBone = entityGet(entity, "rig_spine_bone", r.spineBone);
            r.gunBone = entityGet(entity, "rig_gun_bone", r.gunBone);
            return r;
        }

        inline std::optional<ModelSpec> readStaticMesh(const MapEntity& entity, const fs::path& assetRoot) {
            warnUnknownKeys(entity, "static_mesh", { "model_path", "origin", "rotation_vec", "modelscale_vec", "solid" });

            const std::string model = entityGet<std::string>(entity, "model_path");
            if (model.empty()) {
                std::cerr << "[game] static_mesh: missing 'model_path', skipped\n";
                return std::nullopt;
            }
            ModelSpec m;
            m.assetPath = assetRoot;
            m.model = assetRoot / model;
            m.transform = readTransform(entity);
            m.solid = entityFlag(entity, "solid", true);
            return m;
        }

        inline PlayerSpec readPlayerStart(const MapEntity& entity, const fs::path& assetRoot) {
            warnUnknownKeys(entity, "info_player_start",
                { "origin", "rotation_vec", "model_path", "move_speed", "facing_offset",
                  "rig_forward", "rig_back", "rig_idle", "rig_left", "rig_right", "rig_falling", "rig_land",
                  "rig_sprint", "rig_spine_bone", "rig_gun_bone" });

            PlayerSpec p;
            p.model.assetPath = assetRoot;
            p.model.model = assetRoot / entityGet<std::string>(entity, "model_path", kDefaultPlayerModel);
            p.model.transform.position = entityGet(entity, "origin", p.model.transform.position);
            p.model.transform.rotationDeg = entityGet(entity, "rotation_vec", p.model.transform.rotationDeg);
            p.moveSpeed = entityGet(entity, "move_speed", p.moveSpeed);
            p.facingOffset = entityGet(entity, "facing_offset", p.facingOffset);
            p.rig = readRig(entity);
            return p;
        }

        inline LightSpec readLight(const MapEntity& entity) {
            warnUnknownKeys(entity, "light_point", { "origin", "intensity", "cast_shadows" });

            LightSpec l;
            l.transform.position = entityGet(entity, "origin", l.transform.position);
            if (entityHas(entity, "intensity"))    l.intensity = entityGet<float>(entity, "intensity", 0.0f);
            if (entityHas(entity, "cast_shadows")) l.castShadows = entityFlag(entity, "cast_shadows", false);
            return l;
        }

    }  // namespace detail

    // Loads <assetRoot>/maps/<mapName>.json (+ .obj). Returns nothing (and logs why) if the map is
    // missing or malformed, so a caller can't use a half-read map by accident.
    [[nodiscard]] inline std::optional<MapSpec> mapLoad(const fs::path& assetRoot, const std::string& mapName) {
        const fs::path mapDir = assetRoot / "maps";
        const fs::path mapPath = mapDir / (mapName + ".json");
        const fs::path geometryPath = mapDir / (mapName + ".obj");

        std::error_code ec;
        if (!fs::is_regular_file(mapPath, ec)) {
            std::cerr << "[game] cannot open map: " << fs::absolute(mapPath).string() << '\n';
            return std::nullopt;
        }

        const std::vector<MapEntity> entities = mapEntitiesLoad(mapPath);
        if (entities.empty()) {
            std::cerr << "[game] map has no entities (malformed json?): " << mapPath.string() << '\n';
            return std::nullopt;
        }

        // worldspawn first: it holds the settings every other entity depends on.
        const MapEntity* worldspawn = nullptr;
        for (const MapEntity& entity : entities)
            if (entityGet<std::string>(entity, "classname") == "worldspawn") { worldspawn = &entity; break; }

        MapSpec spec;
        spec.textureRoot = assetRoot / "textures";

        bool geometrySolid = true;
        if (worldspawn) {
            detail::warnUnknownKeys(*worldspawn, "worldspawn", { "physics_max_step_hz", "solid" });
            spec.physicsMaxStepHz = entityGet(*worldspawn, "physics_max_step_hz", spec.physicsMaxStepHz);
            geometrySolid = detail::entityFlag(*worldspawn, "solid", true);
        }

        // Map geometry: same file name, .obj.
        if (fs::is_regular_file(geometryPath, ec)) {
            ModelSpec geometry;
            // The material bind (map_texture.h) stores texture paths relative to the texture root, and the
            // preloaded textures are keyed root / rel, so the importer must resolve against that root.
            geometry.assetPath = spec.textureRoot;
            geometry.model = geometryPath;
            geometry.solid = geometrySolid;
            geometry.mapMaterials = true;
            spec.staticModels.push_back(std::move(geometry));
        }
        else {
            std::cerr << "[game] map geometry not found: " << geometryPath.string() << '\n';
        }

        for (const MapEntity& entity : entities) {
            const std::string classname = entityGet<std::string>(entity, "classname");

            if (classname == "worldspawn") continue;   // handled above
            else if (classname == "info_player_start") {
                if (spec.player) std::cerr << "[game] more than one info_player_start, using the first\n";
                else spec.player = detail::readPlayerStart(entity, assetRoot);
            }
            else if (classname == "light_point")
                spec.lights.push_back(detail::readLight(entity));
            else if (classname == "static_mesh") {
                if (auto m = detail::readStaticMesh(entity, assetRoot)) spec.staticModels.push_back(std::move(*m));
            }
            else
                std::cerr << "[game] ignoring unknown classname '" << classname << "'\n";
        }

        std::cerr << "[game] map '" << mapName << "': " << spec.staticModels.size() << " static model(s), "
            << spec.lights.size() << " light(s), player " << (spec.player ? "yes" : "NO")
            << ", textures " << spec.textureRoot.string() << '\n';
        return spec;
    }

}  // namespace game
