$input v_texcoord0, v_clip

#include "bgfx_shader.sh"
#include "common.sh"

SAMPLER2D(s_input, 0);          // HDR scene
uniform vec4 u_exposureParams;  // x = how far to move towards this frame's measurement (0..1)

#define GRID 24

// One pixel measures the geometric-mean luminance over a 24x24 grid of taps. The blend state does the
// temporal adaptation: result = measured * a + previous * (1 - a), so no ping-pong texture is needed.
void main()
{
	float sum = 0.0;
	for (int y = 0; y < GRID; ++y)
		for (int x = 0; x < GRID; ++x)
		{
			vec2 uv = (vec2(float(x), float(y)) + 0.5) / float(GRID);
			sum += log(clamp(luminance(texture2DLod(s_input, uv, 0.0).rgb), 1e-4, 1000.0));
		}
	float avg = exp(sum / float(GRID * GRID));
	gl_FragColor = vec4(avg, avg, avg, u_exposureParams.x);
}