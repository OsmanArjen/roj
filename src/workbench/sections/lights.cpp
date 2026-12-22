#include <workbench/extend.h>

#include <gfx/light.h>

using namespace workbench;

template <typename Light>
static bool shadowBias(Light& l) {
    bool changed = propFloat("Normal bias", l.shadowNormalBias, 0.01f, 0.0f, 10.0f, "%.2f texels");
    changed |= propFloat("Depth bias", l.shadowDepthBias, 0.01f, 0.0f, 10.0f, "%.2f texels");
    return changed;
}

static bool drawDirectional(SelectedEntity&, roj::GfxDirectionalLight& l) {
    bool changed = propColor("Color", l.color);
    changed |= propFloat("Illuminance", l.illuminance, 0.05f, 0.0f, 1.0e5f, "%.2f lux");
    changed |= propCheck("Shadows", l.castShadows);
    changed |= propFloat("Shadow distance", l.shadowDistance, 0.5f, 1.0f, 1000.0f, "%.0f m");
    changed |= shadowBias(l);
    return changed;
}

static bool drawPoint(SelectedEntity&, roj::GfxPointLight& l) {
    bool changed = propColor("Color", l.color);
    changed |= propFloat("Intensity", l.intensity, 0.1f, 0.0f, 1.0e5f, "%.2f cd");
    changed |= propFloat("Range", l.range, 0.05f, 0.01f, 1000.0f, "%.2f m");
    changed |= propCheck("Shadows", l.castShadows);
    changed |= shadowBias(l);
    return changed;
}

static bool drawSpot(SelectedEntity&, roj::GfxSpotLight& l) {
    bool changed = propColor("Color", l.color);
    changed |= propFloat("Intensity", l.intensity, 0.5f, 0.0f, 1.0e5f, "%.1f cd");
    changed |= propFloat("Range", l.range, 0.05f, 0.01f, 1000.0f, "%.2f m");
    changed |= propAngle("Inner angle", l.innerAngle, 0.0f, glm::degrees(l.outerAngle));
    changed |= propAngle("Outer angle", l.outerAngle, glm::degrees(l.innerAngle), 89.0f);
    changed |= propCheck("Shadows", l.castShadows);
    changed |= shadowBias(l);
    return changed;
}

static constexpr ImU32 kYellow = IM_COL32(200, 170, 50, 255);
static const Section directional{ "Directional light", &drawDirectional, { "SUN", kYellow } };
static const Section point{ "Point light", &drawPoint, { "LIGHT", kYellow } };
static const Section spot{ "Spot light", &drawSpot, { "SPOT", kYellow } };
