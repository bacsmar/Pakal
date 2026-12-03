// The body of fs_pbr.sc and fs_pbr_hex.sc (the same shader with hex-tiling built in: PAKAL_HEX_TILING 1)
#include <bgfx_shader.sh>
#include "pakal_cutout.sh"
#include "pakal_precision.sh"
#include "pakal_lighting.sh"
#include "pakal_local_lights.sh"
#include "pakal_env.sh"

SAMPLER2D(s_texColor, 0);
PAKAL_SAMPLER2D_HIGH(s_texNormal, 1);
PAKAL_SAMPLER2D_HIGH(s_texOrm, 2);

uniform vec4 u_lightDir;      // xyz: direction the light travels (from the light into the scene)
uniform vec4 u_lightColor;    // rgb: light color
uniform vec4 u_ambient;       // rgb: ambient color from above (the sky)
uniform vec4 u_ambientGround; // rgb: ambient color from below (the light bounced by the ground)
uniform vec4 u_tint;          // material color multiplier
uniform vec4 u_material;      // x: alpha test reference (0 = off), y: keep the texture alpha, z: unlit, w: dithered opacity, -1 for alpha-to-coverage
uniform vec4 u_cut;       // a model cut away (MeshComponent3D_Bgfx::set_fade_cut): x: the height (world y) above which
                          // nothing is drawn, y: the rim under it (m), drawn flat in u_cutColor; w: 1 = on
uniform vec4 u_cutColor;
uniform vec4 u_ground;        // x: how much a second, turned read of the texture breaks its tiling, y: the macro variation (0: off),
							// z: 1 + the hex tiles' turn on a detiled texture (0: off), w: the same for the mix layers (MeshComponent3D_Bgfx::ground_uniform)
uniform vec4 u_waterColors[3];   // water: deep, between, shallow (its material's: a sea's turquoise, a marsh's mud green)
uniform vec4 u_uvScroll;      // z: water (how much it reflects the sky; 0 for the rest), w: its clock in seconds
uniform vec4 u_pbr;           // x: 1 = the ORM texture's red is the occlusion, y: the metalness factor, z: the roughness factor (glTF's)

