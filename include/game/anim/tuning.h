#pragma once

// Animation tuning as data. The defaults are the player's; other characters can change their copy.

namespace game::anim {

    struct LocomotionTuning {
        bool blendWalkDirections = false;  // false: one walk clip at a time
        float directionHysteresis = 0.2f;  // extra sideways movement needed to leave forward/back
        // Movement (m/s). Separate start and stop speeds prevent flickering.
        float moveStartSpeed = 0.5f;
        float moveStopSpeed = 0.3f;

        // Walk clips play at 1x when the body moves at fullSpeed * walkClipSpeedScale. Raise it if
        // the feet move too fast for the ground, lower it if they move too slowly.
        float walkClipSpeedScale = 0.5f;
        float minWalkRate = 0.6f;
        float maxWalkRate = 1.5f;
        // A walk clip whose share of the direction blend is below this stays out. Under 0.5.
        float walkBlendDeadzone = 0.15f;

        // Sprint. sprintSpeedScale must match the movement code's sprint multiplier.
        float sprintSpeedScale = 1.0f;
        float sprintClipRate = 1.0f;     // rate at full sprint speed; tune to stop foot sliding
        float minSprintClipFactor = 0.6f;
        float maxSprintClipFactor = 1.2f;

        // Jumping and falling.
        float jumpRequestTime = 0.15f;   // a key press may take this long to lift the body
        float takeoffSpeed = 1.0f;       // upward m/s that confirms a requested jump
        float jumpGraceTime = 0.1f;      // physics may still report contact right after take-off
        float airborneDelay = 0.15f;     // without a jump, contact must be lost this long

        // Landing.
        // MEASURE THIS: the time in the landing clip (clip seconds, at 1x) where the feet first
        // touch the ground. In Blender: that frame, counted from the clip start, divided by fps.
        float landContactTime = 0.2f;
        float landPlaySpeed = 2.0f;
        float landMaxLead = 0.25f;       // most the clip may start before touchdown (s)
        float landAbortMargin = 0.1f;    // prediction may exceed the lead by this before giving up
        float landImpactTime = 0.12f;    // after touchdown, before moving may cancel it
        float minLandImpactSpeed = 3.0f; // softer touchdowns skip the landing clip
    };

    // Per 60 FPS frame, a weight fading out is multiplied by the rate and a weight fading in is
    // divided by it. Each in (0, 1); lower = quicker. Picked by what is being faded to.
    struct BlendRates {
        float sprint = 0.9f;         // into sprint, and sprint back to walking
        float sprintFiring = 0.65f;  // sprint pose fade while firing
        float idle = 0.85f;
        float walk = 0.75f;          // quick, so the legs start with the body
        float falling = 0.85f;
        float land = 0.65f;          // quick, so the impact is visible
    };

    struct AnimatorTuning {
        LocomotionTuning locomotion;
        BlendRates blend;
    };

}  // namespace game::anim