#include <workbench/extend.h>

#include <gfx/resource/material.h>

using namespace workbench;

// The material of this one entity: instantiateModel copies it, so nothing else changes.
static bool draw(SelectedEntity& at, roj::GfxPbrMaterial& m) {
    propLabel("Base color");
    bool changed = ImGui::ColorEdit4("##base", &m.baseColor.x, ImGuiColorEditFlags_Float);
    changed |= propColor("Emissive", m.emissiveFactor);
    changed |= propSlider("Metallic", m.metallicFactor, 0.0f, 1.0f, "%.2f");
    changed |= propSlider("Roughness", m.roughnessFactor, 0.0f, 1.0f, "%.2f");
    changed |= propSlider("Normal scale", m.normalScale, 0.0f, 3.0f, "%.2f");
    changed |= propSlider("Occlusion", m.occlusionStrength, 0.0f, 1.0f, "%.2f");

    int mode = int(m.alphaMode);
    propLabel("Alpha");
    if (ImGui::Combo("##alpha", &mode, "Opaque\0Mask\0Blend\0")) {
        m.alphaMode = roj::GfxAlphaMode(mode);
        changed = true;
    }
    if (m.alphaMode == roj::GfxAlphaMode::Mask) changed |= propSlider("Cutoff", m.alphaCutoff, 0.0f, 1.0f, "%.2f");
    changed |= propCheck("Double sided", m.doubleSided);

    entityLink(at.wb, at.reg, "albedo", m.albedo);
    entityLink(at.wb, at.reg, "normal", m.normal);
    entityLink(at.wb, at.reg, "metal/rough", m.metallicRoughness);
    entityLink(at.wb, at.reg, "emissive", m.emissive);
    entityLink(at.wb, at.reg, "occlusion", m.occlusion);
    return changed;
}

static const Section entry{ "Material", &draw };
