#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include <bgfx/bgfx.h>
#include <entt/fwd.hpp>
#include <glm/glm.hpp>

namespace roj {
    constexpr uint16_t kGfxMaxJoints = 128;

    // Shared with the shaders (lights.sh repeats these numbers).
    constexpr uint32_t kGfxMaxLights = 256;   // directional + local
    constexpr uint32_t kGfxMaxDirectional = 4;
    constexpr uint32_t kGfxMaxCascades = 4;
    constexpr uint32_t kGfxMaxShadowViews = 64;
    constexpr uint32_t kGfxMaxLightsPerCluster = 48;
    constexpr uint32_t kGfxClusterX = 16, kGfxClusterY = 9, kGfxClusterZ = 24;
    constexpr uint32_t kGfxClusterIndexW = 1024, kGfxClusterIndexH = 128;
    constexpr uint32_t kGfxBloomLevels = 6;
    constexpr uint16_t kGfxEnvSize = 512, kGfxIrradianceSize = 32, kGfxPrefilterSize = 256;
    constexpr uint8_t  kGfxEnvMips = 6, kGfxPrefilterMips = 7;

    // Every pass owns one bgfx view, numbered relative to forwardView.id. Put UI (ImGui) on a view >= kGfxViewCount.
    enum GfxViewSlot : uint32_t {
        kGfxViewShadow = 0,                                    // kGfxMaxShadowViews views (also reused while baking the environment)
        kGfxViewDepth = kGfxViewShadow + kGfxMaxShadowViews,
        kGfxViewSsao, kGfxViewSsaoBlurH, kGfxViewSsaoBlurV,
        kGfxViewOpaque, kGfxViewSky, kGfxViewTransmission, kGfxViewTransparent,
        kGfxViewExposure,
        kGfxViewBloomDown,                                     // kGfxBloomLevels views
        kGfxViewBloomUp = kGfxViewBloomDown + kGfxBloomLevels, // kGfxBloomLevels - 1 views
        kGfxViewTonemap = kGfxViewBloomUp + kGfxBloomLevels - 1,
        kGfxViewFxaa,
        kGfxViewCount
    };

    struct GfxInit {
        void* nwh = nullptr;
        glm::ivec2 resolution{ 1280, 720 };
        bgfx::RendererType::Enum type = bgfx::RendererType::Vulkan;
        const char* shaderRoot = "..\\..\\..\\assets\\shaders\\compiled\\";
    };

    struct Camera;
    struct GfxView {
        uint16_t    id = bgfx::kInvalidHandle;
        const char* name{ nullptr };
        glm::ivec2  origin{ 0 };
        glm::ivec2  size{ 0 };
        glm::mat4   view = glm::mat4(1.0f);
        glm::mat4   projection = glm::mat4(1.0f);
        glm::vec3   eye{ 0.0f };

        bgfx::FrameBufferHandle target = BGFX_INVALID_HANDLE;   // final output: backbuffer when invalid

        uint16_t    clearFlags = BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH;   // only the colour is used: the prepass owns depth
        uint32_t    clearRgba = 0x303030FF;
        float       clearDepth = 1.0f;
        uint8_t     clearStencil = 0;
    };

    // Optional mesh-local bounding sphere, put on the *mesh resource* entity (the one GfxMeshHandle lives on).
    // Meshes without it are never culled; skinned meshes are never culled either.
    struct GfxBounds { glm::vec3 center{ 0.0f }; float radius = 0.0f; };

    struct GfxSettings {
        bool     shadows = true;
        uint16_t shadowAtlasSize = 4096;     // one D32F atlas shared by every light
        uint16_t shadowTile = 1024;          // per cascade / spot light; point-light faces use half
        float    shadowCasterRange = 100.0f; // how far towards the sun casters are still captured
        float    cascadeLambda = 0.75f;      // 0 = uniform splits, 1 = logarithmic
        bool     transmissiveCastShadows = false;   // KHR_materials_transmission meshes: glass would cast a fully opaque shadow

        // GTAO. Radius is in world units; intensity is the exponent on the visibility (1 = as computed, 2+ = punchier);
        // bias is how far above the tangent plane (world units) a surface must rise before it counts as an occluder.
        bool  ssao = true;
        float ssaoRadius = 0.5f, ssaoIntensity = 2.0f, ssaoBias = 0.025f;

        bool  bloom = true;
        float bloomThreshold = 1.0f, bloomKnee = 0.5f, bloomIntensity = 0.35f, bloomRadius = 0.003f;

        bool  autoExposure = true;
        float exposure = 1.0f;               // used when autoExposure is off
        float exposureCompensation = 0.0f;   // stops
        float adaptSpeed = 1.5f;

        int   tonemapper = 1;                // 0 ACES, 1 Khronos PBR Neutral
        float contrast = 1.0f, saturation = 1.0f, vignette = 0.0f;
        bool  fxaa = true;

