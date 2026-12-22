#ifndef ROJ_LIGHTS_SH
#define ROJ_LIGHTS_SH

#include <bgfx_compute.sh>
#include "clusters.sh"

// Keep these in sync with renderer.h.
#define MAX_DIR_LIGHTS    4      // kGfxMaxDirectional
#define MAX_CASCADES      4      // kGfxMaxCascades
#define SHADOW_VIEW_VEC4S 7      // kGfxShadowViewVec4s
#define SHADOW_VIEW_ROWS  448    // kGfxMaxShadowViews * kGfxShadowViewVec4s (a literal: shaderc reads array sizes as numbers)

// Apparent size of the light sources (shader-only, no need to mirror renderer.h). Punctual lights have no extent, so
// a smooth surface would show them as a sub-pixel sparkle; see lightSizeAlpha() in pbr.sh. Set either to 0 to get an
// ideal point light back. Rough surfaces (roughness >= 0.3) are barely affected.
#define SUN_SIN_ANGULAR_RADIUS 0.00465   // the real sun, 0.267 degrees; raise for a softer, stylised sun
#define LOCAL_LIGHT_RADIUS     0.05      // metres, point and spot lights

// Stages must match passes.cpp; buffers and textures share bgfx's slots.
BUFFER_RO(b_lights,   vec4, 5);      // LIGHT_STRIDE vec4s per light
BUFFER_RO(b_clusters, uint, 6);      // CLUSTER_STRIDE uints per cluster, written by cs_cluster.sc
SAMPLER2DSHADOW(s_shadowAtlas, 7);
SAMPLERCUBE(s_irradiance,      8);
SAMPLERCUBE(s_prefiltered,     9);
SAMPLER2D(s_ssao,             10);

uniform vec4 u_camPos;        // xyz = eye, w = view-space forward sign (+1 left-handed, -1 right-handed)
uniform vec4 u_lightParams;   // x = directional count, y = shadows on, z = 1 / atlas size, w = total light count
uniform vec4 u_clusterDim;    // xyz = tiles in x, tiles in y, depth slices
uniform vec4 u_clusterSlice;  // x = log2 scale, y = log2 bias, z = near, w = far
uniform vec4 u_envParams;     // x = environment intensity, y = last prefiltered mip

// SHADOW_VIEW_VEC4S rows per shadow view, written by lighting.cpp:
//   0-3  the light's view-projection as rows: dot products instead of a matrix multiply, so matrix layout can't differ
//        between back ends. GL's [-1,1] depth is already remapped to [0,1].
//   4    the view's tile in atlas uv; the texture-origin flip is folded in, so nothing here branches per API
//   5    x texel size (world units; per unit of distance when perspective), y perspective, z normal bias, w depth bias
//   6    x cascade far edge, in view depth
uniform vec4 u_shadowViews[SHADOW_VIEW_ROWS];
#define SHADOW_VIEW(view, row) u_shadowViews[(view) * SHADOW_VIEW_VEC4S + (row)]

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
	int base = i * LIGHT_STRIDE;
	vec4 t0 = b_lights[base + 0];
	vec4 t1 = b_lights[base + 1];
	vec4 t2 = b_lights[base + 2];
	vec4 t3 = b_lights[base + 3];
	Light l;
	l.position   = t0.xyz;  l.range       = t0.w;
	l.color      = t1.xyz;  l.type        = t1.w;
	l.direction  = t2.xyz;  l.spotScale   = t2.w;
	l.spotOffset = t3.x;    l.shadowFirst = t3.y;  l.shadowCount = t3.z;
	return l;
}

// ----------------------------------------------------------------------------- shadows

// The receiver, pushed off the surface before it is projected into a shadow view. Normal offset + towards-light bias,
// both in texels, so acne is fixed where it comes from: the receiver sits slightly inside the occluder's texel footprint.
vec3 shadowBiasedPos(float view, vec3 wpos, vec3 Ng, vec3 L, float dist)
{
	vec4  prm   = SHADOW_VIEW(int(view), 5);
	float texel = prm.x * mix(1.0, dist, prm.y);   // world size of one texel here: constant for ortho, grows for perspective
	float NoL   = saturate(dot(Ng, L));
	float sinT  = sqrt(saturate(1.0 - NoL * NoL));
	return wpos + Ng * (prm.z * texel * sinT) + L * (prm.w * texel);
}

// One hardware 2x2 compare, `offset` atlas texels from `base`, kept inside the tile so no tap reads another view.
float shadowCompare(vec2 base, vec2 offset, float depth, vec4 bounds)
{
	vec2 uv = clamp(base + offset * u_lightParams.z, bounds.xy, bounds.zw);
	return shadow2D(s_shadowAtlas, vec3(uv, depth));
}

