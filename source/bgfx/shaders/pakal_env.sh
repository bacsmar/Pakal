// Reflections of the environment (image-based lighting): the sky and the ground's light, captured into a cube and
// blurred by roughness down its mips (BgfxEnvironment, fs_env_sky.sc, fs_env_filter.sc). A quality level's
// "reflections" turns them on (docs/QUALITY.md); with them off a surface keeps the flat sky sheen it had.

#ifndef PAKAL_ENV_SH
#define PAKAL_ENV_SH

// The cube and its strength only in the shaders built for the reflections (fs_pbr_env, fs_mesh_env...: PAKAL_REFLECTIONS 1):
// in the plain ones the code would cost every lit pixel registers with the reflections off (as hex-tiling's did).
#ifndef PAKAL_REFLECTIONS
#define PAKAL_REFLECTIONS 0
#endif
#if PAKAL_REFLECTIONS
SAMPLERCUBE(s_envMap, 10);
uniform vec4 u_env;   // x: the reflections' strength (0: off), y: the cube's last mip (the roughest)

// The sky and ground in a reflected direction, as blurred as a surface of 'roughness' (0..1) reflects them
vec3 env_sample(vec3 r, float roughness)
{
	return textureCubeLod(s_envMap, r, roughness * u_env.y).rgb;
}

#endif

// How much of a reflection reaches the eye (the split sum's second half), without its lookup table: Karis's analytic
// fit for phones ("Physically Based Shading on Mobile", 2014)
vec3 env_brdf(vec3 f0, float roughness, float ndv)
{
	vec4 r = roughness * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
	float a004 = min(r.x * r.x, exp2(-9.28 * ndv)) * r.x + r.y;
	vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
	return f0 * ab.x + ab.y;
}

// How much of the open sky a point sees, by the light that reaches it: the baked light (probes, lightmap) against the
// plain sky/ground blend. Under an awning or in a room the reflections dim as the ambient light does.
float env_shelter(vec3 ambient, vec3 open)
{
	vec3 luma = vec3(0.299, 0.587, 0.114);
	return clamp(dot(ambient, luma) / max(dot(open, luma), 0.001), 0.0, 1.0);
}

// A reflection that points into the surface (a normal map bent past its face) fades instead of showing the sky
float env_horizon(vec3 r, vec3 faceNormal)
{
	float h = clamp(1.0 + 1.3 * dot(r, faceNormal), 0.0, 1.0);
	return h * h;
}

#endif // PAKAL_ENV_SH
