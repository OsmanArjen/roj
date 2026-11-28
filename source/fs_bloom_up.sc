$input v_texcoord0, v_clip

#include "bgfx_shader.sh"

SAMPLER2D(s_input, 0);
uniform vec4 u_bloomTexel;    // xy = texel size of the (smaller) source
uniform vec4 u_bloomParams;   // w = tent radius in source texels

vec3 tap(vec2 uv, float ox, float oy, vec2 r)
{
	return texture2DLod(s_input, uv + vec2(ox, oy) * r, 0.0).rgb;
}

// 3x3 tent; the pass is blended additively onto the larger level.
void main()
{
	vec2 uv = v_texcoord0;
	vec2 r  = u_bloomTexel.xy * u_bloomParams.w;
	vec3 c  = tap(uv, -1.0,  1.0, r) + tap(uv, 1.0,  1.0, r) + tap(uv, -1.0, -1.0, r) + tap(uv, 1.0, -1.0, r)
	        + (tap(uv, 0.0, 1.0, r) + tap(uv, -1.0, 0.0, r) + tap(uv, 1.0, 0.0, r) + tap(uv, 0.0, -1.0, r)) * 2.0
	        + tap(uv, 0.0, 0.0, r) * 4.0;
	gl_FragColor = vec4(c * (1.0 / 16.0), 1.0);
}