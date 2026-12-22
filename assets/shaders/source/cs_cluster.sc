// Light binning: one thread per cluster. Tests every local light's sphere against the cluster's view-space
// bounding box and writes the ones that touch it. Lights arrive nearest-first, so a full cluster drops the farthest.
#include "bgfx_compute.sh"
#include "clusters.sh"

BUFFER_RO(b_lights,   vec4, 0);   // only the first vec4 of each light (position, range) is read here
BUFFER_RW(b_clusters, uint, 1);   // write-only in practice; RW because the write-only macro's name differs between bgfx versions

uniform vec4 u_camPos;         // w = view-space forward sign
uniform vec4 u_lightParams;    // x = directional count (locals start there), w = total light count
uniform vec4 u_clusterDim;     // xyz = tiles in x, tiles in y, depth slices
uniform vec4 u_clusterSlice;   // x = log2 scale, y = log2 bias
uniform vec4 u_clusterProj;    // xy = 1 / P00, 1 / P11; zw = projection centre offset

NUM_THREADS(64, 1, 1)
void main()
{
	uvec3 dim     = uvec3(u_clusterDim.xyz);
	uint  cluster = gl_GlobalInvocationID.x;
	if (cluster >= dim.x * dim.y * dim.z)
		return;

	uvec3 cell = uvec3(cluster % dim.x, (cluster / dim.x) % dim.y, cluster / (dim.x * dim.y));

	// Bounding box of the cluster: its screen tile taken at its near and far depth.
	vec2  ndc0  = vec2(cell.xy) / u_clusterDim.xy * 2.0 - 1.0;
	vec2  ndc1  = vec2(cell.xy + uvec2(1u, 1u)) / u_clusterDim.xy * 2.0 - 1.0;
	float dNear = exp2((float(cell.z) - u_clusterSlice.y) / u_clusterSlice.x);
	float dFar  = exp2((float(cell.z + 1u) - u_clusterSlice.y) / u_clusterSlice.x);

	vec2 a  = (ndc0 - u_clusterProj.zw) * u_clusterProj.xy;   // view-space x, y per unit of depth
	vec2 b  = (ndc1 - u_clusterProj.zw) * u_clusterProj.xy;
	vec2 lo = min(min(a * dNear, a * dFar), min(b * dNear, b * dFar));
	vec2 hi = max(max(a * dNear, a * dFar), max(b * dNear, b * dFar));

	float zNear  = u_camPos.w * dNear;
	float zFar   = u_camPos.w * dFar;
	vec3  boxMin = vec3(lo, min(zNear, zFar));
	vec3  boxMax = vec3(hi, max(zNear, zFar));

	uint base  = cluster * uint(CLUSTER_STRIDE);
	uint count = 0u;
	int  total = int(u_lightParams.w);
	for (int i = int(u_lightParams.x); i < total; ++i)
	{
		if (count >= uint(MAX_LIGHTS_PER_CLUSTER))
			break;
		vec4 sphere = b_lights[i * LIGHT_STRIDE];
		vec3 centre = mul(u_view, vec4(sphere.xyz, 1.0)).xyz;
		vec3 gap    = centre - clamp(centre, boxMin, boxMax);
		if (dot(gap, gap) <= sphere.w * sphere.w)
		{
			b_clusters[base + 1u + count] = uint(i);
			count += 1u;
		}
	}
	b_clusters[base] = count;
}
