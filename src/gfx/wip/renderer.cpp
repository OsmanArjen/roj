#include <gfx/renderer.h>
#include <gfx/resource/mesh.h>
#include <gfx/resource/material.h>
#include <bgfx/defines.h>
#include <app/log.h>
#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtc/constants.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <bx/error.h>
#include <bx/file.h>
#include <bx/readerwriter.h>
#include <bx/timer.h>

#include <bimg/bimg.h>

#include <gfx/light.h>

#include <entt/entity/registry.hpp>
#include <entity/transform.h>
#include <entity/camera.h>
#include <animation/animation.h>
#include "material.h" // internal texture/material related functionality and resource loaders for textures.
namespace roj {
    namespace {
        enum : uint8_t {
            kStageAlbedo = 0, kStageNormal, kStageMetalRough, kStageEmissive, kStageOcclusion,
            kStageLightData, kStageShadowViews, kStageClusterGrid, kStageClusterIndex, kStageShadowAtlas,
            kStageIrradiance, kStagePrefiltered, kStageSsao,
            kStageExtension, kStageClearcoatNormal, kStageSceneColor   // 13..15: glTF extensions
        };
        constexpr uint32_t kClamp = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
        constexpr uint32_t kClampPoint = kClamp | BGFX_SAMPLER_POINT;
        constexpr uint32_t kShadowSampler = kClamp | BGFX_SAMPLER_COMPARE_LEQUAL;

        template <class H> void release(H& h) { if (bgfx::isValid(h)) bgfx::destroy(h); h = BGFX_INVALID_HANDLE; }

        // ---------------------------------------------------------------- scene drawables
        struct Drawable {
            const GfxMeshHandle* mesh;
            const GfxPbrMaterial* material;
            const SkinPalette* skin;       // null when static
            glm::mat4 model;
            glm::vec4 sphere;                 // world centre + radius; radius < 0 = unbounded
            float     depth;                  // distance along the camera's forward axis
        };

        void gatherDrawables(const GfxContext& r, entt::registry& reg, std::vector<Drawable>& out) {
            auto objects = reg.view<GfxMeshInstance, GfxPbrMaterial, Transform::GlobalMatrix>();
            for (auto&& [entity, instance, material, global] : objects.each()) {
                const GfxMeshHandle* mesh = reg.try_get<GfxMeshHandle>(instance.id);
                if (!mesh || !mesh->valid()) continue;
                Drawable d;
                d.mesh = mesh; d.material = &material;
                const SkinPalette* skin = reg.try_get<SkinPalette>(entity);
                d.skin = (skin && !skin->matrices.empty()) ? skin : nullptr;
                d.model = global;
                d.depth = r.viewForward * (r.forwardView.view * d.model[3]).z;
                d.sphere = glm::vec4(0, 0, 0, -1);
                if (!d.skin)
                    if (const GfxBounds* b = reg.try_get<GfxBounds>(instance.id)) {
                        const float s = std::max({ glm::length(glm::vec3(d.model[0])), glm::length(glm::vec3(d.model[1])),
                                                   glm::length(glm::vec3(d.model[2])) });
                        d.sphere = glm::vec4(glm::vec3(d.model * glm::vec4(b->center, 1.0f)), b->radius * s);
                    }
                out.push_back(d);
            }
        }

        bool visible(const GfxFrustum* f, const Drawable& d) {
            return !f || d.sphere.w < 0.0f || gfxSphereVisible(*f, glm::vec3(d.sphere), d.sphere.w);
        }

        uint64_t cullState(const GfxPbrMaterial& m) { return m.doubleSided ? 0 : BGFX_STATE_CULL_CCW; }

        void bindAlphaParams(const GfxContext& r, const GfxPbrMaterial& m) {
            const glm::vec4 a(m.alphaCutoff, float(m.alphaMode), m.doubleSided ? 1.0f : 0.0f, 0.0f);
            bgfx::setUniform(r.u_alphaParams, glm::value_ptr(a));
        }

        void drawMesh(const GfxContext& r, const Drawable& d) {
            bgfx::setTransform(glm::value_ptr(d.model));
            bgfx::setVertexBuffer(0, bgfx::VertexBufferHandle{ d.mesh->vbh });
            bgfx::setIndexBuffer(bgfx::IndexBufferHandle{ d.mesh->ibh });
            if (d.skin) {
                const uint16_t count = uint16_t(std::min<size_t>(d.skin->matrices.size(), kGfxMaxJoints));
                bgfx::setUniform(r.u_joints, d.skin->matrices.data(), count);
            }
        }

        void bindMaterial(const GfxContext& r, entt::registry& reg, const GfxPbrMaterial& m) {
            bgfx::setTexture(kStageAlbedo, r.u_albedo, internal::resolveTexture(reg, m.albedo, r.fallbackAlbedo));
            bgfx::setTexture(kStageNormal, r.u_normal, internal::resolveTexture(reg, m.normal, r.fallbackNormal));
            bgfx::setTexture(kStageMetalRough, r.u_metallicroughness, internal::resolveTexture(reg, m.metallicRoughness, r.fallbackMetalRough));
            bgfx::setTexture(kStageEmissive, r.u_emissive, internal::resolveTexture(reg, m.emissive, r.fallbackEmissive));
            bgfx::setTexture(kStageOcclusion, r.u_occlusion, internal::resolveTexture(reg, m.occlusion, r.fallbackOcclusion));
            const glm::vec4 params(m.metallicFactor, m.roughnessFactor, m.normalScale, m.occlusionStrength);
            bgfx::setUniform(r.u_baseColorFactor, glm::value_ptr(m.baseColor));
            bgfx::setUniform(r.u_emissiveFactor, glm::value_ptr(m.emissiveFactor));
            bgfx::setUniform(r.u_materialParams, glm::value_ptr(params));
            bindAlphaParams(r, m);
        }

