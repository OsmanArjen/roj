#pragma once
#include <cstdint>
#include <memory>

#include <entt/entity/fwd.hpp>

namespace bimg { struct ImageContainer; }

namespace roj {

    // A texture in memory. The image knows its own size, format and mips.
    struct GfxTextureData {
        std::shared_ptr<bimg::ImageContainer> image;

        static void on_construct(entt::registry&, entt::entity);   // uploads it, adds the GfxTextureHandle
        static void on_destroy(entt::registry&, entt::entity);     // removes the GfxTextureHandle
    };

    // The same texture on the GPU. Materials store the entity that has it.
    struct GfxTextureHandle {
        uint16_t idx{ UINT16_MAX };   // == bgfx::kInvalidHandle

        bool valid() const { return idx != UINT16_MAX; }
        static void on_destroy(entt::registry&, entt::entity);     // frees the texture
    };
}
