#ifndef ROJ_LIGHTS_SH
#define ROJ_LIGHTS_SH

// Keep these in sync with renderer.h.
#define MAX_DIR_LIGHTS         4
#define MAX_LIGHTS_PER_CLUSTER 48
#define SHADOW_TAPS            12
#define SHADOW_FILTER_TEXELS   1.5

// Apparent size of the light sources (shader-only, no need to mirror renderer.h). Punctual lights have no extent, so
// a smooth surface would show them as a sub-pixel sparkle; see lightSizeAlpha() in pbr.sh. Set either to 0 to get an
// ideal point light back. Rough surfaces (roughness >= 0.3) are barely affected.
#define SUN_SIN_ANGULAR_RADIUS 0.00465   // the real sun, 0.267 degrees; raise for a softer, stylised sun
#define LOCAL_LIGHT_RADIUS     0.05      // metres, point and spot lights

SAMPLER2D(s_lightData,         5);   // 4 texels per light, one light per row
SAMPLER2D(s_shadowViews,       6);   // 7 texels per shadow view, one view per row
SAMPLER2D(s_clusterGrid,       7);   // (offset, count) per cluster; texel = (tileY * X + tileX, slice)
SAMPLER2D(s_clusterIndex,      8);   // light indices, row-major
SAMPLER2DSHADOW(s_shadowAtlas, 9);
SAMPLERCUBE(s_irradiance,     10);
SAMPLERCUBE(s_prefiltered,    11);
SAMPLER2D(s_ssao,             12);

uniform vec4 u_camPos;        // xyz = eye, w = view-space forward sign (+1 left-handed, -1 right-handed)
uniform vec4 u_lightParams;   // x = directional count, y = shadows on, z = 1 / atlas size, w = cluster index width
uniform vec4 u_clusterDim;    // xyz = tiles in x, tiles in y, depth slices
uniform vec4 u_clusterSlice;  // x = log2 scale, y = log2 bias, z = near, w = far
uniform vec4 u_envParams;     // x = environment intensity, y = last prefiltered mip

struct Light
{
	vec3  position;
	float range;
	vec3  color;        // colour * intensity (lux for directional, candela otherwise)
	float type;         // 0 directional, 1 point, 2 spot
	vec3  direction;    // the way the light travels (its local -Z)
	float spotScale;
	float spotOffset;
	float shadowFirst;  // first shadow view, < 0 when unshadowed
	float shadowCount;  // cascades / cube faces / 1
};

Light fetchLight(int i)
{
	vec4 t0 = texelFetch(s_lightData, ivec2(0, i), 0);
	vec4 t1 = texelFetch(s_lightData, ivec2(1, i), 0);
	vec4 t2 = texelFetch(s_lightData, ivec2(2, i), 0);
	vec4 t3 = texelFetch(s_lightData, ivec2(3, i), 0);
	Light l;
	l.position   = t0.xyz;  l.range      = t0.w;
	l.color      = t1.xyz;  l.type       = t1.w;
	l.direction  = t2.xyz;  l.spotScale  = t2.w;
	l.spotOffset = t3.x;    l.shadowFirst = t3.y;  l.shadowCount = t3.z;
	return l;
}

// ----------------------------------------------------------------------------- shadows

vec2 vogelDisk(int i, float rot)
{
	float r = sqrt((float(i) + 0.5) / float(SHADOW_TAPS));
	float a = float(i) * 2.399963 + rot;
	return r * vec2(cos(a), sin(a));
}

vec4 shadowParams(float viewIndex)
{
	return texelFetch(s_shadowViews, ivec2(5, int(viewIndex)), 0);   // x texel size, y perspective, z normal bias, w depth bias
}

// The receiver, pushed off the surface before it is projected into a shadow view.
vec3 shadowBiasedPos(vec4 prm, vec3 wpos, vec3 Ng, vec3 L, float dist)
{
	// World size of one shadow texel at this fragment (constant for ortho, grows with distance for perspective).
	float texel = prm.x * mix(1.0, dist, prm.y);

	// Normal-offset + toward-light bias, both in texels, so acne is fixed where it comes from:
	// the receiver sits slightly inside the occluder's texel footprint.
	float NoL  = saturate(dot(Ng, L));
	float sinT = sqrt(saturate(1.0 - NoL * NoL));
	return wpos + Ng * (prm.z * texel * sinT) + L * (prm.w * texel);
}