        // bgfx forgets draw state after each submit, so the scene bindings are re-set per draw.
        void bindScene(const GfxContext& r) {
            bgfx::setTexture(kStageLightData, r.s_lightData, r.lightDataTex);
            bgfx::setTexture(kStageShadowViews, r.s_shadowViews, r.shadowViewTex);
            bgfx::setTexture(kStageClusterGrid, r.s_clusterGrid, r.clusterGridTex);
            bgfx::setTexture(kStageClusterIndex, r.s_clusterIndex, r.clusterIndexTex);
            bgfx::setTexture(kStageShadowAtlas, r.s_shadowAtlas, r.shadowAtlas, kShadowSampler);
            bgfx::setTexture(kStageIrradiance, r.s_irradiance, r.envIrradiance);
            bgfx::setTexture(kStagePrefiltered, r.s_prefiltered, r.envPrefiltered);
            bgfx::setTexture(kStageSsao, r.s_ssao, r.settings.ssao ? r.targets.ao : r.fallbackOcclusion);
            bgfx::setUniform(r.u_camPos, glm::value_ptr(r.frame.camPos));
            bgfx::setUniform(r.u_lightParams, glm::value_ptr(r.frame.lightParams));
            bgfx::setUniform(r.u_clusterDim, glm::value_ptr(r.frame.clusterDim));
            bgfx::setUniform(r.u_clusterSlice, glm::value_ptr(r.frame.clusterSlice));
            bgfx::setUniform(r.u_envParams, glm::value_ptr(r.frame.envParams));
        }


        // ---------------------------------------------------------------- glTF material extensions
        // Forward fragment shader permutations (shaderc --define ROJ_CLEARCOAT=1 / ROJ_TRANSMISSION=1):
        // bit 0 = clearcoat, bit 1 = transmission + volume.
        enum : uint32_t { kVariantClearcoat = 1, kVariantTransmission = 2 };

        // A transmissive material needs the scene copy; without it (no blit support) it is drawn as an ordinary opaque one.
        bool isTransmissive(const GfxContext& r, const GfxPbrMaterial& m) {
            return m.transmissionFactor > 0.0f && bgfx::isValid(r.targets.sceneColor);
        }

        uint32_t extensionVariant(const GfxContext& r, const GfxPbrMaterial& m) {
            return (m.clearcoatFactor > 0.0f ? kVariantClearcoat : 0u) | (isTransmissive(r, m) ? kVariantTransmission : 0u);
        }

        // The program for a variant; one that was not compiled falls back to the nearest simpler one.
        bgfx::ProgramHandle forwardProgram(const GfxContext& r, bool skinned, uint32_t variant) {
            if (variant == 0)
                return skinned ? r.forwardSkinned : r.forwardStatic;
            const bgfx::ProgramHandle h = skinned ? r.forwardSkinnedVariant[variant - 1] : r.forwardStaticVariant[variant - 1];
            return bgfx::isValid(h) ? h : forwardProgram(r, skinned, variant == 3 ? 2u : 0u);
        }

        // CPU view of one source image for the packer. Only 8-bit uncompressed formats are read.
        bgfx::TextureHandle resolveKHRExtensions(GfxContext& r, entt::registry& reg, const GfxPbrMaterial& m) {
            const entt::entity src[4] = { m.clearcoat, m.clearcoatRoughness, m.transmission, m.thickness };

            std::array<uint32_t, 4> key{};
            bool any = false;
            for (int i = 0; i < 4; ++i) {
                key[i] = static_cast<uint32_t>(src[i]);
                any = any || src[i] != entt::null;
            }
            if (!any)
                return r.fallbackOcclusion;                               // plain white
            if (const auto it = r.extensionTextures.find(key); it != r.extensionTextures.end())
                return it->second;

            auto tex = roj::internal::packKHRExtensions(reg, m);
            if (!bgfx::isValid(tex))
                return r.fallbackOcclusion;
            r.extensionTextures.emplace(key, tex);
            return tex;
        }

        // Textures and uniforms of the extensions the variant uses. Per draw, like everything else here.
        void bindExtensions(GfxContext& r, entt::registry& reg, const Drawable& d, uint32_t variant) {
            if (!variant) return;
            const GfxPbrMaterial& m = *d.material;
            bgfx::setTexture(kStageExtension, r.u_extension, resolveKHRExtensions(r, reg, m));

            if (variant & kVariantClearcoat) {
                const bgfx::TextureHandle none = BGFX_INVALID_HANDLE;
                const bgfx::TextureHandle cn = internal::resolveTexture(reg, m.clearcoatNormal, none);
                const bool hasNormal = bgfx::isValid(cn);
                bgfx::setTexture(kStageClearcoatNormal, r.u_clearcoatNormal, hasNormal ? cn : r.fallbackNormal);
                const glm::vec4 cp(m.clearcoatFactor, m.clearcoatRoughnessFactor, m.clearcoatNormalScale, hasNormal ? 1.0f : 0.0f);
                bgfx::setUniform(r.u_clearcoatParams, glm::value_ptr(cp));
            }
            if (variant & kVariantTransmission) {
                // glTF thickness lives in the mesh's local space; the shader works in world units.
                const float scale = (glm::length(glm::vec3(d.model[0])) + glm::length(glm::vec3(d.model[1])) +
                    glm::length(glm::vec3(d.model[2]))) / 3.0f;
                const float att = (std::isfinite(m.attenuationDistance) && m.attenuationDistance > 0.0f) ? m.attenuationDistance : 0.0f;   // 0 = infinite
                const glm::vec4 tp(m.transmissionFactor, m.thicknessFactor * scale, att, m.ior);
                const glm::vec4 ac(m.attenuationColor, 0.0f);
                const glm::vec4 sp(bgfx::getCaps()->originBottomLeft ? -1.0f : 1.0f, 0.0f, 0.0f, 0.0f);   // same convention as setPost()
                bgfx::setTexture(kStageSceneColor, r.s_sceneColor, r.targets.sceneColor, kClamp);
                bgfx::setUniform(r.u_transmissionParams, glm::value_ptr(tp));
                bgfx::setUniform(r.u_attenuationColor, glm::value_ptr(ac));
                bgfx::setUniform(r.u_sceneParams, glm::value_ptr(sp));
            }
        }

