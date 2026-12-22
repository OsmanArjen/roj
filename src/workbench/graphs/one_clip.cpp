#include <workbench/extend.h>

using namespace workbench;

// Only the first ticked clip.
static uint32_t oneClip(GraphBuild& build, Clips clips) {
    const auto speed = addPin(build, "speed", 1.0f);
    return roj::animBuilderAddClip(build.builder, clips[0].clip, speed, clips[0].loop);
}

static const TestGraph entry{ "One clip", &oneClip };
