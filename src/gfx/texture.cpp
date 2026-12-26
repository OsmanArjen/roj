#include <gfx/resource/texture.h>

#include <algorithm>
#include <bgfx/bgfx.h>
#include <bimg/bimg.h>
#include <entt/entity/registry.hpp>

#include <app/log.h>

namespace roj {
    namespace {
        bgfx::TextureHandle createBgfxTexture(const std::shared_ptr<bimg::ImageContainer>& image) {
            if (!image)
                return BGFX_INVALID_HANDLE;

            const bimg::ImageContainer& img = *image;

            if (img.m_offset != 0 || img.m_data == nullptr)
                return BGFX_INVALID_HANDLE;

            const bgfx::Caps::Limits& limits = bgfx::getCaps()->limits;
            uint32_t fullChain = 1;
            for (uint32_t side = std::max({ img.m_width, img.m_height, img.m_depth }); side > 1; side >>= 1)
                ++fullChain;
            if (img.m_width > limits.maxTextureSize || img.m_height > limits.maxTextureSize ||
                (img.m_numMips > 1 && img.m_numMips != fullChain))
                return BGFX_INVALID_HANDLE;

            const auto format = static_cast<bgfx::TextureFormat::Enum>(img.m_format);
            const bool volume = !img.m_cubeMap && img.m_depth > 1;
            const bool hasMips = img.m_numMips > 1;
            const auto width = static_cast<uint16_t>(img.m_width);
            const auto height = static_cast<uint16_t>(img.m_height);
            const auto depth = static_cast<uint16_t>(volume ? img.m_depth : 0);
            const uint16_t layers = img.m_numLayers;
            const uint64_t flags = img.m_srgb ? BGFX_TEXTURE_SRGB : BGFX_TEXTURE_NONE;

            // Format support (including the sRGB view) and the layer limit.
            if (!bgfx::isTextureValid(depth, img.m_cubeMap, layers, format, flags))
                return BGFX_INVALID_HANDLE;

            // ReleaseFn gets one void*, a shared_ptr is two pointers, hence the heap copy.
            const bgfx::Memory* mem = bgfx::makeRef(
                img.m_data, img.m_size,
                [](void*, void* ref) { delete static_cast<std::shared_ptr<bimg::ImageContainer>*>(ref); },
                new std::shared_ptr<bimg::ImageContainer>(image));

            if (img.m_cubeMap)
                return bgfx::createTextureCube(width, hasMips, layers, format, flags, mem);
            if (volume)
                return bgfx::createTexture3D(width, height, depth, hasMips, format, flags, mem);
            return bgfx::createTexture2D(width, height, hasMips, layers, format, flags, mem);
        }
    }

    void GfxTextureData::on_construct(entt::registry& reg, entt::entity entity) {
        const bgfx::TextureHandle handle = createBgfxTexture(reg.get<GfxTextureData>(entity).image);
        if (!bgfx::isValid(handle)) {
            logWrite(LogError, "Texture (entity %u): upload failed", unsigned(entt::to_entity(entity)));
            return;
        }
        reg.emplace<GfxTextureHandle>(entity, handle.idx);
    }

    void GfxTextureData::on_destroy(entt::registry& reg, entt::entity entity) {
        reg.remove<GfxTextureHandle>(entity);
    }

    void GfxTextureHandle::on_destroy(entt::registry& reg, entt::entity entity) {
        const GfxTextureHandle& handle = reg.get<GfxTextureHandle>(entity);
        if (handle.valid()) bgfx::destroy(bgfx::TextureHandle{ handle.idx });
    }
}