// Metal-rough shading for the models that come with a normal map and an ORM texture (occlusion, roughness, metalness in
// R, G, B): GGX for the sun's highlight, the baked occlusion on the ambient light, a little sky reflection on shiny surfaces
void main()
{
	vec4 texel;
#if PAKAL_HEX_TILING
	if (u_ground.z > 0.0)
	{
		// hex-tiling (a quality level's hexTiling on a detiled ground): three reads that never line up
		HEX_TILE(texel, s_texColor, v_texcoord0, u_ground.z - 1.0);   // (z: 1 + how far each tile turns)
		texel = ground_macro(texel, v_worldpos.xz, u_ground);
	}
	else
#endif
	{
		texel = texture2D(s_texColor, v_texcoord0);
		if (u_ground.x + u_ground.y > 0.0)
		{
			texel = ground_detile(texel, texture2D(s_texColor, ground_second_uv(v_texcoord0)), v_worldpos.xz, u_ground);
		}
	}
	texel = ground_mix(texel, v_worldpos.xz, u_ground.w);
	texel = paint_texel(texel, v_texcoord0);
	vec4 albedo = texel * u_tint;
	// the alpha written (a blended material keeps its texture's; the water's shore fades it below)
	float outputAlpha = mix(1.0, albedo.a, u_material.y);
	// the cutout follows the texture alone: a faded model (u_tint.a) keeps its leaves
	if (u_material.x > 0.0)
	{
		// the alpha lifted by its mip level (pakal_cutout.sh): the coverage and the discard alike
		float alpha = cutout_alpha(texel.a, v_texcoord0);
		if (u_material.w < 0.0)
		{
			outputAlpha = clamp(0.5 + (alpha - u_material.x) / max(fwidth(alpha), 0.001), 0.0, 1.0);
		}
		else if (alpha < u_material.x)
		{
			discard;
		}
	}
	// cut away: nothing above the cut; the band under it flat in the rim's color, so the edge reads from above
	if (u_cut.w > 0.0)
	{
		if (v_worldpos.y > u_cut.x)
		{
			discard;
		}
		if (v_worldpos.y > u_cut.x - u_cut.y)
		{
			gl_FragColor = vec4(u_cutColor.rgb, 1.0);
			return;
		}
	}
	// a model faded by dithering leaves out the pixels of a 4x4 pattern above its opacity (u_material.w)
	if (u_material.w > 0.0)
	{
		vec2 p = mod(floor(gl_FragCoord.xy), 4.0);
		vec2 a = mod(p, 2.0);
		vec2 b = floor(p * 0.5);
		float inner = 2.0 * a.x + 3.0 * a.y - 4.0 * a.x * a.y;
		float outer = 2.0 * b.x + 3.0 * b.y - 4.0 * b.x * b.y;
		if ((4.0 * inner + outer + 0.5) / 16.0 > u_material.w)
		{
			discard;
		}
	}

	// a faded (blended) model, mostly see-through: a flat color from the ambient and a share of the sun, without the shadows,
	// the lightmap, the probes or the reflections. A building that fills the screen blends layers of these, and each costs
	// the whole lighting otherwise.
	if (u_material.z > 1.5)
	{
		gl_FragColor = vec4(albedo.rgb * (u_ambient.rgb * 0.75 + u_lightColor.rgb * 0.12), outputAlpha);
		return;
	}

	if (u_uvScroll.z > 0.0)
	{
		// water: turquoise where it is shallow (v_texcoord1.x: 1 by the shore, 0 out at sea; a sea without it is deep),
		// its own color farther out
		// (three stops, as a stylized water graph blends its depth colors: deep, mid, shallow)
		float shore = clamp(v_texcoord1.x, 0.0, 1.0);
		vec3 water = mix(u_waterColors[0].rgb, u_waterColors[1].rgb, smoothstep(0.0, 0.4, shore));
		water = mix(water, u_waterColors[2].rgb, smoothstep(0.4, 0.9, shore));
		albedo.rgb = mix(albedo.rgb, water, 0.9);
	}
	vec3 orm = texture2D(s_texOrm, v_texcoord0).rgb;
	// glTF's metallic-roughness texture: roughness in G, metalness in B, each times its factor; the red is the occlusion
	// only when the material says so (its occlusionTexture is the same image)
	float occlusion = mix(1.0, orm.r, u_pbr.x);
	// Matte masked foliage keeps broad highlights on narrow leaves.
	float roughness = clamp(orm.g * u_pbr.z, u_style.x < 0.0 ? 0.85 : 0.06, 1.0);
	float metal = clamp(orm.b * u_pbr.y, 0.0, 1.0);

	// Normal map: tangent space, green up (the glTF convention)
	vec3 n = normalize(v_normal);
	vec3 t = normalize(v_tangent - n * dot(n, v_tangent));
	vec3 b = cross(n, t);
	vec3 tn = texture2D(s_texNormal, v_texcoord0).xyz * 2.0 - 1.0;
	if (u_uvScroll.z > 0.0)
	{
		// water: the ripples' map read twice, its places wobbled by sines of the world position at two wavelengths and
		// speeds (no sheet sliding one way: they interfere into ripples that come and go)
		float time = u_uvScroll.w;
		vec2 wobble0 = sin(v_worldpos.zx * 0.45 + time * vec2(0.9, 0.7)) * 0.035;
		vec2 wobble1 = sin(v_worldpos.zx * 0.27 - time * vec2(0.6, 0.8)) * 0.05;
		vec3 n0 = texture2D(s_texNormal, v_texcoord0 + wobble0).xyz;
		vec3 n1 = texture2D(s_texNormal, v_texcoord0 * 1.43 + vec2(0.37, 0.61) + wobble1).xyz;
		tn = n0 + n1 - 1.0;
		tn = normalize(vec3(tn.xy * 1.3, tn.z));
	}
	vec3 normal = normalize(t * tn.x + b * tn.y + n * tn.z);
	float waterNoise = clamp(tn.x * 1.6 + 0.5, 0.0, 1.0);

	vec3 l = -normalize(u_lightDir.xyz);
	vec3 eye = mul(u_invView, vec4(0.0, 0.0, 0.0, 1.0)).xyz;
	vec3 v = normalize(eye - v_worldpos);
	vec3 h = normalize(l + v);
	float visibility = sun_visibility(v_worldpos, n);

	float ndl = clamp((dot(normal, l) + 0.25) / 1.25, 0.0, 1.0);
	float ndh = max(dot(normal, h), 0.0);
	float ndv = max(dot(normal, v), 0.001);
	float vdh = max(dot(v, h), 0.0);

	// GGX distribution, Schlick fresnel, a cheap visibility term
	float a = roughness * roughness;
	float a2 = a * a;
	float denom = ndh * ndh * (a2 - 1.0) + 1.0;
	float distribution = a2 / (3.14159265 * denom * denom);
	vec3 f0 = mix(vec3_splat(0.04), albedo.rgb, metal);
	vec3 fresnel = f0 + (vec3_splat(1.0) - f0) * pow(1.0 - vdh, 5.0);
	float vis = 0.5 / (ndl * (ndv * (1.0 - a) + a) + ndv * (ndl * (1.0 - a) + a) + 0.0001);
	vec3 specular = distribution * vis * fresnel * max(dot(normal, l), 0.0);

	vec3 diffuseColor = albedo.rgb * (1.0 - metal);
	vec3 ambient = ambient_light(v_worldpos, normal, u_ambient.rgb, u_ambientGround.rgb);
	apply_lightmap(v_texcoord1, ambient, visibility);
	vec3 direct = u_lightColor.rgb * visibility;
	vec3 color = diffuseColor * (ambient * occlusion + direct * ndl) + direct * specular;
	// the local lights (torches, lanterns, a shot's flash): their diffuse light, on the occlusion as the ambient
#if PAKAL_LIGHTS
	color += diffuseColor * local_lights(v_worldpos, normal, 0.25) * occlusion;
#endif
#if PAKAL_REFLECTIONS
	if (u_env.x > 0.0 && u_uvScroll.z <= 0.0)
	{
		// the environment reflected (pakal_env.sh): sharp on smooth surfaces, blurred on rough ones, a metal tinted by its
		// color; dimmed where the baked light says the sky is hidden and where the reflection points into the surface
		vec3 r = reflect(-v, normal);
		vec3 open = mix(u_ambientGround.rgb, u_ambient.rgb, normal.y * 0.5 + 0.5);
		float hidden = env_shelter(ambient, open) * env_horizon(r, n);
		color += env_sample(r, roughness) * env_brdf(f0, roughness, ndv) * occlusion * hidden * u_env.x;
	}
	else
#endif
	{
		// sky reflection: strongest at grazing angles and on smooth surfaces (a metal gets a dim share of the ambient in its
		// color; its real reflection is the cube's, with the reflections on). Nothing more here: a metal's fuller fallback
		// (a reflected direction, a smoothstep, the BRDF fit's exp2) cost an Adreno 650 3 ms a frame on every lit pixel,
		// metal or not, branch or no branch (tests/EnvironmentTests.cpp keeps it out).
		float reflectance = pow(1.0 - ndv, 4.0) * (1.0 - roughness) + metal * (1.0 - roughness) * 0.5;
		color += u_ambient.rgb * f0 * reflectance * occlusion * 0.45;
	}
	if (u_uvScroll.z > 0.0)
	{
		// water: the sky reflected about the rippled normal (its color from the ambient's: above bright, near the horizon
		// paler), more at grazing angles (fresnel), over the water's own color
		vec3 r = reflect(-v, normal);
		vec3 sky = mix(u_ambientGround.rgb * 1.2 + u_lightColor.rgb * 0.25, u_ambient.rgb * 1.6, clamp(r.y * 1.5, 0.0, 1.0));
		float facing = pow(1.0 - ndv, 3.0);
		color = mix(color, sky, clamp(u_uvScroll.z * (0.25 + 0.75 * facing), 0.0, 0.9));
		// foam: a band along the shore that breathes in and out (its edge slides with the clock and the wave's phase along
		// the coast), broken up by the ripples' noise, and a few flecks on the crests farther out
		float shoreNow = clamp(v_texcoord1.x, 0.0, 1.0);
		float shoreFade = u_waterColors[2].w;
		if (shoreFade > 0.0 && u_material.y > 0.0)
		{
			float depth = (1.0 - shoreNow) * 2.0;
			outputAlpha *= smoothstep(0.0, shoreFade, depth);
		}
		float edge = 0.88 + 0.05 * sin(u_uvScroll.w * 0.8 + v_worldpos.x * 0.21 + v_worldpos.z * 0.17);
		float band = smoothstep(edge - 0.04, edge + 0.03, shoreNow);
		float lace = smoothstep(0.42, 0.62, waterNoise + (shoreNow - edge) * 1.4);
		float crest = smoothstep(0.80, 0.95, waterNoise) * smoothstep(0.1, 0.5, shoreNow) * 0.5;
		float foam = clamp(band * lace + crest, 0.0, 1.0);
		// caustics: a bright web on the shallows, from the same ripples (it drifts as they do)
		float web = smoothstep(0.60, 0.74, waterNoise) * smoothstep(0.5, 0.9, shoreNow);
		float detail = shoreFade > 0.0 ? 0.22 : 1.0;
		color += vec3(0.10, 0.16, 0.12) * web * detail * (0.4 + 0.6 * visibility);
		color = mix(color, vec3(0.92, 0.97, 0.97) * (u_ambient.rgb * 0.9 + u_lightColor.rgb * 0.6 * visibility), foam * (0.85 * detail));
	}
	color = mix(color, albedo.rgb, u_material.z);

	gl_FragColor = vec4(color, outputAlpha);
}
