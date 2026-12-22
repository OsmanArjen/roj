$input a_position, a_texcoord0, a_normal, a_tangent, a_bitangent, a_indices, a_weight
$output v_texcoord0, v_normal, v_tangent, v_bitangent, v_wpos

#define BGFX_CONFIG_MAX_BONES 2   // u_model[0] and u_model[1]: bgfx_shader.sh sizes u_model with this, default 1
#include "bgfx_shader.sh"
#include "common.sh"

#define MAX_JOINTS 128   // keep equal to kGfxMaxJoints in renderer.h
uniform mat4 u_joints[MAX_JOINTS];

// vs_static_forward with the skin applied first.
void main()
{
	// Each palette matrix carries a vertex from the bind pose to where that joint is now, in the mesh's local space.
	// A vertex follows several joints, so blend their matrices by weight.
	mat4 skin =
		a_weight.x * u_joints[int(a_indices.x)] +
		a_weight.y * u_joints[int(a_indices.y)] +
		a_weight.z * u_joints[int(a_indices.z)] +
		a_weight.w * u_joints[int(a_indices.w)];

	vec4 wpos = mul(u_model[0], mul(skin, vec4(a_position, 1.0)));
	gl_Position = mul(u_viewProj, wpos);

	v_texcoord0 = a_texcoord0;
	v_normal    = transformNormal(u_model[1], transformNormal(skin, a_normal));
	v_tangent   = mul(u_model[1], mul(skin, vec4(a_tangent,   0.0))).xyz;
	v_bitangent = mul(u_model[1], mul(skin, vec4(a_bitangent, 0.0))).xyz;
	v_wpos      = wpos.xyz;
}