        // Depth-only draw of everything that casts (prepass and shadow views share it).
        void drawDepth(GfxContext& r, entt::registry& reg, const std::vector<const Drawable*>& list,
            const GfxFrustum* fr, uint16_t view) {
            for (const Drawable* d : list) {
                if (!visible(fr, *d)) continue;
                const GfxPbrMaterial& m = *d->material;
                const bool masked = m.alphaMode == GfxAlphaMode::Mask, skinned = d->skin != nullptr;
                drawMesh(r, *d);
                if (masked) {
                    bgfx::setTexture(kStageAlbedo, r.u_albedo, internal::resolveTexture(reg, m.albedo, r.fallbackAlbedo));
                    bgfx::setUniform(r.u_baseColorFactor, glm::value_ptr(m.baseColor));
                    bindAlphaParams(r, m);
                }
                bgfx::setState(BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LESS | cullState(m));
                bgfx::submit(view, masked ? (skinned ? r.depthMaskSkinned : r.depthMaskStatic)
                    : (skinned ? r.depthSkinned : r.depthStatic));
            }
        }

        void drawForward(GfxContext& r, entt::registry& reg, const std::vector<const Drawable*>& list, uint16_t view, uint64_t state) {
            for (const Drawable* d : list) {
                drawMesh(r, *d);
                bindMaterial(r, reg, *d->material);
                const uint32_t variant = extensionVariant(r, *d->material);
                bindExtensions(r, reg, *d, variant);
                bindScene(r);
                bgfx::setState(state | cullState(*d->material));
                bgfx::submit(view, forwardProgram(r, d->skin != nullptr, variant));
            }
        }

        // ---------------------------------------------------------------- views and fullscreen passes
        uint16_t viewId(const GfxContext& r, uint32_t slot) { return uint16_t(r.forwardView.id + slot); }

        void setupView(uint16_t id, const char* name, bgfx::FrameBufferHandle fb, int x, int y, int w, int h,
            uint16_t clear = BGFX_CLEAR_NONE, uint32_t rgba = 0) {
            bgfx::setViewName(id, name);
            bgfx::setViewFrameBuffer(id, fb);
            bgfx::setViewRect(id, uint16_t(x), uint16_t(y), uint16_t(w), uint16_t(h));
            bgfx::setViewClear(id, clear, rgba, 1.0f, 0);
        }

        void setCamera(const GfxContext& r, uint16_t id) {
            bgfx::setViewTransform(id, glm::value_ptr(r.forwardView.view), glm::value_ptr(r.forwardView.projection));
        }

        void fullscreen(const GfxContext& r, uint16_t view, bgfx::ProgramHandle program, uint64_t state) {
            bgfx::setVertexBuffer(0, r.fullscreenVb);
            bgfx::setState(state);
            bgfx::submit(view, program);
        }

        void setPost(const GfxContext& r, float flag = 0.0f) {
            const bgfx::Caps* caps = bgfx::getCaps();
            const glm::vec4 p(caps->originBottomLeft ? -1.0f : 1.0f, caps->homogeneousDepth ? 1.0f : 0.0f, flag, 0.0f);
            bgfx::setUniform(r.u_postParams, glm::value_ptr(p));
        }
        // ---------------------------------------------------------------- SSAO
// One separable blur pass. The two directions share every binding except the source, target and axis.
        void ssaoBlur(const GfxContext& r, uint16_t view, const char* name, bgfx::FrameBufferHandle dst,
            bgfx::TextureHandle src, const glm::vec4& texelDir) {
            const GfxTargets& t = r.targets;
            setupView(view, name, dst, 0, 0, t.size.x, t.size.y);
            setCamera(r, view);
            bgfx::setTexture(0, r.s_input, src, kClamp);
            bgfx::setTexture(1, r.s_input1, t.depth, kClampPoint);
            bgfx::setUniform(r.u_blurDir, glm::value_ptr(texelDir));
            setPost(r);
            fullscreen(r, view, r.ssaoBlur, BGFX_STATE_WRITE_RGB);
        }

        // GTAO off the prepass depth into t.ao, then ao -> aoBlur (horizontal) -> ao (vertical).
        void drawSsao(const GfxContext& r) {
            const GfxTargets& t = r.targets;
            const GfxSettings& s = r.settings;
            const uint16_t idAo = viewId(r, kGfxViewSsao), idH = viewId(r, kGfxViewSsaoBlurH), idV = viewId(r, kGfxViewSsaoBlurV);

            // Pixels spanned by one world unit at distance 1; the shader divides by the pixel's view depth.
            const float pixelsPerUnit = 0.5f * float(t.size.y) * glm::abs(r.forwardView.projection[1][1]);
            const glm::vec4 params(s.ssaoRadius, s.ssaoIntensity, s.ssaoBias, pixelsPerUnit);

            setupView(idAo, "ssao", t.aoFb, 0, 0, t.size.x, t.size.y);
            setCamera(r, idAo);
            bgfx::setTexture(0, r.s_input, t.depth, kClampPoint);
            bgfx::setUniform(r.u_ssaoParams, glm::value_ptr(params));
            setPost(r);
            fullscreen(r, idAo, r.ssao, BGFX_STATE_WRITE_RGB);

            const glm::vec2 texel = 1.0f / glm::vec2(t.size);
            ssaoBlur(r, idH, "ssao blur h", t.aoBlurFb, t.ao, glm::vec4(texel.x, 0.0f, 0.0f, 0.0f));
            ssaoBlur(r, idV, "ssao blur v", t.aoFb, t.aoBlur, glm::vec4(0.0f, texel.y, 0.0f, 0.0f));
        }
        // ---------------------------------------------------------------- render targets
        void destroyTargets(GfxTargets& t) {
            for (uint32_t i = 0; i < kGfxBloomLevels; ++i) { release(t.bloomFb[i]); release(t.bloom[i]); }
            release(t.hdrFb); release(t.depthFb); release(t.aoFb); release(t.aoBlurFb); release(t.ldrFb); release(t.exposureFb);
            release(t.sceneColor); release(t.hdr); release(t.depth); release(t.ao); release(t.aoBlur); release(t.ldr); release(t.exposure);
            t.size = glm::ivec2(0);
        }

