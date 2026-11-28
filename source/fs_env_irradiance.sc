$input v_texcoord0, v_clip

#include "bgfx_shader.sh"
#include "common.sh"

SAMPLERCUBE(s_cube, 0);
uniform vec4 u_envBake;       // x = face, w = source cube size

#define SAMPLES  256
#define SRC_MIPS 6

// Cosine-weighted sampling gives mean radiance = E / PI, which is exactly what Lambert needs: diffuse = albedo * stored.
void main()
{
	vec3 N  = cubeFaceDirection(u_envBake.x, v_texcoord0);
	vec3 up = abs(N.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
	vec3 T  = normalize(cross(up, N));
	vec3 B  = cross(N, T);

	float saTexel = 4.0 * PI / (6.0 * u_envBake.w * u_envBake.w);
	vec3  sum = vec3_splat(0.0);
	for (int i = 0; i < SAMPLES; ++i)
	{
		vec2  xi   = hammersley(i, SAMPLES);
		float phi  = 2.0 * PI * xi.x;
		float cosT = sqrt(1.0 - xi.y);
		float sinT = sqrt(xi.y);
		vec3  L    = T * (cos(phi) * sinT) + B * (sin(phi) * sinT) + N * cosT;

		// Read from the mip whose texels are as wide as this sample's solid angle: no noise, no fireflies.
		float saSample = 1.0 / (float(SAMPLES) * cosT / PI);
		float lod = clamp(0.5 * log2(saSample / saTexel) + 1.0, 0.0, float(SRC_MIPS - 1));
		sum += textureCubeLod(s_cube, L, lod).rgb;
	}
	gl_FragColor = vec4(sum / float(SAMPLES), 1.0);
}