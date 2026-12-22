$input v_texcoord0, v_clip

#include "bgfx_shader.sh"
#include "common.sh"

SAMPLERCUBE(s_cube, 0);
uniform vec4 u_envBake;       // x = face, z = roughness, w = source cube size

#define SAMPLES  256
#define SRC_MIPS 6

void main()
{
	vec3 N = cubeFaceDirection(u_envBake.x, v_texcoord0);
	vec3 c;
	if (u_envBake.z <= 0.0)
	{
		// Roughness 0 is a mirror: a plain copy, read from the source mip that matches this face's size.
		c = textureCubeLod(s_cube, N, log2(u_envBake.w / u_viewRect.z)).rgb;
	}
	else
	{
		float alpha = u_envBake.z * u_envBake.z;
		vec3  up    = abs(N.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
		vec3  T     = normalize(cross(up, N));
		vec3  B     = cross(N, T);

		float saTexel = 4.0 * PI / (6.0 * u_envBake.w * u_envBake.w);
		float a2      = alpha * alpha;
		vec3  sum  = vec3_splat(0.0);
		float wsum = 0.0;
		for (int i = 0; i < SAMPLES; ++i)
		{
			vec2  xi   = hammersley(i, SAMPLES);
			float phi  = 2.0 * PI * xi.x;
			float cosT = sqrt((1.0 - xi.y) / (1.0 + (a2 - 1.0) * xi.y));
			float sinT = sqrt(max(1.0 - cosT * cosT, 0.0));
			vec3  H    = T * (sinT * cos(phi)) + B * (sinT * sin(phi)) + N * cosT;
			vec3  L    = 2.0 * dot(N, H) * H - N;      // V = N: the usual "no view dependence" assumption
			float NoL  = dot(N, L);
			if (NoL > 0.0)
			{
				// Read from the mip whose texels are as wide as this sample's solid angle: no noise, no fireflies.
				float d   = cosT * cosT * (a2 - 1.0) + 1.0;
				float D   = a2 / (PI * d * d);
				float pdf = D * 0.25;                  // D * NoH / (4 VoH) with V = N
				float lod = clamp(0.5 * log2(1.0 / (float(SAMPLES) * pdf * saTexel + 1e-6)) + 1.0, 0.0, float(SRC_MIPS - 1));
				sum  += textureCubeLod(s_cube, L, lod).rgb * NoL;
				wsum += NoL;
			}
		}
		c = sum / max(wsum, 1e-4);
	}
	gl_FragColor = vec4(c, 1.0);
}
