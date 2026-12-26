#include <gfx/renderer.h>
#include <bgfx/defines.h>
#include <app/log.h>
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <cmath>

#include <bx/timer.h>

#include <entt/entity/registry.hpp>
#include <entity/transform.h>
#include <gfx/resource/texture.h>

namespace roj {

    // =================================================================================================================
    // 1. Constants and thin wrappers over bgfx
    // =================================================================================================================
    namespace {

        // Texture and buffer stages (bgfx has one set of slots for both). They must match the shaders.
        enum : uint8_t {
            // material textures (fs_static_forward.sc)
            kStageAlbedo = 0, kStageNormal = 1, kStageMetalRough = 2, kStageEmissive = 3, kStageOcclusion = 4,
            // scene-wide lighting and environment (lights.sh)
            kStageLights = 5, kStageClusters = 6, kStageShadowAtlas = 7, kStageIrradiance = 8, kStagePrefiltered = 9,
            kStageSsao = 10,
        };

        constexpr uint32_t kClamp = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
        constexpr uint32_t kClampPoint = kClamp | BGFX_SAMPLER_POINT;
        constexpr uint32_t kShadowSampler = kClamp | BGFX_SAMPLER_COMPARE_LEQUAL;

        // Premultiplied alpha over the HDR scene, no depth writes: transparent surfaces.
        constexpr uint64_t kStatePremultiplied =
            BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LESS | BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA);

        void setVec4(bgfx::UniformHandle uniform, const glm::vec4& v) { bgfx::setUniform(uniform, glm::value_ptr(v)); }

        void setViewCamera(bgfx::ViewId id, const GfxView& view) {
            bgfx::setViewTransform(id, glm::value_ptr(view.view), glm::value_ptr(view.projection));
        }

        void setViewOutput(bgfx::ViewId id, const char* name, bgfx::FrameBufferHandle fb, glm::ivec2 origin, glm::ivec2 size,
            uint16_t clear = BGFX_CLEAR_NONE, uint32_t rgba = 0) {
            bgfx::setViewName(id, name);
            bgfx::setViewFrameBuffer(id, fb);
            bgfx::setViewRect(id, uint16_t(origin.x), uint16_t(origin.y), uint16_t(size.x), uint16_t(size.y));
            bgfx::setViewClear(id, clear, rgba, 1.0f, 0);
        }

        // Sets up bgfx view `id` to show a GfxView: where it draws and what it sees.
        void beginView(bgfx::ViewId id, const char* name, const GfxView& view, uint16_t clear = BGFX_CLEAR_NONE) {
            setViewOutput(id, name, view.target, view.origin, view.size, clear, view.clearRgba);
            setViewCamera(id, view);
        }
        // Sets up bgfx view `id` to fill one of our own targets: a destination without a camera.
        void beginView(bgfx::ViewId id, const char* name, const GfxColorTarget& target) {
            setViewOutput(id, name, target.fb, glm::ivec2(0), target.size);
        }

        // Draws the fullscreen triangle. Bind textures and uniforms first.
        void fullscreen(const GfxResources& r, bgfx::ViewId id, bgfx::ProgramHandle program, uint64_t state = BGFX_STATE_WRITE_RGB) {
            bgfx::setVertexBuffer(0, r.triangle);
            bgfx::setState(state);
            bgfx::submit(id, program);
        }

        // y flip, homogeneous depth and a per-pass flag; every fullscreen pass that cares calls this.
        void setPost(const GfxResources& r, float flag = 0.0f) {
            const bgfx::Caps* caps = bgfx::getCaps();
            setVec4(r.uniforms.u_postParams, { caps->originBottomLeft ? -1.0f : 1.0f, caps->homogeneousDepth ? 1.0f : 0.0f, flag, 0.0f });
        }

