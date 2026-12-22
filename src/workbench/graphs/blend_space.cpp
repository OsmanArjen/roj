#include <workbench/extend.h>

using namespace workbench;

// All ticked clips in one blend space. Where each one sits is set by dragging it in the window (ClipChoice::point).
static uint32_t blendSpace(GraphBuild& build, Clips clips) {
    const auto speed = addPin(build, "speed", 1.0f);
    const auto point = addPin(build, "point", clips[0].point);

    std::vector<roj::AnimationGraph::Builder::Input> inputs;
    for (const ClipChoice& c : clips)
        inputs.push_back({ roj::animBuilderAddClip(build.builder, c.clip, speed, c.loop), c.point });
    return roj::animBuilderAddBlend(build.builder, point, inputs);
}

static const TestGraph entry{ "Blend space", &blendSpace, -1 };   // -1: the first in the list, so what a model starts with
