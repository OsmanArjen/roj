#include <workbench/extend.h>

#include <gfx/renderer.h>

using namespace workbench;

// GfxView has colours as 0xRRGGBBAA, ImGui as 0xAABBGGRR.
static ImU32 swapBytes(ImU32 c) { return c >> 24 | (c >> 8 & 0xFF00u) | (c << 8 & 0xFF0000u) | c << 24; }

static bool section(const char* title) { return ImGui::CollapsingHeader(title, ImGuiTreeNodeFlags_DefaultOpen); }

static void draw(Workbench&, entt::registry& reg) {
    auto& s = reg.ctx().get<roj::GfxSettings>();
    auto& view = reg.ctx().get<roj::GfxView>();

    if (section("Tone mapping")) {
        propLabel("Curve");
        ImGui::Combo("##curve", &s.tonemap.tonemapper, "ACES\0Khronos PBR Neutral\0AgX\0");
        propCheck("Auto exposure", s.exposure.automatic);
        if (s.exposure.automatic) propSlider("Adapt speed", s.exposure.adaptSpeed, 0.1f, 10.0f, "%.1f");
        else propFloat("Exposure", s.tonemap.exposure, 0.01f, 0.0f, 100.0f);
        propSlider("Compensation", s.tonemap.exposureCompensation, -5.0f, 5.0f, "%.2f stops");
        propSlider("Contrast", s.tonemap.contrast, 0.5f, 2.0f, "%.2f");
        propSlider("Saturation", s.tonemap.saturation, 0.0f, 2.0f, "%.2f");
        propSlider("Vignette", s.tonemap.vignette, 0.0f, 1.0f, "%.2f");
    }
    if (section("Sky and environment")) {
        propCheck("Draw the sky", s.sky.enabled);
        propSlider("Intensity", s.sky.intensity, 0.0f, 4.0f, "%.2f");   // also lights the scene
        propSlider("Blur", s.sky.blurMip, 0.0f, float(roj::kGfxEnvMips - 1), "%.1f");
        if (!s.sky.enabled) {
            ImVec4 color = ImGui::ColorConvertU32ToFloat4(swapBytes(view.clearRgba));
            propLabel("Background");
            if (ImGui::ColorEdit3("##background", &color.x)) view.clearRgba = swapBytes(ImGui::ColorConvertFloat4ToU32(color));
        }
    }
    if (section("Shadows")) {
        propCheck("Shadows", s.lighting.shadows);
        propFloat("Caster range", s.lighting.shadowCasterRange, 1.0f, 1.0f, 1000.0f, "%.0f m");
        propSlider("Cascade split", s.lighting.cascadeLambda, 0.0f, 1.0f, "%.2f");
    }
    if (section("Ambient occlusion")) {
        propCheck("On", s.ssao.enabled);
        propSlider("Radius", s.ssao.radius, 0.05f, 3.0f, "%.2f m");
        propSlider("Intensity", s.ssao.intensity, 0.0f, 5.0f, "%.2f");
        propSlider("Bias", s.ssao.bias, 0.0f, 0.2f, "%.3f");
    }
    if (section("Bloom")) {
        ImGui::PushID("bloom");
        propCheck("On", s.bloom.enabled);
        propSlider("Threshold", s.bloom.threshold, 0.0f, 5.0f, "%.2f");
        propSlider("Knee", s.bloom.knee, 0.0f, 1.0f, "%.2f");
        propSlider("Intensity", s.bloom.intensity, 0.0f, 2.0f, "%.2f");
        propSlider("Radius", s.bloom.radius, 0.5f, 3.0f, "%.2f");
        ImGui::PopID();
    }
    propCheck("FXAA", s.present.fxaa);
}

static const Window entry{ "Render", &draw, Dock::Right };
