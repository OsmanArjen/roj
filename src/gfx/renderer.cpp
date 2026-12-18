#include <gfx/renderer.h>
#include <bgfx/defines.h>
#include <app/log.h>

#include <bimg/bimg.h>
#include <entt/entity/registry.hpp>
#include <gfx/light.h>
#include "internal/texture_impl.h"   // internal: image / texture registry hooks

// The composition root: owns the renderer's context variables and wires the passes together.
namespace roj {

    namespace {

        bool createRenderer(entt::registry& reg, const char* shaderRoot) {
            auto& ctx = reg.ctx();

            // Add everything before holding references: adding to the context can move what is already in it.
            // emplace keeps a value that is already there, e.g. settings the application provided.
            ctx.emplace<GfxSettings>();
            ctx.emplace<GfxView>();             // the camera: the application writes it
            ctx.emplace<GfxEnvironment>();
            ctx.emplace<GfxLighting>();
            ctx.emplace<GfxResources>();
            ctx.emplace<GfxTargets>();          // created on first gfxSubmit, at the view's size
            ctx.emplace<GfxExposure>();
            ctx.emplace<GfxEnvBakeContext>();

            GfxResources& resources = ctx.get<GfxResources>();
            GfxExposure& exposure = ctx.get<GfxExposure>();

            bool ok = gfxCreateResources(resources, shaderRoot);
            ok = gfxCreateEnvBakeContext(ctx.get<GfxEnvBakeContext>(), shaderRoot, resources.triangle) && ok;
            exposure.target = gfxCreateColorTarget(glm::ivec2(1), bgfx::TextureFormat::R16F);
            gfxCreateLighting(ctx.get<GfxLighting>(), ctx.get<GfxSettings>().lighting.shadowAtlasSize);
            ok = gfxCreateLightBuffers(ctx.get<GfxLighting>(), shaderRoot) && ok;
            return ok && gfxIsValid(exposure.target);
        }

        void destroyRenderer(entt::registry& reg) {
            auto& ctx = reg.ctx();

            gfxDestroyTargets(ctx.get<GfxTargets>());
            gfxDestroyColorTarget(ctx.get<GfxExposure>().target);
            gfxDestroyEnvBakeContext(ctx.get<GfxEnvBakeContext>());
            gfxDestroyEnvironment(ctx.get<GfxEnvironment>());
            gfxDestroyLightBuffers(ctx.get<GfxLighting>());
            gfxDestroyLighting(ctx.get<GfxLighting>());
            gfxDestroyResources(ctx.get<GfxResources>());

            ctx.erase<GfxEnvBakeContext>();
            ctx.erase<GfxExposure>();
            ctx.erase<GfxTargets>();
            ctx.erase<GfxResources>();
            ctx.erase<GfxLighting>();
            ctx.erase<GfxEnvironment>();
            ctx.erase<GfxView>();
            ctx.erase<GfxSettings>();
        }

    } // anonymous namespace

    // =================================================================================================================
    // Environment bake resources (the bake itself lives with the environment code)
    // =================================================================================================================
    bool gfxCreateEnvBakeContext(GfxEnvBakeContext& r, const char* root, bgfx::VertexBufferHandle triangle) {
        r.triangle = triangle;
        bool ok = gfxCreateProgram(r.capture, root, "fullscreen", "env_capture");
        ok = gfxCreateProgram(r.irradiance, root, "fullscreen", "env_irradiance") && ok;
        ok = gfxCreateProgram(r.prefilter, root, "fullscreen", "env_prefilter") && ok;
        r.cube = bgfx::createUniform("s_cube", bgfx::UniformType::Sampler);
        r.bake = bgfx::createUniform("u_envBake", bgfx::UniformType::Vec4);
        gfxCreateFullscreenUniforms(r.io);
        return ok;
    }

    void gfxDestroyEnvBakeContext(GfxEnvBakeContext& r) {
        gfxReleaseAll(r.capture, r.irradiance, r.prefilter, r.cube, r.bake);
        gfxDestroyFullscreenUniforms(r.io);
        r.triangle = BGFX_INVALID_HANDLE;
    }

    // =================================================================================================================
    // Entry points
    // =================================================================================================================
    bool gfxInitialize(entt::registry& reg, const GfxInit& gi) {
        bgfx::Init bi{};
        bi.type = gi.type;
        bi.swapChain.width = gi.resolution.x;
        bi.swapChain.height = gi.resolution.y;
        bi.swapChain.nwh = gi.nwh;
        bi.reset = BGFX_RESET_VSYNC | BGFX_RESET_MAXANISOTROPY;   // no MSAA: scene renders to non-MSAA HDR targets, FXAA does the rest
        if (!bgfx::init(bi)) {
            logWrite(LogError, "bgfx::init failed");
            return false;
        }

        bool ok = createRenderer(reg, gi.shaderRoot);
        if (ok && !gfxBakeEnvironment(reg.ctx().get<GfxEnvironment>(), reg.ctx().get<GfxEnvBakeContext>(), kGfxViewShadow)) {
            logWrite(LogError, "environment bake failed");
            ok = false;
        }
        if (!ok) {
            destroyRenderer(reg);
            bgfx::shutdown();
            return false;
        }

        reg.on_construct<std::shared_ptr<bimg::ImageContainer>>().connect<&internal::onImageConstruct>();
        reg.on_destroy<std::shared_ptr<bimg::ImageContainer>>().connect<&internal::onImageDestroy>();
        reg.on_destroy<bgfx::TextureHandle>().connect<&internal::onTextureDestroy>();
        return true;
    }