        bool  sky = true;
        float envIntensity = 0.5f;
        float skyBlurMip = 0.0f;
    };

    struct GfxFrustum { glm::vec4 plane[6]; };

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
    inline bool gfxSphereVisible(const GfxFrustum& f, const glm::vec3& c, float r) {
        for (const glm::vec4& p : f.plane)
            if (glm::dot(glm::vec3(p), c) + p.w < -r) return false;
        return true;
    }

    // One depth render into the shadow atlas.
    struct GfxShadowView {
        glm::mat4  view{ 1.0f }, proj{ 1.0f };
        glm::ivec3 tile{ 0 };        // x, y, size in atlas pixels (top-left origin)
        glm::vec4  params{ 0.0f };   // x texel size (world, or angular if perspective), y perspective?, z normal bias, w depth bias
        float      splitFar = 0.0f;  // cascades: far edge in view depth
    };

    struct GfxTargets {
        glm::ivec2 size{ 0 };
        bgfx::TextureHandle hdr = BGFX_INVALID_HANDLE, depth = BGFX_INVALID_HANDLE, ao = BGFX_INVALID_HANDLE,
            aoBlur = BGFX_INVALID_HANDLE, ldr = BGFX_INVALID_HANDLE, exposure = BGFX_INVALID_HANDLE;
        // Copy of hdr taken after the opaque pass and the sky; what transmissive materials see behind them.
        // Invalid when the back end cannot blit, in which case transmission is skipped.
        bgfx::TextureHandle sceneColor = BGFX_INVALID_HANDLE;
        bgfx::FrameBufferHandle hdrFb = BGFX_INVALID_HANDLE, depthFb = BGFX_INVALID_HANDLE, aoFb = BGFX_INVALID_HANDLE,
            aoBlurFb = BGFX_INVALID_HANDLE, ldrFb = BGFX_INVALID_HANDLE, exposureFb = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle     bloom[kGfxBloomLevels];
        bgfx::FrameBufferHandle bloomFb[kGfxBloomLevels];
        glm::ivec2              bloomSize[kGfxBloomLevels];
        GfxTargets() {
            for (uint32_t i = 0; i < kGfxBloomLevels; ++i) {
                bloom[i] = BGFX_INVALID_HANDLE; bloomFb[i] = BGFX_INVALID_HANDLE; bloomSize[i] = glm::ivec2(0);
            }
        }
    };

    // Per-frame values the scene shader needs, produced by gfxPrepareLights().
    struct GfxFrameUniforms {
        glm::vec4 camPos{ 0.0f }, lightParams{ 0.0f }, clusterDim{ 0.0f }, clusterSlice{ 0.0f }, envParams{ 0.0f };
    };

    struct GfxContext {
        GfxView     forwardView;
        GfxSettings settings;

        // Programs
        bgfx::ProgramHandle forwardStatic = BGFX_INVALID_HANDLE, forwardSkinned = BGFX_INVALID_HANDLE;
        // Fragment-shader permutations for the glTF extensions, index = variant - 1 where variant bit 0 is clearcoat and
        // bit 1 is transmission/volume (so: clearcoat, transmission, both). Optional: a missing one falls back.
        bgfx::ProgramHandle forwardStaticVariant[3] = { BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE };
        bgfx::ProgramHandle forwardSkinnedVariant[3] = { BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE };
        bgfx::ProgramHandle depthStatic = BGFX_INVALID_HANDLE, depthSkinned = BGFX_INVALID_HANDLE;
        bgfx::ProgramHandle depthMaskStatic = BGFX_INVALID_HANDLE, depthMaskSkinned = BGFX_INVALID_HANDLE;
        bgfx::ProgramHandle ssao = BGFX_INVALID_HANDLE, ssaoBlur = BGFX_INVALID_HANDLE, sky = BGFX_INVALID_HANDLE;
        bgfx::ProgramHandle bloomDown = BGFX_INVALID_HANDLE, bloomUp = BGFX_INVALID_HANDLE, exposure = BGFX_INVALID_HANDLE;
        bgfx::ProgramHandle tonemap = BGFX_INVALID_HANDLE, fxaa = BGFX_INVALID_HANDLE;
        bgfx::ProgramHandle envCapture = BGFX_INVALID_HANDLE, envIrradianceProg = BGFX_INVALID_HANDLE, envPrefilterProg = BGFX_INVALID_HANDLE;

