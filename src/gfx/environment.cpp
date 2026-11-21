#include <gfx/renderer.h>
#include <app/log.h>
#include <algorithm>
#include <vector>

namespace roj {
    bool gfxBakeEnvironment(GfxContext& r, bgfx::TextureHandle equirect) {
        if (!bgfx::isValid(r.envCapture) || !bgfx::isValid(r.envIrradianceProg) || !bgfx::isValid(r.envPrefilterProg))
            return false;
        for (bgfx::TextureHandle* t : { &r.envSource, &r.envIrradiance, &r.envPrefiltered })
            if (bgfx::isValid(*t)) { bgfx::destroy(*t); *t = BGFX_INVALID_HANDLE; }

        const uint64_t rt = BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_W_CLAMP;
        const auto fmt = bgfx::TextureFormat::RGBA16F;
        r.envSource = bgfx::createTextureCube(kGfxEnvSize, true, 1, fmt, rt);
        r.envIrradiance = bgfx::createTextureCube(kGfxIrradianceSize, false, 1, fmt, rt);
        r.envPrefiltered = bgfx::createTextureCube(kGfxPrefilterSize, true, 1, fmt, rt);

        std::vector<bgfx::FrameBufferHandle> fbs;
        const uint16_t baseView = uint16_t(r.forwardView.id + kGfxViewShadow);   // free: baking happens outside a frame
        uint16_t view = baseView;

        // Renders one face of one mip. The mips of the source are each rendered directly (rather than
        // auto-generated) so the result doesn't depend on a back end's mip-generation support.
        auto pass = [&](bgfx::ProgramHandle prog, bgfx::TextureHandle dst, uint8_t mip, uint8_t face, uint16_t size,
            bool srcIsCube, bgfx::TextureHandle src, const glm::vec4& bake) {
                bgfx::Attachment att;
                att.init(dst, bgfx::Access::Write, face, 1, mip, BGFX_RESOLVE_NONE);   // older bgfx: drop the "1" (numLayers)
                const bgfx::FrameBufferHandle fb = bgfx::createFrameBuffer(1, &att, false);
                fbs.push_back(fb);

                bgfx::setViewName(view, "environment bake");
                bgfx::setViewFrameBuffer(view, fb);
                bgfx::setViewRect(view, 0, 0, size, size);
                bgfx::setViewClear(view, BGFX_CLEAR_NONE);
                bgfx::setTexture(0, srcIsCube ? r.s_cube : r.s_input, src);
                bgfx::setUniform(r.u_envBake, &bake);
                bgfx::setVertexBuffer(0, r.fullscreenVb);
                bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
                bgfx::submit(view, prog);
                ++view;
            };
        auto flush = [&]() {
            bgfx::frame();
            for (bgfx::FrameBufferHandle fb : fbs) bgfx::destroy(fb);
            fbs.clear();
            view = baseView;
            };

        // 1. Source cube, every mip: your procedural sky, or the equirect HDRI.
        const bool hdri = bgfx::isValid(equirect);
        for (uint8_t m = 0; m < kGfxEnvMips; ++m)
            for (uint8_t f = 0; f < 6; ++f)
                pass(r.envCapture, r.envSource, m, f, uint16_t(kGfxEnvSize >> m), false, hdri ? equirect : r.fallbackAlbedo,
                    glm::vec4(float(f), hdri ? 1.0f : 0.0f, float(m), 0.0f));
        flush();

        // 2. Diffuse irradiance, 3. specular prefilter: mip m holds roughness m / (mips - 1).
        for (uint8_t f = 0; f < 6; ++f)
            pass(r.envIrradianceProg, r.envIrradiance, 0, f, kGfxIrradianceSize, true, r.envSource,
                glm::vec4(float(f), 0.0f, 0.0f, float(kGfxEnvSize)));
        for (uint8_t m = 0; m < kGfxPrefilterMips; ++m)
            for (uint8_t f = 0; f < 6; ++f)
                pass(r.envPrefilterProg, r.envPrefiltered, m, f, std::max<uint16_t>(1, uint16_t(kGfxPrefilterSize >> m)), true, r.envSource,
                    glm::vec4(float(f), 0.0f, float(m) / float(kGfxPrefilterMips - 1), float(kGfxEnvSize)));
        flush();
        return true;
    }
}