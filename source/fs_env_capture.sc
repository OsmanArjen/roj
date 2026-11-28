$input v_texcoord0, v_clip

#include "bgfx_shader.sh"
#include "common.sh"

SAMPLER2D(s_input, 0);        // equirect HDRI (bound but unused in procedural mode)
uniform vec4 u_envBake;       // x = face, y = mode (0 procedural, 1 equirect), z = mip being rendered

#define ENV_HORIZON vec3(0.80, 0.82, 0.85)
#define ENV_ZENITH  vec3(0.30, 0.40, 0.58)
#define ENV_GROUND  vec3(0.08, 0.07, 0.065)

void main()
{
	vec3 d = cubeFaceDirection(u_envBake.x, v_texcoord0);
	vec3 c;
	if (u_envBake.y < 0.5)
	{
		float t   = smoothstep(-0.02, 0.02, d.y);
		vec3  sky = mix(ENV_HORIZON, ENV_ZENITH, saturate(d.y));
		c = mix(ENV_GROUND, sky, t);
	}
	else
	{
		vec2 uv = vec2(atan2(d.z, d.x) * (0.5 / PI) + 0.5, acos(clamp(d.y, -1.0, 1.0)) / PI);
		c = texture2DLod(s_input, uv, u_envBake.z).rgb;   // the mip being rendered picks the matching equirect mip
	}
	gl_FragColor = vec4(c, 1.0);
}