    // The frame. Read top to bottom:
    //
    //   pass          seen from       reads                              writes
    //   shadows       shadow views    casters                            lighting.shadowAtlas
    //   clusters      camera          lighting.lightBuffer               lighting.clusterBuffer      (compute)
    //   depth         camera          opaque                             depth
    //   ssao          camera          depth                              ao (aoScratch in between)
    //   opaque        camera          lighting, environment, ao, depth   hdr
    //   sky           camera          environment cube, depth            hdr
    //   transparent   camera          lighting, environment, ao, depth   hdr
    //   exposure      -               hdr                                exposure (1x1)
    //   bloom         -               hdr                                bloom[0..]
    //   tonemap       -               hdr, bloom[0], exposure            ldr
    //   present       camera's rect   ldr                                camera.target
    void gfxSubmit(entt::registry& reg) {
        auto& ctx = reg.ctx();
        const GfxView& camera = ctx.get<GfxView>();
        if (camera.size.x <= 0 || camera.size.y <= 0) return;                // minimized

        const GfxSettings& s = ctx.get<GfxSettings>();
        const GfxResources& r = ctx.get<GfxResources>();
        const GfxEnvironment& env = ctx.get<GfxEnvironment>();
        GfxLighting& lighting = ctx.get<GfxLighting>();
        GfxExposure& exposure = ctx.get<GfxExposure>();
        GfxTargets& t = ctx.get<GfxTargets>();

        if (t.size != camera.size) {                                         // first use and resize
            exposure.valid = false;                                          // the adapted value belongs to the old frame
            if (!gfxCreateTargets(t, camera.size)) {
                logWrite(LogError, "render targets failed");
                return;
            }
        }

        // ---- what to draw
        gfxPrepareLights(reg, camera, s.lighting, s.sky, lighting);
        std::vector<GfxDrawable> drawables;
        gfxGatherDrawables(reg, drawables);
        gfxPlaceViewModels(camera, drawables);
        GfxDrawLists lists;
        gfxBuildDrawLists(camera, drawables, lists);

        // ---- the pipeline. The scene is rendered offscreen, from the camera's point of view
        const GfxView depthView = gfxOffscreen(camera, t.depthFb);
        const GfxView hdrView = gfxOffscreen(camera, t.hdrFb);
        const bgfx::TextureHandle none = BGFX_INVALID_HANDLE;

        for (size_t i = 0; i < lighting.shadowViews.size(); ++i)
            gfxPassDepth(reg, r, lighting.shadowViews[i], lists.casters, bgfx::ViewId(kGfxViewShadow + i), "shadow");
        gfxPassClusterLights(r, camera, lighting, kGfxViewClusters);
        gfxPassDepth(reg, r, depthView, lists.opaque, kGfxViewDepth, "depth prepass");
        if (s.ssao.enabled)
            gfxPassSSAO(r, s.ssao, camera, t.depth, t.ao, t.aoScratch, kGfxViewSsao);

        const GfxForwardInputs forward{ lighting, env, s.ssao.enabled ? t.ao.tex : none };
        gfxPassOpaque(reg, r, hdrView, forward, lists.opaque, kGfxViewOpaque);
        if (s.sky.enabled)
            gfxPassSky(r, s.sky, hdrView, env.source, kGfxViewSky);
        gfxPassTransparent(reg, r, hdrView, forward, lists.blend, kGfxViewTransparent);

        if (s.exposure.automatic)
            gfxPassAutoExposure(r, s.exposure, t.hdr, exposure, kGfxViewExposure);
        if (s.bloom.enabled)
            gfxPassBloom(r, s.bloom, t.hdr, camera.size, t.bloom, kGfxViewBloom);

        const GfxTonemapInputs tonemap{
            t.hdr,
            s.bloom.enabled ? t.bloom[0].tex : none,
            s.bloom.intensity,
            s.exposure.automatic ? exposure.target.tex : none,
        };
        gfxPassTonemap(r, s.tonemap, tonemap, t.ldr, kGfxViewTonemap);
        gfxPassPresent(r, s.present, camera, t.ldr.tex, kGfxViewFxaa);

        bgfx::frame();
    }

    void gfxShutdown(entt::registry& reg) {
        reg.clear<roj::GfxMeshData>();
        destroyRenderer(reg);
        bgfx::shutdown();
    }

} // namespace roj
