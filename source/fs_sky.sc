$input v_texcoord0, v_clip

#include "bgfx_shader.sh"

SAMPLERCUBE(s_cube, 0);
uniform vec4 u_skyParams;   // x = intensity, y = mip (blur)

void main()
{
	vec4 p    = mul(u_invProj, vec4(v_clip, 1.0, 1.0));            // a point on the far plane, in view space
	vec3 dir  = normalize(mul(u_invView, vec4(p.xyz / p.w, 0.0)).xyz);
	gl_FragColor = vec4(textureCubeLod(s_cube, dir, u_skyParams.y).rgb * u_skyParams.x, 1.0);
}