// One shadow view, looked up at an already-biased position. The CPU stores the light's view-projection as four
// rows, so dot products replace matrix multiplies (no matrix-layout differences between back ends), with two
// fixes baked in: GL's [-1,1] depth is remapped to [0,1], and the atlas rect carries the texture-origin flip.
float shadowTileAt(float viewIndex, vec3 biasedPos, float rot)
{
	int vi = int(viewIndex);
	vec4 r0   = texelFetch(s_shadowViews, ivec2(0, vi), 0);
	vec4 r1   = texelFetch(s_shadowViews, ivec2(1, vi), 0);
	vec4 r2   = texelFetch(s_shadowViews, ivec2(2, vi), 0);
	vec4 r3   = texelFetch(s_shadowViews, ivec2(3, vi), 0);
	vec4 rect = texelFetch(s_shadowViews, ivec2(4, vi), 0);
	vec4 pp   = vec4(biasedPos, 1.0);

	vec4 q = vec4(dot(r0, pp), dot(r1, pp), dot(r2, pp), dot(r3, pp));
	if (q.w <= 0.0)
		return 1.0;
	vec3 ndc = q.xyz / q.w;
	if (abs(ndc.x) > 1.0 || abs(ndc.y) > 1.0 || ndc.z > 1.0)
		return 1.0;

	vec2 base = rect.xy + vec2(0.5 * ndc.x + 0.5, 0.5 - 0.5 * ndc.y) * rect.zw;
	vec2 lo   = min(rect.xy, rect.xy + rect.zw) + u_lightParams.z;   // stay one texel inside the tile
	vec2 hi   = max(rect.xy, rect.xy + rect.zw) - u_lightParams.z;
	float radius = u_lightParams.z * SHADOW_FILTER_TEXELS;

	// Each tap is itself a 2x2 hardware PCF compare; a rotated Vogel disk hides the banding.
	float lit = 0.0;
	for (int i = 0; i < SHADOW_TAPS; ++i)
	{
		vec2 suv = clamp(base + vogelDisk(i, rot) * radius, lo, hi);
		lit += shadow2D(s_shadowAtlas, vec3(suv, ndc.z));
	}
	return lit / float(SHADOW_TAPS);
}

float shadowTile(float viewIndex, vec3 wpos, vec3 Ng, vec3 L, float dist, float rot)
{
	return shadowTileAt(viewIndex, shadowBiasedPos(shadowParams(viewIndex), wpos, Ng, L, dist), rot);
}

float splitFar(float viewIndex) { return texelFetch(s_shadowViews, ivec2(6, int(viewIndex)), 0).x; }

float directionalShadow(Light l, vec3 wpos, vec3 Ng, vec3 L, float viewZ, float rot)
{
	int count = int(l.shadowCount);
	int c = 0;
	for (int i = 0; i < 3; ++i)
		if (i < count - 1 && viewZ > splitFar(l.shadowFirst + float(i)))
			c = i + 1;

	float far0 = splitFar(l.shadowFirst + float(c));
	float s    = shadowTile(l.shadowFirst + float(c), wpos, Ng, L, 1.0, rot);
	float k    = saturate((far0 - viewZ) / (0.1 * far0));   // 0 at the split, 1 once 10% inside it

	if (c < count - 1)
	{
		if (k < 1.0)   // cross-fade into the next cascade so the seam disappears
			s = mix(shadowTile(l.shadowFirst + float(c + 1), wpos, Ng, L, 1.0, rot), s, k);
	}
	else
		s = mix(1.0, s, k);   // fade out at the maximum shadow distance
	return s;
}

float pointShadow(Light l, vec3 wpos, vec3 Ng, vec3 L, float dist, float rot)
{
	// Pick the face from the *biased* position, not the raw one. The bias moves the receiver by a few shadow
	// texels; picked from the raw position, that nudge can carry a fragment near a face edge outside the chosen
	// face's frustum, where the lookup gives up and returns "lit": a bright seam along the cube's edges.
	// All six faces share one resolution and FOV, so face 0's parameters stand for any of them.
	vec3 pp = shadowBiasedPos(shadowParams(l.shadowFirst), wpos, Ng, L, dist);
	vec3 d  = pp - l.position;
	vec3 a  = abs(d);
	float face;   // +X -X +Y -Y +Z -Z, the order lighting.cpp renders them in
	if      (a.x >= a.y && a.x >= a.z) face = d.x > 0.0 ? 0.0 : 1.0;
	else if (a.y >= a.z)               face = d.y > 0.0 ? 2.0 : 3.0;
	else                               face = d.z > 0.0 ? 4.0 : 5.0;
	return shadowTileAt(l.shadowFirst + face, pp, rot);
}

// ----------------------------------------------------------------------------- shading

