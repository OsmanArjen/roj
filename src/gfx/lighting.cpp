#include <gfx/renderer.h>
#include <gfx/light.h>
#include <app/log.h>

#include <entity/transform.h>
#include <entt/entity/registry.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>

namespace roj {
    namespace {

        constexpr int kAtlasCell = 512;

        // ---- what a view's projection implies

        // x = near, y = far: positive distances along the forward axis
        glm::vec2 depthRange(const glm::mat4& projection, bool homogeneous) {
            const glm::mat4 inv = glm::inverse(projection);
            auto distanceAt = [&](float zNdc) { const glm::vec4 p = inv * glm::vec4(0, 0, zNdc, 1); return std::abs(p.z / p.w); };
            return { std::max(distanceAt(homogeneous ? -1.0f : 0.0f), 0.01f), distanceAt(1.0f) };
        }
        // 1/P00, 1/P11, centre offset x, y. At depth d the NDC point n is at view-space xy = (n - offset) * scale * d.
        // The cascade fit and the cluster shader both unproject with exactly this.
        glm::vec4 unprojection(const glm::mat4& p, float forward) {
            return { 1.0f / p[0][0], 1.0f / p[1][1], p[2][0] * forward, p[2][1] * forward };
        }

        // ---- building light views

        // The light matrices must have the same handedness as the camera's, or the cull flag that works
        // for the camera would cull the wrong faces in shadow passes. So we detect it and follow it.
        struct Conv { bool leftHanded; bool homogeneous; };

        glm::mat4 makeLookAt(const Conv& c, const glm::vec3& eye, const glm::vec3& at, const glm::vec3& up) {
            return c.leftHanded ? glm::lookAtLH(eye, at, up) : glm::lookAtRH(eye, at, up);
        }
        glm::mat4 makeOrtho(const Conv& c, float h, float zFar) {
            if (c.leftHanded) return c.homogeneous ? glm::orthoLH_NO(-h, h, -h, h, 0.0f, zFar) : glm::orthoLH_ZO(-h, h, -h, h, 0.0f, zFar);
            return c.homogeneous ? glm::orthoRH_NO(-h, h, -h, h, 0.0f, zFar) : glm::orthoRH_ZO(-h, h, -h, h, 0.0f, zFar);
        }
        glm::mat4 makePerspective(const Conv& c, float fovy, float zNear, float zFar) {
            if (c.leftHanded) return c.homogeneous ? glm::perspectiveLH_NO(fovy, 1.0f, zNear, zFar) : glm::perspectiveLH_ZO(fovy, 1.0f, zNear, zFar);
            return c.homogeneous ? glm::perspectiveRH_NO(fovy, 1.0f, zNear, zFar) : glm::perspectiveRH_ZO(fovy, 1.0f, zNear, zFar);
        }
        glm::vec3 pickUp(const glm::vec3& dir) { return std::abs(dir.y) > 0.99f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0); }

        // First-fit allocator over a grid of 512-pixel cells.
        struct Atlas {
            int cells;
            std::vector<uint8_t> used;
            explicit Atlas(int sizePx) : cells(sizePx / kAtlasCell), used(size_t(cells) * cells, 0) {}
            bool alloc(int sizePx, glm::ivec2& out) {
                const int n = std::max(1, sizePx / kAtlasCell);
                for (int y = 0; y + n <= cells; ++y)
                    for (int x = 0; x + n <= cells; ++x) {
                        bool fits = true;
                        for (int j = 0; j < n && fits; ++j)
                            for (int i = 0; i < n; ++i)
                                if (used[(y + j) * cells + x + i]) { fits = false; break; }
                        if (!fits) continue;
                        for (int j = 0; j < n; ++j)
                            for (int i = 0; i < n; ++i) used[(y + j) * cells + x + i] = 1;
                        out = glm::ivec2(x * kAtlasCell, y * kAtlasCell);
                        return true;
                    }
                return false;
            }
        };

