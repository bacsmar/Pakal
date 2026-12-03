#pragma once
// What the frame governor (BgfxGraphicsSystem::governor_frame) counts as a frame's work, and how far up it may draw.
// No bgfx here: plain rules, tested on their own (tests/GovernorRulesTests.cpp).

#include <algorithm>

namespace Pakal
{
	// A frame's work, in ms: what the game's frame took before it was handed to the driver, or the GPU's time for it
	// when the GPU's timer is there (gpuMs > 0), whichever is more. The submit itself is left out: with vsync it waits
	// for the screen, so at the frame cap it is the rest of the frame's budget, and counting it the governor saw no
	// room to spare ever and never stepped back up (a phone stayed at 30 FPS, or at its start's 50%, after one slow
	// moment). What the GPU costs without a timer (most phones) shows up as frames missed: the governor's probe up is
	// undone, and its waits double.
	inline double governor_work_ms(double frameMs, double submitMs, double gpuMs)
	{
		const double cpu = std::max(0.0, frameMs - std::max(0.0, submitMs));
		return std::max(cpu, std::max(0.0, gpuMs));
	}

	// The most of the screen the governor draws at, going back up:
	// - the level's renderScale when the game gives one (QualityProfile.h);
	// - else, when the GPU's time is measured, the screen's plain share (it can tell a bigger picture will hold);
	// - else the scale it started at (the GPU's cost unknown: no higher than the start).
	inline float governor_top_scale(float startScale, float levelScale, float plainScale, bool gpuMeasured)
	{
		if (levelScale > 0.0f) return levelScale;
		if (gpuMeasured) return std::max(startScale, plainScale);
		return startScale;
	}

	// Whether the governor may try a step up (a higher cap, a bigger picture). With the GPU's timer it knows the step will
	// hold. Without it (most phones on GLES: bgfx's timers read 0) its room to spare is the CPU's alone, and a step up is a
	// bet: one that does not hold costs a few slow seconds. A Mali-T880 at 30 FPS measured 14.5 ms of CPU work, tried 45
	// and fell back, and would have tried again every few minutes, a hitch each time. So without the timer, two steps up
	// that did not hold end the tries until the next level.
	inline bool governor_may_climb(bool gpuMeasured, int failedClimbs)
	{
		return gpuMeasured || failedClimbs < 2;
	}
}
