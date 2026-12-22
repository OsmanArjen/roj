#include <gfx/renderer.h>
#include <algorithm>
#include <vector>

namespace roj {
    // The bake submits one bgfx view per face per mip, in two batches with a frame between them.
    constexpr uint32_t kBakeViewsSource = 6u * kGfxEnvMips;
    constexpr uint32_t kBakeViewsFiltered = 6u * (1u + kGfxPrefilterMips);
    static_assert(kBakeViewsSource <= kGfxMaxShadowViews && kBakeViewsFiltered <= kGfxMaxShadowViews,
        "gfxInitialize bakes the environment on the shadow views");

    bool gfxBakeEnvironment(GfxEnvironment& env, const GfxResources& r, bgfx::ViewId firstView, bgfx::TextureHandle equirect) {
        const GfxPrograms& p = r.programs;
        if (!bgfx::isValid(p.envCapture) || !bgfx::isValid(p.envIrradiance) || !bgfx::isValid(p.envPrefilter)
            || !bgfx::isValid(r.triangle)) {
            return false;
        }

        gfxDestroyEnvironment(env);

        const uint64_t rt = BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_W_CLAMP;
        const auto fmt = bgfx::TextureFormat::RGBA16F;
        env.source = bgfx::createTextureCube(kGfxEnvSize, true, 1, fmt, rt);
        env.irradiance = bgfx::createTextureCube(kGfxIrradianceSize, false, 1, fmt, rt);
        env.prefiltered = bgfx::createTextureCube(kGfxPrefilterSize, true, 1, fmt, rt);

        const bool hdri = bgfx::isValid(equirect);
        std::vector<bgfx::FrameBufferHandle> fbs;
        bgfx::ViewId view = firstView;

        // Renders one face of one mip. The mips of the source are each rendered directly (rather than
        // auto-generated) so the result doesn't depend on a back end's mip-generation support.
        auto pass = [&](bgfx::ProgramHandle prog, bgfx::TextureHandle dst, uint8_t mip, uint8_t face, uint16_t size,
            bgfx::UniformHandle sampler, bgfx::TextureHandle src, const glm::vec4& bake) {
                bgfx::Attachment att;
                att.init(dst, bgfx::Access::Write, face, 1, mip, BGFX_ATTACHMENT_NONE);   // older bgfx: drop the "1" (numLayers)
                const bgfx::FrameBufferHandle fb = bgfx::createFrameBuffer(1, &att, false);
                fbs.push_back(fb);

                bgfx::setViewName(view, "environment bake");
                bgfx::setViewFrameBuffer(view, fb);
                bgfx::setViewRect(view, 0, 0, size, size);
                bgfx::setViewClear(view, BGFX_CLEAR_NONE);
                bgfx::setTexture(0, sampler, src);
                bgfx::setUniform(r.uniforms.u_envBake, &bake);
                bgfx::setVertexBuffer(0, r.triangle);
                bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
                bgfx::submit(view, prog);
                ++view;
            };
        // Renders what was submitted, then lets go of the framebuffers and of the views that pointed at them.
        auto flush = [&]() {
            bgfx::frame();
            for (bgfx::ViewId v = firstView; v < view; ++v) bgfx::setViewFrameBuffer(v, BGFX_INVALID_HANDLE);
            for (bgfx::FrameBufferHandle fb : fbs) bgfx::destroy(fb);
            fbs.clear();
            view = firstView;
            };

        // 1. Source cube, every mip: the procedural sky, or the equirect HDRI (s_input is a white dummy without one).
        for (uint8_t m = 0; m < kGfxEnvMips; ++m)
            for (uint8_t f = 0; f < 6; ++f)
                pass(p.envCapture, env.source, m, f, uint16_t(kGfxEnvSize >> m), r.uniforms.s_input, hdri ? equirect : r.fallback.white,
                    glm::vec4(float(f), hdri ? 1.0f : 0.0f, float(m), 0.0f));
        flush();

        // 2. Diffuse irradiance, 3. specular prefilter: mip m holds roughness m / (mips - 1).
        for (uint8_t f = 0; f < 6; ++f)
            pass(p.envIrradiance, env.irradiance, 0, f, kGfxIrradianceSize, r.uniforms.s_cube, env.source,
                glm::vec4(float(f), 0.0f, 0.0f, float(kGfxEnvSize)));
        for (uint8_t m = 0; m < kGfxPrefilterMips; ++m)
            for (uint8_t f = 0; f < 6; ++f)
                pass(p.envPrefilter, env.prefiltered, m, f, std::max<uint16_t>(1, uint16_t(kGfxPrefilterSize >> m)), r.uniforms.s_cube,
                    env.source, glm::vec4(float(f), 0.0f, float(m) / float(kGfxPrefilterMips - 1), float(kGfxEnvSize)));
        flush();
        return true;
    }

    void gfxDestroyEnvironment(GfxEnvironment& e) {
        gfxReleaseAll(e.source, e.irradiance, e.prefiltered);
    }

}
