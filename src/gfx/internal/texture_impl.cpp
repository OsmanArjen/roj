#include "texture_impl.h"
#include <entt/entity/registry.hpp>
#include <app/log.h>
namespace roj {
	namespace internal {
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

        // Loader: uploads the image and adds the handle.
        void onImageConstruct(entt::registry& reg, entt::entity entity) {
            const bgfx::TextureHandle handle = createBgfxTexture(reg.get<std::shared_ptr<bimg::ImageContainer>>(entity));
            if (!bgfx::isValid(handle))
                return;
            reg.remove<bgfx::TextureHandle>(entity); // a stale one would otherwise be overwritten without being destroyed
            reg.emplace<bgfx::TextureHandle>(entity, handle);
        }

        void onImageDestroy(entt::registry& reg, entt::entity entity) {
            reg.remove<bgfx::TextureHandle>(entity);
        }


        void onTextureDestroy(entt::registry& reg, entt::entity entity) {
            const bgfx::TextureHandle handle = reg.get<bgfx::TextureHandle>(entity);
            if (bgfx::isValid(handle))
                bgfx::destroy(handle);
        }

        bgfx::TextureHandle resolveTexture(entt::registry& reg, entt::entity e, bgfx::TextureHandle fallback) {
            if (e == entt::null)
                return fallback;
            const bgfx::TextureHandle* t = reg.try_get<bgfx::TextureHandle>(e);
            return (t && bgfx::isValid(*t)) ? *t : fallback;
        }

        bgfx::TextureHandle gfxCreateSolidTexture(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
            const uint8_t texel[4] = { r, g, b, a };
            return bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8,
                BGFX_TEXTURE_NONE, bgfx::copy(texel, sizeof(texel)));
        }
	}
}