        // Material uniforms
        bgfx::UniformHandle u_albedo = BGFX_INVALID_HANDLE, u_normal = BGFX_INVALID_HANDLE, u_metallicroughness = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_emissive = BGFX_INVALID_HANDLE, u_occlusion = BGFX_INVALID_HANDLE, u_joints = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_baseColorFactor = BGFX_INVALID_HANDLE, u_emissiveFactor = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_materialParams = BGFX_INVALID_HANDLE, u_alphaParams = BGFX_INVALID_HANDLE;
        // glTF extension uniforms (clearcoat, transmission, volume)
        bgfx::UniformHandle u_extension = BGFX_INVALID_HANDLE, u_clearcoatNormal = BGFX_INVALID_HANDLE, s_sceneColor = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_clearcoatParams = BGFX_INVALID_HANDLE, u_transmissionParams = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_attenuationColor = BGFX_INVALID_HANDLE, u_sceneParams = BGFX_INVALID_HANDLE;
        // Scene uniforms
        bgfx::UniformHandle u_camPos = BGFX_INVALID_HANDLE, u_lightParams = BGFX_INVALID_HANDLE, u_clusterDim = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_clusterSlice = BGFX_INVALID_HANDLE, u_envParams = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle s_lightData = BGFX_INVALID_HANDLE, s_shadowViews = BGFX_INVALID_HANDLE, s_clusterGrid = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle s_clusterIndex = BGFX_INVALID_HANDLE, s_shadowAtlas = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle s_irradiance = BGFX_INVALID_HANDLE, s_prefiltered = BGFX_INVALID_HANDLE, s_ssao = BGFX_INVALID_HANDLE;
        // Fullscreen-pass uniforms
        bgfx::UniformHandle s_input = BGFX_INVALID_HANDLE, s_input1 = BGFX_INVALID_HANDLE, s_input2 = BGFX_INVALID_HANDLE, s_cube = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_postParams = BGFX_INVALID_HANDLE, u_ssaoParams = BGFX_INVALID_HANDLE, u_blurDir = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_bloomParams = BGFX_INVALID_HANDLE, u_bloomTexel = BGFX_INVALID_HANDLE, u_exposureParams = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_tonemapParams = BGFX_INVALID_HANDLE, u_gradeParams = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_skyParams = BGFX_INVALID_HANDLE, u_envBake = BGFX_INVALID_HANDLE;
        std::vector<bgfx::ProgramHandle> programs;     // everything above, for shutdown
        std::vector<bgfx::UniformHandle> uniforms;

        // Fallbacks
        bgfx::TextureHandle fallbackAlbedo = BGFX_INVALID_HANDLE, fallbackNormal = BGFX_INVALID_HANDLE, fallbackMetalRough = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle fallbackEmissive = BGFX_INVALID_HANDLE, fallbackOcclusion = BGFX_INVALID_HANDLE;

        // Packed clearcoat / clearcoat roughness / transmission / thickness textures (r, g, b, a), built on first use and
        // keyed by the four source texture entities. See packExtensionTexture() in renderer.cpp.
        std::map<std::array<uint32_t, 4>, bgfx::TextureHandle> extensionTextures;

        // Light data uploaded every frame
        bgfx::TextureHandle lightDataTex = BGFX_INVALID_HANDLE, shadowViewTex = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle clusterGridTex = BGFX_INVALID_HANDLE, clusterIndexTex = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle shadowAtlas = BGFX_INVALID_HANDLE;
        bgfx::FrameBufferHandle shadowFb = BGFX_INVALID_HANDLE;
        std::vector<GfxShadowView> shadowViews;        // this frame's shadow renders
        GfxFrameUniforms frame;
        float viewForward = -1.0f;                     // +1 if the camera looks down +Z in view space, -1 for -Z
        float nearPlane = 0.1f, farPlane = 100.0f;     // recovered from the projection matrix

        // Image-based lighting
        bgfx::TextureHandle envSource = BGFX_INVALID_HANDLE, envIrradiance = BGFX_INVALID_HANDLE, envPrefiltered = BGFX_INVALID_HANDLE;

        GfxTargets targets;
        bgfx::VertexBufferHandle fullscreenVb = BGFX_INVALID_HANDLE;
        bool    exposureValid = false;
        int64_t lastCounter = 0;
    };

    std::string gfxShaderPath(const char* root, const char* stage, const char* name);

    bgfx::ShaderHandle  gfxLoadShader(const char* path);
    bgfx::ProgramHandle gfxLoadProgram(const char* vsPath, const char* fsPath);   // fsPath may be nullptr (depth-only)

    bool gfxInitialize(entt::registry& reg, GfxContext& r, const GfxInit& gi);
    void gfxSetViewCamera(GfxView& v, const Camera& cam);

    // Gathers lights, fits shadow views, bins lights into clusters and uploads it all (gfxSubmit calls it).
    void gfxPrepareLights(GfxContext& r, entt::registry& registry);
    // Bakes irradiance + prefiltered specular. Invalid handle = the procedural sky. Call outside a frame.
    bool gfxBakeEnvironment(GfxContext& r, bgfx::TextureHandle equirect = BGFX_INVALID_HANDLE);

    void gfxSubmit(GfxContext& r, entt::registry& registry);
    void gfxShutdown(GfxContext& r, entt::registry& registry);
}