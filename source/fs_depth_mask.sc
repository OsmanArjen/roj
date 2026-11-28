$input v_texcoord0, v_normal, v_tangent, v_bitangent, v_wpos

#include "bgfx_shader.sh"

SAMPLER2D(u_albedo, 0);
uniform vec4 u_baseColorFactor;
uniform vec4 u_alphaParams;

void main()
{
	if (texture2D(u_albedo, v_texcoord0).a * u_baseColorFactor.a < u_alphaParams.x)
		discard;
	gl_FragColor = vec4_splat(0.0);
}