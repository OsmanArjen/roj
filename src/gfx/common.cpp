#include <gfx/renderer.h>
#include <bgfx/defines.h>
#include <app/log.h>

#include <bx/error.h>
#include <bx/file.h>
#include <bx/readerwriter.h>

#include "internal/texture_impl.h" // internal: gfxCreateSolidTexture

namespace roj {

    // =================================================================================================================
    // Shader loading
    // =================================================================================================================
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
            if (bgfx::isValid(vsh)) bgfx::destroy(vsh);
            if (bgfx::isValid(fsh)) bgfx::destroy(fsh);
            return bgfx::ProgramHandle{ bgfx::kInvalidHandle };
        }
        return bgfx::createProgram(vsh, fsh, true);
    }

    bool gfxCreateProgram(bgfx::ProgramHandle& out, const char* root, const char* vs, const char* fs) {
        out = gfxLoadProgram(gfxShaderPath(root, "vs", vs).c_str(), fs ? gfxShaderPath(root, "fs", fs).c_str() : nullptr);
        if (!bgfx::isValid(out)) { logWrite(LogError, "program %s / %s failed to load", vs, fs ? fs : "(none)"); return false; }
        return true;
    }

    // =================================================================================================================
    // Render targets
    // =================================================================================================================
    namespace {
        constexpr uint64_t kRenderTarget = BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    }

    GfxColorTarget gfxCreateColorTarget(glm::ivec2 size, bgfx::TextureFormat::Enum format) {
        GfxColorTarget t;
        t.size = size;
        t.tex = bgfx::createTexture2D(uint16_t(size.x), uint16_t(size.y), false, 1, format, kRenderTarget);
        t.fb = bgfx::createFrameBuffer(1, &t.tex, false);
        return t;
    }

    void gfxDestroyColorTarget(GfxColorTarget& t) {
        gfxReleaseAll(t.fb, t.tex);   // framebuffer first: it references the texture
        t.size = glm::ivec2(0);
    }

    bool gfxCreateTargets(GfxTargets& t, glm::ivec2 size) {
        gfxDestroyTargets(t);
        using TF = bgfx::TextureFormat;
        const uint16_t w = uint16_t(size.x), h = uint16_t(size.y);

        t.size = size;
        t.hdr = bgfx::createTexture2D(w, h, false, 1, TF::RGBA16F, kRenderTarget);
        t.depth = bgfx::createTexture2D(w, h, false, 1, TF::D32F, kRenderTarget | BGFX_SAMPLER_POINT);
        const bgfx::TextureHandle hdrAndDepth[2] = { t.hdr, t.depth };
        t.hdrFb = bgfx::createFrameBuffer(2, hdrAndDepth, false);
        t.depthFb = bgfx::createFrameBuffer(1, &t.depth, false);

        t.ao = gfxCreateColorTarget(size, TF::R8);
        t.aoScratch = gfxCreateColorTarget(size, TF::R8);
        for (uint32_t i = 0; i < kGfxBloomLevels; ++i)
            t.bloom[i] = gfxCreateColorTarget(glm::max(size >> int(i + 1), glm::ivec2(1)), TF::RGBA16F);
        t.ldr = gfxCreateColorTarget(size, TF::RGBA8);

        bool ok = bgfx::isValid(t.hdrFb) && bgfx::isValid(t.depthFb)
               && gfxIsValid(t.ao) && gfxIsValid(t.aoScratch) && gfxIsValid(t.ldr);
        for (const GfxColorTarget& level : t.bloom) ok = ok && gfxIsValid(level);
        if (!ok) gfxDestroyTargets(t);
        return ok;
    }

    void gfxDestroyTargets(GfxTargets& t) {
        gfxReleaseAll(t.hdrFb, t.depthFb, t.hdr, t.depth);   // framebuffers before the textures they reference
        gfxDestroyColorTarget(t.ao);
        gfxDestroyColorTarget(t.aoScratch);
        for (GfxColorTarget& level : t.bloom) gfxDestroyColorTarget(level);
        gfxDestroyColorTarget(t.ldr);
        t.size = glm::ivec2(0);
    }

    // =================================================================================================================
    // Shared resources
    // =================================================================================================================
    namespace {
        bgfx::VertexBufferHandle createFullscreenTriangle() {
            const bgfx::Caps* caps = bgfx::getCaps();
            struct FsVertex { float x, y, z, u, v; };
            const float v0 = caps->originBottomLeft ? 0.0f : 1.0f, v1 = caps->originBottomLeft ? 2.0f : -1.0f;
            const FsVertex tri[3] = { { -1, -1, 0, 0, v0 }, { 3, -1, 0, 2, v0 }, { -1, 3, 0, 0, v1 } };
            bgfx::VertexLayout layout;
            layout.begin().add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
                .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float).end();
            return bgfx::createVertexBuffer(bgfx::copy(tri, sizeof(tri)), layout);
        }
    }

    bool gfxCreateResources(GfxResources& r, const char* root) {
        // every program is attempted even if an earlier one failed, so all failures are logged in one go
        bool ok = true;
#define X(name, vs, fs) ok = gfxCreateProgram(r.programs.name, root, vs, fs) && ok;
        GFX_PROGRAMS(X)
#undef X
#define X(name, type, count) r.uniforms.name = bgfx::createUniform(#name, bgfx::UniformType::type, count);
        GFX_UNIFORMS(X)
#undef X
        GfxFallbackTextures& f = r.fallback;
        f.albedo = internal::gfxCreateSolidTexture(255, 255, 255, 255);
        f.normal = internal::gfxCreateSolidTexture(128, 128, 255, 255);
        f.metalRough = internal::gfxCreateSolidTexture(255, 255, 0, 255);
        f.emissive = internal::gfxCreateSolidTexture(255, 255, 255, 255);
        f.occlusion = internal::gfxCreateSolidTexture(255, 255, 255, 255);

        r.triangle = createFullscreenTriangle();
        return ok;
    }

    void gfxDestroyResources(GfxResources& r) {
#define X(name, vs, fs) gfxRelease(r.programs.name);
        GFX_PROGRAMS(X)
#undef X
#define X(name, type, count) gfxRelease(r.uniforms.name);
        GFX_UNIFORMS(X)
#undef X
        GfxFallbackTextures& f = r.fallback;
        gfxReleaseAll(f.albedo, f.normal, f.metalRough, f.emissive, f.occlusion, r.triangle);
    }

    // Used by the environment bake.
    void gfxCreateFullscreenUniforms(GfxFullscreenUniforms& u) {
        using UT = bgfx::UniformType;
        u.input = bgfx::createUniform("s_input", UT::Sampler);
        u.input1 = bgfx::createUniform("s_input1", UT::Sampler);
        u.input2 = bgfx::createUniform("s_input2", UT::Sampler);
        u.common = bgfx::createUniform("u_postParams", UT::Vec4);
    }
    void gfxDestroyFullscreenUniforms(GfxFullscreenUniforms& u) { gfxReleaseAll(u.input, u.input1, u.input2, u.common); }

    // =================================================================================================================
    // Lighting and environment
    // =================================================================================================================
    void gfxCreateLighting(GfxLighting& l, uint16_t shadowAtlasSize) {
        using TF = bgfx::TextureFormat;

        // one depth atlas shared by every shadow view
        l.shadowAtlas = bgfx::createTexture2D(shadowAtlasSize, shadowAtlasSize, false, 1, TF::D32F,
            BGFX_TEXTURE_RT | BGFX_SAMPLER_COMPARE_LEQUAL | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP);
        l.shadowFb = bgfx::createFrameBuffer(1, &l.shadowAtlas, false);
    }

    void gfxDestroyLighting(GfxLighting& l) {
        gfxReleaseAll(l.shadowFb, l.shadowAtlas);
        l.shadowViews.clear();
    }

    void gfxDestroyEnvironment(GfxEnvironment& e) {
        gfxReleaseAll(e.source, e.irradiance, e.prefiltered);
    }

} // namespace roj
