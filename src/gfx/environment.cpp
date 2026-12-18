#include <gfx/renderer.h>
#include <app/log.h>
#include <algorithm>
#include <vector>

namespace roj {
    bool gfxBakeEnvironment(GfxEnvironment& env, const GfxEnvBakeContext& res, uint16_t firstView,
        bgfx::TextureHandle equirect) {
        if (!bgfx::isValid(res.capture) || !bgfx::isValid(res.irradiance) || !bgfx::isValid(res.prefilter)
            || !bgfx::isValid(res.triangle)) {
            return false;
        }

        gfxDestroyEnvironment(env);

        const uint64_t rt = BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_W_CLAMP;
        const auto fmt = bgfx::TextureFormat::RGBA16F;
        env.source = bgfx::createTextureCube(kGfxEnvSize, true, 1, fmt, rt);
        env.irradiance = bgfx::createTextureCube(kGfxIrradianceSize, false, 1, fmt, rt);
        env.prefiltered = bgfx::createTextureCube(kGfxPrefilterSize, true, 1, fmt, rt);

        const bool hdri = bgfx::isValid(equirect);
        bgfx::TextureHandle dummy2D = BGFX_INVALID_HANDLE;
        if (!hdri) {
            const uint32_t white = 0xffffffffu;
            dummy2D = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0,
                bgfx::copy(&white, sizeof(white)));
        }

        const bgfx::Caps* caps = bgfx::getCaps();
        const glm::vec4 postParams(
            caps->originBottomLeft ? 1.0f : 0.0f,
            caps->homogeneousDepth ? 1.0f : 0.0f,
            0.0f, 0.0f);

        std::vector<bgfx::FrameBufferHandle> fbs;
        uint16_t view = firstView;

        // Renders one face of one mip. The mips of the source are each rendered directly (rather than
        // auto-generated) so the result doesn't depend on a back end's mip-generation support.
        auto pass = [&](bgfx::ProgramHandle prog, bgfx::TextureHandle dst, uint8_t mip, uint8_t face, uint16_t size,
            bool srcIsCube, bgfx::TextureHandle src, const glm::vec4& bake) {
                bgfx::Attachment att;
                att.init(dst, bgfx::Access::Write, face, 1, mip, BGFX_ATTACHMENT_NONE);   // older bgfx: drop the "1" (numLayers)
                const bgfx::FrameBufferHandle fb = bgfx::createFrameBuffer(1, &att, false);
                fbs.push_back(fb);

                bgfx::setViewName(view, "environment bake");
                bgfx::setViewFrameBuffer(view, fb);
                bgfx::setViewRect(view, 0, 0, size, size);
                bgfx::setViewClear(view, BGFX_CLEAR_NONE);
                bgfx::setTexture(0, srcIsCube ? res.cube : res.io.input, src);
                bgfx::setUniform(res.bake, &bake);
                bgfx::setUniform(res.io.common, &postParams);
                bgfx::setVertexBuffer(0, res.triangle);
                bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
                bgfx::submit(view, prog);
                ++view;
            };
        auto flush = [&]() {
            bgfx::frame();
            for (bgfx::FrameBufferHandle fb : fbs) bgfx::destroy(fb);
            fbs.clear();
            view = firstView;
            };

        // 1. Source cube, every mip: your procedural sky, or the equirect HDRI.
        for (uint8_t m = 0; m < kGfxEnvMips; ++m)
            for (uint8_t f = 0; f < 6; ++f)
                pass(res.capture, env.source, m, f, uint16_t(kGfxEnvSize >> m), false, hdri ? equirect : dummy2D,
                    glm::vec4(float(f), hdri ? 1.0f : 0.0f, float(m), 0.0f));
        flush();

        // 2. Diffuse irradiance, 3. specular prefilter: mip m holds roughness m / (mips - 1).
        for (uint8_t f = 0; f < 6; ++f)
            pass(res.irradiance, env.irradiance, 0, f, kGfxIrradianceSize, true, env.source,
                glm::vec4(float(f), 0.0f, 0.0f, float(kGfxEnvSize)));
        for (uint8_t m = 0; m < kGfxPrefilterMips; ++m)
            for (uint8_t f = 0; f < 6; ++f)
                pass(res.prefilter, env.prefiltered, m, f, std::max<uint16_t>(1, uint16_t(kGfxPrefilterSize >> m)), true, env.source,
                    glm::vec4(float(f), 0.0f, float(m) / float(kGfxPrefilterMips - 1), float(kGfxEnvSize)));
        flush();

        gfxRelease(dummy2D);
        return true;
    }

}