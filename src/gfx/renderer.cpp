#include <gfx/renderer.h>
#include <bgfx/defines.h>
#include <app/platform.h>
#include <app/log.h>
#include <entity/camera.h>
#include <entt/entity/registry.hpp>
#include <entt/signal/dispatcher.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <gfx/resource/mesh.h>
#include <gfx/resource/texture.h>

namespace roj {

    namespace {
        constexpr auto kResetFlags = BGFX_RESET_VSYNC | BGFX_RESET_MAXANISOTROPY;   // no MSAA: scene renders to non-MSAA HDR targets, FXAA does the rest
        bool createRenderer(entt::registry& reg, const char* shaderRoot) {
            auto& ctx = reg.ctx();
            ctx.emplace<GfxSettings>();
            ctx.emplace<GfxView>();             // the camera: the application writes it
            ctx.emplace<GfxEnvironment>();
            ctx.emplace<GfxLighting>();
            ctx.emplace<GfxResources>();
            ctx.emplace<GfxTargets>();          // created on first gfxSubmit, at the view's size
            ctx.emplace<GfxExposure>();

            GfxExposure& exposure = ctx.get<GfxExposure>();
            bool ok = gfxCreateResources(ctx.get<GfxResources>(), shaderRoot);
            ok = gfxCreateLighting(ctx.get<GfxLighting>(), ctx.get<GfxSettings>().lighting.shadowAtlasSize, shaderRoot) && ok;
            exposure.target = gfxCreateColorTarget(glm::ivec2(1), bgfx::TextureFormat::R16F);
            return ok && gfxIsValid(exposure.target);
        }

        void destroyRenderer(entt::registry& reg) {
            auto& ctx = reg.ctx();

            gfxDestroyTargets(ctx.get<GfxTargets>());
            gfxDestroyColorTarget(ctx.get<GfxExposure>().target);
            gfxDestroyEnvironment(ctx.get<GfxEnvironment>());
            gfxDestroyLighting(ctx.get<GfxLighting>());
            gfxDestroyResources(ctx.get<GfxResources>());

            ctx.erase<GfxExposure>();
            ctx.erase<GfxTargets>();
            ctx.erase<GfxResources>();
            ctx.erase<GfxLighting>();
            ctx.erase<GfxEnvironment>();
            ctx.erase<GfxView>();
            ctx.erase<GfxSettings>();
        }

        void onWindowResized(const roj::WindowResized& ev) {
            if (ev.pixelSize.x <= 0 || ev.pixelSize.y <= 0) return;   // minimized
            bgfx::SwapChain swapChain;
            swapChain.width = uint32_t(ev.pixelSize.x);
            swapChain.height = uint32_t(ev.pixelSize.y);
            bgfx::reset(kResetFlags, &swapChain);
        }
    } // anonymous namespace

    bool gfxInitialize(entt::registry& reg, const char* shaderRoot, bgfx::RendererType::Enum backend) {
        auto& events = reg.ctx().emplace<entt::dispatcher>();
        auto& winstate = reg.ctx().get<roj::WindowState>();
        auto& nativewin = reg.ctx().get<roj::NativeWindow>();
        bgfx::Init bi{};
        bi.type = backend;
        bi.swapChain.width = winstate.pixelSize.x;
        bi.swapChain.height = winstate.pixelSize.y;
        bi.swapChain.nwh = nativewin.window;
        bi.reset = kResetFlags;   // no MSAA: scene renders to non-MSAA HDR targets, FXAA does the rest
        if (!bgfx::init(bi)) {
            logWrite(LogError, "bgfx::init failed");
            return false;
        }

        bool ok = createRenderer(reg, shaderRoot);
        if (ok && !gfxBakeEnvironment(reg.ctx().get<GfxEnvironment>(), reg.ctx().get<GfxResources>(), kGfxViewShadow)) {
            logWrite(LogError, "environment bake failed");
            ok = false;
        }
        if (!ok) {
            destroyRenderer(reg);
            bgfx::shutdown();
            return false;
        }

        events.sink<roj::WindowResized>().connect<&onWindowResized>();
        return true;
    }

