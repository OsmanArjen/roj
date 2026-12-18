#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>
#include <cmath>

#include <bgfx/bgfx.h>
#include <entt/fwd.hpp>
#include <glm/glm.hpp>
#include <gfx/resource/mesh.h>
#include <gfx/resource/material.h>
#include <animation/animation.h>   // SkinPalette

// =====================================================================================================================
// The whole GPU interface of the pipeline. Adding a program or uniform = adding one line here.
// =====================================================================================================================

//    name                 vertex shader       fragment shader (nullptr = depth only)
#define GFX_PROGRAMS(X) \
    X(depthStatic,         "static_forward",   nullptr)          \
    X(depthSkinned,        "skinned_forward",  nullptr)          \
    X(depthMaskedStatic,   "static_forward",   "depth_mask")     \
    X(depthMaskedSkinned,  "skinned_forward",  "depth_mask")     \
    X(forwardStatic,       "static_forward",   "static_forward") \
    X(forwardSkinned,      "skinned_forward",  "static_forward") \
    X(ssao,                "fullscreen",       "ssao")           \
    X(ssaoBlur,            "fullscreen",       "ssao_blur")      \
    X(sky,                 "fullscreen",       "sky")            \
    X(exposure,            "fullscreen",       "exposure")       \
    X(bloomDown,           "fullscreen",       "bloom_down")     \
    X(bloomUp,             "fullscreen",       "bloom_up")       \
    X(tonemap,             "fullscreen",       "tonemap")        \
    X(present,             "fullscreen",       "fxaa")

// The C++ member name IS the shader name, so either side can be grepped for the other.
//    name                  type     count
#define GFX_UNIFORMS(X) \
    /* material */ \
    X(u_albedo,             Sampler, 1) \
    X(u_normal,             Sampler, 1) \
    X(u_metallicroughness,  Sampler, 1) \
    X(u_emissive,           Sampler, 1) \
    X(u_occlusion,          Sampler, 1) \
    X(u_baseColorFactor,    Vec4,    1) \
    X(u_emissiveFactor,     Vec4,    1) \
    X(u_materialParams,     Vec4,    1)              /* metallic, roughness, normal scale, occlusion strength */ \
    X(u_alphaParams,        Vec4,    1)              /* cutoff, mode, double sided */ \
    /* mesh */ \
    X(u_joints,             Mat4,    kGfxMaxJoints)  /* skin palette */ \
    /* scene: values come from GfxFrameUniforms */ \
    X(u_camPos,             Vec4,    1) \
    X(u_lightParams,        Vec4,    1) \
    X(u_clusterDim,         Vec4,    1) \
    X(u_clusterSlice,       Vec4,    1) \
    X(u_envParams,          Vec4,    1) \
    X(u_clusterProj,        Vec4,    1)              /* 1/P00, 1/P11, projection centre offset (compute only) */ \
    X(s_shadowAtlas,        Sampler, 1) \
    X(s_irradiance,         Sampler, 1) \
    X(s_prefiltered,        Sampler, 1) \
    X(s_ssao,               Sampler, 1) \
    /* fullscreen passes */ \
    X(s_input,              Sampler, 1) \
    X(s_input1,             Sampler, 1) \
    X(s_input2,             Sampler, 1) \
    X(s_cube,               Sampler, 1) \
    X(u_postParams,         Vec4,    1)              /* y flip, homogeneous depth, per-pass flag */ \
    X(u_ssaoParams,         Vec4,    1)              /* radius, intensity, bias, pixels per world unit */ \
    X(u_blurDir,            Vec4,    1)              /* texel step x, y */ \
    X(u_skyParams,          Vec4,    1)              /* intensity, blur mip */ \
    X(u_exposureParams,     Vec4,    1)              /* blend factor towards this frame */ \
    X(u_bloomParams,        Vec4,    1)              /* threshold, knee, is first level, radius */ \
    X(u_bloomTexel,         Vec4,    1)              /* 1 / source size */ \
    X(u_tonemapParams,      Vec4,    1)              /* exposure, bloom intensity, use exposure tex, compensation */ \
    X(u_gradeParams,        Vec4,    1)              /* contrast, saturation, vignette, tonemapper */

namespace roj {
    constexpr uint16_t kGfxMaxJoints = 128;

