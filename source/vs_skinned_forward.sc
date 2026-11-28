$input a_position, a_texcoord0, a_normal, a_tangent, a_bitangent, a_indices, a_weight
$output v_texcoord0, v_normal, v_tangent, v_bitangent, v_wpos

#include "bgfx_shader.sh"

#define MAX_JOINTS 128   // keep equal to kGfxMaxJoints in renderer.h
uniform mat4 u_joints[MAX_JOINTS];

void main()
{
	// Each palette matrix carries a vertex from the bind pose to where that joint is now.
	// A vertex follows several joints, so blend their matrices by weight.
	mat4 skin =
		a_weight.x * u_joints[int(a_indices.x)] +
		a_weight.y * u_joints[int(a_indices.y)] +
		a_weight.z * u_joints[int(a_indices.z)] +
		a_weight.w * u_joints[int(a_indices.w)];

	// The palette lands in the mesh's local space; the model matrix then places it in the world,
	// exactly as for a static mesh.
	vec4 localPos = mul(skin, vec4(a_position, 1.0));
	vec3 localNrm = mul(skin, vec4(a_normal,    0.0)).xyz;
	vec3 localTan = mul(skin, vec4(a_tangent,   0.0)).xyz;
	vec3 localBit = mul(skin, vec4(a_bitangent, 0.0)).xyz;

	vec4 wpos = mul(u_model[0], localPos);
	gl_Position = mul(u_viewProj, wpos);

	v_texcoord0 = a_texcoord0;
	v_normal    = mul(u_model[0], vec4(localNrm, 0.0)).xyz;
	v_tangent   = mul(u_model[0], vec4(localTan, 0.0)).xyz;
	v_bitangent = mul(u_model[0], vec4(localBit, 0.0)).xyz;
	v_wpos = wpos.xyz;
}