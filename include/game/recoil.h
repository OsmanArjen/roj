#pragma once

// Recoil: a kick that answers shots. It watches Shooter::shotCount, so launchers never call it and
// any weapon (player, enemy, turret) can have a different profile, or none.
//
// An entity with recoil has Recoil + RecoilProfile (recoilAttach adds both) next to its Shooter.
//
//   RecoilProfile   tuning, one per weapon; never written at runtime
//   Recoil          state: two kick channels plus the spray bookkeeping
//   Shooter         shotCount is the trigger for new impulses (shooter.h)
//   AimBlend        optional: aimed shots scale the kick by RecoilProfile::aimScale
//   MoveIntent      optional: shots while moving scale the kick by RecoilProfile::movingScale
//
// Each shot adds an impulse to a target (up, plus a sideways sweep from a fixed pattern with a little
// random jitter). The visible kick chases that target at the "rise" rate, and the target falls back
// at the "return" rate once no shot has left for a moment.
//
// Two channels, so the owner can apply them differently:
//   aim   the real aim kick, in DEGREES. The player adds it to the camera (player_camera.h), which
//         moves the view, the crosshair point and so the shots.
//   gun   a smaller extra, in RADIANS, that only bends the spine/gun pose. Keep it small.
// x is yaw, y is pitch (up is positive).

#include <cmath>
#include <cstdint>

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>

#include <game/intent.h>
#include <game/shooter.h>

namespace game {

    // Sideways sweep per shot of a burst, -1..1, repeating. A slow S-curve so the spray is
    // learnable rather than pure noise.
    inline constexpr float kDefaultRecoilPattern[] = {
        0.0f, 0.3f, 0.6f, 0.9f, 0.6f, 0.1f, -0.4f, -0.8f, -1.0f, -0.7f, -0.2f, 0.3f };
    inline constexpr std::uint32_t kDefaultRecoilPatternLength =
        sizeof(kDefaultRecoilPattern) / sizeof(kDefaultRecoilPattern[0]);

    // Units follow the channel (radians for gun, degrees for aim). Rates are per second.
    struct RecoilChannelProfile {
        float pitchPerShot;
        float yawPerShot;
        float maxPitch;
        float maxYaw;
        float riseRate;       // how fast the visible kick chases its target
        float returnRate;     // how fast the target falls back
        float settleSq;       // below this squared length (target and kick) the channel snaps to exactly zero
    };

    struct RecoilProfile {
        RecoilChannelProfile gun{ 0.03f, 0.01f, 0.08f, 0.03f, 40.0f, 12.0f, 1e-8f };   // quick: the gun snaps up with the shot
        RecoilChannelProfile aim{ 1.2f, 0.35f, 5.0f, 1.5f, 30.0f, 5.0f, 1e-6f };       // slower return than the gun: the view settles last

        // Spray behaviour.
        float recoverDelay = 0.06f;     // seconds after a shot before the target starts to fall
        float patternReset = 0.5f;      // a pause this long starts the pattern over
        float climbFalloff = 0.5f;      // 0..1: the upward kick shrinks by this much as it nears its maximum
        float jitter = 0.3f;            // random share added to the sideways sweep (same -1..1 scale as the pattern)
        const float* pattern = kDefaultRecoilPattern;
        std::uint32_t patternLength = kDefaultRecoilPatternLength;

        // Scales on the whole kick.
        float aimScale = 3.0f;          // while aiming (blended in by the aim weight)
        float movingScale = 5.0f;       // while movement input is held
    };

    // A shot raises `target`; `current` chases it quickly, so the kick climbs over a few frames
    // instead of jumping; then `target` falls back to zero.
    struct RecoilChannel {
        glm::vec2 target{ 0.0f };
        glm::vec2 current{ 0.0f };
    };

    struct Recoil {
        RecoilChannel gun;                  // radians
        RecoilChannel aim;                  // degrees
        std::uint32_t pattern = 0;          // shots in the current burst; picks the sideways sweep
        std::uint32_t seenShots = 0;        // how much of Shooter::shotCount has been turned into impulses
        float sinceShot = 1e3f;             // seconds since the last shot
    };

    inline void recoilAttach(entt::registry& reg, entt::entity e, const RecoilProfile& profile = {}) {
        reg.emplace<RecoilProfile>(e, profile);
        reg.emplace<Recoil>(e);
    }

