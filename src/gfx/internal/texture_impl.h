#pragma once
#include <entt/entity/fwd.hpp>
#include <bgfx/defines.h>
#include <bimg/bimg.h>
#include <bgfx/bgfx.h>
#include <gfx/resource/material.h>

namespace roj {

	namespace internal {
        void onImageConstruct(entt::registry& reg, entt::entity entity);
        void onImageDestroy(entt::registry& reg, entt::entity entity);
        void onTextureDestroy(entt::registry& reg, entt::entity entity);
        bgfx::TextureHandle resolveTexture(entt::registry& reg, entt::entity e, bgfx::TextureHandle fallback);
        bgfx::TextureHandle createBgfxTexture(const std::shared_ptr<bimg::ImageContainer>& image);
        bgfx::TextureHandle gfxCreateSolidTexture(uint8_t r, uint8_t g, uint8_t b, uint8_t a);
	}
}