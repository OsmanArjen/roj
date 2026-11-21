#include <gfx/renderer.h>
#include <gfx/light.h>

#include <entity/transform.h>
#include <entt/entity/registry.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>

namespace roj {
    namespace {

        constexpr int kAtlasCell = 512;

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
            int cells = 0;
            std::vector<uint8_t> used;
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

        struct LocalLight {
            glm::vec3 position{ 0 }, direction{ 0, 0, -1 }, color{ 0 };
            float range = 1, spotScale = 0, spotOffset = 0, outer = 0, distance = 0, normalBias = 0, depthBias = 0;
            bool spot = false, shadow = false;
        };

        void addView(GfxContext& r, const glm::mat4& view, const glm::mat4& proj, glm::ivec2 pos, int size,
            const glm::vec4& params, float splitFar) {
            GfxShadowView sv;
            sv.view = view; sv.proj = proj; sv.tile = glm::ivec3(pos, size); sv.params = params; sv.splitFar = splitFar;
            r.shadowViews.push_back(sv);
        }

        // Cascaded shadow map: split the camera frustum, wrap each slice in a bounding sphere (so the
        // size doesn't change when the camera turns), and snap the ortho box to whole texels (so edges don't shimmer).
        int buildCascades(GfxContext& r, const Conv& c, Atlas& atlas, const GfxDirectionalLight& L,
            const glm::vec3& dir, int& count) {
            const GfxSettings& s = r.settings;
            const GfxView& v = r.forwardView;
            const int   tile = s.shadowTile;
            const float zn = r.nearPlane, zf = std::min(L.shadowDistance, r.farPlane);
            const glm::mat4 invView = glm::inverse(v.view);
            const float tanX = 1.0f / v.projection[0][0], tanY = 1.0f / v.projection[1][1];
            const glm::vec3 up = pickUp(dir);
            const glm::mat4 rot = makeLookAt(c, glm::vec3(0.0f), dir, up);
            const glm::mat4 rotInv = glm::inverse(rot);

            const int first = int(r.shadowViews.size());
            float prev = zn;
            count = 0;
            for (int i = 0; i < int(kGfxMaxCascades); ++i) {
                glm::ivec2 pos;
                if (r.shadowViews.size() >= kGfxMaxShadowViews || !atlas.alloc(tile, pos)) break;

                const float t = float(i + 1) / float(kGfxMaxCascades);
                const float split = glm::mix(zn + (zf - zn) * t, zn * std::pow(zf / zn, t), s.cascadeLambda);

                glm::vec3 corners[8];
                glm::vec3 centre(0.0f);
                int k = 0;
                for (float d : { prev, split })
                    for (float sx : { -1.0f, 1.0f })
                        for (float sy : { -1.0f, 1.0f }) {
                            corners[k] = glm::vec3(invView * glm::vec4(sx * tanX * d, sy * tanY * d, r.viewForward * d, 1.0f));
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

                const float back = radius + s.shadowCasterRange;   // casters between the slice and the sun still shadow it
                addView(r, makeLookAt(c, snapped - dir * back, snapped, up), makeOrtho(c, radius, back + radius),
                    pos, tile, glm::vec4(texel, 0.0f, L.shadowNormalBias, L.shadowDepthBias), split);
                prev = split;
                ++count;
            }
            return count > 0 ? first : -1;
        }

        int buildSpot(GfxContext& r, const Conv& c, Atlas& atlas, const LocalLight& l) {
            glm::ivec2 pos;
            if (r.shadowViews.size() >= kGfxMaxShadowViews || !atlas.alloc(r.settings.shadowTile, pos)) return -1;
            const float fov = std::min(2.0f * l.outer + 0.05f, glm::radians(170.0f));
            const int first = int(r.shadowViews.size());
            addView(r, makeLookAt(c, l.position, l.position + l.direction, pickUp(l.direction)),
                makePerspective(c, fov, std::max(0.05f, l.range * 0.005f), l.range), pos, r.settings.shadowTile,
                glm::vec4(2.0f * std::tan(fov * 0.5f) / float(r.settings.shadowTile), 1.0f, l.normalBias, l.depthBias), 0.0f);
            return first;
        }

        // Six faces in the order lights.sh expects: +X -X +Y -Y +Z -Z. Slightly over 90 degrees so the
        // PCF kernel has texels to read across face edges.
        int buildPoint(GfxContext& r, const Conv& c, Atlas& atlas, const LocalLight& l) {
            const int tile = std::max<int>(kAtlasCell, r.settings.shadowTile / 2);
            if (r.shadowViews.size() + 6 > kGfxMaxShadowViews) return -1;
            glm::ivec2 pos[6];
            for (int f = 0; f < 6; ++f)
                if (!atlas.alloc(tile, pos[f])) return -1;   // (leaks the cells already taken this frame; harmless)
            static const glm::vec3 dirs[6] = { {1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1} };
            static const glm::vec3 ups[6] = { {0,1,0}, {0,1,0},  {0,0,1}, {0,0,1},  {0,1,0}, {0,1,0} };
            const float fov = glm::radians(92.0f);
            const glm::mat4 proj = makePerspective(c, fov, std::max(0.05f, l.range * 0.005f), l.range);
            const int first = int(r.shadowViews.size());
            for (int f = 0; f < 6; ++f)
                addView(r, makeLookAt(c, l.position, l.position + dirs[f], ups[f]), proj, pos[f], tile,
                    glm::vec4(2.0f * std::tan(fov * 0.5f) / float(tile), 1.0f, l.normalBias, l.depthBias), 0.0f);
            return first;
        }

        // Bins the lights into the cluster grid. A cluster is one screen tile times one slice of view
        // depth, with slices spaced logarithmically so near clusters stay small.
        void buildClusters(GfxContext& r, const std::vector<LocalLight>& locals, uint32_t firstIndex) {
            const GfxView& v = r.forwardView;
            const int X = kGfxClusterX, Y = kGfxClusterY, Z = kGfxClusterZ;
            const uint32_t total = uint32_t(X * Y * Z);
            const float n = r.nearPlane, f = r.farPlane;
            const float scale = float(Z) / std::log2(f / n), bias = -std::log2(n) * scale;
            auto slice = [&](float d) { return std::clamp(int(std::floor(std::log2(std::max(d, n)) * scale + bias)), 0, Z - 1); };
            const float P00 = v.projection[0][0], P11 = v.projection[1][1];

            struct Range { int x0, x1, y0, y1, z0, z1; };
            std::vector<Range> ranges(locals.size());
            std::vector<uint32_t> counts(total, 0);
            auto forEach = [&](const Range& g, auto&& fn) {
                for (int z = g.z0; z <= g.z1; ++z)
                    for (int y = g.y0; y <= g.y1; ++y)
                        for (int x = g.x0; x <= g.x1; ++x) fn(uint32_t((z * Y + y) * X + x));
                };

            for (size_t i = 0; i < locals.size(); ++i) {
                const LocalLight& l = locals[i];
                const glm::vec4 c = v.view * glm::vec4(l.position, 1.0f);
                const float d = r.viewForward * c.z, rad = l.range;
                const float dn = std::max(d - rad, n), df = std::max(d + rad, n);   // nearest / farthest depth the sphere reaches
                Range& g = ranges[i];
                g.z0 = slice(dn); g.z1 = slice(df);
                // A sphere's screen extent in x is widest at its nearest depth if it reaches the left of
                // the axis, and so on. This is a conservative box, never too small.
                auto span = [&](float lo, float hi, float P, int cells, int& a, int& b) {
                    const float ndcLo = P * lo / (lo < 0.0f ? dn : df);
                    const float ndcHi = P * hi / (hi > 0.0f ? dn : df);
                    a = std::clamp(int(std::floor((ndcLo * 0.5f + 0.5f) * float(cells))), 0, cells - 1);
                    b = std::clamp(int(std::floor((ndcHi * 0.5f + 0.5f) * float(cells))), 0, cells - 1);
                    };
                span(c.x - rad, c.x + rad, P00, X, g.x0, g.x1);
                span(c.y - rad, c.y + rad, P11, Y, g.y0, g.y1);
                forEach(g, [&](uint32_t id) { if (counts[id] < kGfxMaxLightsPerCluster) ++counts[id]; });
            }

            // Counting sort: offsets, then fill. Lights arrive nearest-first, so a full cluster drops the farthest.
            const uint32_t capacity = kGfxClusterIndexW * kGfxClusterIndexH;
            std::vector<uint32_t> offset(total), cursor(total, 0);
            uint32_t sum = 0;
            for (uint32_t id = 0; id < total; ++id) { offset[id] = sum; sum += counts[id]; }
            const uint32_t used = std::min(sum, capacity);
            const uint32_t rows = std::max(1u, (used + kGfxClusterIndexW - 1) / kGfxClusterIndexW);
            std::vector<float> indices(size_t(rows) * kGfxClusterIndexW, 0.0f);
            for (size_t i = 0; i < locals.size(); ++i)
                forEach(ranges[i], [&](uint32_t id) {
                if (cursor[id] < counts[id] && offset[id] + cursor[id] < capacity)
                    indices[offset[id] + cursor[id]++] = float(firstIndex + uint32_t(i));
                    });

            std::vector<glm::vec2> grid(total);
            for (uint32_t id = 0; id < total; ++id)
                grid[id] = glm::vec2(float(offset[id]), offset[id] + counts[id] <= capacity ? float(counts[id]) : 0.0f);

            bgfx::updateTexture2D(r.clusterGridTex, 0, 0, 0, 0, uint16_t(X * Y), uint16_t(Z),
                bgfx::copy(grid.data(), uint32_t(grid.size() * sizeof(glm::vec2))));
            bgfx::updateTexture2D(r.clusterIndexTex, 0, 0, 0, 0, uint16_t(kGfxClusterIndexW), uint16_t(rows),
                bgfx::copy(indices.data(), uint32_t(indices.size() * sizeof(float))));

            r.frame.clusterDim = glm::vec4(float(X), float(Y), float(Z), 0.0f);
            r.frame.clusterSlice = glm::vec4(scale, bias, n, f);
        }
    }

