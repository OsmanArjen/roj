$input v_texcoord0, v_normal, v_tangent, v_bitangent, v_wpos

#include "bgfx_shader.sh"
#include "common.sh"
#include "pbr.sh"
#include "lights.sh"

SAMPLER2D(u_albedo,            0);   // sRGB:   rgb = base color, a = opacity
SAMPLER2D(u_normal,            1);   // linear: tangent-space normal (RG is enough)
SAMPLER2D(u_metallicroughness, 2);   // linear: g = roughness, b = metallic
SAMPLER2D(u_emissive,          3);   // sRGB
SAMPLER2D(u_occlusion,         4);   // linear: r = occlusion

uniform vec4 u_baseColorFactor;
uniform vec4 u_emissiveFactor;
uniform vec4 u_materialParams;       // x metallic, y roughness, z normalScale, w occlusionStrength
uniform vec4 u_alphaParams;          // x alphaCutoff, y mode (0 opaque, 1 mask, 2 blend), z doubleSided

#define MIN_ROUGHNESS  0.045         // real lights have a size, so the old 0.1 floor is no longer needed
#define NORMAL_FLIP_Y  0
#define HORIZON_FADE   1.3           // how quickly reflections fade out as they dip below the geometric surface

#define SPEC_AA_SIGMA2 0.15915494
#define SPEC_AA_KAPPA  0.18

vec3 perturbNormal(vec3 Ng, vec3 T, vec3 B, vec3 tn)
{
	T  = T - Ng * dot(Ng, T);
	T *= inversesqrt(max(dot(T, T), 1e-30));
	B  = B - Ng * dot(Ng, B) - T * dot(T, B);
	B *= inversesqrt(max(dot(B, B), 1e-30));
	return normalize(T * tn.x + B * tn.y + Ng * tn.z);
}

