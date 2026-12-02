#ifndef PAKAL_LOCAL_LIGHTS_SH
#define PAKAL_LOCAL_LIGHTS_SH

// Local lights (LocalLights.h, docs/LIGHTS.md): point lights and spots besides the sun, packed once a frame by
// pack_local_lights, three vec4 each. Built only into the _lights variants (#define PAKAL_LIGHTS 1 before the include),
// which the engine draws with on a frame that has a light; the plain lit shaders carry none of it.
//   [0] xyz position (render space), w 1 / range
//   [1] rgb color * intensity (* its fade near the reach), w a spot's cos(inner angle), -2 for a point light
//   [2] xyz a spot's direction, w its cos(outer angle)
#if PAKAL_LIGHTS
#define PAKAL_MOST_LOCAL_LIGHTS 8
uniform vec4 u_localLights[24];
uniform vec4 u_localLightCount;   // x: how many of them this frame

// The light they bring to a surface at 'worldPos' facing 'normal', as a color to multiply by the albedo. 'wrap' lets the
// light reach a little past the terminator (soft, as the sun's). Each falls off smoothly to none at its range (a windowed
// inverse square: bright near it, no edge where it ends).
vec3 local_lights(vec3 worldPos, vec3 normal, float wrap)
{
	vec3 sum = vec3_splat(0.0);
	for (int i = 0; i < PAKAL_MOST_LOCAL_LIGHTS; ++i)
	{
		if (float(i) >= u_localLightCount.x)
		{
			break;
		}
		vec4 a = u_localLights[i * 3];
		vec4 b = u_localLights[i * 3 + 1];
		vec4 c = u_localLights[i * 3 + 2];
		vec3 d = a.xyz - worldPos;
		float dist = length(d);
		float x = clamp(dist * a.w, 0.0, 1.0);
		float window = 1.0 - x * x;
		float falloff = window * window / (1.0 + 16.0 * x * x);
		vec3 l = d / max(dist, 0.0001);
		float ndl = clamp((dot(normal, l) + wrap) / (1.0 + wrap), 0.0, 1.0);
		float cone = b.w < -1.5 ? 1.0 : smoothstep(c.w, b.w, dot(-l, c.xyz));
		sum += b.rgb * (falloff * ndl * cone);
	}
	return sum;
}
#endif // PAKAL_LIGHTS

#endif