        bool createTargets(GfxTargets& t, glm::ivec2 size) {
            const uint64_t rt = BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
            const uint16_t w = uint16_t(size.x), h = uint16_t(size.y);
            using TF = bgfx::TextureFormat;
            t.size = size;
            t.hdr = bgfx::createTexture2D(w, h, false, 1, TF::RGBA16F, rt);
            t.depth = bgfx::createTexture2D(w, h, false, 1, TF::D32F, rt | BGFX_SAMPLER_POINT);
            t.ao = bgfx::createTexture2D(w, h, false, 1, TF::R8, rt);
            t.aoBlur = bgfx::createTexture2D(w, h, false, 1, TF::R8, rt);
            t.ldr = bgfx::createTexture2D(w, h, false, 1, TF::RGBA8, rt);
            t.exposure = bgfx::createTexture2D(1, 1, false, 1, TF::R16F, rt);
            // Destination of the blit that snapshots the opaque scene for transmission. Not a render target.
            t.sceneColor = bgfx::createTexture2D(w, h, false, 1, TF::RGBA16F,
                BGFX_TEXTURE_BLIT_DST | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP);

            // The prepass and the main pass share one depth texture: the prepass fills it, the main pass tests against it.
            const bgfx::TextureHandle hdrAndDepth[2] = { t.hdr, t.depth };
            t.hdrFb = bgfx::createFrameBuffer(2, hdrAndDepth, false);
            t.depthFb = bgfx::createFrameBuffer(1, &t.depth, false);
            t.aoFb = bgfx::createFrameBuffer(1, &t.ao, false);
            t.aoBlurFb = bgfx::createFrameBuffer(1, &t.aoBlur, false);
            t.ldrFb = bgfx::createFrameBuffer(1, &t.ldr, false);
            t.exposureFb = bgfx::createFrameBuffer(1, &t.exposure, false);

            bool ok = bgfx::isValid(t.hdrFb) && bgfx::isValid(t.depthFb) && bgfx::isValid(t.aoFb) &&
                bgfx::isValid(t.aoBlurFb) && bgfx::isValid(t.ldrFb) && bgfx::isValid(t.exposureFb);
            for (uint32_t i = 0; i < kGfxBloomLevels; ++i) {
                t.bloomSize[i] = glm::max(size >> int(i + 1), glm::ivec2(1));
                t.bloom[i] = bgfx::createTexture2D(uint16_t(t.bloomSize[i].x), uint16_t(t.bloomSize[i].y), false, 1, TF::RGBA16F, rt);
                t.bloomFb[i] = bgfx::createFrameBuffer(1, &t.bloom[i], false);
                ok = ok && bgfx::isValid(t.bloomFb[i]);
            }
            return ok;
        }
    }