// 5x5 tent PCF out of 9 bilinear compares (Castano, "Shadow Mapping Summary", as in The Witness). Smooth and noise-free:
// nothing in the frame resolves the noise of a rotated sample disk, so the penumbra stays clean instead.
float shadowFilter(vec2 uv, float depth, vec4 bounds)
{
	vec2 tc   = uv / u_lightParams.z;                 // in atlas texels
	vec2 base = floor(tc + 0.5);
	vec2 st   = tc + 0.5 - base;
	base      = (base - 0.5) * u_lightParams.z;

	vec3 wu = vec3(4.0 - 3.0 * st.x, 7.0, 1.0 + 3.0 * st.x);
	vec3 wv = vec3(4.0 - 3.0 * st.y, 7.0, 1.0 + 3.0 * st.y);
	vec3 ou = vec3((3.0 - 2.0 * st.x) / wu.x - 2.0, (3.0 + st.x) / wu.y, st.x / wu.z + 2.0);
	vec3 ov = vec3((3.0 - 2.0 * st.y) / wv.x - 2.0, (3.0 + st.y) / wv.y, st.y / wv.z + 2.0);

	float sum =
		  wu.x * wv.x * shadowCompare(base, vec2(ou.x, ov.x), depth, bounds)
		+ wu.y * wv.x * shadowCompare(base, vec2(ou.y, ov.x), depth, bounds)
		+ wu.z * wv.x * shadowCompare(base, vec2(ou.z, ov.x), depth, bounds)
		+ wu.x * wv.y * shadowCompare(base, vec2(ou.x, ov.y), depth, bounds)
		+ wu.y * wv.y * shadowCompare(base, vec2(ou.y, ov.y), depth, bounds)
		+ wu.z * wv.y * shadowCompare(base, vec2(ou.z, ov.y), depth, bounds)
		+ wu.x * wv.z * shadowCompare(base, vec2(ou.x, ov.z), depth, bounds)
		+ wu.y * wv.z * shadowCompare(base, vec2(ou.y, ov.z), depth, bounds)
		+ wu.z * wv.z * shadowCompare(base, vec2(ou.z, ov.z), depth, bounds);
	return sum * (1.0 / 144.0);
}

// How lit an already-biased position is, seen from one shadow view. Outside the view counts as lit.
float shadowView(float view, vec3 pos)
{
	int  vi = int(view);
	vec4 p  = vec4(pos, 1.0);
	vec4 q  = vec4(dot(SHADOW_VIEW(vi, 0), p), dot(SHADOW_VIEW(vi, 1), p), dot(SHADOW_VIEW(vi, 2), p), dot(SHADOW_VIEW(vi, 3), p));
	if (q.w <= 0.0)
		return 1.0;
	vec3 ndc = q.xyz / q.w;
	if (abs(ndc.x) > 1.0 || abs(ndc.y) > 1.0 || ndc.z > 1.0)
		return 1.0;

	vec4 rect   = SHADOW_VIEW(vi, 4);
	vec2 uv     = rect.xy + vec2(0.5 * ndc.x + 0.5, 0.5 - 0.5 * ndc.y) * rect.zw;
	vec4 bounds = vec4(min(rect.xy, rect.xy + rect.zw) + u_lightParams.z,    // one texel inside the tile
	                   max(rect.xy, rect.xy + rect.zw) - u_lightParams.z);
	return shadowFilter(uv, ndc.z, bounds);
}

// The cascade is picked by view depth and cross-faded with the next one over the last 10% of its range, so the seam
// never shows; the last cascade fades out towards the light's shadow distance.
float directionalShadow(Light l, vec3 wpos, vec3 Ng, vec3 L, float viewZ)
{
	int first = int(l.shadowFirst);
	int count = int(l.shadowCount);
	int c = 0;
	for (int i = 0; i < MAX_CASCADES - 1; ++i)
		if (i < count - 1 && viewZ > SHADOW_VIEW(first + i, 6).x)
			c = i + 1;

	float view = l.shadowFirst + float(c);
	float far0 = SHADOW_VIEW(first + c, 6).x;
	float k    = saturate((far0 - viewZ) / (0.1 * far0));   // 0 at the far edge, 1 once 10% inside it
	float s    = shadowView(view, shadowBiasedPos(view, wpos, Ng, L, 1.0));

	if (c < count - 1)
	{
		if (k < 1.0)
			s = mix(shadowView(view + 1.0, shadowBiasedPos(view + 1.0, wpos, Ng, L, 1.0)), s, k);
	}
	else
		s = mix(1.0, s, k);
	return s;
}