        // The shadow views of one frame. Each one added is a GfxView to render and, in the same order, the
        // kGfxShadowViewVec4s that lights.sh samples its tile with.
        struct ShadowBuilder {
            GfxLighting&               lighting;
            const GfxLightingSettings& settings;
            Conv                       conv;
            bool                       originBottomLeft;
            Atlas                      atlas;

            bool hasRoom(size_t views) const { return lighting.shadowViews.size() + views <= kGfxMaxShadowViews; }
            int  count() const { return int(lighting.shadowViews.size()); }

            void add(const glm::mat4& view, const glm::mat4& projection, glm::ivec2 pos, int size,
                const glm::vec4& params, float splitFar) {
                lighting.shadowViews.push_back(GfxView{ pos, glm::ivec2(size), view, projection, lighting.shadowFb });

                // Matrix rows rather than a mat4 so the shader needs only dot products. GL's [-1,1] depth is remapped
                // to [0,1] here, and the atlas rect absorbs the texture-origin flip, so lights.sh has no per-API branches.
                const glm::mat4 vp = projection * view;
                auto row = [&](int i) { return glm::vec4(vp[0][i], vp[1][i], vp[2][i], vp[3][i]); };
                const float inv = 1.0f / float(settings.shadowAtlasSize);
                const float u0 = float(pos.x) * inv, v0 = float(pos.y) * inv, extent = float(size) * inv;

                std::vector<glm::vec4>& data = lighting.shadowData;
                data.push_back(row(0));
                data.push_back(row(1));
                data.push_back(conv.homogeneous ? 0.5f * (row(2) + row(3)) : row(2));
                data.push_back(row(3));
                data.emplace_back(u0, originBottomLeft ? 1.0f - v0 : v0, extent, originBottomLeft ? -extent : extent);
                data.push_back(params);   // x texel size (world, or angular if perspective), y perspective?, z normal bias, w depth bias
                data.emplace_back(splitFar, 0.0f, 0.0f, 0.0f);   // cascades: far edge in view depth
            }
        };

        struct LocalLight {
            glm::vec3 position{ 0 }, direction{ 0, 0, -1 }, color{ 0 };
            float range = 1, spotScale = 0, spotOffset = 0, outer = 0, distance = 0, normalBias = 0, depthBias = 0;
            bool spot = false, shadow = false;
        };

        // Cascaded shadow map: split the camera frustum, wrap each slice in a bounding sphere (so the
        // size doesn't change when the camera turns), and snap the ortho box to whole texels (so edges don't shimmer).
        int buildCascades(ShadowBuilder& s, const GfxView& camera, const GfxDirectionalLight& light,
            const glm::vec3& dir, int& count) {
            const int       tile = s.settings.shadowTile;
            const float     forward = gfxForward(camera);
            const glm::vec2 clip = depthRange(camera.projection, s.conv.homogeneous);
            const glm::vec4 unproj = unprojection(camera.projection, forward);
            const float     zn = clip.x, zf = std::min(light.shadowDistance, clip.y);
            const glm::mat4 invView = glm::inverse(camera.view);
            const glm::vec3 up = pickUp(dir);
            const glm::mat4 rot = makeLookAt(s.conv, glm::vec3(0.0f), dir, up);
            const glm::mat4 rotInv = glm::inverse(rot);

            const int first = s.count();
            float prev = zn;
            count = 0;
            for (int i = 0; i < int(kGfxMaxCascades); ++i) {
                glm::ivec2 pos;
                if (!s.hasRoom(1) || !s.atlas.alloc(tile, pos)) break;

                const float t = float(i + 1) / float(kGfxMaxCascades);
                const float split = glm::mix(zn + (zf - zn) * t, zn * std::pow(zf / zn, t), s.settings.cascadeLambda);

                glm::vec3 corners[8];
                glm::vec3 centre(0.0f);
                int k = 0;
                for (float d : { prev, split })
                    for (float sx : { -1.0f, 1.0f })
                        for (float sy : { -1.0f, 1.0f }) {
                            const glm::vec2 xy = (glm::vec2(sx, sy) - glm::vec2(unproj.z, unproj.w)) * glm::vec2(unproj.x, unproj.y) * d;
                            corners[k] = glm::vec3(invView * glm::vec4(xy, forward * d, 1.0f));
                            centre += corners[k++];
                        }
                centre /= 8.0f;
                float radius = 0.0f;
                for (const glm::vec3& p : corners) radius = std::max(radius, glm::length(p - centre));
                radius = std::ceil(radius * 16.0f) / 16.0f;

                const float texel = 2.0f * radius / float(tile);
                glm::vec3 lc = glm::vec3(rot * glm::vec4(centre, 1.0f));
                lc.x = std::floor(lc.x / texel) * texel;
                lc.y = std::floor(lc.y / texel) * texel;
                const glm::vec3 snapped = glm::vec3(rotInv * glm::vec4(lc, 1.0f));

                const float back = radius + s.settings.shadowCasterRange;   // casters between the slice and the sun still shadow it
                s.add(makeLookAt(s.conv, snapped - dir * back, snapped, up), makeOrtho(s.conv, radius, back + radius),
                    pos, tile, glm::vec4(texel, 0.0f, light.shadowNormalBias, light.shadowDepthBias), split);
                prev = split;
                ++count;
            }
            return count > 0 ? first : -1;
        }