    bool gfxInitialize(entt::registry& reg, GfxContext& r, const GfxInit& gi) {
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
        const bgfx::Caps* caps = bgfx::getCaps();

        // ---- programs
        const char* root = "../../../assets/shaders/compiled";
        bool ok = true;
        auto program = [&](bgfx::ProgramHandle& out, const char* vs, const char* fs) {
            out = gfxLoadProgram(gfxShaderPath(root, "vs", vs).c_str(), fs ? gfxShaderPath(root, "fs", fs).c_str() : nullptr);
            if (!bgfx::isValid(out)) { logWrite(LogError, "program %s / %s failed to load", vs, fs ? fs : "(none)"); ok = false; }
            else r.programs.push_back(out);
            };
        program(r.forwardStatic, "static_forward", "static_forward");
        program(r.forwardSkinned, "skinned_forward", "static_forward");
        // glTF extension permutations are optional: a missing binary just means that extension is ignored.
        static const char* const kVariantFs[3] = { "static_forward_cc", "static_forward_tr", "static_forward_cctr" };
        for (int i = 0; i < 3; ++i) {
            const struct { bgfx::ProgramHandle* out; const char* vs; } targets[2] = {
                { &r.forwardStaticVariant[i], "static_forward" },{ &r.forwardSkinnedVariant[i], "skinned_forward" } };
            for (const auto& tg : targets) {
                *tg.out = gfxLoadProgram(gfxShaderPath(root, "vs", tg.vs).c_str(), gfxShaderPath(root, "fs", kVariantFs[i]).c_str());
                if (bgfx::isValid(*tg.out)) r.programs.push_back(*tg.out);
                else logWrite(LogError, "optional program %s / %s not available; materials needing it fall back to the plain shader", tg.vs, kVariantFs[i]);
            }
        }
        program(r.depthStatic, "static_forward", nullptr);    // same vertex shader as the main pass: identical depths, which EQUAL needs
        program(r.depthSkinned, "skinned_forward", nullptr);
        program(r.depthMaskStatic, "static_forward", "depth_mask");
        program(r.depthMaskSkinned, "skinned_forward", "depth_mask");
        program(r.ssao, "fullscreen", "ssao");
        program(r.ssaoBlur, "fullscreen", "ssao_blur");
        program(r.sky, "fullscreen", "sky");
        program(r.bloomDown, "fullscreen", "bloom_down");
        program(r.bloomUp, "fullscreen", "bloom_up");
        program(r.exposure, "fullscreen", "exposure");
        program(r.tonemap, "fullscreen", "tonemap");
        program(r.fxaa, "fullscreen", "fxaa");
        program(r.envCapture, "fullscreen", "env_capture");
        program(r.envIrradianceProg, "fullscreen", "env_irradiance");
        program(r.envPrefilterProg, "fullscreen", "env_prefilter");
        if (!ok) { bgfx::shutdown(); return false; }

        // ---- uniforms
        using UT = bgfx::UniformType;
        auto uni = [&](bgfx::UniformHandle& out, const char* name, UT::Enum type, uint16_t n = 1) {
            out = bgfx::createUniform(name, type, n);
            r.uniforms.push_back(out);
            };
        uni(r.u_joints, "u_joints", UT::Mat4, kGfxMaxJoints);
        uni(r.u_albedo, "u_albedo", UT::Sampler);           uni(r.u_normal, "u_normal", UT::Sampler);
        uni(r.u_metallicroughness, "u_metallicroughness", UT::Sampler);
        uni(r.u_emissive, "u_emissive", UT::Sampler);       uni(r.u_occlusion, "u_occlusion", UT::Sampler);
        uni(r.u_baseColorFactor, "u_baseColorFactor", UT::Vec4);   uni(r.u_emissiveFactor, "u_emissiveFactor", UT::Vec4);
        uni(r.u_materialParams, "u_materialParams", UT::Vec4);     uni(r.u_alphaParams, "u_alphaParams", UT::Vec4);
        uni(r.u_camPos, "u_camPos", UT::Vec4);              uni(r.u_lightParams, "u_lightParams", UT::Vec4);
        uni(r.u_clusterDim, "u_clusterDim", UT::Vec4);      uni(r.u_clusterSlice, "u_clusterSlice", UT::Vec4);
        uni(r.u_envParams, "u_envParams", UT::Vec4);
        uni(r.s_lightData, "s_lightData", UT::Sampler);     uni(r.s_shadowViews, "s_shadowViews", UT::Sampler);
        uni(r.s_clusterGrid, "s_clusterGrid", UT::Sampler); uni(r.s_clusterIndex, "s_clusterIndex", UT::Sampler);
        uni(r.s_shadowAtlas, "s_shadowAtlas", UT::Sampler); uni(r.s_irradiance, "s_irradiance", UT::Sampler);
        uni(r.s_prefiltered, "s_prefiltered", UT::Sampler); uni(r.s_ssao, "s_ssao", UT::Sampler);
        uni(r.s_input, "s_input", UT::Sampler);  uni(r.s_input1, "s_input1", UT::Sampler);
        uni(r.s_input2, "s_input2", UT::Sampler); uni(r.s_cube, "s_cube", UT::Sampler);
        uni(r.u_postParams, "u_postParams", UT::Vec4);      uni(r.u_ssaoParams, "u_ssaoParams", UT::Vec4);
        uni(r.u_blurDir, "u_blurDir", UT::Vec4);            uni(r.u_bloomParams, "u_bloomParams", UT::Vec4);
        uni(r.u_bloomTexel, "u_bloomTexel", UT::Vec4);      uni(r.u_exposureParams, "u_exposureParams", UT::Vec4);
        uni(r.u_tonemapParams, "u_tonemapParams", UT::Vec4); uni(r.u_gradeParams, "u_gradeParams", UT::Vec4);
        uni(r.u_skyParams, "u_skyParams", UT::Vec4);        uni(r.u_envBake, "u_envBake", UT::Vec4);
        uni(r.u_extension, "u_extension", UT::Sampler);     uni(r.u_clearcoatNormal, "u_clearcoatNormal", UT::Sampler);
        uni(r.s_sceneColor, "s_sceneColor", UT::Sampler);
        uni(r.u_clearcoatParams, "u_clearcoatParams", UT::Vec4);       uni(r.u_transmissionParams, "u_transmissionParams", UT::Vec4);
        uni(r.u_attenuationColor, "u_attenuationColor", UT::Vec4);     uni(r.u_sceneParams, "u_sceneParams", UT::Vec4);

        // ---- fallbacks (unchanged)
        r.fallbackAlbedo = internal::gfxCreateSolidTexture(255, 255, 255, 255);
        r.fallbackNormal = internal::gfxCreateSolidTexture(128, 128, 255, 255);
        r.fallbackMetalRough = internal::gfxCreateSolidTexture(255, 255, 0, 255);
        r.fallbackEmissive = internal::gfxCreateSolidTexture(255, 255, 255, 255);
        r.fallbackOcclusion = internal::gfxCreateSolidTexture(255, 255, 255, 255);

        // ---- light data textures (rewritten every frame; point-sampled, fetched with texelFetch)
        const uint64_t data = BGFX_SAMPLER_POINT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
        using TF = bgfx::TextureFormat;
        r.lightDataTex = bgfx::createTexture2D(4, kGfxMaxLights, false, 1, TF::RGBA32F, data);
        r.shadowViewTex = bgfx::createTexture2D(7, kGfxMaxShadowViews, false, 1, TF::RGBA32F, data);
        r.clusterGridTex = bgfx::createTexture2D(uint16_t(kGfxClusterX * kGfxClusterY), uint16_t(kGfxClusterZ), false, 1, TF::RG32F, data);
        r.clusterIndexTex = bgfx::createTexture2D(uint16_t(kGfxClusterIndexW), uint16_t(kGfxClusterIndexH), false, 1, TF::R32F, data);

        r.shadowAtlas = bgfx::createTexture2D(r.settings.shadowAtlasSize, r.settings.shadowAtlasSize, false, 1, TF::D32F,
            BGFX_TEXTURE_RT | BGFX_SAMPLER_COMPARE_LEQUAL | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP);
        r.shadowFb = bgfx::createFrameBuffer(1, &r.shadowAtlas, false);

        // ---- fullscreen triangle. v runs the way the back end stores texture rows, so shaders never branch on it.
        struct FsVertex { float x, y, z, u, v; };
        const float v0 = caps->originBottomLeft ? 0.0f : 1.0f, v1 = caps->originBottomLeft ? 2.0f : -1.0f;
        const FsVertex tri[3] = { { -1, -1, 0, 0, v0 },{ 3, -1, 0, 2, v0 },{ -1, 3, 0, 0, v1 } };
        bgfx::VertexLayout layout;
        layout.begin().add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
            .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float).end();
        r.fullscreenVb = bgfx::createVertexBuffer(bgfx::copy(tri, sizeof(tri)), layout);

