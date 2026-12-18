#pragma once
#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>

#include <app/input.h>
#include <entity/camera.h>

namespace roj {
    // =========================================================================
    // third-person camera                      >>> FILE: roj/third_person_camera.h
    // =========================================================================
    //
    // A sibling of FlyController: it drives the same Camera (position / yaw /
    // pitch), so cameraViewMatrix(), cameraProjMatrix() and cameraRotation()
    // work unchanged. Same conventions as camera.h (left-handed, +Z forward,
    // yaw > 0 turns right, pitch > 0 looks up).
    //
    // Per frame, in this order:
    //   1. move the character (see thirdPersonMoveDirection / thirdPersonFacingYaw)
    //   2. set tc->aiming (the game decides when: key press, key held, ...)
    //   3. thirdPersonUpdate(&tps, &camera, characterPos, input, dt)
    //   4. build view / projection from the camera as usual
    // Updating the camera BEFORE the character moves makes it trail one frame.
    //
    // Aiming
    // ------
    // tc->aiming is only the *target*. The camera never jumps: it keeps a
    // linear progress value that moves toward 0 or 1 over aimInTime /
    // aimOutTime and runs it through smoothstep to get tc->aimWeight. Every
    // aim-dependent quantity (distance, shoulder, pivot height, look speed,
    // follow tightness, FOV) is a plain blend by that one weight, so
    //   - the transition eases in and out,
    //   - flipping `aiming` mid-transition reverses from wherever it is,
    //   - gameplay code can use aimWeight for crosshair alpha, move speed, etc.
    // The FOV is blended too: thirdPersonUpdate writes camera->fovY, so
    // cameraProjMatrix() picks it up with no extra wiring.

    // Optional world query so the camera doesn't sit inside walls. Cast a ray
    // from `from` (the pivot) toward `to` (the wanted camera position) and
    // return the distance from `from` to the first obstruction, or any value
    // >= |to - from| when the way is clear.
    using CameraProbeFn = float (*)(void* user, const glm::vec3& from, const glm::vec3& to);

    struct ThirdPersonController {
        // --- framing -------------------------------------------------------
        float pivotHeight = 1.6f;   // pivot above the target's origin (assumes origin at the feet)
        float shoulderOffset = 0.5f;   // > 0 puts the character on the left of the screen (over-the-right-shoulder)
        float distance = 4.0f;   // desired distance behind the pivot
        float minDistance = 1.0f;
        float maxDistance = 10.0f;
        float zoomStep = 1.15f;  // distance multiplier per wheel notch

        // --- aim framing (fully blended in when aimWeight == 1) -------------
        float aimDistance = 2.2f;         // never farther than the normal distance
        float aimShoulderOffset = 0.75f; // keep the same sign as shoulderOffset, or the camera swaps shoulders
        float aimPivotHeight = 1.65f;
        float aimLookScale = 0.6f;        // look-speed multiplier while aiming (finer control)
        float aimFovScale = 0.85f;        // camera->fovY multiplier while aiming (1 = leave the FOV alone)
        float aimFollowSharpness = 25.0f; // pivot follows the character tighter, so the crosshair doesn't drift
        float aimInTime = 0.22f;          // seconds to go from hip to aim
        float aimOutTime = 0.30f;         // seconds to go back

        // --- look ----------------------------------------------------------
        float lookSpeed = 0.12f;  // degrees per pixel of mouse travel
        float minPitch = -70.0f;  // looking down (camera above the character)
        float maxPitch = 35.0f;  // looking up (camera drops below the pivot)

        // --- smoothing (1/seconds; larger = tighter, <= 0 = rigid) ---------
        float followSharpness = 12.0f;  // pivot chasing the character
        float zoomSharpness = 10.0f;  // wheel zoom
        float recoverSharpness = 4.0f;   // easing back out after a collision pull-in

        // --- collision -----------------------------------------------------
        float groundClearance = 0.25f;  // camera stays this far above the target's origin height
        CameraProbeFn probe = nullptr;
        void* probeUser = nullptr;
        float probeMargin = 0.25f;  // stay this far in front of a hit

        // --- input (written by the game) -----------------------------------
        bool aiming = false;      // the target state; the camera eases toward it

        // --- state (written by thirdPersonUpdate) --------------------------
        glm::vec3 smoothPivot{ 0.0f };
        glm::vec3 pivot{ 0.0f };     // world-space pivot used for this frame's camera
        float zoomDistance = 4.0f;   // wheel zoom, smoothed
        float baseFovY = 60.0f;      // hip FOV (degrees); picked up from the camera, see thirdPersonUpdate
        float appliedFovY = 0.0f;    // the fovY this controller last wrote to the camera
        float limitRatio = 1.0f;     // fraction of the framed distance the world allows (1 = clear)
        float aimProgress = 0.0f;    // 0..1, linear in time
        float aimWeight = 0.0f;      // 0..1, eased; use this for everything aim-related
        bool snapped = false;
    };

