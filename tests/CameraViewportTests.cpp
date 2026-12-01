///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: CameraViewportTests.cpp
// Purpose: A 3D camera's rect in the frame (CameraComponent3D_Bgfx::viewport_for). Until a game sets one it
//          is the whole frame at its current size: a window maximized from 1280 x 720 to 1920 x 1009 kept
//          drawing the scene in the old 1280 x 720 corner (a camera made by the engine itself, a genre's
//          stage camera, never set one). A rect the game sets stays as it is. No GPU.
///////////////////////////////////////////////////////////////////////////////////////////////////////
#include "bgfx/CameraComponent3D_Bgfx.h"

#include <cstdio>

namespace
{
	int g_failed = 0;
	void check(bool ok, const char* what)
	{
		std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
		if (!ok) ++g_failed;
	}

	bool is(const int r[4], int x, int y, int w, int h) { return r[0] == x && r[1] == y && r[2] == w && r[3] == h; }
}

int main()
{
	Pakal::CameraComponent3D_Bgfx camera;
	int rect[4];
	camera.viewport_for(1280, 720, rect);
	check(is(rect, 0, 0, 1280, 720), "a camera with no rect of its own draws over the whole frame");
	camera.viewport_for(1920, 1009, rect);
	check(is(rect, 0, 0, 1920, 1009), "and over the whole frame again when the window is maximized");
	camera.viewport_for(960, 504, rect);
	check(is(rect, 0, 0, 960, 504), "or drawn at a lower render scale");

	camera.set_viewport(10, 20, 640, 360);
	camera.viewport_for(1920, 1009, rect);
	check(is(rect, 10, 20, 640, 360), "a rect the game sets stays, whatever the frame's size");

	std::printf("%s\n", g_failed ? "CameraViewportTests: FAILED" : "CameraViewportTests: all passed");
	return g_failed ? 1 : 0;
}