        r.forwardView.id = 0;
        r.forwardView.name = "forward";

        if (!gfxBakeEnvironment(r)) { logWrite(LogError, "environment bake failed"); bgfx::shutdown(); return false; }

        reg.on_construct<std::shared_ptr<bimg::ImageContainer>>().connect<&internal::onImageConstruct>();
        reg.on_destroy<std::shared_ptr<bimg::ImageContainer>>().connect<&internal::onImageDestroy>();
        reg.on_destroy<bgfx::TextureHandle>().connect<&internal::onTextureDestroy>();
        return true;
    }

    void gfxSubmit(GfxContext& r, entt::registry& registry) {
        GfxView& v = r.forwardView;
        if (v.size.x <= 0 || v.size.y <= 0) return;                    // minimized
        const GfxSettings& s = r.settings;
        const bgfx::Caps* caps = bgfx::getCaps();

        if (r.targets.size != v.size) {                                 // (re)create on first use and on resize
            destroyTargets(r.targets);
            if (!createTargets(r.targets, v.size)) { logWrite(LogError, "render targets failed"); destroyTargets(r.targets); return; }
            r.exposureValid = false;
        }
        const GfxTargets& t = r.targets;
        const int W = v.size.x, H = v.size.y;

        gfxPrepareLights(r, registry);

        // ---- what to draw. casters = everything that can cast a shadow; opaque / blend = what the camera can see.
        std::vector<Drawable> all;
        gatherDrawables(r, registry, all);
        const GfxFrustum camFr = gfxFrustum(v.projection * v.view, caps->homogeneousDepth);
        std::vector<const Drawable*> casters, opaque, blend, transmissive;
        for (const Drawable& d : all) {
            if (isTransmissive(r, *d.material)) {   // KHR_materials_transmission: drawn after the opaque scene, which it samples
                if (s.transmissiveCastShadows) casters.push_back(&d);
                if (visible(&camFr, d)) transmissive.push_back(&d);
                continue;
            }
            if (d.material->alphaMode == GfxAlphaMode::Blend) { if (visible(&camFr, d)) blend.push_back(&d); continue; }
            casters.push_back(&d);
            if (visible(&camFr, d)) opaque.push_back(&d);
        }
        std::sort(opaque.begin(), opaque.end(), [](const Drawable* a, const Drawable* b) { return a->depth < b->depth; });
        std::sort(blend.begin(), blend.end(), [](const Drawable* a, const Drawable* b) { return a->depth > b->depth; });
        std::sort(transmissive.begin(), transmissive.end(), [](const Drawable* a, const Drawable* b) { return a->depth > b->depth; });

        // 1. Shadow maps
        for (size_t i = 0; i < r.shadowViews.size(); ++i) {
            const GfxShadowView& sv = r.shadowViews[i];
            const uint16_t id = viewId(r, kGfxViewShadow + uint32_t(i));
            setupView(id, "shadow", r.shadowFb, sv.tile.x, sv.tile.y, sv.tile.z, sv.tile.z, BGFX_CLEAR_DEPTH);
            bgfx::setViewTransform(id, glm::value_ptr(sv.view), glm::value_ptr(sv.proj));
            bgfx::touch(id);
            const GfxFrustum fr = gfxFrustum(sv.proj * sv.view, caps->homogeneousDepth);
            drawDepth(r, registry, casters, &fr, id);
        }

        // 2. Depth prepass
        const uint16_t idDepth = viewId(r, kGfxViewDepth);
        setupView(idDepth, "depth prepass", t.depthFb, 0, 0, W, H, BGFX_CLEAR_DEPTH);
        setCamera(r, idDepth);
        bgfx::touch(idDepth);
        drawDepth(r, registry, opaque, nullptr, idDepth);

        // 3. SSAO (GTAO + separable plane-aware blur)
        if (s.ssao) drawSsao(r);

        // 4. Opaque + masked forward: depth is already final, so EQUAL shades each pixel exactly once
        const uint16_t idOpaque = viewId(r, kGfxViewOpaque);
        setupView(idOpaque, "forward opaque", t.hdrFb, 0, 0, W, H, BGFX_CLEAR_COLOR, v.clearRgba);
        setCamera(r, idOpaque);
        bgfx::touch(idOpaque);
        drawForward(r, registry, opaque, idOpaque, BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_DEPTH_TEST_EQUAL);

        // 5. Sky: only the pixels the prepass left at depth 1
        if (s.sky) {
            const uint16_t id = viewId(r, kGfxViewSky);
            setupView(id, "sky", t.hdrFb, 0, 0, W, H);
            setCamera(r, id);
            const glm::vec4 sp(s.envIntensity, s.skyBlurMip, 0.0f, 0.0f);
            bgfx::setTexture(0, r.s_cube, r.envSource);
            bgfx::setUniform(r.u_skyParams, glm::value_ptr(sp));
            fullscreen(r, id, r.sky, BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LEQUAL);
        }

        // 5b. Transmission: snapshot the HDR scene (opaque + sky), then draw the transmissive meshes back to front. Their
        // shader already composites the background it reads from the snapshot, so the blend state only has to
        // keep a surface with opacity < 1 premultiplied. The blit runs at the start of this view, before its draws.
        if (!transmissive.empty()) {
            const uint16_t id = viewId(r, kGfxViewTransmission);
            setupView(id, "forward transmission", t.hdrFb, 0, 0, W, H);
            setCamera(r, id);
            bgfx::setViewMode(id, bgfx::ViewMode::Sequential);
            bgfx::TextureRegion blitDst, blitSrc;
            blitDst.init(t.sceneColor);   // zero offset and size: all of mip 0
            blitSrc.init(t.hdr);
            bgfx::blit(id, blitDst, blitSrc);
            drawForward(r, registry, transmissive, id,
                BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LESS | BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA));
        }

        // 6. Transparent: back to front, premultiplied, no depth writes
        const uint16_t idBlend = viewId(r, kGfxViewTransparent);
        setupView(idBlend, "forward transparent", t.hdrFb, 0, 0, W, H);
        setCamera(r, idBlend);
        bgfx::setViewMode(idBlend, bgfx::ViewMode::Sequential);         // submission order is the sort order
        drawForward(r, registry, blend, idBlend,
            BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LESS | BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA));

        // 7. Auto exposure: one pixel, blended towards this frame's measurement
        if (s.autoExposure) {
            const int64_t now = bx::getHPCounter();
            const float dt = r.lastCounter ? std::clamp(float(double(now - r.lastCounter) / double(bx::getHPFrequency())), 0.0f, 0.1f) : 0.0f;
            r.lastCounter = now;
            const float k = r.exposureValid ? 1.0f - std::exp(-dt * s.adaptSpeed) : 1.0f;
            const glm::vec4 p(k, 0, 0, 0);
            const uint16_t id = viewId(r, kGfxViewExposure);
            setupView(id, "exposure", t.exposureFb, 0, 0, 1, 1);
            bgfx::setTexture(0, r.s_input, t.hdr, kClamp);
            bgfx::setUniform(r.u_exposureParams, glm::value_ptr(p));
            fullscreen(r, id, r.exposure, BGFX_STATE_WRITE_RGB | BGFX_STATE_BLEND_ALPHA);
            r.exposureValid = true;
        }

        // 8. Bloom: a dual-filter pyramid. Down to the smallest level, then back up, adding into each larger one.
        if (s.bloom) {
            const int N = int(kGfxBloomLevels);
            for (int i = 0; i < N; ++i) {
                const bgfx::TextureHandle src = i == 0 ? t.hdr : t.bloom[i - 1];
                const glm::ivec2 srcSize = i == 0 ? v.size : t.bloomSize[i - 1];
                const glm::vec4 texel(1.0f / float(srcSize.x), 1.0f / float(srcSize.y), 0, 0);
                const glm::vec4 bp(s.bloomThreshold, s.bloomKnee, i == 0 ? 1.0f : 0.0f, s.bloomRadius);
                const uint16_t id = viewId(r, kGfxViewBloomDown + uint32_t(i));
                setupView(id, "bloom down", t.bloomFb[i], 0, 0, t.bloomSize[i].x, t.bloomSize[i].y);
                bgfx::setTexture(0, r.s_input, src, kClamp);
                bgfx::setUniform(r.u_bloomTexel, glm::value_ptr(texel));
                bgfx::setUniform(r.u_bloomParams, glm::value_ptr(bp));
                fullscreen(r, id, r.bloomDown, BGFX_STATE_WRITE_RGB);
            }
            for (int i = N - 2; i >= 0; --i) {
                const glm::vec4 texel(1.0f / float(t.bloomSize[i + 1].x), 1.0f / float(t.bloomSize[i + 1].y), 0, 0);
                const glm::vec4 bp(0, 0, 0, s.bloomRadius);
                const uint16_t id = viewId(r, kGfxViewBloomUp + uint32_t(N - 2 - i));
                setupView(id, "bloom up", t.bloomFb[i], 0, 0, t.bloomSize[i].x, t.bloomSize[i].y);
                bgfx::setTexture(0, r.s_input, t.bloom[i + 1], kClamp);
                bgfx::setUniform(r.u_bloomTexel, glm::value_ptr(texel));
                bgfx::setUniform(r.u_bloomParams, glm::value_ptr(bp));
                fullscreen(r, id, r.bloomUp, BGFX_STATE_WRITE_RGB | BGFX_STATE_BLEND_ADD);
            }
        }

        // 9. Tonemap + grade: HDR -> display-referred 8 bit
        {
            const uint16_t id = viewId(r, kGfxViewTonemap);
            const glm::vec4 tp(s.exposure, s.bloom ? s.bloomIntensity : 0.0f, s.autoExposure ? 1.0f : 0.0f, s.exposureCompensation);
            const glm::vec4 gp(s.contrast, s.saturation, s.vignette, float(s.tonemapper));
            setupView(id, "tonemap", t.ldrFb, 0, 0, W, H);
            bgfx::setTexture(0, r.s_input, t.hdr, kClamp);
            bgfx::setTexture(1, r.s_input1, s.bloom ? t.bloom[0] : r.fallbackEmissive, kClamp);
            bgfx::setTexture(2, r.s_input2, t.exposure, kClampPoint);
            bgfx::setUniform(r.u_tonemapParams, glm::value_ptr(tp));
            bgfx::setUniform(r.u_gradeParams, glm::value_ptr(gp));
            fullscreen(r, id, r.tonemap, BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
        }

        // 10. FXAA onto the real target (editor viewport or backbuffer). Disabled = a plain copy.
        {
            const uint16_t id = viewId(r, kGfxViewFxaa);
            setupView(id, v.name ? v.name : "output", v.target, v.origin.x, v.origin.y, W, H);
            bgfx::setTexture(0, r.s_input, t.ldr, kClamp);
            setPost(r, s.fxaa ? 1.0f : 0.0f);
            fullscreen(r, id, r.fxaa, BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
        }

        bgfx::frame();
    }

    void gfxShutdown(GfxContext& r, entt::registry& registry) {
        registry.clear<roj::GfxMeshData>();
        destroyTargets(r.targets);
        release(r.shadowFb);
        for (auto& kv : r.extensionTextures) release(kv.second);
        r.extensionTextures.clear();
        for (bgfx::TextureHandle* h : { &r.shadowAtlas, &r.lightDataTex, &r.shadowViewTex, &r.clusterGridTex, &r.clusterIndexTex,
                                        &r.envSource, &r.envIrradiance, &r.envPrefiltered,
                                        &r.fallbackAlbedo, &r.fallbackNormal, &r.fallbackMetalRough, &r.fallbackEmissive, &r.fallbackOcclusion })
            release(*h);
        release(r.fullscreenVb);
        for (bgfx::ProgramHandle h : r.programs) bgfx::destroy(h);
        for (bgfx::UniformHandle h : r.uniforms) bgfx::destroy(h);
        r = GfxContext{};
        bgfx::shutdown();
    }



    namespace {

        const char* shaderPlatformDir() {
#if defined(_WIN32)
            return "windows/";
#elif defined(__APPLE__)
            return "osx/";
#elif defined(__EMSCRIPTEN__)
            return "web/";
#elif defined(__ANDROID__)
            return "android/";
#elif defined(__linux__)
            return "linux/";
#else
            return "unknown/";
#endif
        }

        const char* shaderRendererDir(bgfx::RendererType::Enum type) {
            switch (type) {
            case bgfx::RendererType::Direct3D11: return "dx11/";
            case bgfx::RendererType::Direct3D12: return "dx12/";
            case bgfx::RendererType::OpenGL:     return "gl/";
            case bgfx::RendererType::OpenGLES:   return "gles/";
            case bgfx::RendererType::Vulkan:     return "spirv/";
            case bgfx::RendererType::Metal:      return "metal/";
            case bgfx::RendererType::WebGPU:     return "wgpu/";
            default:                             return "unknown/";
            }
        }

        // Reads the file into `out` plus `extra` zeroed bytes of tail padding. Reading
        // into plain memory first means a failed read can't leak a bgfx::alloc block
        // (bgfx only frees memory that has been handed back to it).
        bool readFile(const char* path, std::vector<uint8_t>* out, uint32_t extra, uint32_t* outSize) {
            bx::FileReader reader;
            if (!bx::open(&reader, path)) {
                logWrite(LogError, "Failed to open shader file: %s", path);
                return false;
            }

            const int64_t fileSize = bx::getSize(&reader);
            if (fileSize <= 0) {
                bx::close(&reader);
                logWrite(LogError, "Shader file is empty: %s", path);
                return false;
            }

            const uint32_t size = uint32_t(fileSize);
            out->assign(size_t(size) + extra, 0);
            bx::Error err;
            const int32_t got = bx::read(&reader, out->data(), int32_t(size), &err);
            bx::close(&reader);
            if (!err.isOk() || got != int32_t(size)) {
                logWrite(LogError, "Failed to read shader file: %s", path);
                return false;
            }
            *outSize = size;
            return true;
        }

    } // anonymous namespace

    std::string gfxShaderPath(const char* root, const char* stage, const char* name) {
        std::string path(root ? root : "");
        if (!path.empty() && path.back() != '/' && path.back() != '\\')
            path += '/';
        path += shaderPlatformDir();
        path += shaderRendererDir(bgfx::getRendererType());
        path += stage;
        path += '_';
        path += name;
        path += ".bin";
        return path;
    }

    bgfx::ShaderHandle gfxLoadShader(const char* path) {
        std::vector<uint8_t> bytes;
        uint32_t size = 0;
        if (!readFile(path, &bytes, 1, &size))
            return bgfx::ShaderHandle{ bgfx::kInvalidHandle };

        bgfx::ShaderHandle handle = bgfx::createShader(bgfx::copy(bytes.data(), size + 1));
        if (!bgfx::isValid(handle)) {
            logWrite(LogError, "bgfx rejected shader: %s", path);
            return bgfx::ShaderHandle{ bgfx::kInvalidHandle };
        }
        bgfx::setName(handle, path);
        return handle;
    }

    bgfx::ProgramHandle gfxLoadProgram(const char* vsPath, const char* fsPath) {
        bgfx::ShaderHandle vsh = gfxLoadShader(vsPath);
        bgfx::ShaderHandle fsh = fsPath ? gfxLoadShader(fsPath) : bgfx::ShaderHandle{ bgfx::kInvalidHandle };   // depth-only programs have no fragment stage
        if (!bgfx::isValid(vsh) || (fsPath && !bgfx::isValid(fsh))) {
            bgfx::destroy(vsh);
            bgfx::destroy(fsh);

            return bgfx::ProgramHandle{ bgfx::kInvalidHandle };
        }
        return bgfx::createProgram(vsh, fsh, true);
    }

} // namespace roj