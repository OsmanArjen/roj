$input v_texcoord0, v_clip

#include "bgfx_shader.sh"

SAMPLER2D(s_input,  0);       // ao
SAMPLER2D(s_input1, 1);       // depth
uniform vec4 u_blurDir;       // xy = one texel along the blur axis
uniform vec4 u_postParams;    // y = GL depth range

#define SSAO_BLUR_RADIUS    4       // taps on each side
#define SSAO_BLUR_SHARPNESS 60.0    // how hard a depth mismatch is rejected (relative to the depth)

float depthAt(vec2 uv) { return texture2DLod(s_input1, uv, 0.0).r; }

float viewDepth(float d)
{
	float z = u_postParams.y > 0.5 ? d * 2.0 - 1.0 : d;
	vec4  p = mul(u_invProj, vec4(0.0, 0.0, z, 1.0));
	return abs(p.z / p.w);
}

// 1 / view depth is affine in screen space across any plane, which makes it the right quantity to extrapolate.
float invDepthAt(vec2 uv) { return 1.0 / viewDepth(depthAt(uv)); }

// Separable and plane-aware: a tap is compared with where the centre's own plane would put it, so slanted surfaces
// keep their full blur while taps across a real depth discontinuity are rejected and AO never bleeds over edges.
void main()
{
	vec2  uv     = v_texcoord0;
	float d0     = depthAt(uv);
	float center = texture2DLod(s_input, uv, 0.0).r;
	float ao     = center;

	if (d0 < 1.0)   // sky carries no occlusion and has nothing to blur
	{
		float izc = 1.0 / viewDepth(d0);
		float dl  = izc - invDepthAt(uv - u_blurDir.xy);
		float dr  = invDepthAt(uv + u_blurDir.xy) - izc;
		float slope = abs(dl) < abs(dr) ? dl : dr;   // the gentler side: an edge on the other side can't corrupt it

		float sum  = center;
		float wsum = 1.0;
		for (int i = -SSAO_BLUR_RADIUS; i <= SSAO_BLUR_RADIUS; ++i)
		{
			if (i == 0)
				continue;
			vec2  o   = uv + u_blurDir.xy * float(i);
			float err = abs(invDepthAt(o) - (izc + slope * float(i))) / izc;
			float w   = exp(-0.125 * float(i * i) - err * SSAO_BLUR_SHARPNESS);
			sum  += texture2DLod(s_input, o, 0.0).r * w;
			wsum += w;
		}
		ao = sum / wsum;
	}
	gl_FragColor = vec4(ao, ao, ao, 1.0);
}