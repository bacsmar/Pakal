// LightSpecTests: a local light as a game's data (topdown/view/LightSpec.h). It reads its kind, color, intensity, range,
// cone, height, offset, flicker and hours; it refuses what is not a light; it shines within its hours (over midnight too)
// and fades at their ends; placed at its owner, its offset turns with the owner and it lands in render space (z south); a
// spot points ahead and down; a flame wavers within its amount.

#include "topdown/view/LightSpec.h"

#include <cmath>
#include <cstdio>
#include <string>

using Pakal::LocalLight;
using Pakal::TopDown::LightSpec;

namespace
{
	int g_failures = 0;

	void check(bool condition, const char* description)
	{
		std::printf("%s %s\n", condition ? "[ OK ]" : "[FAIL]", description);
		if (!condition) ++g_failures;
	}

	bool near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) < e; }
}

int main()
{
	std::string error;
	LightSpec torch;
	const bool read = LightSpec::from_json(nlohmann::json::parse(R"({ "type": "point", "color": [1.0, 0.6, 0.3], "intensity": 2.0,
		"range": 7, "height": 1.6, "offset": [0.4, 0.2], "flicker": { "amount": 0.2, "speed": 9 },
		"hours": { "from": 19, "to": 6, "fade": 1 } })"), torch, error);
	check(read, "a torch reads");
	check(torch.light.type == LocalLight::Type::Point && near(torch.light.color[1], 0.6f) && near(torch.light.intensity, 2.0f)
		&& near(torch.light.range, 7.0f) && near(torch.height, 1.6f) && near(torch.offset[0], 0.4f) && near(torch.flickerAmount, 0.2f),
		"its kind, color, intensity, range, height, offset and flicker");

	LightSpec bad;
	check(!LightSpec::from_json(nlohmann::json::parse(R"({ "type": "laser" })"), bad, error) && !error.empty(), "an unknown kind is refused, with why");
	check(!LightSpec::from_json(nlohmann::json::parse(R"({ "range": 0 })"), bad, error), "a light with no range is refused");
	check(!LightSpec::from_json(nlohmann::json::parse("[1, 2]"), bad, error), "an array is not a light");

	// its hours, over midnight: on from 19 to 6, fading in over 19..20 and out over 5..6
	check(near(torch.hour_weight(23.0f), 1.0f) && near(torch.hour_weight(2.0f), 1.0f), "within its hours, over midnight: full");
	check(near(torch.hour_weight(12.0f), 0.0f) && near(torch.hour_weight(18.5f), 0.0f), "outside them: off");
	check(near(torch.hour_weight(19.5f), 0.5f) && near(torch.hour_weight(5.5f), 0.5f), "fading in at dusk and out at dawn");
	check(near(torch.hour_weight(-1.0f), 1.0f), "no clock: on");
	LightSpec always;
	LightSpec::from_json(nlohmann::json::parse(R"({ "range": 4 })"), always, error);
	check(near(always.hour_weight(12.0f), 1.0f), "no hours: always on");
	LightSpec allDay, fadeOnly;
	LightSpec::from_json(nlohmann::json::parse(R"({ "range": 4, "hours": { "from": 0, "to": 24 } })"), allDay, error);
	LightSpec::from_json(nlohmann::json::parse(R"({ "range": 4, "hours": { "fade": 1 } })"), fadeOnly, error);
	check(near(allDay.hour_weight(12.0f), 1.0f) && near(allDay.hour_weight(0.2f), 1.0f), "hours from 0 to 24: all day, not never");
	check(near(fadeOnly.hour_weight(12.0f), 1.0f), "hours with only a fade (from and to at their defaults): all day");

	// placed: facing north (yaw 90 degrees), 0.4 m to its right is east, 0.2 m ahead is north; render z is south
	torch.flickerAmount = 0.0f;
	LocalLight at = torch.at(10.0f, 20.0f, 1.0f, 3.14159265f / 2.0f, 0.0f, 23.0f);
	check(near(at.position[0], 10.4f) && near(at.position[1], 2.6f) && near(at.position[2], -20.2f),
		"its offset turns with its owner, its height over the floor, render space's z south");
	check(near(at.intensity, 2.0f), "full at night");
	check(near(torch.at(0, 0, 0, 0, 0, 12.0f).intensity, 0.0f), "off at noon");

	// a spot points ahead of its owner and down by its tilt
	LightSpec lamp;
	LightSpec::from_json(nlohmann::json::parse(R"({ "type": "spot", "range": 12, "tilt": 30, "inner": 15, "outer": 30 })"), lamp, error);
	LocalLight beam = lamp.at(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, -1.0f);   // facing east
	check(beam.type == LocalLight::Type::Spot && near(beam.direction[0], std::cos(0.5236f)) && near(beam.direction[1], -0.5f)
		&& near(beam.direction[2], 0.0f), "a spot points ahead (east) and 30 degrees down");

	// a flame wavers, never past its amount
	LightSpec flame;
	LightSpec::from_json(nlohmann::json::parse(R"({ "range": 5, "intensity": 1, "flicker": { "amount": 0.3, "speed": 8 } })"), flame, error);
	float low = 10.0f, high = 0.0f;
	for (int i = 0; i < 400; ++i)
	{
		const float v = flame.at(0, 0, 0, 0, i * 0.013f, -1.0f).intensity;
		low = std::min(low, v);
		high = std::max(high, v);
	}
	check(low >= 0.7f - 1e-3f && high <= 1.0f + 1e-3f && high - low > 0.05f, "a flame wavers within its amount");
	check(!near(flame.at(0, 0, 0, 0, 1.0f, -1.0f, 0.0f).intensity, flame.at(0, 0, 0, 0, 1.0f, -1.0f, 3.0f).intensity),
		"two flames with their own seeds do not waver together");

	std::printf("%s\n", g_failures ? "SOME FAILED" : "all passed");
	return g_failures ? 1 : 0;
}
