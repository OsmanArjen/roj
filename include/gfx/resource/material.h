#pragma once
#include <entt/entity/entity.hpp>
#include <limits>
#include <glm/glm.hpp>
namespace roj {
    enum class GfxAlphaMode : uint8_t { Opaque, Mask, Blend };
    struct GfxPbrMaterial {
        glm::vec4 baseColor = glm::vec4(1.0f);
        glm::vec3 emissiveFactor = glm::vec3(0.0f);

        float metallicFactor = 1.0f;
        float roughnessFactor = 1.0f;

        entt::entity albedo = entt::null;
        entt::entity normal = entt::null;
        entt::entity metallicRoughness = entt::null;
        entt::entity emissive = entt::null;
        entt::entity occlusion = entt::null;

        float normalScale = 1.0f;
        float occlusionStrength = 1.0f;

        GfxAlphaMode alphaMode = GfxAlphaMode::Opaque;
        float alphaCutoff = 0.5f;
        bool  doubleSided = false;

        // KHR_materials_clearcoat. The material is a clearcoat material when clearcoatFactor > 0.
        float clearcoatFactor = 0.0f;
        float clearcoatRoughnessFactor = 0.0f;
        float clearcoatNormalScale = 1.0f;
        entt::entity clearcoat = entt::null;            // texture, r channel
        entt::entity clearcoatRoughness = entt::null;   // texture, g channel
        entt::entity clearcoatNormal = entt::null;      // tangent-space normal map

        // KHR_materials_transmission. The material is transmissive when transmissionFactor > 0.
        float transmissionFactor = 0.0f;
        entt::entity transmission = entt::null;         // texture, r channel

        // KHR_materials_volume. thickness is in the mesh's local space (the renderer applies the model scale).
        float thicknessFactor = 0.0f;
        entt::entity thickness = entt::null;            // texture, g channel
        float attenuationDistance = std::numeric_limits<float>::infinity();
        glm::vec3 attenuationColor = glm::vec3(1.0f);

        // KHR_materials_ior. Only the refraction of transmissive materials uses it.
        float ior = 1.5f;
    };
}