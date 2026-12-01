// The frame governor's rules (source/bgfx/GovernorRules.h): a frame's work without the wait for the screen, and how far up
// it may draw. No GPU.

#include "bgfx/GovernorRules.h"

#include <cmath>
#include <cstdio>

using namespace Pakal;

static int failures = 0;

static void check(const char* what, bool ok)
{
	std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++failures;
}

static bool near(double a, double b) { return std::fabs(a - b) < 1e-6; }

int main()
{
	// a phone at its 60 FPS cap with vsync: 16.7 ms a frame, 12 of them waiting in the submit for the screen
	const double work = governor_work_ms(16.7, 12.0, 0.0);
	check("the wait for the screen is not work", near(work, 4.7));
	// the governor's test for room at 60: work under 85% of the 16.7 ms budget
	check("so a light game at the cap has room to spare", work < 1000.0 / 60.0 * 0.85);
	check("the GPU's time counts when it is more", near(governor_work_ms(16.7, 12.0, 14.0), 14.0));
	check("the frame's own time when the GPU's is less", near(governor_work_ms(16.7, 2.0, 5.0), 14.7));
	check("a submit longer than the frame (clock skew): no negative work", near(governor_work_ms(5.0, 9.0, 0.0), 0.0));

	check("the level's renderScale is the top", governor_top_scale(0.5f, 1.0f, 0.75f, false) == 1.0f);
	check("no level scale, GPU measured: the platform's plain share", governor_top_scale(0.5f, 0.0f, 0.75f, true) == 0.75f);
	check("no level scale, GPU unknown: no higher than the start", governor_top_scale(0.5f, 0.0f, 0.75f, false) == 0.5f);
	check("never below the start", governor_top_scale(0.67f, 0.0f, 0.5f, true) == 0.67f);

	check("GPU timer: it keeps trying steps up", governor_may_climb(true, 5));
	check("no GPU timer: the first try", governor_may_climb(false, 0));
	check("no GPU timer: a second try after one that did not hold", governor_may_climb(false, 1));
	check("no GPU timer: no third try after two that did not hold (a hitch each)", !governor_may_climb(false, 2));

	if (failures) std::printf("%d failed\n", failures);
	else std::printf("all passed\n");
	return failures ? 1 : 0;
}