    // ---- Pure steps ---------------------------------------------------------------------------

    // Deterministic noise in -1..1 from a counter (an integer hash), so a spray is repeatable
    // without keeping a random generator around.
    inline float recoilNoise(std::uint32_t n) {
        n += 0x9E3779B9u;
        n ^= n >> 16;  n *= 0x85EBCA6Bu;
        n ^= n >> 13;  n *= 0xC2B2AE35u;
        n ^= n >> 16;
        return static_cast<float>(n) * (2.0f / 4294967295.0f) - 1.0f;
    }

    inline void recoilKick(const RecoilChannelProfile& c, RecoilChannel& ch, float scale, float climb, float sweep) {
        ch.target.y = glm::min(ch.target.y + c.pitchPerShot * scale * climb, c.maxPitch);
        ch.target.x = glm::clamp(ch.target.x + c.yawPerShot * scale * sweep, -c.maxYaw, c.maxYaw);
    }

    // The impulse of one shot. shotIndex is the shot's number (Shooter::shotCount before it), which
    // seeds the jitter.
    inline void recoilAddShot(const RecoilProfile& p, Recoil& r, std::uint32_t shotIndex, float aimWeight, bool moving) {
        // A pause between bursts starts the sweep pattern again from its first entry.
        if (r.sinceShot > p.patternReset) r.pattern = 0;
        r.sinceShot = 0.0f;

        const float scale = glm::mix(1.0f, p.aimScale, aimWeight) * (moving ? p.movingScale : 1.0f);
        const float base = p.patternLength > 0 ? p.pattern[r.pattern % p.patternLength] : 0.0f;
        const float sweep = glm::clamp(base + p.jitter * recoilNoise(shotIndex), -1.0f, 1.0f);
        ++r.pattern;

        // The upward kick shrinks as the target nears its maximum, so a long spray climbs fast at
        // first and then flattens out instead of hitting a hard wall. Both channels share one climb
        // factor, driven by the gun channel, so they flatten out together.
        const float fill = glm::clamp(r.gun.target.y / glm::max(p.gun.maxPitch, 1e-6f), 0.0f, 1.0f);
        const float climb = 1.0f - p.climbFalloff * fill;

        recoilKick(p.gun, r.gun, scale, climb, sweep);
        recoilKick(p.aim, r.aim, scale, climb, sweep);
    }

    inline void recoilStepChannel(const RecoilChannelProfile& c, RecoilChannel& ch, bool recovering, float dt) {
        if (recovering) ch.target *= std::exp(-c.returnRate * dt);
        ch.current += (ch.target - ch.current) * (1.0f - std::exp(-c.riseRate * dt));

        // Settle tiny leftovers to exactly zero.
        if (glm::dot(ch.target, ch.target) < c.settleSq && glm::dot(ch.current, ch.current) < c.settleSq)
            ch.target = ch.current = glm::vec2(0.0f);
    }

    // Advances the recoil one frame: the visible kick chases its target, and the target falls back
    // once no shot has left for recoverDelay.
    inline void recoilAdvance(const RecoilProfile& p, Recoil& r, float dt) {
        r.sinceShot = glm::min(r.sinceShot + dt, 1e3f);
        const bool recovering = r.sinceShot > p.recoverDelay;
        recoilStepChannel(p.gun, r.gun, recovering, dt);
        recoilStepChannel(p.aim, r.aim, recovering, dt);
    }

    // ---- System -------------------------------------------------------------------------------

    // Turns the shots counted since last frame into impulses, then advances the kick. Run once per
    // frame, before whoever applies the kick (the camera).
    inline void recoilUpdate(entt::registry& reg, float dt) {
        reg.view<Recoil, const RecoilProfile, const Shooter>().each(
            [&](entt::entity e, Recoil& r, const RecoilProfile& p, const Shooter& s) {
                if (r.seenShots != s.shotCount) {
                    const auto* aim = reg.try_get<AimBlend>(e);
                    const auto* move = reg.try_get<MoveIntent>(e);
                    const float aimWeight = aim ? aim->weight : 0.0f;
                    const bool moving = move && moveIntentActive(*move);
                    for (; r.seenShots != s.shotCount; ++r.seenShots)
                        recoilAddShot(p, r, r.seenShots, aimWeight, moving);
                }
                recoilAdvance(p, r, dt);
            });
    }

}  // namespace game
