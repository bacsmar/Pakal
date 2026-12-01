// HitFeelTests: what makes a blow read as one in CharacterViewComponent. A look's hitSpeed plays the hit clip faster on
// top of clipSpeed; the drawn offset moves only the model (a hit-stop's tremble). No GPU: the pace is hit_pace, which
// sync() follows, and the offset is the view's own.

#include "topdown/view/CharacterViewComponent.h"
#include "bgfx/MeshComponent3D_Bgfx.h"   // (the view owns its model: a test may see the backend, a game never does)

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdio>

using Pakal::TopDown::CharacterViewComponent;

namespace
{
	int g_failures = 0;

	void check(bool condition, const char* description)
	{
		std::printf("%s %s\n", condition ? "[ OK ]" : "[FAIL]", description);
		if (!condition) ++g_failures;
	}

	bool near(float a, float b) { return std::fabs(a - b) < 1e-5f; }
}

int main()
{
	const CharacterViewComponent::Look defaults;
	check(near(CharacterViewComponent::hit_pace(defaults), defaults.clipSpeed), "by default the hit clip plays at the clips' pace");

	const auto sharp = CharacterViewComponent::Look::from_json(nlohmann::json::parse(R"({ "clipSpeed": 1.2, "hitSpeed": 1.7 })"), defaults);
	check(near(sharp.hitSpeed, 1.7f), "the look reads hitSpeed");
	check(near(CharacterViewComponent::hit_pace(sharp), 1.2f * 1.7f), "the hit clip plays at clipSpeed times hitSpeed");

	const auto stopped = CharacterViewComponent::Look::from_json(nlohmann::json::parse(R"({ "hitSpeed": 0 })"), defaults);
	check(CharacterViewComponent::hit_pace(stopped) > 0.0f, "a hitSpeed of 0 does not stop the clip forever (its timer would never end)");

	CharacterViewComponent view(nullptr, defaults);   // (no model: nothing drawn)
	check(view.draw_offset().x == 0.0f && view.draw_offset().y == 0.0f, "a view is drawn where its body is until told otherwise");
	view.set_draw_offset(Pakal::Vec2(0.03f, 0.0f));
	check(near(view.draw_offset().x, 0.03f), "the drawn offset is kept");

	std::printf("%s\n", g_failures ? "SOME FAILED" : "all passed");
	return g_failures ? 1 : 0;
}
