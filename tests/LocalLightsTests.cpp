// LocalLightsTests: which local lights a frame draws and how they are packed for the shaders (LocalLights.h). The ones
// whose light reaches nearest the focus, at most the limit; none past the reach; a light fades over the last share of the
// reach; a spot keeps its cone and a point light none. No GPU.

#include "LocalLights.h"

#include <cmath>
#include <cstdio>
#include <vector>

using Pakal::LocalLight;

namespace
{
	int g_failures = 0;

	void check(bool condition, const char* description)
	{
		std::printf("%s %s\n", condition ? "[ OK ]" : "[FAIL]", description);
		if (!condition) ++g_failures;
	}

	LocalLight point(float x, float z, float range = 5.0f, float intensity = 1.0f)
	{
		LocalLight light;
		light.position[0] = x; light.position[1] = 2.0f; light.position[2] = z;
		light.range = range;
		light.intensity = intensity;
		light.color[0] = 1.0f; light.color[1] = 0.5f; light.color[2] = 0.25f;
		return light;
	}

	bool near(float a, float b) { return std::fabs(a - b) < 1e-4f; }
}

int main()
{
	const float focus[3] = { 0.0f, 0.0f, 0.0f };
	float out[Pakal::kMostLocalLights * Pakal::kLocalLightVec4s * 4] = {};
	const int stride = Pakal::kLocalLightVec4s * 4;

	// the nearest first, at most the limit
	std::vector<LocalLight> lights = { point(30.0f, 0.0f), point(3.0f, 0.0f), point(12.0f, 0.0f), point(7.0f, 0.0f) };
	int count = Pakal::pack_local_lights(lights, focus, 2, 40.0f, 0.0f, out);
	check(count == 2, "the limit: two of four lights");
	check(near(out[0], 3.0f) && near(out[stride], 7.0f), "the two whose light reaches nearest the focus, nearest first");

	// a wide light reaches nearer than a small one at the same place
	lights = { point(10.0f, 0.0f, 2.0f), point(12.0f, 0.0f, 9.0f) };
	count = Pakal::pack_local_lights(lights, focus, 1, 40.0f, 0.0f, out);
	check(count == 1 && near(out[0], 12.0f), "its reach counts: a wide light farther off goes before a small one nearer");

	// none past the reach; none without range or intensity
	lights = { point(60.0f, 0.0f), point(1.0f, 0.0f, 0.0f), point(1.0f, 0.0f, 5.0f, 0.0f) };
	count = Pakal::pack_local_lights(lights, focus, 8, 40.0f, 0.2f, out);
	check(count == 0, "a light past the reach, one with no range and one with no intensity are left out");

	// the fade: full light up to (1 - fade) of the reach, then less, none at the reach
	const float level[3] = { 0.0f, 2.0f, 0.0f };   // (the focus at the lights' height: distances along the ground)
	lights = { point(5.0f + 20.0f, 0.0f) };   // its light 20 m from the focus (range 5)
	count = Pakal::pack_local_lights(lights, level, 8, 40.0f, 0.25f, out);
	check(count == 1 && near(out[4], 1.0f) && near(out[5], 0.5f), "within the reach's first 75%: its full color");
	lights = { point(5.0f + 35.0f, 0.0f) };   // 35 m: halfway through the last 10 m
	count = Pakal::pack_local_lights(lights, level, 8, 40.0f, 0.25f, out);
	check(count == 1 && near(out[4], 0.5f) && near(out[6], 0.125f), "halfway through the fade: half its light");

	// the packing: position and 1 / range; color times intensity; a point light marks its cone off
	lights = { point(1.0f, -2.0f, 4.0f, 2.0f) };
	count = Pakal::pack_local_lights(lights, focus, 8, 40.0f, 0.0f, out);
	check(count == 1 && near(out[1], 2.0f) && near(out[2], -2.0f) && near(out[3], 0.25f), "position and 1 / range");
	check(near(out[4], 2.0f) && near(out[5], 1.0f) && near(out[6], 0.5f), "color times intensity");
	check(near(out[7], -2.0f) && near(out[11], -2.0f), "a point light has no cone");

	// a spot: its direction normalized, the cosines of its inner and outer angles
	LocalLight spot = point(0.0f, 0.0f);
	spot.type = LocalLight::Type::Spot;
	spot.direction[0] = 0.0f; spot.direction[1] = -3.0f; spot.direction[2] = 0.0f;
	spot.innerAngle = 20.0f;
	spot.outerAngle = 40.0f;
	lights = { spot };
	count = Pakal::pack_local_lights(lights, focus, 8, 40.0f, 0.0f, out);
	check(count == 1 && near(out[8], 0.0f) && near(out[9], -1.0f) && near(out[10], 0.0f), "a spot's direction, normalized");
	check(near(out[7], std::cos(20.0f * 3.14159265f / 180.0f)) && near(out[11], std::cos(40.0f * 3.14159265f / 180.0f)),
		"a spot's inner and outer cosines");

	// never more than the shaders hold
	lights.assign(20, point(1.0f, 1.0f));
	count = Pakal::pack_local_lights(lights, focus, 50, 40.0f, 0.0f, out);
	check(count == Pakal::kMostLocalLights, "never more than kMostLocalLights");

	std::printf("%s\n", g_failures ? "SOME FAILED" : "all passed");
	return g_failures ? 1 : 0;
}