    void gfxPrepareLights(GfxContext& r, entt::registry& reg) {
        const GfxView& v = r.forwardView;
        const GfxSettings& s = r.settings;
        const bgfx::Caps* caps = bgfx::getCaps();
        Conv conv{ false, caps->homogeneousDepth };

        // Recover what the projection says: which way "forward" points in view space and the depth range.
        const glm::mat4 invProj = glm::inverse(v.projection);
        auto unproject = [&](float zNdc) { glm::vec4 p = invProj * glm::vec4(0, 0, zNdc, 1); return p / p.w; };
        const glm::vec4 nearP = unproject(conv.homogeneous ? -1.0f : 0.0f), farP = unproject(1.0f);
        r.viewForward = farP.z >= 0.0f ? 1.0f : -1.0f;
        r.nearPlane = std::max(std::abs(nearP.z), 0.01f);
        r.farPlane = std::abs(farP.z);
        conv.leftHanded = r.viewForward > 0.0f;

        r.shadowViews.clear();
        Atlas atlas;
        atlas.cells = s.shadowAtlasSize / kAtlasCell;
        atlas.used.assign(size_t(atlas.cells) * atlas.cells, 0);
        const bool shadowsOn = s.shadows && bgfx::isValid(r.shadowAtlas);

        std::vector<glm::vec4> texels;   // 4 per light: position/range, color/type, direction/spotScale, spotOffset/shadow info
        auto push = [&](const glm::vec3& pos, float range, const glm::vec3& color, float type, const glm::vec3& dir,
            float spotScale, float spotOffset, int firstShadow, int shadowCount) {
                texels.emplace_back(pos, range);
                texels.emplace_back(color, type);
                texels.emplace_back(dir, spotScale);
                texels.emplace_back(spotOffset, float(firstShadow), float(shadowCount), 0.0f);
            };

        // ---- directional lights (unbounded: they never enter the clusters)
        uint32_t nDir = 0;
        for (auto&& [e, light, global] : reg.view<GfxDirectionalLight, Transform::GlobalMatrix>().each()) {
            if (nDir >= kGfxMaxDirectional) break;
            const glm::mat4 m = global;
            const glm::vec3 dir = glm::normalize(glm::vec3(m * glm::vec4(0, 0, -1, 0)));
            int first = -1, count = 0;
            if (shadowsOn && light.castShadows) first = buildCascades(r, conv, atlas, light, dir, count);
            push(glm::vec3(0.0f), 0.0f, light.color * light.illuminance, 0.0f, dir, 0.0f, 0.0f, first, count);
            ++nDir;
        }

        // ---- local lights: frustum-cull, then keep the nearest ones if there are too many
        const GfxFrustum fr = gfxFrustum(v.projection * v.view, conv.homogeneous);
        std::vector<LocalLight> locals;
        for (auto&& [e, light, global] : reg.view<GfxPointLight, Transform::GlobalMatrix>().each()) {
            const glm::mat4 m = global;
            LocalLight l;
            l.position = glm::vec3(m[3]); l.range = light.range;
            if (!gfxSphereVisible(fr, l.position, l.range)) continue;
            l.color = light.color * light.intensity;
            l.shadow = light.castShadows; l.normalBias = light.shadowNormalBias; l.depthBias = light.shadowDepthBias;
            l.distance = glm::distance(l.position, v.eye);
            locals.push_back(l);
        }
        for (auto&& [e, light, global] : reg.view<GfxSpotLight, Transform::GlobalMatrix>().each()) {
            const glm::mat4 m = global;
            LocalLight l;
            l.position = glm::vec3(m[3]); l.range = light.range;
            if (!gfxSphereVisible(fr, l.position, l.range)) continue;
            l.spot = true;
            l.direction = glm::normalize(glm::vec3(m * glm::vec4(0, 0, -1, 0)));
            const float cosOuter = std::cos(light.outerAngle), cosInner = std::cos(light.innerAngle);
            l.spotScale = 1.0f / std::max(cosInner - cosOuter, 1e-4f);
            l.spotOffset = -cosOuter * l.spotScale;
            l.outer = light.outerAngle;
            l.color = light.color * light.intensity;
            l.shadow = light.castShadows; l.normalBias = light.shadowNormalBias; l.depthBias = light.shadowDepthBias;
            l.distance = glm::distance(l.position, v.eye);
            locals.push_back(l);
        }
        std::sort(locals.begin(), locals.end(), [](const LocalLight& a, const LocalLight& b) { return a.distance < b.distance; });
        if (locals.size() > kGfxMaxLights - nDir) locals.resize(kGfxMaxLights - nDir);

        for (const LocalLight& l : locals) {   // nearest lights get shadow tiles first
            int first = -1, count = 0;
            if (shadowsOn && l.shadow) {
                first = l.spot ? buildSpot(r, conv, atlas, l) : buildPoint(r, conv, atlas, l);
                count = first < 0 ? 0 : (l.spot ? 1 : 6);
            }
            push(l.position, l.range, l.color, l.spot ? 2.0f : 1.0f, l.direction, l.spotScale, l.spotOffset, first, count);
        }

        // ---- upload
        const uint32_t lightCount = uint32_t(texels.size() / 4);
        if (lightCount)
            bgfx::updateTexture2D(r.lightDataTex, 0, 0, 0, 0, 4, uint16_t(lightCount),
                bgfx::copy(texels.data(), uint32_t(texels.size() * sizeof(glm::vec4))));

        // A shadow view is 7 texels: four matrix rows, atlas rect, params, split. Rows rather than a mat4
        // so the shader needs only dot products. GL's [-1,1] depth is remapped to [0,1] here, and the
        // atlas rect absorbs the texture-origin flip, so lights.sh has no per-API branches.
        if (!r.shadowViews.empty()) {
            std::vector<glm::vec4> sv;
            const float inv = 1.0f / float(s.shadowAtlasSize);
            for (const GfxShadowView& w : r.shadowViews) {
                const glm::mat4 vp = w.proj * w.view;
                auto row = [&](int i) { return glm::vec4(vp[0][i], vp[1][i], vp[2][i], vp[3][i]); };
                glm::vec4 r2 = row(2);
                if (conv.homogeneous) r2 = 0.5f * (r2 + row(3));
                float u0 = float(w.tile.x) * inv, v0 = float(w.tile.y) * inv, su = float(w.tile.z) * inv, sv_ = su;
                if (caps->originBottomLeft) { v0 = 1.0f - v0; sv_ = -sv_; }
                sv.push_back(row(0)); sv.push_back(row(1)); sv.push_back(r2); sv.push_back(row(3));
                sv.emplace_back(u0, v0, su, sv_);
                sv.push_back(w.params);
                sv.emplace_back(w.splitFar, 0.0f, 0.0f, 0.0f);
            }
            bgfx::updateTexture2D(r.shadowViewTex, 0, 0, 0, 0, 7, uint16_t(r.shadowViews.size()),
                bgfx::copy(sv.data(), uint32_t(sv.size() * sizeof(glm::vec4))));
        }

        buildClusters(r, locals, nDir);

        r.frame.camPos = glm::vec4(v.eye, r.viewForward);
        r.frame.lightParams = glm::vec4(float(nDir), shadowsOn ? 1.0f : 0.0f, (1.0f / float(s.shadowAtlasSize)), float(kGfxClusterIndexW));
        r.frame.envParams = glm::vec4(s.envIntensity, float(kGfxPrefilterMips - 1), 0.0f, 0.0f);
    }
}