    constexpr uint32_t kGfxMaxLights = 256;   // directional + local
    constexpr uint32_t kGfxMaxDirectional = 4;
    constexpr uint32_t kGfxMaxCascades = 4;
    constexpr uint32_t kGfxMaxShadowViews = 64;
    constexpr uint32_t kGfxMaxLightsPerCluster = 48;
    constexpr uint32_t kGfxClusterX = 16, kGfxClusterY = 9, kGfxClusterZ = 24;
    constexpr uint32_t kGfxClusterCount = kGfxClusterX * kGfxClusterY * kGfxClusterZ;
    constexpr uint32_t kGfxClusterStride = kGfxMaxLightsPerCluster + 1;   // uints per cluster: count, then light indices
    constexpr uint32_t kGfxClusterGroupSize = 64;                         // NUM_THREADS in cs_cluster.sc
    constexpr uint32_t kGfxLightVec4s = 4;        // per light in the light buffer
    constexpr uint32_t kGfxShadowViewVec4s = 7;   // per view in u_shadowViews

    constexpr uint32_t kGfxBloomLevels = 6;
    constexpr uint16_t kGfxEnvSize = 512, kGfxIrradianceSize = 32, kGfxPrefilterSize = 256;
    constexpr uint8_t  kGfxEnvMips = 6, kGfxPrefilterMips = 7;
    constexpr uint32_t kGfxSSAOViewCount = 3;   // gtao, blur h, blur v
    constexpr uint32_t kGfxBloomViewCount = 2 * kGfxBloomLevels - 1;   // kGfxBloomLevels down, kGfxBloomLevels - 1 up

    // bgfx view ids, i.e. the order the GPU executes the frame in. A GfxView says what is seen and where it
    // lands; each pass binds one of those to one of these.
    enum GfxViewSlot : uint32_t {
        kGfxViewShadow = 0,                                    // kGfxMaxShadowViews views (also reused while baking the environment)
        kGfxViewClusters = kGfxViewShadow + kGfxMaxShadowViews,   // compute: light binning
        kGfxViewDepth,
        kGfxViewSsao,                                          // kGfxSSAOViewCount views
        kGfxViewOpaque = kGfxViewSsao + kGfxSSAOViewCount,
        kGfxViewSky, kGfxViewTransparent,
        kGfxViewExposure,
        kGfxViewBloom,                                         // kGfxBloomViewCount views
        kGfxViewTonemap = kGfxViewBloom + kGfxBloomViewCount,
        kGfxViewFxaa,
        kGfxViewCount
    };

    // =================================================================================================================
    // Inputs the application writes
    // =================================================================================================================
    struct GfxInit {
        void* nwh = nullptr;
        glm::ivec2 resolution{ 1280, 720 };
        bgfx::RendererType::Enum type = bgfx::RendererType::Vulkan;
        const char* shaderRoot = "../../../assets/shaders/compiled";
    };

    // A point of view and the rectangle its image lands in. This is the only description of a camera in the
    // renderer: the application fills one in for the player (registry context), and every shadow cascade,
    // spot light and cube face is one too.
    // Only what cannot be derived is stored. Eye, forward axis, clip planes and frustum follow from the matrices.
    struct GfxView {
        glm::ivec2  origin{ 0 };                        // pixels from the top-left of `target`
        glm::ivec2  size{ 0 };
        glm::mat4   view = glm::mat4(1.0f);
        glm::mat4   projection = glm::mat4(1.0f);

        bgfx::FrameBufferHandle target = BGFX_INVALID_HANDLE;   // backbuffer when invalid

        uint32_t    clearRgba = 0x303030FF;             // background of the colour image
        uint32_t    layers = ~0u;                       // which GfxVisibility layers this view sees
    };

    // World-space position of the viewer.
    inline glm::vec3 gfxEye(const GfxView& v) { return glm::vec3(glm::inverse(v.view)[3]); }