// Smooth inverse-square falloff that reaches exactly zero at `range` (Karis, UE4).
float rangeAttenuation(float d2, float range)
{
	float r = d2 / (range * range);
	float w = saturate(1.0 - r * r);
	return w * w / max(d2, 1e-4);
}

// sinAlpha: sine of the light's angular radius (0 = ideal point light); widens the highlight to the light's size.
void addLightSized(Surface s, vec3 L, vec3 radiance, float sinAlpha, inout vec3 diff, inout vec3 spec)
{
	float NoL = dot(s.N, L);
	if (NoL <= 0.0)
		return;
	vec3  H   = normalize(s.V + L);
	float NoH = saturate(dot(s.N, H));
	float VoH = saturate(dot(s.V, H));
	vec3  NxH = cross(s.N, H);
	float D   = D_GGX(dot(NxH, NxH), NoH, lightSizeAlpha(s.alpha, sinAlpha, VoH));
	float Vis = V_SmithGGXCorrelated(s.NoV, NoL, s.alpha);
	vec3  F   = F_Schlick(s.F0, VoH);

	vec3 e = radiance * NoL;
	spec += F * (D * Vis) * s.energyComp * e;
	diff += s.diffuse * (1.0 / PI) * e;
}

void addLight(Surface s, vec3 L, vec3 radiance, inout vec3 diff, inout vec3 spec)
{
	addLightSized(s, L, radiance, 0.0, diff, spec);
}

// Directional lights are unbounded, so they skip the clusters. Local lights come only from the
// fragment's cluster, found from its view-space position.
void shadeLights(Surface s, vec3 wpos, vec3 Ng, float viewZ, vec2 frag, inout vec3 diff, inout vec3 spec)
{
	float rot       = interleavedGradientNoise(frag) * 6.2831853;
	bool  shadowsOn = u_lightParams.y > 0.5;

	int nDir = int(u_lightParams.x);
	for (int i = 0; i < MAX_DIR_LIGHTS; ++i)
	{
		if (i >= nDir)
			break;
		Light l = fetchLight(i);
		vec3  L = -l.direction;
		float vis = 1.0;
		if (shadowsOn && l.shadowFirst >= 0.0 && dot(Ng, L) > 0.0)
			vis = directionalShadow(l, wpos, Ng, L, viewZ, rot);
		addLightSized(s, L, l.color * vis, SUN_SIN_ANGULAR_RADIUS, diff, spec);
	}

	vec4 vp  = mul(u_view, vec4(wpos, 1.0));
	vec4 cp  = mul(u_proj, vp);
	vec2 ndc = cp.xy / cp.w;
	int cx = int(clamp(floor((ndc.x * 0.5 + 0.5) * u_clusterDim.x), 0.0, u_clusterDim.x - 1.0));
	int cy = int(clamp(floor((ndc.y * 0.5 + 0.5) * u_clusterDim.y), 0.0, u_clusterDim.y - 1.0));
	int cz = int(clamp(floor(log2(max(viewZ, u_clusterSlice.z)) * u_clusterSlice.x + u_clusterSlice.y),
	                   0.0, u_clusterDim.z - 1.0));

	vec2 cell  = texelFetch(s_clusterGrid, ivec2(cy * int(u_clusterDim.x) + cx, cz), 0).xy;
	int  first = int(cell.x + 0.5);
	int  count = int(cell.y + 0.5);
	int  W     = int(u_lightParams.w);

	for (int k = 0; k < MAX_LIGHTS_PER_CLUSTER; ++k)
	{
		if (k >= count)
			break;
		int o   = first + k;
		int row = o / W;
		int idx = int(texelFetch(s_clusterIndex, ivec2(o - row * W, row), 0).x + 0.5);
		Light l = fetchLight(idx);

		vec3  toLight = l.position - wpos;
		float d2      = dot(toLight, toLight);
		float invDist = inversesqrt(max(d2, 1e-8));
		vec3  L       = toLight * invDist;
		float att     = rangeAttenuation(d2, l.range);
		if (l.type > 1.5)
		{
			float t = saturate(dot(l.direction, -L) * l.spotScale + l.spotOffset);
			att *= t * t;
		}
		if (att <= 0.0)
			continue;

		float vis = 1.0;
		if (shadowsOn && l.shadowFirst >= 0.0 && dot(Ng, L) > 0.0)
		{
			float dist = sqrt(d2);
			if (l.type > 1.5) vis = shadowTile(l.shadowFirst, wpos, Ng, L, dist, rot);
			else              vis = pointShadow(l, wpos, Ng, L, dist, rot);
		}
		addLightSized(s, L, l.color * (att * vis), saturate(LOCAL_LIGHT_RADIUS * invDist), diff, spec);
	}
}

#endif