$input v_texcoord0, v_clip

#include "bgfx_shader.sh"

SAMPLER2D(s_input, 0);        // tonemapped, sRGB-encoded
uniform vec4 u_postParams;    // z = FXAA on

#define FXAA_REDUCE_MIN (1.0 / 128.0)
#define FXAA_REDUCE_MUL (1.0 / 8.0)
#define FXAA_SPAN_MAX   8.0

vec3 tap(vec2 uv) { return texture2DLod(s_input, uv, 0.0).rgb; }

void main()
{
	vec2 uv = v_texcoord0;
	vec2 px = u_viewTexel.xy;
	vec3 rgbM = tap(uv);
	vec3 result = rgbM;

	if (u_postParams.z > 0.5)
	{
		vec3 luma = vec3(0.299, 0.587, 0.114);
		vec3 rgbNW = tap(uv + vec2(-1.0, -1.0) * px);
		vec3 rgbNE = tap(uv + vec2( 1.0, -1.0) * px);
		vec3 rgbSW = tap(uv + vec2(-1.0,  1.0) * px);
		vec3 rgbSE = tap(uv + vec2( 1.0,  1.0) * px);
		float lNW = dot(rgbNW, luma), lNE = dot(rgbNE, luma), lSW = dot(rgbSW, luma), lSE = dot(rgbSE, luma);
		float lM  = dot(rgbM, luma);
		float lMin = min(lM, min(min(lNW, lNE), min(lSW, lSE)));
		float lMax = max(lM, max(max(lNW, lNE), max(lSW, lSE)));

		vec2 dir = vec2(-((lNW + lNE) - (lSW + lSE)), (lNW + lSW) - (lNE + lSE));
		float reduce = max((lNW + lNE + lSW + lSE) * (0.25 * FXAA_REDUCE_MUL), FXAA_REDUCE_MIN);
		float rcp    = 1.0 / (min(abs(dir.x), abs(dir.y)) + reduce);
		dir = clamp(dir * rcp, vec2_splat(-FXAA_SPAN_MAX), vec2_splat(FXAA_SPAN_MAX)) * px;

		vec3 rgbA = 0.5 * (tap(uv + dir * (1.0 / 3.0 - 0.5)) + tap(uv + dir * (2.0 / 3.0 - 0.5)));
		vec3 rgbB = rgbA * 0.5 + 0.25 * (tap(uv + dir * -0.5) + tap(uv + dir * 0.5));
		float lB  = dot(rgbB, luma);
		result = (lB < lMin || lB > lMax) ? rgbA : rgbB;
	}
	gl_FragColor = vec4(result, 1.0);
}