#ifndef ROJ_PBR_SH
#define ROJ_PBR_SH

// Everything the BRDF needs about the shaded point, computed once per pixel.
struct Surface
{
	vec3  N;            // shading normal (normal-mapped)
	vec3  V;            // towards the eye
	vec3  F0;
	vec3  diffuse;      // diffuse albedo left over after specular took its share (diffuseColor * kD)
	vec3  energyComp;   // multiple-scattering compensation for the specular lobe
	float NoV;
	float alpha;        // roughness^2 after specular anti-aliasing
};

// What the lights add up to.
struct LightAccum
{
	vec3 diff;          // Lambert, already multiplied by Surface.diffuse
	vec3 spec;
};

// GGX. sin2 = 1 - NoH^2 is supplied as |N x H|^2 so it never cancels near the peak.
float D_GGX(float sin2, float NoH, float alpha)
{
	float k = alpha / max(sin2 + NoH * NoH * alpha * alpha, 1e-8);
	return k * k * (1.0 / PI);
}

// Height-correlated Smith visibility (includes 1 / (4 NoL NoV)).
float V_SmithGGXCorrelated(float NoV, float NoL, float alpha)
{
	float a2 = alpha * alpha;
	float gv = NoL * sqrt(NoV * NoV * (1.0 - a2) + a2);
	float gl = NoV * sqrt(NoL * NoL * (1.0 - a2) + a2);
	return 0.5 / max(gv + gl, 1e-5);
}

// A light is not a point: it subtends a small angle (sinAlpha = radius / distance, ~0.00465 for the sun). Treated as an
// ideal point, its highlight on a very smooth surface collapses to a sub-pixel sparkle. Widening the lobe to cover the
// light's disc (Karis, "Real Shading in UE4") turns that sparkle into a mirror image of the right size and radiance.
// Feed the result to D only; V keeps the real alpha. D stays normalised, so no energy factor is needed.
// sinAlpha = 0 returns alpha unchanged.
float lightSizeAlpha(float alpha, float sinAlpha, float VoH)
{
	return sqrt(saturate(alpha * alpha + 0.25 * sinAlpha * (3.0 * alpha + sinAlpha) / (VoH + 0.001)));
}

vec3 F_Schlick(vec3 F0, float VoH)
{
	float f = pow(1.0 - VoH, 5.0);
	return F0 + (vec3_splat(1.0) - F0) * f;
}

// Karis' analytic split-sum fit: directional albedo of the specular lobe = F0 * x + y.
vec2 dfgApprox(float roughness, float NoV)
{
	vec4 c0 = vec4(-1.0, -0.0275, -0.572,  0.022);
	vec4 c1 = vec4( 1.0,  0.0425,  1.04,  -0.04);
	vec4 r  = roughness * c0 + c1;
	float a004 = min(r.x * r.x, exp2(-9.28 * NoV)) * r.x + r.y;
	return vec2(-1.04, 1.04) * a004 + r.zw;
}

// Jimenez et al.: light bounced between occluders brightens AO, more so on bright albedo.
vec3 multiBounceAO(float ao, vec3 albedo)
{
	vec3 a =  2.0404 * albedo - 0.3324;
	vec3 b = -4.7951 * albedo + 0.6417;
	vec3 c =  2.7552 * albedo + 0.6903;
	return max(vec3_splat(ao), ((ao * a + b) * ao + c) * ao);
}

// How much of the ambient occlusion also blocks the specular lobe: little at grazing angles and on smooth surfaces,
// whose reflection comes from a narrow cone (Lagarde & de Rousiers, "Moving Frostbite to PBR").
float specularOcclusion(float NoV, float ao, float alpha)
{
	return saturate(pow(NoV + ao, exp2(-16.0 * alpha - 1.0)) - 1.0 + ao);
}

// Where a rough surface's environment reflection really comes from: between the mirror direction and the normal (Frostbite).
vec3 dominantSpecularDir(vec3 N, vec3 R, float roughness)
{
	float s = 1.0 - roughness;
	return normalize(mix(N, R, s * (sqrt(s) + roughness)));
}

#endif