        bgfx::TextureHandle resolveTexture(entt::registry& reg, entt::entity e, bgfx::TextureHandle fallback) {
            if (e == entt::null) return fallback;
            const auto* t = reg.try_get<GfxTextureHandle>(e);
            return t && t->valid() ? bgfx::TextureHandle{ t->idx } : fallback;
        }
        bgfx::TextureHandle orWhite(const GfxResources& r, bgfx::TextureHandle t) { return bgfx::isValid(t) ? t : r.fallback.white; }

    } // anonymous namespace

    // =================================================================================================================
    // 2. Scene drawables
    // =================================================================================================================
    namespace {

        bool visible(const GfxFrustum& f, const GfxDrawable& d) {
            return d.sphere.w < 0.0f || gfxSphereVisible(f, glm::vec3(d.sphere), d.sphere.w);
        }

    } // anonymous namespace

    void gfxGatherDrawables(entt::registry& reg, std::vector<GfxDrawable>& out) {
        auto objects = reg.view<GfxMeshInstance, GfxPbrMaterial, Transform::GlobalMatrix>();
        for (auto&& [entity, instance, material, global] : objects.each()) {
            const GfxMeshHandle* mesh = reg.try_get<GfxMeshHandle>(instance.id);
            if (!mesh || !mesh->valid()) continue;
            GfxDrawable d;
            d.mesh = mesh; d.material = &material;
            const SkinPalette* skin = reg.try_get<SkinPalette>(entity);
            d.skin = (skin && !skin->matrices.empty()) ? skin : nullptr;
            const GfxVisibility* visibility = reg.try_get<GfxVisibility>(entity);
            d.layers = visibility ? visibility->layers : kGfxLayerWorld;
            d.castShadows = visibility ? visibility->castShadows : true;
            d.viewModel = reg.try_get<GfxViewModel>(entity);
            d.model = d.world = global;
            d.sphere = glm::vec4(0, 0, 0, -1);
            if (!d.skin)   // a skinned mesh moves away from its bind-pose bounds, so it is never culled
                if (const GfxBounds* b = reg.try_get<GfxBounds>(instance.id)) {
                    const float s = std::max({ glm::length(glm::vec3(d.model[0])), glm::length(glm::vec3(d.model[1])),
                                               glm::length(glm::vec3(d.model[2])) });
                    d.sphere = glm::vec4(glm::vec3(d.model * glm::vec4(b->center, 1.0f)), b->radius * s);
                }
            out.push_back(d);
        }
    }

    void gfxPlaceViewModels(const GfxView& camera, std::vector<GfxDrawable>& all) {
        for (GfxDrawable& d : all) {
            if (!d.viewModel) continue;
            d.model = gfxViewModelMatrix(camera, *d.viewModel) * d.world;   // drawn squashed, still lit through `world`
            d.sphere.w = -1.0f;       // never culled
            d.castShadows = false;    // a shrunken mesh would cast a wrong shadow
        }
    }

    void gfxBuildDrawLists(const GfxView& camera, const std::vector<GfxDrawable>& all, GfxDrawLists& out) {
        const GfxFrustum frustum = gfxFrustum(camera);

        for (const GfxDrawable& d : all) {
            const bool blend = d.material->alphaMode == GfxAlphaMode::Blend;
            if (!blend && d.castShadows) out.casters.push_back(&d);   // shadows ignore the camera's layers
            if ((d.layers & camera.layers) && visible(frustum, d)) (blend ? out.blend : out.opaque).push_back(&d);
        }

        // Blending depends on order and the transparent pass draws in submission order: farthest first.
        const float forward = gfxForward(camera);
        auto depth = [&](const GfxDrawable* d) { return forward * (camera.view * d->model[3]).z; };
        std::stable_sort(out.blend.begin(), out.blend.end(),
            [&](const GfxDrawable* a, const GfxDrawable* b) { return depth(a) > depth(b); });
    }

    // =================================================================================================================
    // 3. Draw state binding and draw loops
    //    bgfx forgets draw state after each submit, so everything is re-set per draw.
    // =================================================================================================================
    namespace {

        // u_model[0] places the vertices, u_model[1] orients the tangent frame (see vs_static_forward.sc).
        void drawMesh(const GfxUniforms& u, const GfxDrawable& d) {
            const glm::mat4 transforms[2] = { d.model, d.world };
            bgfx::setTransform(glm::value_ptr(transforms[0]), 2);
            bgfx::setVertexBuffer(0, bgfx::VertexBufferHandle{ d.mesh->vbh });
            bgfx::setIndexBuffer(bgfx::IndexBufferHandle{ d.mesh->ibh });
            if (d.skin) {
                const uint16_t count = uint16_t(std::min<size_t>(d.skin->matrices.size(), kGfxMaxJoints));
                bgfx::setUniform(u.u_joints, d.skin->matrices.data(), count);
            }
        }

        // The parts of the material that decide alpha-test coverage; shared by the forward and the masked depth draws.
        void bindAlphaInputs(entt::registry& reg, const GfxResources& r, const GfxPbrMaterial& m) {
            const GfxUniforms& u = r.uniforms;
            bgfx::setTexture(kStageAlbedo, u.u_albedo, resolveTexture(reg, m.albedo, r.fallback.white));
            setVec4(u.u_baseColorFactor, m.baseColor);
            setVec4(u.u_alphaParams, { m.alphaCutoff, float(m.alphaMode), m.doubleSided ? 1.0f : 0.0f, 0.0f });
        }

        void bindMaterial(entt::registry& reg, const GfxResources& r, const GfxPbrMaterial& m) {
            const GfxUniforms& u = r.uniforms;
            const bgfx::TextureHandle white = r.fallback.white;
            bindAlphaInputs(reg, r, m);
            bgfx::setTexture(kStageNormal, u.u_normal, resolveTexture(reg, m.normal, r.fallback.normal));
            bgfx::setTexture(kStageMetalRough, u.u_metallicroughness, resolveTexture(reg, m.metallicRoughness, white));
            bgfx::setTexture(kStageEmissive, u.u_emissive, resolveTexture(reg, m.emissive, white));
            bgfx::setTexture(kStageOcclusion, u.u_occlusion, resolveTexture(reg, m.occlusion, white));
            setVec4(u.u_emissiveFactor, glm::vec4(m.emissiveFactor, 0.0f));
            setVec4(u.u_materialParams, { m.metallicFactor, m.roughnessFactor, m.normalScale, m.occlusionStrength });
        }

        void bindScene(const GfxResources& r, const GfxForwardInputs& in) {
            const GfxUniforms& u = r.uniforms;
            const GfxLighting& l = in.lighting;
            bgfx::setBuffer(kStageLights, l.lightBuffer, bgfx::Access::Read);
            bgfx::setBuffer(kStageClusters, l.clusterBuffer, bgfx::Access::Read);
            bgfx::setTexture(kStageShadowAtlas, u.s_shadowAtlas, l.shadowAtlas, kShadowSampler);
            bgfx::setTexture(kStageIrradiance, u.s_irradiance, in.environment.irradiance);
            bgfx::setTexture(kStagePrefiltered, u.s_prefiltered, in.environment.prefiltered);
            bgfx::setTexture(kStageSsao, u.s_ssao, orWhite(r, in.ssao));
            setVec4(u.u_camPos, l.frame.camPos);
            setVec4(u.u_lightParams, l.frame.lightParams);
            setVec4(u.u_clusterDim, l.frame.clusterDim);
            setVec4(u.u_clusterSlice, l.frame.clusterSlice);
            setVec4(u.u_envParams, l.frame.envParams);
        }

        void drawForward(entt::registry& reg, const GfxResources& r, const GfxForwardInputs& in, const GfxDrawList& list,
            bgfx::ViewId id, uint64_t state) {
            for (const GfxDrawable* d : list) {
                drawMesh(r.uniforms, *d);
                bindMaterial(reg, r, *d->material);
                bindScene(r, in);
                bgfx::setState(state | (d->material->doubleSided ? 0 : BGFX_STATE_CULL_CCW));
                bgfx::submit(id, d->skin ? r.programs.forwardSkinned : r.programs.forwardStatic);
            }
        }

    } // anonymous namespace

    // =================================================================================================================
    // 4. Passes, in pipeline order
    //    The depth and forward passes use the same vertex shaders: identical depths, which the EQUAL test needs.
    // =================================================================================================================

    // depth only: each shadow view renders the casters into its atlas tile, and the camera's prepass fills the
    // depth buffer the main passes then test against. Masked materials are cut out here, once, for the whole frame.
    void gfxPassDepth(entt::registry& reg, const GfxResources& r, const GfxView& view,
        const GfxDrawList& list, bgfx::ViewId id, const char* name) {
        beginView(id, name, view, BGFX_CLEAR_DEPTH);
        bgfx::touch(id);   // clear even when nothing is visible

        const GfxPrograms& p = r.programs;
        const GfxFrustum frustum = gfxFrustum(view);
        for (const GfxDrawable* d : list) {
            if (!visible(frustum, *d)) continue;
            const GfxPbrMaterial& m = *d->material;
            const bool masked = m.alphaMode == GfxAlphaMode::Mask, skinned = d->skin != nullptr;
            drawMesh(r.uniforms, *d);
            if (masked) bindAlphaInputs(reg, r, m);
            bgfx::setState(BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LESS | (m.doubleSided ? 0 : BGFX_STATE_CULL_CCW));
            bgfx::submit(id, masked ? (skinned ? p.depthMaskedSkinned : p.depthMaskedStatic)
                : (skinned ? p.depthSkinned : p.depthStatic));
        }
    }

    // light binning: one thread per cluster, reads the light buffer, writes the cluster buffer
    void gfxPassClusterLights(const GfxResources& r, const GfxView& camera, const GfxLighting& lighting, bgfx::ViewId id) {
        const GfxUniforms& u = r.uniforms;
        bgfx::setViewName(id, "light clusters");
        setViewCamera(id, camera);   // the shader reads u_view
        setVec4(u.u_camPos, lighting.frame.camPos);
        setVec4(u.u_lightParams, lighting.frame.lightParams);
        setVec4(u.u_clusterDim, lighting.frame.clusterDim);
        setVec4(u.u_clusterSlice, lighting.frame.clusterSlice);
        setVec4(u.u_clusterProj, lighting.frame.clusterProj);
        bgfx::setBuffer(0, lighting.lightBuffer, bgfx::Access::Read);
        bgfx::setBuffer(1, lighting.clusterBuffer, bgfx::Access::Write);
        bgfx::dispatch(id, lighting.clusterProgram, (kGfxClusterCount + kGfxClusterGroupSize - 1) / kGfxClusterGroupSize);
    }

    // GTAO + separable plane-aware blur
    void gfxPassSSAO(const GfxResources& r, const GfxSSAOSettings& s, const GfxView& camera, bgfx::TextureHandle depth,
        const GfxColorTarget& ao, const GfxColorTarget& scratch, bgfx::ViewId firstId) {
        const GfxUniforms& u = r.uniforms;
        // Pixels spanned by one world unit at distance 1; the shader divides by the pixel's view depth.
        const float pixelsPerUnit = 0.5f * float(ao.size.y) * glm::abs(camera.projection[1][1]);

        beginView(firstId, "ssao", ao);
        setViewCamera(firstId, camera);
        bgfx::setTexture(0, u.s_input, depth, kClampPoint);
        setVec4(u.u_ssaoParams, { s.radius, s.intensity, s.bias, pixelsPerUnit });
        setPost(r);
        fullscreen(r, firstId, r.programs.ssao);

        // ao -> scratch (horizontal) -> ao (vertical)
        auto blur = [&](bgfx::ViewId id, const char* name, bgfx::TextureHandle src, const GfxColorTarget& dst, const glm::vec4& step) {
            beginView(id, name, dst);
            setViewCamera(id, camera);
            bgfx::setTexture(0, u.s_input, src, kClamp);
            bgfx::setTexture(1, u.s_input1, depth, kClampPoint);
            setVec4(u.u_blurDir, step);
            setPost(r);
            fullscreen(r, id, r.programs.ssaoBlur);
            };
        const glm::vec2 texel = 1.0f / glm::vec2(ao.size);
        blur(bgfx::ViewId(firstId + 1), "ssao blur h", ao.tex, scratch, { texel.x, 0.0f, 0.0f, 0.0f });
        blur(bgfx::ViewId(firstId + 2), "ssao blur v", scratch.tex, ao, { 0.0f, texel.y, 0.0f, 0.0f });
    }

    // opaque + masked forward: depth is already final, so EQUAL shades each pixel exactly once
    void gfxPassOpaque(entt::registry& reg, const GfxResources& r, const GfxView& view, const GfxForwardInputs& in,
        const GfxDrawList& opaque, bgfx::ViewId id) {
        beginView(id, "forward opaque", view, BGFX_CLEAR_COLOR);
        bgfx::touch(id);
        drawForward(reg, r, in, opaque, id, BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_DEPTH_TEST_EQUAL);
    }

    // sky: only the pixels the prepass left at depth 1
    void gfxPassSky(const GfxResources& r, const GfxSkySettings& s, const GfxView& view,
        bgfx::TextureHandle environmentCube, bgfx::ViewId id) {
        beginView(id, "sky", view);
        bgfx::setTexture(0, r.uniforms.s_cube, environmentCube);
        setVec4(r.uniforms.u_skyParams, { s.intensity, std::clamp(s.blurMip, 0.0f, float(kGfxEnvMips - 1)), 0.0f, 0.0f });   // only these mips are baked
        fullscreen(r, id, r.programs.sky, BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LEQUAL);
    }

    // transparent: premultiplied, no depth writes
    void gfxPassTransparent(entt::registry& reg, const GfxResources& r, const GfxView& view, const GfxForwardInputs& in,
        const GfxDrawList& blend, bgfx::ViewId id) {
        beginView(id, "forward transparent", view);
        bgfx::setViewMode(id, bgfx::ViewMode::Sequential);         // keep the list's back-to-front order
        drawForward(reg, r, in, blend, id, kStatePremultiplied);
    }

    // auto exposure: one pixel, blended towards this frame's measurement (in EV)
    void gfxPassAutoExposure(const GfxResources& r, const GfxExposureSettings& s, bgfx::TextureHandle hdr,
        GfxExposure& exposure, bgfx::ViewId id) {
        const int64_t now = bx::getHPCounter();
        const float dt = exposure.lastCounter
            ? std::clamp(float(double(now - exposure.lastCounter) / double(bx::getHPFrequency())), 0.0f, 0.1f) : 0.0f;
        const float blend = exposure.valid ? 1.0f - std::exp(-dt * s.adaptSpeed) : 1.0f;
        exposure.lastCounter = now;
        exposure.valid = true;

        beginView(id, "exposure", exposure.target);
        bgfx::setTexture(0, r.uniforms.s_input, hdr, kClamp);
        setVec4(r.uniforms.u_exposureParams, { blend, 0.0f, 0.0f, 0.0f });
        fullscreen(r, id, r.programs.exposure, BGFX_STATE_WRITE_RGB | BGFX_STATE_BLEND_ALPHA);
    }

    // bloom: a dual-filter pyramid. Down to the smallest level, then back up, adding into each larger one
    void gfxPassBloom(const GfxResources& r, const GfxBloomSettings& s, bgfx::TextureHandle hdr, glm::ivec2 hdrSize,
        const GfxColorTarget* levels, bgfx::ViewId firstId) {
        bgfx::ViewId id = firstId;   // one bgfx view per filter step
        auto filter = [&](const char* name, bgfx::ProgramHandle program, bgfx::TextureHandle src, glm::ivec2 srcSize,
            const GfxColorTarget& dst, const glm::vec4& params, uint64_t state) {
                beginView(id, name, dst);
                bgfx::setTexture(0, r.uniforms.s_input, src, kClamp);
                setVec4(r.uniforms.u_bloomTexel, { 1.0f / float(srcSize.x), 1.0f / float(srcSize.y), 0.0f, 0.0f });
                setVec4(r.uniforms.u_bloomParams, params);
                fullscreen(r, id++, program, state);
            };

        const int count = int(kGfxBloomLevels);
        for (int i = 0; i < count; ++i)
            filter("bloom down", r.programs.bloomDown, i == 0 ? hdr : levels[i - 1].tex, i == 0 ? hdrSize : levels[i - 1].size,
                levels[i], { s.threshold, s.knee, i == 0 ? 1.0f : 0.0f, 0.0f }, BGFX_STATE_WRITE_RGB);

        for (int i = count - 2; i >= 0; --i)
            filter("bloom up", r.programs.bloomUp, levels[i + 1].tex, levels[i + 1].size,
                levels[i], { 0.0f, 0.0f, 0.0f, s.radius }, BGFX_STATE_WRITE_RGB | BGFX_STATE_BLEND_ADD);
    }

    // tonemap + grade: HDR -> display-referred 8 bit
    void gfxPassTonemap(const GfxResources& r, const GfxTonemapSettings& s, const GfxTonemapInputs& in,
        const GfxColorTarget& out, bgfx::ViewId id) {
        const bool hasBloom = bgfx::isValid(in.bloom), hasExposure = bgfx::isValid(in.exposure);

        beginView(id, "tonemap", out);
        bgfx::setTexture(0, r.uniforms.s_input, in.hdr, kClamp);
        bgfx::setTexture(1, r.uniforms.s_input1, orWhite(r, in.bloom), kClamp);
        bgfx::setTexture(2, r.uniforms.s_input2, orWhite(r, in.exposure), kClampPoint);
        setVec4(r.uniforms.u_tonemapParams,
            { s.exposure, hasBloom ? in.bloomIntensity : 0.0f, hasExposure ? 1.0f : 0.0f, s.exposureCompensation });
        setVec4(r.uniforms.u_gradeParams, { s.contrast, s.saturation, s.vignette, float(s.tonemapper) });
        fullscreen(r, id, r.programs.tonemap, BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
    }

    // FXAA onto the real target (editor viewport or backbuffer). Disabled = a plain copy
    void gfxPassPresent(const GfxResources& r, const GfxPresentSettings& s, const GfxView& view,
        bgfx::TextureHandle ldr, bgfx::ViewId id) {
        beginView(id, "output", view);
        bgfx::setTexture(0, r.uniforms.s_input, ldr, kClamp);
        setPost(r, s.fxaa ? 1.0f : 0.0f);
        fullscreen(r, id, r.programs.present, BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
    }

} // namespace roj
