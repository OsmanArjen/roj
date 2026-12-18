#pragma once

// Map textures: an index of the texture folder and the import hook that binds it to materials.
//
// Textures live under one root as <root>/foo/bar.png, bar_metallicRoughness.png, bar_normal.png
// and are grouped under the material key "foo/bar". This table is the only place that knows the
// scheme: it drives indexing (suffix -> slot) and binding (slot -> assimp texture type).

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <vector>

#include <entt/core/hashed_string.hpp>
#include <entt/entity/registry.hpp>

#include <asset/model.h>
#include <asset/resource.h>
#include <asset/texture.h>

namespace game {

    struct MapTextureSlot {
        std::string_view suffix;   // lowercase file-name suffix; empty = base colour
        aiTextureType    type;
    };

    inline constexpr MapTextureSlot kMapTextureSlots[] = {
        { "",                   aiTextureType_BASE_COLOR },
        { "_metallicroughness", aiTextureType_GLTF_METALLIC_ROUGHNESS },
        { "_normal",            aiTextureType_NORMALS },
    };

    // Relative paths of one material, indexed like kMapTextureSlots. Empty = absent.
    using MapTextureSet = std::array<std::string, std::size(kMapTextureSlots)>;

    // Registry-context. Immutable once built, because importer threads read it.
    struct MapTextureIndex {
        std::filesystem::path                          root;
        std::unordered_map<std::string, MapTextureSet> byMaterial;   // key: "castle/brick1"
    };

    inline std::string mapKeyNormalize(std::string s) {
        std::replace(s.begin(), s.end(), '\\', '/');
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        return s;
    }

    inline bool mapKeyStrip(std::string& key, std::string_view suffix) {
        if (key.size() < suffix.size() || std::string_view(key).substr(key.size() - suffix.size()) != suffix)
            return false;
        key.resize(key.size() - suffix.size());
        return true;
    }

    inline MapTextureIndex mapTexturesBuild(const std::filesystem::path& root) {
        namespace fs = std::filesystem;

        MapTextureIndex index{ root, {} };
        std::error_code ec;
        if (!fs::is_directory(root, ec)) return index;

        std::vector<fs::path> files;
        for (const auto& entry : fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec)) {
            const std::string ext = mapKeyNormalize(entry.path().extension().string());
            if (entry.is_regular_file(ec) && (ext == ".png" || ext == ".jpg")) files.push_back(entry.path());
        }
        std::sort(files.begin(), files.end());   // deterministic: for a given slot the first file wins

        for (const fs::path& file : files) {
            const fs::path rel = file.lexically_relative(root);
            std::string key = mapKeyNormalize(fs::path(rel).replace_extension().generic_string());

            std::size_t slot = 0;   // base colour unless a suffix says otherwise
            for (std::size_t i = 1; i < std::size(kMapTextureSlots); ++i)
                if (mapKeyStrip(key, kMapTextureSlots[i].suffix)) { slot = i; break; }

            std::string& dst = index.byMaterial[key][slot];
            if (dst.empty()) dst = rel.generic_string();
        }
        return index;
    }

    // Once, at startup: builds the index into the registry context and starts loading every texture in it.
    // The index is complete before any importer thread can see it.
    inline const MapTextureIndex& mapTexturesInit(entt::registry& reg, const std::filesystem::path& root) {
        const MapTextureIndex& index = reg.ctx().emplace<MapTextureIndex>(mapTexturesBuild(root));

        for (const auto& entry : index.byMaterial)
            for (const std::string& rel : entry.second) {
                if (rel.empty()) continue;
                const std::filesystem::path full = root / rel;
                const entt::id_type key = entt::hashed_string(full.generic_string().c_str());
                roj::resourceLoad<std::shared_ptr<bimg::ImageContainer>>(reg, key, full);
            }
        return index;
    }

    // Import post-process hook: binds the indexed textures to each material by name.
    inline void mapMaterialsBind(const MapTextureIndex& index, roj::ModelAsset& asset) {
        for (auto& mat : asset.materials) {
            const auto it = index.byMaterial.find(mapKeyNormalize(mat->GetName().C_Str()));
            if (it == index.byMaterial.end()) continue;

            for (std::size_t i = 0; i < it->second.size(); ++i) {
                if (it->second[i].empty()) continue;
                aiString path(it->second[i].c_str());
                mat->AddProperty(&path, AI_MATKEY_TEXTURE(kMapTextureSlots[i].type, 0));
            }
        }
    }

}  // namespace game
