#include <workbench/viewport.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <vector>

#include <entt/entity/registry.hpp>

#include <animation/animation.h>
#include <entity/transform.h>
#include <gfx/resource/mesh.h>
#include <workbench/scene.h>

namespace workbench {

    namespace {

        // Where an attribute starts in a vertex. The importer and shapes.h only write floats; a mesh with
        // anything else can't be picked.
        struct Layout { uint32_t stride = 0; std::optional<uint32_t> position, joints, weights; };

        Layout layoutOf(const roj::GfxMeshData& mesh) {
            Layout out;
            for (const roj::GfxVertexAttribute& a : mesh.layout) {
                if (a.format != roj::GfxVertexFormat::Float) return {};
                if (a.type == roj::GfxVertexSemantic::Position && a.component == 3) out.position = out.stride;
                if (a.type == roj::GfxVertexSemantic::Indices && a.component == 4) out.joints = out.stride;
                if (a.type == roj::GfxVertexSemantic::Weight && a.component == 4) out.weights = out.stride;
                out.stride += uint32_t(sizeof(float)) * a.component;
            }
            return out;
        }

        template <typename T>
        T fetch(const roj::GfxMeshData& mesh, std::size_t at) {
            T out;
            std::memcpy(&out, mesh.vertices.data() + at, sizeof(T));
            return out;
        }

        // Every vertex in the world, as it is drawn right now: the same sum the skinned vertex shader does.
        std::vector<glm::vec3> worldPositions(const entt::registry& reg, entt::entity e, const roj::GfxMeshData& mesh) {
            const Layout layout = layoutOf(mesh);
            if (!layout.position || layout.stride == 0) return {};
            const glm::mat4 world = reg.get<roj::Transform::GlobalMatrix>(e);
            const auto* skin = reg.try_get<roj::SkinPalette>(e);

            std::vector<glm::vec3> out(mesh.vertices.size() / layout.stride);
            for (std::size_t i = 0; i < out.size(); ++i) {
                const std::size_t at = i * layout.stride;
                const glm::vec4 local(fetch<glm::vec3>(mesh, at + *layout.position), 1.0f);
                glm::vec4 posed = local;
                if (skin && layout.joints && layout.weights) {
                    const glm::vec4 joints = fetch<glm::vec4>(mesh, at + *layout.joints);
                    const glm::vec4 weights = fetch<glm::vec4>(mesh, at + *layout.weights);
                    posed = glm::vec4(0.0f);
                    for (int k = 0; k < 4; ++k) {
                        const std::size_t joint = std::size_t(joints[k]);
                        if (weights[k] > 0.0f && joint < skin->matrices.size())
                            posed += skin->matrices[joint] * local * weights[k];
                    }
                }
                out[i] = glm::vec3(world * glm::vec4(glm::vec3(posed), 1.0f));
            }
            return out;
        }

        // Moeller-Trumbore, both sides. Distance along the ray, or infinity.
        float hitTriangle(const Ray& ray, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
            constexpr float kMiss = std::numeric_limits<float>::infinity();
            const glm::vec3 ab = b - a, ac = c - a;
            const glm::vec3 p = glm::cross(ray.dir, ac);
            const float det = glm::dot(ab, p);
            if (std::abs(det) < 1e-12f) return kMiss;
            const glm::vec3 s = ray.origin - a;
            const float u = glm::dot(s, p) / det;
            const glm::vec3 q = glm::cross(s, ab);
            const float v = glm::dot(ray.dir, q) / det;
            if (u < 0.0f || v < 0.0f || u + v > 1.0f) return kMiss;
            const float t = glm::dot(ac, q) / det;
            return t > 0.0f ? t : kMiss;
        }

        // False if the ray passes the mesh's bounding sphere. Skinned meshes leave theirs, so they always pass.
        bool mayHit(const entt::registry& reg, entt::entity e, entt::entity meshEntity, const Ray& ray) {
            const auto* bounds = reg.try_get<roj::GfxBounds>(meshEntity);
            if (!bounds || reg.all_of<roj::SkinPalette>(e)) return true;
            const glm::mat4 world = reg.get<roj::Transform::GlobalMatrix>(e);
            const glm::vec3 center = world * glm::vec4(bounds->center, 1.0f);
            const float scale = std::max({ glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])) });
            const glm::vec3 toCenter = center - ray.origin;
            const glm::vec3 nearest = toCenter - ray.dir * std::max(glm::dot(toCenter, ray.dir), 0.0f);
            return glm::length(nearest) <= bounds->radius * scale;
        }

    }  // namespace

    entt::entity pickMesh(entt::registry& reg, const Ray& ray) {
        entt::entity nearest = entt::null;
        float distance = std::numeric_limits<float>::infinity();

        reg.view<const roj::GfxMeshInstance, const roj::Transform::GlobalMatrix>().each(
            [&](entt::entity e, const roj::GfxMeshInstance& instance, const roj::Transform::GlobalMatrix&) {
                const auto* mesh = reg.try_get<roj::GfxMeshData>(instance.id);
                if (!mesh || !mayHit(reg, e, instance.id, ray)) return;

                const std::vector<glm::vec3> points = worldPositions(reg, e, *mesh);
                for (std::size_t i = 0; i + 2 < mesh->indices.size(); i += 3) {
                    const uint32_t a = mesh->indices[i], b = mesh->indices[i + 1], c = mesh->indices[i + 2];
                    if (std::max({ a, b, c }) >= points.size()) continue;
                    const float t = hitTriangle(ray, points[a], points[b], points[c]);
                    if (t < distance) { distance = t; nearest = e; }
                }
            });
        return nearest;
    }

    bool worldBounds(entt::registry& reg, entt::entity root, glm::vec3& lo, glm::vec3& hi) {
        lo = glm::vec3(std::numeric_limits<float>::max());
        hi = -lo;

        for (const entt::entity e : withChildren(reg, root)) {
            const auto* instance = reg.try_get<roj::GfxMeshInstance>(e);
            const auto* mesh = instance ? reg.try_get<roj::GfxMeshData>(instance->id) : nullptr;
            if (!mesh) continue;
            for (const glm::vec3& p : worldPositions(reg, e, *mesh)) {
                lo = glm::min(lo, p);
                hi = glm::max(hi, p);
            }
        }
        return lo.x <= hi.x;
    }

}  // namespace workbench
