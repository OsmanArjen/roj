#pragma once
#include <glm/glm.hpp>

namespace roj {
    // Lights are components that sit next to a Transform::GlobalMatrix. As in glTF's
    // KHR_lights_punctual a light shines along its local -Z, so you aim one by rotating its node.
    // Units are photometric (lux for the sun, candela for the others); with auto exposure the
    // absolute scale only matters relative to the other lights and the environment.
    // Bias values are in shadow texels, so they stay right when the map resolution changes.

    struct GfxDirectionalLight {
        glm::vec3 color{ 1.0f };
        float illuminance = 3.14159265f;   // pi lux ~ a white surface facing the light has radiance 1
        bool  castShadows = true;
        float shadowDistance = 80.0f;      // cascades cover [camera near, this]
        float shadowNormalBias = 1.5f;
        float shadowDepthBias = 1.0f;
    };

    struct GfxPointLight {
        glm::vec3 color{ 1.0f };
        float intensity = 100.0f;          // candela
        float range = 10.0f;               // influence radius: lighting reaches exactly zero here
        bool  castShadows = false;         // 6 depth renders: opt in per light
        float shadowNormalBias = 1.5f;
        float shadowDepthBias = 1.5f;
    };

    struct GfxSpotLight {
        glm::vec3 color{ 1.0f };
        float intensity = 200.0f;          // candela
        float range = 15.0f;
        float innerAngle = 0.35f;          // radians, full intensity inside
        float outerAngle = 0.6f;           // radians, zero outside
        bool  castShadows = false;
        float shadowNormalBias = 1.5f;
        float shadowDepthBias = 1.5f;
    };
}