#ifndef ROJ_COMMON_SH
#define ROJ_COMMON_SH

#define PI 3.14159265359

vec3 srgbToLinear(vec3 c)
{
	vec3 lo = c / 12.92;
	vec3 hi = pow((c + 0.055) / 1.055, vec3_splat(2.4));
	return mix(lo, hi, step(vec3_splat(0.04045), c));
}

vec3 linearToSrgb(vec3 c)
{
	c = saturate(c);
	vec3 lo = c * 12.92;
	vec3 hi = 1.055 * pow(c, vec3_splat(1.0 / 2.4)) - 0.055;
	return mix(lo, hi, step(vec3_splat(0.0031308), c));
}

float luminance(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }

// Cheap screen-space noise in [0,1) (Jimenez 2014).
float interleavedGradientNoise(vec2 p)
{
	return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

// Van der Corput without bit operations, so it compiles identically on every back end.
float radicalInverse(int i)
{
	float f = 1.0, r = 0.0, n = float(i);
	for (int k = 0; k < 16; ++k)
	{
		f *= 0.5;
		r += f * mod(n, 2.0);
		n  = floor(n * 0.5);
	}
	return r;
}

vec2 hammersley(int i, int n) { return vec2((float(i) + 0.5) / float(n), radicalInverse(i)); }

// Direction of the texel (s,t) on a cube face, straight from the GL/D3D/Vulkan cube-map table.
// st is the texel position in *storage* orientation, which is what the fullscreen triangle's uv is.
vec3 cubeFaceDirection(float face, vec2 st)
{
	float sc = st.x * 2.0 - 1.0;
	float tc = st.y * 2.0 - 1.0;
	vec3 d;
	if      (face < 0.5) d = vec3( 1.0, -tc, -sc);
	else if (face < 1.5) d = vec3(-1.0, -tc,  sc);
	else if (face < 2.5) d = vec3( sc,  1.0,  tc);
	else if (face < 3.5) d = vec3( sc, -1.0, -tc);
	else if (face < 4.5) d = vec3( sc, -tc,  1.0);
	else                 d = vec3(-sc, -tc, -1.0);
	return normalize(d);
}

// A normal carried through the affine part of `m`. The cofactor matrix (determinant times the inverse transpose) keeps it
// perpendicular to the surface under non-uniform scale, where transforming it like a direction tilts it; the sign of the
// determinant keeps it pointing out of a mirrored mesh. Not normalised.
vec3 transformNormal(mat4 m, vec3 n)
{
	vec3 c0 = mul(m, vec4(1.0, 0.0, 0.0, 0.0)).xyz;
	vec3 c1 = mul(m, vec4(0.0, 1.0, 0.0, 0.0)).xyz;
	vec3 c2 = mul(m, vec4(0.0, 0.0, 1.0, 0.0)).xyz;
	vec3 r  = n.x * cross(c1, c2) + n.y * cross(c2, c0) + n.z * cross(c0, c1);
	return dot(c0, cross(c1, c2)) < 0.0 ? -r : r;
}

#endif