// The face is picked from the *biased* position: the bias moves the receiver by a few texels, and picked from the raw
// position that can carry a fragment near a face edge out of the chosen face's frustum, where the lookup returns "lit"
// (a bright seam along the cube's edges). All six faces share one resolution and FOV, so face 0's bias stands for any.
float pointShadow(Light l, vec3 wpos, vec3 Ng, vec3 L, float dist)
{
	vec3 p = shadowBiasedPos(l.shadowFirst, wpos, Ng, L, dist);
	vec3 d = p - l.position;
	vec3 a = abs(d);
	float face;   // +X -X +Y -Y +Z -Z, the order lighting.cpp renders them in
	if      (a.x >= a.y && a.x >= a.z) face = d.x > 0.0 ? 0.0 : 1.0;
	else if (a.y >= a.z)               face = d.y > 0.0 ? 2.0 : 3.0;
	else                               face = d.z > 0.0 ? 4.0 : 5.0;
	return shadowView(l.shadowFirst + face, p);
}

// ----------------------------------------------------------------------------- shading

// Smooth inverse-square falloff that reaches exactly zero at `range` (Karis, UE4). The distance never drops below the
// light's own radius, so a surface touching the bulb stays finite instead of flaring to fp16 infinity.
float rangeAttenuation(float d2, float range)
{
	float r = d2 / (range * range);
	float w = saturate(1.0 - r * r);
	return w * w / max(d2, LOCAL_LIGHT_RADIUS * LOCAL_LIGHT_RADIUS);
}

// Adds one light to both lobes. sinAlpha: sine of the light's angular radius (0 = ideal point light), which widens the
// highlight to the light's size.
void addLight(Surface s, vec3 L, vec3 radiance, float sinAlpha, inout LightAccum acc)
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
	acc.spec += F * (D * Vis) * s.energyComp * e;
	acc.diff += s.diffuse * (1.0 / PI) * e;
}

// Every light reaching the surface. Directional lights are unbounded, so they skip the clusters; local lights come only
// from the fragment's cluster. A light behind the geometric surface can't reach it, whatever the normal map says.
void shadeLights(Surface s, vec3 wpos, vec3 Ng, inout LightAccum acc)
{
	vec4  vp      = mul(u_view, vec4(wpos, 1.0));
	vec4  cp      = mul(u_proj, vp);
	float viewZ   = u_camPos.w * vp.z;                // distance along the camera's forward axis
	bool  shadows = u_lightParams.y > 0.5;

	int nDir = int(u_lightParams.x);
	for (int i = 0; i < MAX_DIR_LIGHTS; ++i)
	{
		if (i >= nDir)
			break;
		Light l = fetchLight(i);
		vec3  L = -l.direction;
		if (dot(Ng, L) <= 0.0)
			continue;
		float vis = 1.0;
		if (shadows && l.shadowFirst >= 0.0)
			vis = directionalShadow(l, wpos, Ng, L, viewZ);
		addLight(s, L, l.color * vis, SUN_SIN_ANGULAR_RADIUS, acc);
	}

	vec2 ndc = cp.xy / cp.w;
	int cx = int(clamp(floor((ndc.x * 0.5 + 0.5) * u_clusterDim.x), 0.0, u_clusterDim.x - 1.0));
	int cy = int(clamp(floor((ndc.y * 0.5 + 0.5) * u_clusterDim.y), 0.0, u_clusterDim.y - 1.0));
	int cz = int(clamp(floor(log2(max(viewZ, u_clusterSlice.z)) * u_clusterSlice.x + u_clusterSlice.y),
	                   0.0, u_clusterDim.z - 1.0));

	int base  = ((cz * int(u_clusterDim.y) + cy) * int(u_clusterDim.x) + cx) * CLUSTER_STRIDE;
	int count = int(b_clusters[base]);

	for (int k = 0; k < MAX_LIGHTS_PER_CLUSTER; ++k)
	{
		if (k >= count)
			break;
		Light l = fetchLight(int(b_clusters[base + 1 + k]));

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
		if (att <= 0.0 || dot(Ng, L) <= 0.0)
			continue;

		float vis = 1.0;
		if (shadows && l.shadowFirst >= 0.0)
		{
			float dist = d2 * invDist;
			if (l.type > 1.5) vis = shadowView(l.shadowFirst, shadowBiasedPos(l.shadowFirst, wpos, Ng, L, dist));
			else              vis = pointShadow(l, wpos, Ng, L, dist);
		}
		addLight(s, L, l.color * (att * vis), saturate(LOCAL_LIGHT_RADIUS * invDist), acc);
	}
}

#endif
