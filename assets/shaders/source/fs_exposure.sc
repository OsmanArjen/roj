$input v_texcoord0, v_clip

#include "bgfx_shader.sh"
#include "common.sh"

SAMPLER2D(s_input, 0);          // HDR scene
uniform vec4 u_exposureParams;  // x = how far to move towards this frame's measurement (0..1)

#define GRID 24

// Metering. Deep shadow, black backdrops and an unlit sky each count as "very dark" and would drag a plain geometric
// mean down by several stops, which the exposure would then "fix" by brightening the whole frame. So:
//   * taps are weighted towards the centre of the frame, where the subject usually is
//   * luminance is clamped to a sensible window, so one lamp or the sun disc cannot swing the result either
//   * a second pass throws away taps that sit far from the dominant brightness (soft window of METER_WINDOW_EV
//     stops around the first estimate): a small patch of black or glare no longer drags the average
// All measurements are done in EV (log2), the same space the eye adapts in.
#define METER_MIN_LUM       0.01    // darker than this counts as black
#define METER_MAX_LUM       64.0
#define METER_CENTER_WEIGHT 0.35    // weight at the corners relative to the centre (1 = no centre weighting)
#define METER_WINDOW_EV     2.0     // taps beyond this many stops from the first estimate fade out, fully gone at 1.5x

float tapEV(vec2 uv)
{
	return log2(clamp(luminance(texture2DLod(s_input, uv, 0.0).rgb), METER_MIN_LUM, METER_MAX_LUM));
}

float tapWeight(vec2 uv)
{
	vec2 c = uv * 2.0 - 1.0;
	return mix(METER_CENTER_WEIGHT, 1.0, saturate(1.0 - 0.5 * dot(c, c)));
}

// One pixel measures the scene over a 24x24 grid of taps and stores it as EV. The blend state does the temporal
// adaptation, result = measured * a + previous * (1 - a), so no ping-pong texture is needed; doing it in EV makes
// the eye adapt at the same pace in stops whether the scene gets brighter or darker.
void main()
{
	// pass 1: centre-weighted mean EV
	float sum  = 0.0;
	float wsum = 0.0;
	for (int y = 0; y < GRID; ++y)
		for (int x = 0; x < GRID; ++x)
		{
			vec2  uv = (vec2(float(x), float(y)) + 0.5) / float(GRID);
			float w  = tapWeight(uv);
			sum  += tapEV(uv) * w;
			wsum += w;
		}
	float mean1 = sum / max(wsum, 1e-4);

	// pass 2: the same, rejecting outliers around the first estimate
	sum  = 0.0;
	wsum = 0.0;
	for (int y = 0; y < GRID; ++y)
		for (int x = 0; x < GRID; ++x)
		{
			vec2  uv = (vec2(float(x), float(y)) + 0.5) / float(GRID);
			float ev = tapEV(uv);
			float w  = tapWeight(uv) * (1.0 - smoothstep(METER_WINDOW_EV, METER_WINDOW_EV * 1.5, abs(ev - mean1)));
			sum  += ev * w;
			wsum += w;
		}
	float mean2 = wsum > 1e-3 ? sum / wsum : mean1;

	gl_FragColor = vec4(mean2, mean2, mean2, u_exposureParams.x);
}
