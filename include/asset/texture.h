#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <gfx/resource/texture.h>


namespace roj {

    // A texture as it sits inside a model file, not decoded yet.
    struct EmbeddedTexture {
        uint32_t width = 0, height = 0;   // height == 0: `data` is a whole png, jpg, ... file and width is its size
        // height != 0: width * height texels, 4 bytes each, in B,G,R,A order
        std::string format;               // assimp's hint: "png", "jpg", or "rgba8888" for raw texels
        std::vector<uint8_t> data;        // empty: the model had no data for it
    };

    // Both decode and make the mips. They run on a loader thread, so they never touch the registry.
    std::optional<GfxTextureData> loadTextureFile(const std::filesystem::path& file);
    std::optional<GfxTextureData> readEmbeddedTexture(const EmbeddedTexture& embedded);
}
