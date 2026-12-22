$input a_position, a_texcoord0, a_normal, a_tangent, a_bitangent
$output v_texcoord0, v_normal, v_tangent, v_bitangent, v_wpos

#define BGFX_CONFIG_MAX_BONES 2   // u_model[0] and u_model[1]: bgfx_shader.sh sizes u_model with this, default 1
#include "bgfx_shader.sh"
#include "common.sh"

// u_model[0] puts the mesh where it is drawn; u_model[1] is the entity's own world matrix, which the tangent frame
// follows. The two differ only for a viewmodel: it is drawn squashed towards the eye, but lit as the shape it really is.
void main()
{
	vec4 wpos = mul(u_model[0], vec4(a_position, 1.0));
	gl_Position = mul(u_viewProj, wpos);

	v_texcoord0 = a_texcoord0;
	v_normal    = transformNormal(u_model[1], a_normal);
	v_tangent   = mul(u_model[1], vec4(a_tangent,   0.0)).xyz;
	v_bitangent = mul(u_model[1], vec4(a_bitangent, 0.0)).xyz;
	v_wpos      = wpos.xyz;
}
