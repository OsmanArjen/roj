$input v_texcoord0, v_clip

#include "bgfx_shader.sh"
#include "common.sh"

SAMPLER2D(s_input, 0);        // scene depth
uniform vec4 u_postParams;    // x = sign mapping uv.y to ndc.y (+1 top-left origin, -1 bottom-left), y = GL depth range
uniform vec4 u_ssaoParams;    // x = world radius, y = intensity (exponent on the visibility), z = bias (world units), w = pixels per unit at distance 1

// Ground-truth ambient occlusion (Jimenez et al. 2016): a few screen-space slices through the view vector, a horizon
// search on both sides of each slice, and the closed-form cosine-weighted visible arc between the two horizons.
#define SSAO_SLICES     2       // slice directions per pixel, rotated per pixel; the blur averages them
#define SSAO_STEPS      4       // horizon taps on each side of a slice
#define SSAO_MAX_PIXELS 96.0    // cap on the screen radius; the world radius shrinks with it so the falloff stays consistent
#define SSAO_MIN_PIXELS 1.3     // below this the radius is sub-pixel: the first tap lands this far out and AO fades away
#define SSAO_FALLOFF    0.6     // fraction of the radius, at its outer edge, over which occluders fade out
#define SSAO_PI         3.14159265359
#define SSAO_HALF_PI    1.57079632679

float depthAt(vec2 uv) { return texture2DLod(s_input, uv, 0.0).r; }

// Depth is point sampled, so a tap describes its texel centre: reconstruct there, not at the raw offset.
vec2 texelCenter(vec2 uv) { return (floor(uv * u_viewRect.zw) + 0.5) * u_viewTexel.xy; }

vec3 viewPos(vec2 uv, float d)
{
	vec2  ndc = vec2(uv.x * 2.0 - 1.0, (1.0 - 2.0 * uv.y) * u_postParams.x);
	float z   = u_postParams.y > 0.5 ? d * 2.0 - 1.0 : d;
	vec4  p   = mul(u_invProj, vec4(ndc, z, 1.0));
	return p.xyz / p.w;
}

// Normal from depth. Hardware depth is affine across a plane, so extrapolating the two texels on one side predicts the
// centre exactly when that side lies on the same surface. Taking the side that predicts best keeps edges from smearing.
vec3 viewNormal(vec2 uv, float d0, vec3 P)
{
	vec2 tx = vec2(u_viewTexel.x, 0.0);
	vec2 ty = vec2(0.0, u_viewTexel.y);

	float xm1 = depthAt(uv - tx), xm2 = depthAt(uv - 2.0 * tx);
	float xp1 = depthAt(uv + tx), xp2 = depthAt(uv + 2.0 * tx);
	float ym1 = depthAt(uv - ty), ym2 = depthAt(uv - 2.0 * ty);
	float yp1 = depthAt(uv + ty), yp2 = depthAt(uv + 2.0 * ty);

	vec3 dx;
	if (abs(2.0 * xp1 - xp2 - d0) < abs(2.0 * xm1 - xm2 - d0)) dx = viewPos(uv + tx, xp1) - P;
	else                                                       dx = P - viewPos(uv - tx, xm1);
	vec3 dy;
	if (abs(2.0 * yp1 - yp2 - d0) < abs(2.0 * ym1 - ym2 - d0)) dy = viewPos(uv + ty, yp1) - P;
	else                                                       dy = P - viewPos(uv - ty, ym1);

	vec3 N = normalize(cross(dx, dy));
	return dot(N, P) > 0.0 ? -N : N;   // the camera is at the origin, so a visible normal opposes P
}

// Raises one side's horizon if the tap rises above it. Taps fade with distance, so occluders at the edge of the radius
// don't leave halos. The tap is lowered by the bias, which keeps the surface's own reconstruction noise under the tangent plane.
float raiseHorizon(vec2 suv, vec3 P, vec3 V, vec3 N, float R, float bias, float lowCos, float horizonCos)
{
	suv = texelCenter(suv);
	if (suv.x < 0.0 || suv.x > 1.0 || suv.y < 0.0 || suv.y > 1.0)
		return horizonCos;                                    // off screen: nothing is known, nothing occludes
	float d = depthAt(suv);
	if (d >= 1.0)
		return horizonCos;                                    // sky

	vec3  delta = viewPos(suv, d) - P - N * bias;
	float dist  = max(length(delta), 1e-4);
	float cosH  = dot(delta, V) / dist;                       // cosine of the horizon angle, measured from the view vector
	float w     = saturate((R - dist) / (R * SSAO_FALLOFF));
	return max(horizonCos, lowCos + (cosH - lowCos) * w);
}

