$input a_position, a_texcoord0
$output v_texcoord0, v_clip

#include "bgfx_shader.sh"

void main()
{
	gl_Position = vec4(a_position.xy, 1.0, 1.0);   // z = w: the far plane, so the sky pass can reuse this
	v_texcoord0 = a_texcoord0;                     // already flipped on the CPU for the back end's texture origin
	v_clip      = a_position.xy;
}