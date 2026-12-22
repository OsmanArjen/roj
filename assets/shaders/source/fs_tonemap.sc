$input v_texcoord0, v_clip

#include "bgfx_shader.sh"
#include "common.sh"

SAMPLER2D(s_input,  0);       // HDR scene
SAMPLER2D(s_input1, 1);       // bloom
SAMPLER2D(s_input2, 2);       // 1x1 adapted scene EV (log2 of the metered luminance), written by fs_exposure
uniform vec4 u_tonemapParams; // x manual exposure, y bloom intensity, z auto exposure on, w exposure compensation (stops)
uniform vec4 u_gradeParams;   // x contrast, y saturation, z vignette, w tonemapper (0 ACES, 1 Khronos PBR Neutral, 2 AgX)

// Auto exposure tuning (all in this file, no CPU changes needed).
//   KEY       the average scene luminance is steered towards this value. 0.18 is the photographic "middle grey" but the
//             tonemappers below already render 0.18 fairly bright (ACES puts it near sRGB 0.5), so aim lower.
//   STRENGTH  1 = always normalise fully; below 1 a dark scene stays darker than a bright one.
//   MIN_EV / MAX_EV  limits on the correction in stops. MAX_EV is what stops a dark scene from being blown up;
//             MIN_EV only has to be low enough for sunlight.
#define AUTO_EXPOSURE_KEY       0.12
#define AUTO_EXPOSURE_STRENGTH  0.75
#define AUTO_EXPOSURE_MIN_EV   -10.0
#define AUTO_EXPOSURE_MAX_EV     2.0

// Stephen Hill's fit of the ACES RRT+ODT (matrices as dot products, so layout can't matter).
vec3 tonemapACES(vec3 c)
{
	c *= 1.0 / 0.6;
	vec3 v = vec3(
		dot(vec3(0.59719, 0.35458, 0.04823), c),
		dot(vec3(0.07600, 0.90834, 0.01566), c),
		dot(vec3(0.02840, 0.13383, 0.83777), c));
	vec3 a = v * (v + 0.0245786) - 0.000090537;
	vec3 b = v * (0.983729 * v + 0.4329510) + 0.238081;
	v = a / b;
	return saturate(vec3(
		dot(vec3( 1.60475, -0.53108, -0.07367), v),
		dot(vec3(-0.10208,  1.10813, -0.00605), v),
		dot(vec3(-0.00327, -0.07276,  1.07602), v)));
}

// Khronos PBR Neutral: leaves base colours alone below 0.76, compresses only the highlights.
#define NEUTRAL_START 0.76
#define NEUTRAL_DESAT 0.15
vec3 tonemapNeutral(vec3 c)
{
	float x      = min(c.r, min(c.g, c.b));
	float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
	c -= offset;
	float peak = max(c.r, max(c.g, c.b));
	if (peak < NEUTRAL_START)
		return c;
	float d       = 1.0 - NEUTRAL_START;
	float newPeak = 1.0 - d * d / (peak + d - NEUTRAL_START);
	c *= newPeak / peak;
	float g = 1.0 - 1.0 / (NEUTRAL_DESAT * (peak - newPeak) + 1.0);
	return mix(c, vec3_splat(newPeak), g);
}

// AgX (Troy Sobotka; polynomial contrast curve by Benjamin Wrensch). Designed to avoid the hue skews of the ACES fit
// above (saturated blues drifting purple, bright saturated colours drifting cyan/yellow) while still rolling highlights
// off smoothly. Its base curve is flatter than ACES: raise u_gradeParams.x / .y a little if you want it punchier.
#define AGX_MIN_EV -12.47393
#define AGX_MAX_EV   4.026069
vec3 tonemapAgX(vec3 c)
{
	// Rec.709 -> inset AgX working space (dot products, so matrix layout can't matter).
	c = max(c, vec3_splat(0.0));
	vec3 v = vec3(
		dot(vec3(0.842479062253094,  0.0784335999999992, 0.0792237451477643), c),
		dot(vec3(0.0423282422610123, 0.878468636469772,  0.0791661274605434), c),
		dot(vec3(0.0423756549057051, 0.0784336,          0.879142973793104),  c));
	v = clamp(log2(max(v, vec3_splat(1e-10))), AGX_MIN_EV, AGX_MAX_EV);
	v = (v - AGX_MIN_EV) / (AGX_MAX_EV - AGX_MIN_EV);

	vec3 v2 = v * v;
	vec3 v4 = v2 * v2;
	v = 15.5 * v4 * v2 - 40.14 * v4 * v + 31.96 * v4 - 6.868 * v2 * v + 0.4298 * v2 + 0.1191 * v - 0.00232;

	// Back to Rec.709. The curve's output is display-encoded (~gamma 2.2), so linearise it here;
	// main() applies the real sRGB encode afterwards, like for the other tonemappers.
	v = vec3(
		dot(vec3( 1.19687900512017,   -0.0980208811401368, -0.0990297440797205), v),
		dot(vec3(-0.0528968517574562,  1.15190312990417,   -0.0989611768448433), v),
		dot(vec3(-0.0529716355144438, -0.0980434501171241,  1.15107367264116),   v));
	return saturate(pow(max(v, vec3_splat(0.0)), vec3_splat(2.2)));
}

void main()
{
	vec2 uv  = v_texcoord0;
	vec3 hdr = texture2DLod(s_input, uv, 0.0).rgb + texture2DLod(s_input1, uv, 0.0).rgb * u_tonemapParams.y;

	// Auto exposure. Instead of forcing the average all the way to the target (which turns a dark scene into a bright
	// one), it corrects only part of the way, and never by more than a few stops. See the AUTO_EXPOSURE_* notes above.
	float exposure = u_tonemapParams.x;
	if (u_tonemapParams.z > 0.5)
	{
		float ev = log2(AUTO_EXPOSURE_KEY) - texture2DLod(s_input2, vec2(0.5, 0.5), 0.0).r;
		exposure = exp2(clamp(ev * AUTO_EXPOSURE_STRENGTH, AUTO_EXPOSURE_MIN_EV, AUTO_EXPOSURE_MAX_EV));
	}
	exposure *= exp2(u_tonemapParams.w);

	vec3 scene = hdr * exposure;
	vec3 c;
	if      (u_gradeParams.w > 1.5) c = tonemapAgX(scene);
	else if (u_gradeParams.w > 0.5) c = tonemapNeutral(scene);
	else                            c = tonemapACES(scene);

	// saturation; above 1 it can push a channel below zero, which would reach pow() in the sRGB encode as NaN
	c = max(mix(vec3_splat(luminance(c)), c, u_gradeParams.y), vec3_splat(0.0));
	c = linearToSrgb(c);
	c = (c - 0.5) * u_gradeParams.x + 0.5;                          // contrast, around display mid-grey
	c *= 1.0 - u_gradeParams.z * dot(v_clip, v_clip) * 0.25;        // vignette
	c += (interleavedGradientNoise(gl_FragCoord.xy) - 0.5) / 255.0; // dither: hides 8-bit banding in gradients

	gl_FragColor = vec4(saturate(c), 1.0);
}