void main()
{
	// ---------------------------------------------------------------- material
	vec4  baseTex = texture2D(u_albedo,            v_texcoord0);
	vec2  mrTex   = texture2D(u_metallicroughness, v_texcoord0).gb;
	vec2  nrmTex  = texture2D(u_normal,            v_texcoord0).xy;
	vec3  emTex   = texture2D(u_emissive,          v_texcoord0).rgb;
	float aoTex   = texture2D(u_occlusion,         v_texcoord0).r;

	vec3  albedo    = srgbToLinear(baseTex.rgb) * u_baseColorFactor.rgb;
	float opacity   = baseTex.a * u_baseColorFactor.a;
	float roughness = clamp(mrTex.x * u_materialParams.y, MIN_ROUGHNESS, 1.0);
	float metallic  = saturate(mrTex.y * u_materialParams.x);
	float matAO     = 1.0 + u_materialParams.w * (aoTex - 1.0);
	vec3  emissive  = srgbToLinear(emTex) * u_emissiveFactor.xyz;

	// Masked surfaces cut out; opaque and masked ones then write full coverage. Must match fs_depth_mask.
	if (u_alphaParams.y > 0.5 && u_alphaParams.y < 1.5 && opacity < u_alphaParams.x)
		discard;
	if (u_alphaParams.y < 1.5)
		opacity = 1.0;

	// ------------------------------------------------------------------ normal
	vec2 nxy = nrmTex * 2.0 - 1.0;
#if NORMAL_FLIP_Y
	nxy.y = -nxy.y;
#endif
	vec3 tn = vec3(nxy * u_materialParams.z, sqrt(max(1.0 - dot(nxy, nxy), 1e-4)));

	vec3 Ng = normalize(v_normal);
	vec3 Tg = v_tangent;
	vec3 Bg = v_bitangent;
	if (u_alphaParams.z > 0.5 && !gl_FrontFacing)
	{
		// Double-sided: light the side that faces us. The whole tangent frame flips with the face (as in glTF),
		// so the back shading normal is exactly the negated front one. Flipping Ng alone mirrors the bumps and
		// lights normal-mapped back faces as if they were dented the other way.
		Ng = -Ng;  Tg = -Tg;  Bg = -Bg;
	}
	vec3 N = perturbNormal(Ng, Tg, Bg, tn);
	vec3 V = normalize(u_camPos.xyz - v_wpos);

	// ------------------------------------------------- roughness (specular AA)
	float alpha = roughness * roughness;
	vec3  dNdx  = dFdx(N);
	vec3  dNdy  = dFdy(N);
	float variance = SPEC_AA_SIGMA2 * (dot(dNdx, dNdx) + dot(dNdy, dNdy));
	alpha     = sqrt(saturate(alpha * alpha + min(2.0 * variance, SPEC_AA_KAPPA)));
	roughness = sqrt(alpha);

	// ------------------------------------------------------------ shading terms
	float NoV = max(dot(N, V), 1e-4);

	vec3 diffuseColor = albedo * (1.0 - metallic);
	vec3 F0           = mix(vec3_splat(0.04), albedo, metallic);

	vec2 dfg        = dfgApprox(roughness, NoV);
	vec3 specDFG    = F0 * dfg.x + dfg.y;
	vec3 energyComp = vec3_splat(1.0) + F0 * (1.0 / max(dfg.x + dfg.y, 1e-3) - 1.0);
	vec3 kD         = saturate(vec3_splat(1.0) - specDFG);

	Surface s;
	s.N = N;  s.V = V;  s.F0 = F0;
	s.diffuse    = diffuseColor * kD;
	s.energyComp = energyComp;
	s.NoV        = NoV;
	s.alpha      = alpha;

	// ------------------------------------------------------------- direct light
	float viewZ = u_camPos.w * mul(u_view, vec4(v_wpos, 1.0)).z;   // distance along the camera's forward axis
	vec3 diff = vec3_splat(0.0);
	vec3 spec = vec3_splat(0.0);
	shadeLights(s, v_wpos, Ng, viewZ, gl_FragCoord.xy, diff, spec);

	// ------------------------------------------------------------------ ambient
	// Occlusion only affects indirect light, as in glTF. Baked and screen-space AO describe
	// the same shadowing, so take the darker instead of multiplying them.
	float ssao = texture2D(s_ssao, gl_FragCoord.xy * u_viewTexel.xy).r;
	float occ  = min(matAO, ssao);

	vec3  R  = reflect(-V, N);
	float sm = 1.0 - roughness;
	vec3  Rd = normalize(mix(N, R, sm * (sqrt(sm) + roughness)));   // dominant specular direction

	vec3 irradiance  = textureCube(s_irradiance, N).rgb * u_envParams.x;
	vec3 prefiltered = textureCubeLod(s_prefiltered, Rd, roughness * u_envParams.y).rgb * u_envParams.x;

	float specOcc = saturate(pow(NoV + occ, exp2(-16.0 * alpha - 1.0)) - 1.0 + occ);

	// Horizon occlusion: a normal map can swing the reflection vector below the real surface, where the
	// environment map shows whatever is behind the mesh. Fade that out (Lagarde, Frostbite). Costs nothing on
	// smooth, unperturbed surfaces: R . Ng is positive there, so the factor is 1.
	float horizon = saturate(1.0 + HORIZON_FADE * dot(R, Ng));
	specOcc *= horizon * horizon;

	vec3 ambientDiffuse = s.diffuse * irradiance * multiBounceAO(occ, diffuseColor);
	vec3 ambientSpec    = prefiltered * specDFG * energyComp * specOcc;

	// ------------------------------------------------------------------- output
	// Premultiplied: opacity scales what the surface scatters, never its mirror-like reflection
	// (opacity is 1 unless the material blends, so opaque output is unchanged).
	vec3 color = (diff + ambientDiffuse + emissive) * opacity + spec + ambientSpec;
	// Keep fp16 finite so bloom can't smear infinities, and drop NaNs (max returns the non-NaN operand on the GPUs
	// bgfx targets) so one bad pixel can't turn into a black or white blotch once the bloom blur spreads it.
	gl_FragColor = vec4(min(max(color, vec3_splat(0.0)), vec3_splat(60000.0)), opacity);
}