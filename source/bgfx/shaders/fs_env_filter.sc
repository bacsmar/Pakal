$input v_dir

#include <bgfx_shader.sh>

SAMPLERCUBE(s_envSource, 0);
uniform vec4 u_envFilter;   // x: the roughness this mip holds, y: the source's face size (texels), z: the source's last mip

// One mip of the environment cube (BgfxEnvironment): the sky blurred as a surface of this roughness reflects it, GGX
// importance sampling with the view along the normal (the split sum's usual guess). Each sample reads the source at the
// mip its share of the sphere covers, so a few samples see the sun without sparkling. Run once per capture, on a cube of
// 64 or 128 texels a side: its cost is not a frame's.
void main()
{
	vec3 n = normalize(v_dir);
	float roughness = u_envFilter.x;
	if (roughness < 0.01)
	{
		gl_FragColor = vec4(textureCubeLod(s_envSource, n, 0.0).rgb, 1.0);
		return;
	}
	vec3 upVector = abs(n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
	vec3 tangentX = normalize(cross(upVector, n));
	vec3 tangentY = cross(n, tangentX);
	float a = roughness * roughness;
	float a2 = a * a;
	float texelSolidAngle = 4.0 * 3.14159265 / (6.0 * u_envFilter.y * u_envFilter.y);
	vec3 sum = vec3_splat(0.0);
	float weight = 0.0;
	for (int i = 0; i < 32; ++i)
	{
		// a low-discrepancy point (a golden-ratio spiral; no integer bit tricks, for every shader language bgfx builds for)
		float u = (float(i) + 0.5) / 32.0;
		float phi = 6.28318531 * fract(float(i) * 0.61803399);
		float cosTheta = sqrt((1.0 - u) / (1.0 + (a2 - 1.0) * u));
		float sinTheta = sqrt(max(1.0 - cosTheta * cosTheta, 0.0));
		vec3 h = tangentX * (sinTheta * cos(phi)) + tangentY * (sinTheta * sin(phi)) + n * cosTheta;
		vec3 l = 2.0 * dot(n, h) * h - n;
		float ndl = dot(n, l);
		if (ndl > 0.0)
		{
			// the GGX density of this half vector (with the view along the normal: n.h = v.h)
			float d = (cosTheta * cosTheta) * (a2 - 1.0) + 1.0;
			float pdf = a2 / (3.14159265 * d * d) * 0.25;
			float sampleSolidAngle = 1.0 / (32.0 * pdf + 0.0001);
			float lod = clamp(0.5 * log2(sampleSolidAngle / texelSolidAngle) + 1.0, 0.0, u_envFilter.z);
			sum += textureCubeLod(s_envSource, l, lod).rgb * ndl;
			weight += ndl;
		}
	}
	gl_FragColor = vec4(sum / max(weight, 0.0001), 1.0);
}
