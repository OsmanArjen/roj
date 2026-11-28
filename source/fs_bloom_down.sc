$input v_texcoord0, v_clip

#include "bgfx_shader.sh"
#include "common.sh"

SAMPLER2D(s_input, 0);
uniform vec4 u_bloomTexel;    // xy = texel size of the source
uniform vec4 u_bloomParams;   // x = threshold, y = knee, z = 1 on the first level, w = tent radius (up pass)

vec3 prefilter(vec3 c)
{
	float br   = max(max(c.r, c.g), c.b);
	float knee = u_bloomParams.y;
	float soft = clamp(br - u_bloomParams.x + knee, 0.0, 2.0 * knee);
	soft = soft * soft / (4.0 * knee + 1e-4);
	return c * (max(soft, br - u_bloomParams.x) / max(br, 1e-4));
}

vec3 tap(vec2 uv, float ox, float oy)
{
	vec3 c = texture2DLod(s_input, uv + vec2(ox, oy) * u_bloomTexel.xy, 0.0).rgb;
	return u_bloomParams.z > 0.5 ? prefilter(c) : c;
}

// 13-tap filter from Call of Duty: AW. The first level also thresholds and Karis-averages, so a single
// hot pixel can't turn into a flickering blob.
void main()
{
	vec2 uv = v_texcoord0;
	vec3 a = tap(uv, -2.0,  2.0), b = tap(uv, 0.0,  2.0), c = tap(uv, 2.0,  2.0);
	vec3 d = tap(uv, -2.0,  0.0), e = tap(uv, 0.0,  0.0), f = tap(uv, 2.0,  0.0);
	vec3 g = tap(uv, -2.0, -2.0), h = tap(uv, 0.0, -2.0), i = tap(uv, 2.0, -2.0);
	vec3 j = tap(uv, -1.0,  1.0), k = tap(uv, 1.0,  1.0);
	vec3 l = tap(uv, -1.0, -1.0), m = tap(uv, 1.0, -1.0);

	vec3 g0 = (a + b + d + e) * 0.25;
	vec3 g1 = (b + c + e + f) * 0.25;
	vec3 g2 = (d + e + g + h) * 0.25;
	vec3 g3 = (e + f + h + i) * 0.25;
	vec3 g4 = (j + k + l + m) * 0.25;

	vec3 col;
	if (u_bloomParams.z > 0.5)
	{
		float w0 = 0.125 / (1.0 + luminance(g0));
		float w1 = 0.125 / (1.0 + luminance(g1));
		float w2 = 0.125 / (1.0 + luminance(g2));
		float w3 = 0.125 / (1.0 + luminance(g3));
		float w4 = 0.5   / (1.0 + luminance(g4));
		col = (g0 * w0 + g1 * w1 + g2 * w2 + g3 * w3 + g4 * w4) / (w0 + w1 + w2 + w3 + w4);
	}
	else
		col = g4 * 0.5 + (g0 + g1 + g2 + g3) * 0.125;

	gl_FragColor = vec4(col, 1.0);
}