    // +1 if the view looks down +Z in view space, -1 for -Z.
    inline float gfxForward(const GfxView& v) {
        const glm::vec4 p = glm::inverse(v.projection) * glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);
        return p.z / p.w >= 0.0f ? 1.0f : -1.0f;
    }

    // The same point of view, rendered into one of the pipeline's own targets.
    inline GfxView gfxOffscreen(GfxView v, bgfx::FrameBufferHandle target) {
        v.target = target;
        v.origin = glm::ivec2(0);
        return v;
    }
    constexpr uint32_t kGfxLayerWorld = 1u << 0;
    constexpr uint32_t kGfxLayerOwnerHidden = 1u << 1;   // e.g. the player's own body or head

    // Component. Without it an entity is on the world layer and casts shadows.
    struct GfxVisibility {
        uint32_t layers = kGfxLayerWorld;
        bool     castShadows = true;
    };

    // Component. Draws the entity with its own field of view, pulled towards the eye so it cannot clip into walls.
    struct GfxViewModel {
        float fovY = glm::radians(60.0f);
        float depthScale = 0.25f;
    };

    // Also use this on muzzle and ejection points, so effects start where the weapon appears.
    inline glm::mat4 gfxViewModelMatrix(const GfxView& camera, const GfxViewModel& vm) {
        const float k = 1.0f / (std::abs(camera.projection[1][1]) * std::tan(vm.fovY * 0.5f));
        glm::mat4 scale(1.0f);
        scale[0][0] = vm.depthScale * k;
        scale[1][1] = vm.depthScale * k;
        scale[2][2] = vm.depthScale;
        return glm::inverse(camera.view) * scale * camera.view;
    }
    struct GfxLightingSettings {
        bool     shadows = true;
        uint16_t shadowAtlasSize = 4096;     // one D32F atlas shared by every light (read once, when the atlas is created)
        uint16_t shadowTile = 1024;          // per cascade / spot light; point-light faces use half
        float    shadowCasterRange = 100.0f; // how far towards the sun casters are still captured
        float    cascadeLambda = 0.75f;      // 0 = uniform splits, 1 = logarithmic
    };

    struct GfxSkySettings      { bool enabled = true; float intensity = 0.5f, blurMip = 0.0f; };
    struct GfxSSAOSettings     { bool enabled = true; float radius = 0.5f, intensity = 2.0f, bias = 0.025f; };
    struct GfxExposureSettings { bool automatic = true; float adaptSpeed = 1.5f; };
    struct GfxBloomSettings    { bool enabled = true; float threshold = 1.0f, knee = 0.5f, intensity = 0.35f, radius = 0.003f; };
    struct GfxTonemapSettings {
        int   tonemapper = 1;                // 0 ACES, 1 Khronos PBR Neutral
        float exposure = 1.0f;               // used when no exposure texture is given
        float exposureCompensation = 0.0f;   // stops
        float contrast = 1.0f, saturation = 1.0f, vignette = 0.0f;
    };
    struct GfxPresentSettings  { bool fxaa = true; };

    struct GfxSettings {
        GfxLightingSettings lighting;
        GfxSkySettings      sky;        // also read by gfxPrepareLights (environment intensity)
        GfxSSAOSettings     ssao;
        GfxExposureSettings exposure;
        GfxBloomSettings    bloom;
        GfxTonemapSettings  tonemap;
        GfxPresentSettings  present;
    };

    // =================================================================================================================
    // GPU objects
    // =================================================================================================================
    struct GfxPrograms {
#define X(name, vs, fs) bgfx::ProgramHandle name = BGFX_INVALID_HANDLE;
        GFX_PROGRAMS(X)
#undef X
    };
    struct GfxUniforms {
#define X(name, type, count) bgfx::UniformHandle name = BGFX_INVALID_HANDLE;
        GFX_UNIFORMS(X)
#undef X
    };
    struct GfxFallbackTextures {
        bgfx::TextureHandle albedo = BGFX_INVALID_HANDLE, normal = BGFX_INVALID_HANDLE, metalRough = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle emissive = BGFX_INVALID_HANDLE, occlusion = BGFX_INVALID_HANDLE;   // occlusion = plain white
    };
    // Created once, read-only afterwards. Every pass takes it.
    struct GfxResources {
        GfxPrograms              programs;
        GfxUniforms              uniforms;
        GfxFallbackTextures      fallback;
        bgfx::VertexBufferHandle triangle = BGFX_INVALID_HANDLE;   // fullscreen triangle
    };

    struct GfxColorTarget {
        bgfx::TextureHandle     tex = BGFX_INVALID_HANDLE;
        bgfx::FrameBufferHandle fb = BGFX_INVALID_HANDLE;
        glm::ivec2              size{ 0 };
    };
    // Everything that depends on the output size: created together, destroyed together.
    struct GfxTargets {
        glm::ivec2              size{ 0 };       // 0 = not created
        bgfx::TextureHandle     hdr = BGFX_INVALID_HANDLE, depth = BGFX_INVALID_HANDLE;
        bgfx::FrameBufferHandle hdrFb = BGFX_INVALID_HANDLE;     // hdr + depth
        bgfx::FrameBufferHandle depthFb = BGFX_INVALID_HANDLE;   // depth only
        GfxColorTarget          ao, aoScratch;                   // `ao` holds the final SSAO result
        GfxColorTarget          bloom[kGfxBloomLevels];          // level i is 1 / 2^(i+1) resolution; [0] is the result
        GfxColorTarget          ldr;                             // tonemapped frame
    };
    // Carried from frame to frame, so not part of GfxTargets.
    struct GfxExposure {
        GfxColorTarget target;                   // 1x1, the adapted exposure
        bool           valid = false;            // false until the first measurement
        int64_t        lastCounter = 0;
    };

    // =================================================================================================================
    // Lighting and environment
    // =================================================================================================================
    // Per-frame values the scene shader needs.
    struct GfxFrameUniforms {
        glm::vec4 camPos{ 0.0f }, lightParams{ 0.0f }, clusterDim{ 0.0f }, clusterSlice{ 0.0f }, clusterProj{ 0.0f }, envParams{ 0.0f };
    };
    struct GfxLighting {
        // Light table: written by the CPU every frame, read by the cluster compute pass and the forward shader.
        bgfx::DynamicVertexBufferHandle lightBuffer = BGFX_INVALID_HANDLE;      // kGfxLightVec4s per light
        // Light lists per cluster: written by the compute pass, read by the forward shader. Never touched by the CPU.
        bgfx::DynamicIndexBufferHandle  clusterBuffer = BGFX_INVALID_HANDLE;    // kGfxClusterStride uints per cluster
        bgfx::ProgramHandle             clusterProgram = BGFX_INVALID_HANDLE;   // cs_cluster
        bgfx::UniformHandle             u_shadowViews = BGFX_INVALID_HANDLE;    // set once per frame, not per draw
        // Shared depth atlas every shadow view renders into.
        bgfx::TextureHandle     shadowAtlas = BGFX_INVALID_HANDLE;
        bgfx::FrameBufferHandle shadowFb = BGFX_INVALID_HANDLE;
        // This frame: rebuilt by gfxPrepareLights for the camera it is given.
        std::vector<GfxView>    shadowViews;           // the atlas tiles to render
        std::vector<glm::vec4>  shadowData;            // how lights.sh samples them: kGfxShadowViewVec4s each, same order
        GfxFrameUniforms        frame;                 // uniform values for the scene shader
    };
    // Image-based lighting. Invalid handles = nothing baked yet.
    struct GfxEnvironment {
        bgfx::TextureHandle source = BGFX_INVALID_HANDLE;        // cube map the sky draws
        bgfx::TextureHandle irradiance = BGFX_INVALID_HANDLE;    // diffuse
        bgfx::TextureHandle prefiltered = BGFX_INVALID_HANDLE;   // specular, mip = roughness
    };

    // The environment bake lives with the environment code; its interface is unchanged.
    struct GfxFullscreenUniforms {
        bgfx::UniformHandle input = BGFX_INVALID_HANDLE, input1 = BGFX_INVALID_HANDLE, input2 = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle common = BGFX_INVALID_HANDLE;        // u_postParams
    };
    struct GfxEnvBakeContext {
        bgfx::ProgramHandle capture = BGFX_INVALID_HANDLE, irradiance = BGFX_INVALID_HANDLE, prefilter = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle cube = BGFX_INVALID_HANDLE, bake = BGFX_INVALID_HANDLE;   // s_cube, u_envBake
        GfxFullscreenUniforms io;
        bgfx::VertexBufferHandle triangle = BGFX_INVALID_HANDLE;                      // borrowed
    };

    // =================================================================================================================
    // Drawables
    // =================================================================================================================
    struct GfxBounds { glm::vec3 center{ 0.0f }; float radius = 0.0f; };
    struct GfxFrustum { glm::vec4 plane[6]; };

    // One thing to draw, as it is in the world. Nothing here depends on who is looking.
    struct GfxDrawable {
        const GfxMeshHandle* mesh;
        const GfxPbrMaterial* material;
        const SkinPalette* skin;          // null when static
        const GfxViewModel* viewModel;    // null for ordinary world objects
        glm::mat4 model;
        glm::vec4 sphere;                 // world centre + radius; radius < 0 = unbounded
        uint32_t  layers;
        bool      castShadows;
    };

    using GfxDrawList = std::vector<const GfxDrawable*>;

    // What the frame draws, split by how it is drawn. Pointers refer into the vector given to gfxBuildDrawLists.
    struct GfxDrawLists {
        GfxDrawList casters;         // everything that can cast a shadow (each shadow view culls for itself)
        GfxDrawList opaque;          // opaque + alpha-masked, camera-culled
        GfxDrawList blend;           // alpha-blended, camera-culled, farthest first
    };

    inline GfxFrustum gfxFrustum(const glm::mat4& m, bool homogeneousDepth) {
        auto row = [&](int i) { return glm::vec4(m[0][i], m[1][i], m[2][i], m[3][i]); };
        GfxFrustum f;
        f.plane[0] = row(3) + row(0);   f.plane[1] = row(3) - row(0);
        f.plane[2] = row(3) + row(1);   f.plane[3] = row(3) - row(1);
        f.plane[4] = homogeneousDepth ? row(3) + row(2) : row(2);   // near: GL clips at -w, D3D/Vulkan at 0
        f.plane[5] = row(3) - row(2);
        for (glm::vec4& p : f.plane) p /= glm::length(glm::vec3(p));
        return f;
    }
    inline GfxFrustum gfxFrustum(const GfxView& v) {
        return gfxFrustum(v.projection * v.view, bgfx::getCaps()->homogeneousDepth);
    }
    inline bool gfxSphereVisible(const GfxFrustum& f, const glm::vec3& c, float r) {
        for (const glm::vec4& p : f.plane)
            if (glm::dot(glm::vec3(p), c) + p.w < -r) return false;
        return true;
    }

    // The scene, gathered once per frame independently of any view ...
    void gfxGatherDrawables(entt::registry& reg, std::vector<GfxDrawable>& out);
    // Moves viewmodels into place for this camera. Call between gather and build.
    void gfxPlaceViewModels(const GfxView& camera, std::vector<GfxDrawable>& all);
    // ... then culled and ordered for the camera.
    void gfxBuildDrawLists(const GfxView& camera, const std::vector<GfxDrawable>& all, GfxDrawLists& out);
    // Uploads the light table and fits the shadow views and cluster grid to the camera.
    void gfxPrepareLights(entt::registry& reg, const GfxView& camera, const GfxLightingSettings& settings, const GfxSkySettings& sky,
        GfxLighting& lighting);

    // =================================================================================================================
    // Create / destroy
    // =================================================================================================================
    template <class H> inline void gfxRelease(H& h) { if (bgfx::isValid(h)) bgfx::destroy(h); h = BGFX_INVALID_HANDLE; }
    template <class... H> inline void gfxReleaseAll(H&... h) { (gfxRelease(h), ...); }

    std::string gfxShaderPath(const char* root, const char* stage, const char* name);
    bgfx::ShaderHandle  gfxLoadShader(const char* path);
    bgfx::ProgramHandle gfxLoadProgram(const char* vsPath, const char* fsPath);   // fsPath may be nullptr (depth-only)
    // Loads "<root>/<platform>/<renderer>/vs_<vs>.bin" + "fs_<fs>.bin" (fs may be nullptr). Logs and returns false on failure.
    bool gfxCreateProgram(bgfx::ProgramHandle& out, const char* root, const char* vs, const char* fs);

    bool gfxCreateResources(GfxResources& r, const char* shaderRoot);
    void gfxDestroyResources(GfxResources& r);

    GfxColorTarget gfxCreateColorTarget(glm::ivec2 size, bgfx::TextureFormat::Enum format);
    void           gfxDestroyColorTarget(GfxColorTarget& t);
    inline bool    gfxIsValid(const GfxColorTarget& t) { return bgfx::isValid(t.fb); }

    bool gfxCreateTargets(GfxTargets& t, glm::ivec2 size);   // replaces existing ones; on failure nothing is left
    void gfxDestroyTargets(GfxTargets& t);

    void gfxCreateLighting(GfxLighting& l, uint16_t shadowAtlasSize);
    void gfxDestroyLighting(GfxLighting& l);
    bool gfxCreateLightBuffers(GfxLighting& l, const char* shaderRoot);   // buffers, u_shadowViews, cluster program
    void gfxDestroyLightBuffers(GfxLighting& l);
    void gfxDestroyEnvironment(GfxEnvironment& e);

    void gfxCreateFullscreenUniforms(GfxFullscreenUniforms& u);
    void gfxDestroyFullscreenUniforms(GfxFullscreenUniforms& u);
    bool gfxCreateEnvBakeContext(GfxEnvBakeContext& r, const char* shaderRoot, bgfx::VertexBufferHandle fullscreenTriangle);
    void gfxDestroyEnvBakeContext(GfxEnvBakeContext& r);
    bool gfxBakeEnvironment(GfxEnvironment& env, const GfxEnvBakeContext& res, uint16_t firstView,
        bgfx::TextureHandle equirect = BGFX_INVALID_HANDLE);

    // =================================================================================================================
    // Passes. Each one is a free function: what it reads and what it writes is in the signature.
    // A GfxView says what is seen and where it goes; `id` is the bgfx view it is submitted on.
    // =================================================================================================================
    struct GfxForwardInputs {
        const GfxLighting& lighting;
        const GfxEnvironment& environment;
        bgfx::TextureHandle    ssao;          // invalid = no ambient occlusion (a white texture is bound)
    };
    struct GfxTonemapInputs {
        bgfx::TextureHandle hdr;
        bgfx::TextureHandle bloom;            // invalid = no bloom
        float               bloomIntensity;
        bgfx::TextureHandle exposure;         // invalid = use settings.exposure instead of the adapted value
    };

    // Depth only, culled to `view`. The camera's prepass and every shadow map are this one pass.
    void gfxPassDepth(entt::registry& reg, const GfxResources& r, const GfxView& view,
        const GfxDrawList& list, bgfx::ViewId id, const char* name);
    void gfxPassClusterLights(const GfxResources& r, const GfxView& camera, const GfxLighting& lighting, bgfx::ViewId id);
    void gfxPassSSAO(const GfxResources& r, const GfxSSAOSettings& settings, const GfxView& camera, bgfx::TextureHandle depth,
        const GfxColorTarget& ao, const GfxColorTarget& scratch, bgfx::ViewId firstId);
    void gfxPassOpaque(entt::registry& reg, const GfxResources& r, const GfxView& view, const GfxForwardInputs& in,
        const GfxDrawList& opaque, bgfx::ViewId id);
    void gfxPassSky(const GfxResources& r, const GfxSkySettings& settings, const GfxView& view,
        bgfx::TextureHandle environmentCube, bgfx::ViewId id);
    void gfxPassTransparent(entt::registry& reg, const GfxResources& r, const GfxView& view, const GfxForwardInputs& in,
        const GfxDrawList& blend, bgfx::ViewId id);
    void gfxPassAutoExposure(const GfxResources& r, const GfxExposureSettings& settings, bgfx::TextureHandle hdr,
        GfxExposure& exposure, bgfx::ViewId id);
    void gfxPassBloom(const GfxResources& r, const GfxBloomSettings& settings, bgfx::TextureHandle hdr, glm::ivec2 hdrSize,
        const GfxColorTarget* levels /* [kGfxBloomLevels] */, bgfx::ViewId firstId);
    void gfxPassTonemap(const GfxResources& r, const GfxTonemapSettings& settings, const GfxTonemapInputs& in,
        const GfxColorTarget& out, bgfx::ViewId id);
    void gfxPassPresent(const GfxResources& r, const GfxPresentSettings& settings, const GfxView& view,
        bgfx::TextureHandle ldr, bgfx::ViewId id);

    // =================================================================================================================
    // Entry points
    // =================================================================================================================
    bool gfxInitialize(entt::registry& reg, const GfxInit& init);
    void gfxSubmit(entt::registry& reg);
    void gfxShutdown(entt::registry& reg);
}
