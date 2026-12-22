#include <workbench/world.h>

#include <algorithm>
#include <cctype>
#include <iterator>
#include <string_view>
#include <system_error>

#include <asset/model.h>

namespace workbench {

    namespace {

        // How a file name ends, and what the texture is for. The same order as in MapTextures.
        struct Slot { std::string_view ending; aiTextureType type; };
        constexpr Slot kSlots[] = {
            { "",                   aiTextureType_BASE_COLOR },
            { "_metallicroughness", aiTextureType_GLTF_METALLIC_ROUGHNESS },
            { "_normal",            aiTextureType_NORMALS },
        };

        std::string normalized(std::string s) {   // names differ in case and slashes between the editor and the disk
            std::replace(s.begin(), s.end(), '\\', '/');
            std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            return s;
        }

    }  // namespace

    MapTextures mapTexturesFind(const fs::path& root) {
        std::vector<fs::path> files;
        std::error_code ec;
        for (const auto& entry : fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec)) {
            const std::string extension = normalized(toUtf8(entry.path().extension()));
            if (entry.is_regular_file(ec) && (extension == ".png" || extension == ".jpg")) files.push_back(entry.path());
        }
        std::sort(files.begin(), files.end());   // if two files fit, always the same one wins

        MapTextures textures;
        for (const fs::path& file : files) {
            const fs::path inside = file.lexically_relative(root);
            std::string material = normalized(toUtf8(fs::path(inside).replace_extension()));
            std::size_t slot = 0;
            for (std::size_t i = 1; i < std::size(kSlots); ++i)
                if (material.ends_with(kSlots[i].ending)) slot = i;
            material.resize(material.size() - kSlots[slot].ending.size());

            std::string& path = textures.byMaterial[material][slot];
            if (path.empty()) path = inside.generic_string();
        }
        return textures;
    }

    void mapTexturesBind(const MapTextures& textures, roj::ModelAsset& asset) {
        for (const auto& material : asset.materials) {
            const auto found = textures.byMaterial.find(normalized(material->GetName().C_Str()));
            if (found == textures.byMaterial.end()) continue;
            for (std::size_t i = 0; i < std::size(kSlots); ++i) {
                if (found->second[i].empty()) continue;
                const aiString path(found->second[i]);
                material->AddProperty(&path, AI_MATKEY_TEXTURE(kSlots[i].type, 0));
            }
        }
    }

}  // namespace workbench