        int buildSpot(ShadowBuilder& s, const LocalLight& l) {
            const int tile = s.settings.shadowTile;
            glm::ivec2 pos;
            if (!s.hasRoom(1) || !s.atlas.alloc(tile, pos)) return -1;
            const float fov = std::min(2.0f * l.outer + 0.05f, glm::radians(170.0f));
            const int first = s.count();
            s.add(makeLookAt(s.conv, l.position, l.position + l.direction, pickUp(l.direction)),
                makePerspective(s.conv, fov, std::max(0.05f, l.range * 0.005f), l.range), pos, tile,
                glm::vec4(2.0f * std::tan(fov * 0.5f) / float(tile), 1.0f, l.normalBias, l.depthBias), 0.0f);
            return first;
        }

        // Six faces in the order lights.sh expects: +X -X +Y -Y +Z -Z. Slightly over 90 degrees so the
        // PCF kernel has texels to read across face edges.
        int buildPoint(ShadowBuilder& s, const LocalLight& l) {
            const int tile = std::max<int>(kAtlasCell, s.settings.shadowTile / 2);
            if (!s.hasRoom(6)) return -1;
            glm::ivec2 pos[6];
            for (int f = 0; f < 6; ++f)
                if (!s.atlas.alloc(tile, pos[f])) return -1;   // (leaks the cells already taken this frame; harmless)
            static const glm::vec3 dirs[6] = { { 1,0,0 },{ -1,0,0 },{ 0,1,0 },{ 0,-1,0 },{ 0,0,1 },{ 0,0,-1 } };
            static const glm::vec3 ups[6] = { { 0,1,0 },{ 0,1,0 },{ 0,0,1 },{ 0,0,1 },{ 0,1,0 },{ 0,1,0 } };
            const float fov = glm::radians(92.0f);
            const glm::mat4 proj = makePerspective(s.conv, fov, std::max(0.05f, l.range * 0.005f), l.range);
            const int first = s.count();
            for (int f = 0; f < 6; ++f)
                s.add(makeLookAt(s.conv, l.position, l.position + dirs[f], ups[f]), proj, pos[f], tile,
                    glm::vec4(2.0f * std::tan(fov * 0.5f) / float(tile), 1.0f, l.normalBias, l.depthBias), 0.0f);
            return first;
        }

    } // namespace

    bool gfxCreateLightBuffers(GfxLighting& lighting, const char* shaderRoot) {
        if (!(bgfx::getCaps()->supported & BGFX_CAPS_COMPUTE)) {
            logWrite(LogError, "light clustering needs compute shader support");
            return false;
        }

        bgfx::VertexLayout vec4Layout;
        vec4Layout.begin().add(bgfx::Attrib::TexCoord0, 4, bgfx::AttribType::Float).end();
        lighting.lightBuffer = bgfx::createDynamicVertexBuffer(kGfxMaxLights * kGfxLightVec4s, vec4Layout,
            BGFX_BUFFER_COMPUTE_READ);
        lighting.clusterBuffer = bgfx::createDynamicIndexBuffer(kGfxClusterCount * kGfxClusterStride,
            BGFX_BUFFER_COMPUTE_READ_WRITE | BGFX_BUFFER_INDEX32);
        lighting.u_shadowViews = bgfx::createUniform("u_shadowViews", bgfx::UniformFreq::Frame, bgfx::UniformType::Vec4,
            uint16_t(kGfxMaxShadowViews * kGfxShadowViewVec4s));

        const bgfx::ShaderHandle cs = gfxLoadShader(gfxShaderPath(shaderRoot, "cs", "cluster").c_str());
        if (bgfx::isValid(cs)) lighting.clusterProgram = bgfx::createProgram(cs, true);
        if (!bgfx::isValid(lighting.clusterProgram)) {
            logWrite(LogError, "cluster compute program failed to load");
            return false;
        }
        return bgfx::isValid(lighting.lightBuffer) && bgfx::isValid(lighting.clusterBuffer);
    }

    void gfxDestroyLightBuffers(GfxLighting& lighting) {
        gfxReleaseAll(lighting.lightBuffer, lighting.clusterBuffer, lighting.clusterProgram, lighting.u_shadowViews);
    }

    void gfxPrepareLights(entt::registry& reg, const GfxView& camera, const GfxLightingSettings& settings, const GfxSkySettings& sky,
        GfxLighting& lighting) {
        const bgfx::Caps* caps = bgfx::getCaps();
        const float     forward = gfxForward(camera);
        const glm::vec2 clip = depthRange(camera.projection, caps->homogeneousDepth);
        const glm::vec3 eye = gfxEye(camera);

        lighting.shadowViews.clear();
        lighting.shadowData.clear();
        ShadowBuilder shadows{ lighting, settings, Conv{ forward > 0.0f, caps->homogeneousDepth }, caps->originBottomLeft,
            Atlas(settings.shadowAtlasSize) };
        const bool shadowsOn = settings.shadows && bgfx::isValid(lighting.shadowAtlas);

        std::vector<glm::vec4> lightData;   // kGfxLightVec4s per light: position/range, color/type, direction/spotScale, spotOffset/shadow info
        auto push = [&](const glm::vec3& pos, float range, const glm::vec3& color, float type, const glm::vec3& dir,
            float spotScale, float spotOffset, int firstShadow, int shadowCount) {
                lightData.emplace_back(pos, range);
                lightData.emplace_back(color, type);
                lightData.emplace_back(dir, spotScale);
                lightData.emplace_back(spotOffset, float(firstShadow), float(shadowCount), 0.0f);
            };

        // ---- directional lights (unbounded: they never enter the clusters)
        uint32_t nDir = 0;
        for (auto&& [e, light, global] : reg.view<GfxDirectionalLight, Transform::GlobalMatrix>().each()) {
            if (nDir >= kGfxMaxDirectional) break;
            const glm::mat4 m = global;
            const glm::vec3 dir = glm::normalize(glm::vec3(m * glm::vec4(0, 0, -1, 0)));
            int first = -1, count = 0;
            if (shadowsOn && light.castShadows)
                first = buildCascades(shadows, camera, light, dir, count);
            push(glm::vec3(0.0f), 0.0f, light.color * light.illuminance, 0.0f, dir, 0.0f, 0.0f, first, count);
            ++nDir;
        }

        // ---- local lights: frustum-cull, then keep the nearest ones if there are too many
        const GfxFrustum frustum = gfxFrustum(camera);
        std::vector<LocalLight> locals;
        for (auto&& [e, light, global] : reg.view<GfxPointLight, Transform::GlobalMatrix>().each()) {
            const glm::mat4 m = global;
            LocalLight l;
            l.position = glm::vec3(m[3]); l.range = light.range;
            if (!gfxSphereVisible(frustum, l.position, l.range)) continue;
            l.color = light.color * light.intensity;
            l.shadow = light.castShadows; l.normalBias = light.shadowNormalBias; l.depthBias = light.shadowDepthBias;
            l.distance = glm::distance(l.position, eye);
            locals.push_back(l);
        }
        for (auto&& [e, light, global] : reg.view<GfxSpotLight, Transform::GlobalMatrix>().each()) {
            const glm::mat4 m = global;
            LocalLight l;
            l.position = glm::vec3(m[3]); l.range = light.range;
            if (!gfxSphereVisible(frustum, l.position, l.range)) continue;
            l.spot = true;
            l.direction = glm::normalize(glm::vec3(m * glm::vec4(0, 0, -1, 0)));
            const float cosOuter = std::cos(light.outerAngle), cosInner = std::cos(light.innerAngle);
            l.spotScale = 1.0f / std::max(cosInner - cosOuter, 1e-4f);
            l.spotOffset = -cosOuter * l.spotScale;
            l.outer = light.outerAngle;
            l.color = light.color * light.intensity;
            l.shadow = light.castShadows; l.normalBias = light.shadowNormalBias; l.depthBias = light.shadowDepthBias;
            l.distance = glm::distance(l.position, eye);
            locals.push_back(l);
        }
        std::sort(locals.begin(), locals.end(), [](const LocalLight& a, const LocalLight& b) { return a.distance < b.distance; });
        if (locals.size() > kGfxMaxLights - nDir) locals.resize(kGfxMaxLights - nDir);

        for (const LocalLight& l : locals) {   // nearest lights get shadow tiles first
            int first = -1, count = 0;
            if (shadowsOn && l.shadow) {
                first = l.spot ? buildSpot(shadows, l) : buildPoint(shadows, l);
                count = first < 0 ? 0 : (l.spot ? 1 : 6);
            }
            push(l.position, l.range, l.color, l.spot ? 2.0f : 1.0f, l.direction, l.spotScale, l.spotOffset, first, count);
        }

        // ---- upload
        const uint32_t lightCount = uint32_t(lightData.size() / kGfxLightVec4s);
        if (lightCount)
            bgfx::update(lighting.lightBuffer, 0, bgfx::copy(lightData.data(), uint32_t(lightData.size() * sizeof(glm::vec4))));
        if (!lighting.shadowData.empty())
            bgfx::setFrameUniform(lighting.u_shadowViews, lighting.shadowData.data(), uint16_t(lighting.shadowData.size()));

        // ---- cluster grid parameters; the binning itself is cs_cluster.sc. A cluster is one screen tile times
        // one slice of view depth, with slices spaced logarithmically so near clusters stay small.
        const float scale = float(kGfxClusterZ) / std::log2(clip.y / clip.x);
        const float bias = -std::log2(clip.x) * scale;
        lighting.frame.clusterDim = glm::vec4(float(kGfxClusterX), float(kGfxClusterY), float(kGfxClusterZ), 0.0f);
        lighting.frame.clusterSlice = glm::vec4(scale, bias, clip.x, clip.y);
        lighting.frame.clusterProj = unprojection(camera.projection, forward);

        lighting.frame.camPos = glm::vec4(eye, forward);
        lighting.frame.lightParams = glm::vec4(float(nDir), shadowsOn ? 1.0f : 0.0f, (1.0f / float(settings.shadowAtlasSize)), float(lightCount));
        lighting.frame.envParams = glm::vec4(sky.intensity, float(kGfxPrefilterMips - 1), 0.0f, 0.0f);
    }

}