    // Jump the follow state to `targetPos` with no easing (spawn, teleport,
    // scene change). thirdPersonUpdate calls this itself on the first frame.
    inline void thirdPersonSnap(ThirdPersonController* tc, const glm::vec3& targetPos) {
        tc->smoothPivot = targetPos;
        tc->zoomDistance = glm::clamp(tc->distance, tc->minDistance, tc->maxDistance);
        tc->limitRatio = 1.0f;
        tc->aimProgress = tc->aiming ? 1.0f : 0.0f;
        tc->aimWeight = tc->aimProgress;
        tc->snapped = true;
    }

    // Frame-rate independent exponential smoothing factor.
    inline float cameraDampFactor(float sharpness, float dt) {
        return sharpness > 0.0f ? 1.0f - std::exp(-sharpness * dt) : 1.0f;
    }

    // Ease-in/ease-out curve on [0, 1].
    inline float cameraSmoothStep(float t) {
        t = glm::clamp(t, 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }

    // Yaw-only basis: movement stays on the ground plane however far the
    // camera is pitched.
    inline glm::vec3 cameraPlanarForward(const Camera& c) {
        const float y = glm::radians(c.yaw);
        return { std::sin(y), 0.0f, std::cos(y) };
    }
    inline glm::vec3 cameraPlanarRight(const Camera& c) {
        const float y = glm::radians(c.yaw);
        return { std::cos(y), 0.0f, -std::sin(y) };
    }

    inline void thirdPersonUpdate(ThirdPersonController* tc, Camera& cam,
        const glm::vec3& targetPos, const InputState& in, float dt) {
        if (!tc->snapped)
            thirdPersonSnap(tc, targetPos);

        // Aim blend. Progress is linear in time, the weight is its eased value.
        {
            const float time = tc->aiming ? tc->aimInTime : tc->aimOutTime;
            const float step = time > 1e-4f ? dt / time : 1.0f;
            tc->aimProgress = glm::clamp(tc->aimProgress + (tc->aiming ? step : -step), 0.0f, 1.0f);
            tc->aimWeight = cameraSmoothStep(tc->aimProgress);
        }
        const float aw = tc->aimWeight;

        // FOV: the controller owns camera->fovY while it runs. If anything else changed it since we
        // last wrote it (a settings menu, say), that value becomes the new hip FOV.
        if (cam.fovY != tc->appliedFovY)
            tc->baseFovY = cam.fovY;
        cam.fovY = glm::mix(tc->baseFovY, tc->baseFovY * tc->aimFovScale, aw);
        tc->appliedFovY = cam.fovY;

        // Look and zoom only while the mouse is captured; following the
        // character always continues.
        if (in.mouseCaptured) {
            const float look = tc->lookSpeed * glm::mix(1.0f, tc->aimLookScale, aw);
            cameraRotate(cam, in.lookDelta.x * look, -in.lookDelta.y * look);
            // The wheel is ignored while aiming: the aim distance is fixed, so
            // changing the hip distance would have no visible effect.
            if (in.wheel != 0.0f && !tc->aiming)
                tc->distance = glm::clamp(tc->distance * std::pow(tc->zoomStep, -in.wheel),
                    tc->minDistance, tc->maxDistance);
        }
        cam.pitch = glm::clamp(cam.pitch, tc->minPitch, tc->maxPitch);

        const float follow = tc->followSharpness > 0.0f
            ? glm::mix(tc->followSharpness, std::max(tc->aimFollowSharpness, tc->followSharpness), aw)
            : 0.0f;
        tc->smoothPivot += (targetPos - tc->smoothPivot) * cameraDampFactor(follow, dt);
        tc->zoomDistance += (tc->distance - tc->zoomDistance) * cameraDampFactor(tc->zoomSharpness, dt);

        // Framing for this frame: hip framing blended toward aim framing.
        const float height = glm::mix(tc->pivotHeight, tc->aimPivotHeight, aw);
        const float shoulder = glm::mix(tc->shoulderOffset, tc->aimShoulderOffset, aw);
        const float framed = glm::mix(tc->zoomDistance, std::min(tc->aimDistance, tc->zoomDistance), aw);

        const glm::vec3 pivot = tc->smoothPivot + glm::vec3(0.0f, height, 0.0f);
        tc->pivot = pivot;

        const glm::quat rot = cameraRotation(cam);
        const glm::vec3 fwd = rot * glm::vec3(0.0f, 0.0f, 1.0f);
        const glm::vec3 right = rot * glm::vec3(1.0f, 0.0f, 0.0f);

        // How far back the camera may go this frame, from the world's point of view.
        float allowed = framed;

        // Ground: back off along the line through the pivot instead of
        // clamping the height, so the character stays centred in view.
        if (fwd.y > 1e-4f) {
            const float floorY = tc->smoothPivot.y + tc->groundClearance;
            allowed = std::min(allowed, std::max((pivot.y - floorY) / fwd.y, 0.5f));
        }

        // Walls: ask the world.
        if (tc->probe) {
            const glm::vec3 wanted = pivot + right * shoulder - fwd * framed;
            const float len = glm::length(wanted - pivot);
            const float hit = tc->probe(tc->probeUser, pivot, wanted);
            if (len > 1e-4f && hit < len)
                allowed = std::min(allowed, framed * std::max(hit - tc->probeMargin, 0.0f) / len);
        }

        // Pull in instantly (never show the inside of a wall), ease back out.
        // Tracked as a ratio of the framed distance, so the aim transition
        // scales the obstruction along with it instead of fighting it.
        const float allowedRatio = framed > 1e-4f ? glm::clamp(allowed / framed, 0.0f, 1.0f) : 1.0f;
        if (allowedRatio < tc->limitRatio)
            tc->limitRatio = allowedRatio;
        else
            tc->limitRatio += (allowedRatio - tc->limitRatio) * cameraDampFactor(tc->recoverSharpness, dt);

        cam.position = pivot + right * (shoulder * tc->limitRatio) - fwd * (framed * tc->limitRatio);
    }

    // The world point under the crosshair (screen centre): where a shot from
    // the camera would land, or `range` metres ahead when nothing is hit. Aim
    // the weapon at this, not along the camera's forward vector: the shoulder
    // offset puts the gun beside the camera, so a parallel aim misses by that
    // offset at any distance.
    //
    // The ray starts level with the character, so walls behind the character
    // (between the camera and the pivot) never count as the target.
    // Call after thirdPersonUpdate.
    inline glm::vec3 thirdPersonAimPoint(const ThirdPersonController* tc, const Camera* cam, float range = 100.0f) {
        const glm::vec3 fwd = cameraRotation(*cam) * glm::vec3(0.0f, 0.0f, 1.0f);
        const float ahead = std::max(glm::dot(tc->pivot - cam->position, fwd), 0.0f);
        const glm::vec3 start = cam->position + fwd * ahead;

        float dist = range;
        if (tc->probe)
            dist = glm::clamp(tc->probe(tc->probeUser, start, start + fwd * range), 0.0f, range);
        return start + fwd * dist;
    }

    // Camera-relative ground-plane move direction from the standard move
    // actions: unit length, or zero when there is no input (or the mouse is not
    // captured, so typing into UI doesn't walk the character).
    inline glm::vec3 thirdPersonMoveDirection(const Camera& c, const InputState& in) {
        if (!in.mouseCaptured)
            return glm::vec3(0.0f);

        const glm::vec3 f = cameraPlanarForward(c);
        const glm::vec3 r = cameraPlanarRight(c);

        glm::vec3 d(0.0f);
        if (in.held & ActMoveForward) d += f;
        if (in.held & ActMoveBack)    d -= f;
        if (in.held & ActMoveRight)   d += r;
        if (in.held & ActMoveLeft)    d -= r;

        const float l2 = glm::dot(d, d);
        return l2 > 1e-8f ? d * (1.0f / std::sqrt(l2)) : glm::vec3(0.0f);
    }

    // Turn the character toward its direction of travel along the shortest arc.
    // Angles are radians about +Y. Returns the new facing yaw; unchanged when
    // moveDir is zero. modelYawOffset corrects for the model's own forward axis
    // (0 if it faces +Z, glm::pi<float>() if it faces -Z).
    inline float thirdPersonFacingYaw(float currentYaw, const glm::vec3& moveDir,
        float turnSpeedRadPerSec, float dt, float modelYawOffset = 0.0f) {
        if (glm::dot(moveDir, moveDir) < 1e-8f)
            return currentYaw;

        const float target = std::atan2(moveDir.x, moveDir.z) + modelYawOffset;
        const float diff = std::remainder(target - currentYaw, glm::two_pi<float>());   // (-pi, pi]
        const float maxStep = turnSpeedRadPerSec * dt;
        return std::remainder(currentYaw + glm::clamp(diff, -maxStep, maxStep), glm::two_pi<float>());
    }

}