void main()
{
	vec2  uv = v_texcoord0;
	float d0 = depthAt(uv);
	float ao = 1.0;

	if (d0 < 1.0)   // sky has nothing to occlude
	{
		vec3  P       = viewPos(uv, d0);
		float R       = u_ssaoParams.x;
		float screenR = R * u_ssaoParams.w / max(abs(P.z), 1e-3);   // radius in pixels

		if (screenR > SSAO_MIN_PIXELS)
		{
			float shrink = min(1.0, SSAO_MAX_PIXELS / screenR);
			R       *= shrink;
			screenR *= shrink;

			vec3 N = viewNormal(uv, d0, P);
			vec3 V = normalize(-P);

			// Two decorrelated values per pixel: x rotates the slices, y jitters the taps.
			vec2 pix = floor(gl_FragCoord.xy);
			vec2 rnd = pix.x * vec2(0.7548776662, 0.5698402910) + pix.y * vec2(0.5698402910, 0.7548776662);
			rnd -= floor(rnd);

			float visibility = 0.0;
			for (int slice = 0; slice < SSAO_SLICES; ++slice)
			{
				float phi   = (float(slice) + rnd.x) * (SSAO_PI / float(SSAO_SLICES));
				vec2  omega = vec2(cos(phi), sin(phi));   // slice direction in uv space

				// One pixel along omega as a view-space vector at this pixel's depth: it orients the slice plane
				// without assuming a handedness or a y flip.
				vec3 dirVec   = viewPos(uv + omega * u_viewTexel.xy, d0) - P;
				vec3 orthoDir = dirVec - dot(dirVec, V) * V;
				vec3 axis     = normalize(cross(orthoDir, V));

				// The normal projected into the slice plane; n is its signed angle from the view vector.
				vec3  projN   = N - axis * dot(N, axis);
				float projLen = max(length(projN), 1e-4);
				float cosN    = saturate(dot(projN, V) / projLen);
				float n       = (dot(orthoDir, projN) < 0.0 ? -1.0 : 1.0) * acos(cosN);
				float sinN    = sin(n);

				// Both horizons start on the tangent plane: cos(n + pi/2) on the +omega side, cos(n - pi/2) on the other.
				float low0 = -sinN, low1 = sinN;
				float horizon0 = low0, horizon1 = low1;

				for (int tap = 0; tap < SSAO_STEPS; ++tap)
				{
					float jitter = rnd.y + (float(slice) + float(tap) * float(SSAO_SLICES)) * 0.6180339887;
					jitter -= floor(jitter);
					float t      = (float(tap) + jitter) / float(SSAO_STEPS);
					float pixels = SSAO_MIN_PIXELS + (screenR - SSAO_MIN_PIXELS) * t * t;   // denser near the pixel
					vec2  off    = omega * pixels * u_viewTexel.xy;

					horizon0 = raiseHorizon(uv + off, P, V, N, R, u_ssaoParams.z, low0, horizon0);
					horizon1 = raiseHorizon(uv - off, P, V, N, R, u_ssaoParams.z, low1, horizon1);
				}

				// Horizon angles, kept inside the hemisphere around the normal, then the cosine-weighted arc between them.
				float h0 = -acos(clamp(horizon1, -1.0, 1.0));
				float h1 =  acos(clamp(horizon0, -1.0, 1.0));
				h0 = n + clamp(h0 - n, -SSAO_HALF_PI, SSAO_HALF_PI);
				h1 = n + clamp(h1 - n, -SSAO_HALF_PI, SSAO_HALF_PI);
				float arc = (cosN + 2.0 * h0 * sinN - cos(2.0 * h0 - n))
				          + (cosN + 2.0 * h1 * sinN - cos(2.0 * h1 - n));

				// Nudging the length towards 1 hides banding where the projected normal is short.
				visibility += (projLen + (1.0 - projLen) * 0.05) * arc * 0.25;
			}

			visibility = saturate(visibility / float(SSAO_SLICES));
			ao = pow(max(visibility, 1e-4), u_ssaoParams.y);
			ao = 1.0 - (1.0 - ao) * saturate((screenR - SSAO_MIN_PIXELS) * 0.5);   // fade out as the radius turns sub-pixel
		}
	}
	gl_FragColor = vec4(ao, ao, ao, 1.0);
}