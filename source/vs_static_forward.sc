$input a_position, a_texcoord0, a_normal, a_tangent, a_bitangent
$output v_texcoord0, v_normal, v_tangent, v_bitangent, v_wpos

#include "bgfx_shader.sh"

void main()
{
	vec4 wpos = mul(u_model[0], vec4(a_position, 1.0));
	gl_Position = mul(u_viewProj, wpos);

	v_texcoord0 = a_texcoord0;
	v_normal    = mul(u_model[0], vec4(a_normal,    0.0)).xyz;
	v_tangent   = mul(u_model[0], vec4(a_tangent,   0.0)).xyz;
	v_bitangent = mul(u_model[0], vec4(a_bitangent, 0.0)).xyz;
	v_wpos      = wpos.xyz;
}