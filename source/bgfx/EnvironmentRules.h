///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: EnvironmentRules.h
// Purpose: The environment cube's rules, without bgfx (BgfxEnvironment; tests/EnvironmentTests.cpp): which way each face
//          looks, the roughness each mip holds, when the sky has changed enough to capture it again
///////////////////////////////////////////////////////////////////////////////////////////////////////
#pragma once

#include <algorithm>
#include <cmath>

namespace Pakal
{
	// What the cube is made from: the sky's colors, the sun, the clouds' cover, the ground's light below the horizon
	struct EnvironmentInputs
	{
		float skyTop[3] = {};
		float skyHorizon[3] = {};
		float sunDir[3] = {};     // toward the sun, normalized
		float sunColor[3] = {};   // the light's color brought down to a color (its peak at most 1)
		float ground[3] = {};
		float clouds = 0.0f;
	};

	// Whether the sky moved enough since the last capture to show in a reflection: any color by more than 'tolerance'
	// (0..1 per channel), the sun by more than about a degree, the clouds' cover by more than 'tolerance'
	inline bool environment_changed(const EnvironmentInputs& a, const EnvironmentInputs& b, float tolerance = 0.01f)
	{
		auto moved = [tolerance](const float* x, const float* y)
		{
			return std::fabs(x[0] - y[0]) > tolerance || std::fabs(x[1] - y[1]) > tolerance || std::fabs(x[2] - y[2]) > tolerance;
		};
		const float sunDot = a.sunDir[0] * b.sunDir[0] + a.sunDir[1] * b.sunDir[1] + a.sunDir[2] * b.sunDir[2];
		return moved(a.skyTop, b.skyTop) || moved(a.skyHorizon, b.skyHorizon) || moved(a.sunColor, b.sunColor)
			|| moved(a.ground, b.ground) || std::fabs(a.clouds - b.clouds) > tolerance || sunDot < 0.99985f;
	}

	// Which way a cube face looks and which way is up on it, so that a picture drawn with a left-handed look-at (bgfx's)
	// lands where the cube's lookup reads it: face 0..5 = +X, -X, +Y, -Y, +Z, -Z, the order and orientation of a cube map
	// (the face's s axis is the look-at's right, its t axis its down)
	inline void environment_face(int face, float forward[3], float up[3])
	{
		static const float kForward[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
		static const float kUp[6][3] = { { 0, 1, 0 }, { 0, 1, 0 }, { 0, 0, -1 }, { 0, 0, 1 }, { 0, 1, 0 }, { 0, 1, 0 } };
		face = std::clamp(face, 0, 5);
		for (int i = 0; i < 3; ++i)
		{
			forward[i] = kForward[face][i];
			up[i] = kUp[face][i];
		}
	}

	// The roughness a mip holds: 0 (a mirror) at the top, 1 at the last; the shaders read mip = roughness * last
	inline float environment_roughness(int mip, int mips)
	{
		return mips > 1 ? std::clamp(float(mip) / float(mips - 1), 0.0f, 1.0f) : 0.0f;
	}

	// A cube's mips for a face of 'size' texels down to 4 (below that the roughest blur shows the faces' seams)
	inline int environment_mips(int size)
	{
		int mips = 1;
		while (size > 4)
		{
			size /= 2;
			++mips;
		}
		return mips;
	}
}