    void gfxSubmit(entt::registry& reg) {
        auto& ctx = reg.ctx();
        const auto& camera = ctx.get<roj::Camera>();
        const auto& window = ctx.get<roj::WindowState>();
        auto& mainView = ctx.get<roj::GfxView>();
        mainView.origin = glm::ivec2(0);
        mainView.size = window.minimized ? glm::ivec2(0) : window.pixelSize;
        if (mainView.size.x <= 0 || mainView.size.y <= 0) return;

        roj::cameraViewMatrix(camera, glm::value_ptr(mainView.view));
        roj::cameraProjMatrix(camera, float(mainView.size.x) / float(mainView.size.y), bgfx::getCaps()->homogeneousDepth, glm::value_ptr(mainView.projection));


        const GfxSettings& s = ctx.get<GfxSettings>();
        const GfxResources& r = ctx.get<GfxResources>();
        const GfxEnvironment& env = ctx.get<GfxEnvironment>();
        GfxLighting& lighting = ctx.get<GfxLighting>();
        GfxExposure& exposure = ctx.get<GfxExposure>();
        GfxTargets& t = ctx.get<GfxTargets>();

        if (t.size != mainView.size) {                                         // first use and resize
            exposure.valid = false;                                          // the adapted value belongs to the old frame
            if (!gfxCreateTargets(t, mainView.size)) {
                logWrite(LogError, "render targets failed");
                return;
            }
        }

        // ---- what to draw
        gfxPrepareLights(reg, mainView, s.lighting, s.sky, lighting);
        std::vector<GfxDrawable> drawables;
        gfxGatherDrawables(reg, drawables);
        gfxPlaceViewModels(mainView, drawables);
        GfxDrawLists lists;
        gfxBuildDrawLists(mainView, drawables, lists);

        // ---- the pipeline. The scene is rendered offscreen, from the camera's point of view
        const GfxView depthView = gfxOffscreen(mainView, t.depthFb);
        const GfxView hdrView = gfxOffscreen(mainView, t.hdrFb);
        const bgfx::TextureHandle none = BGFX_INVALID_HANDLE;

        for (size_t i = 0; i < lighting.shadowViews.size(); ++i)
            gfxPassDepth(reg, r, lighting.shadowViews[i], lists.casters, bgfx::ViewId(kGfxViewShadow + i), "shadow");
        gfxPassClusterLights(r, mainView, lighting, kGfxViewClusters);
        gfxPassDepth(reg, r, depthView, lists.opaque, kGfxViewDepth, "depth prepass");
        if (s.ssao.enabled)
            gfxPassSSAO(r, s.ssao, mainView, t.depth, t.ao, t.aoScratch, kGfxViewSsao);

        gfxPassOpaque(reg, r, hdrView, { lighting, env, s.ssao.enabled ? t.ao.tex : none }, lists.opaque, kGfxViewOpaque);
        if (s.sky.enabled)
            gfxPassSky(r, s.sky, hdrView, env.source, kGfxViewSky);
        // The AO buffer holds what lies *behind* a transparent surface, so it gets none.
        gfxPassTransparent(reg, r, hdrView, { lighting, env, none }, lists.blend, kGfxViewTransparent);

        if (s.exposure.automatic)
            gfxPassAutoExposure(r, s.exposure, t.hdr, exposure, kGfxViewExposure);
        if (s.bloom.enabled)
            gfxPassBloom(r, s.bloom, t.hdr, mainView.size, t.bloom, kGfxViewBloom);

        const GfxTonemapInputs tonemap{
            t.hdr,
            s.bloom.enabled ? t.bloom[0].tex : none,
            s.bloom.intensity,
            s.exposure.automatic ? exposure.target.tex : none,
        };
        gfxPassTonemap(r, s.tonemap, tonemap, t.ldr, kGfxViewTonemap);
        gfxPassPresent(r, s.present, mainView, t.ldr.tex, kGfxViewFxaa);

        bgfx::frame();
    }

    void gfxShutdown(entt::registry& reg) {
        reg.clear<roj::GfxMeshData>();
        reg.clear<roj::GfxTextureData>();
        destroyRenderer(reg);
        bgfx::shutdown();
    }

} // namespace roj
