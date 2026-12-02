///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: LocalLights.h
// Purpose: Local lights (docs/LIGHTS.md): point lights and spot lights, besides the sun. A game hands the graphics
//          system every light it has each frame (GraphicsSystem::set_local_lights); the ones nearest what the camera
//          looks at are drawn, at most a quality level's limit, and each fades out as it nears the edge of the reach so
//          none pops in or out. Everything about a light is data: its kind, color, intensity, range and cone.
///////////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

namespace Pakal
{
	// One light, in render space (x east, y up, z south), meters
	struct LocalLight
	{
		enum class Type { Point, Spot };
		Type type = Type::Point;
		float position[3] = { 0.0f, 0.0f, 0.0f };
		float direction[3] = { 0.0f, -1.0f, 0.0f };   // a spot's axis: where it points
		float color[3] = { 1.0f, 0.8f, 0.55f };
		float intensity = 1.0f;     // the color's multiplier at the light (it falls to 0 at 'range')
		float range = 6.0f;         // meters at which its light ends
		float innerAngle = 20.0f;   // a spot: its full light within this half angle (degrees)...
		float outerAngle = 35.0f;   // ... falling to none at this one
	};

	// The most local lights a frame draws: the shaders' arrays hold this many (a quality level asks for fewer)
	constexpr int kMostLocalLights = 8;
	// What each light is in the shaders' uniform array: three vec4 (pakal_lighting.sh local_lights)
	constexpr int kLocalLightVec4s = 3;

	// The lights to draw this frame, packed for the shaders: at most 'most' (and kMostLocalLights) of 'lights', those whose
	// light reaches nearest 'focus' (what the camera looks at), within 'reach' meters of it. A light fades out over the last
	// 'fade' share of the reach (and is gone past it), so it never pops. 'out' takes kMostLocalLights * kLocalLightVec4s
	// vec4s; returns how many lights were packed.
	//   [0] xyz position, w 1 / range
	//   [1] rgb color * intensity * fade, w a spot's cos(inner angle), -2 for a point light
	//   [2] xyz a spot's direction (normalized), w its cos(outer angle)
	inline int pack_local_lights(const std::vector<LocalLight>& lights, const float focus[3], int most, float reach, float fade,
		float* out)
	{
		most = std::clamp(most, 0, kMostLocalLights);
		struct Candidate { float distance; float share; const LocalLight* light; };
		std::vector<Candidate> candidates;
		candidates.reserve(lights.size());
		const float fadeFrom = reach * (1.0f - std::clamp(fade, 0.0f, 1.0f));
		for (const LocalLight& light : lights)
		{
			if (light.range <= 0.0f || light.intensity <= 0.0f) continue;
			const float dx = light.position[0] - focus[0], dy = light.position[1] - focus[1], dz = light.position[2] - focus[2];
			// how far its light is from the focus: its center's distance less its range (a wide light reaches nearer)
			const float distance = std::max(0.0f, std::sqrt(dx * dx + dy * dy + dz * dz) - light.range);
			if (distance >= reach) continue;
			const float share = distance <= fadeFrom || reach <= fadeFrom ? 1.0f : 1.0f - (distance - fadeFrom) / (reach - fadeFrom);
			candidates.push_back({ distance, share, &light });
		}
		std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.distance < b.distance; });
		const int count = std::min(most, static_cast<int>(candidates.size()));
		for (int i = 0; i < count; ++i)
		{
			const LocalLight& light = *candidates[i].light;
			float* v = out + i * kLocalLightVec4s * 4;
			v[0] = light.position[0]; v[1] = light.position[1]; v[2] = light.position[2]; v[3] = 1.0f / light.range;
			const float strength = light.intensity * candidates[i].share;
			v[4] = light.color[0] * strength; v[5] = light.color[1] * strength; v[6] = light.color[2] * strength;
			float dir[3] = { light.direction[0], light.direction[1], light.direction[2] };
			const float length = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
			if (length > 1e-6f) { dir[0] /= length; dir[1] /= length; dir[2] /= length; }
			else { dir[0] = 0.0f; dir[1] = -1.0f; dir[2] = 0.0f; }
			const float degrees = 3.14159265f / 180.0f;
			const float outer = std::clamp(light.outerAngle, 0.5f, 89.0f);
			const float inner = std::clamp(light.innerAngle, 0.0f, outer - 0.25f);
			const bool spot = light.type == LocalLight::Type::Spot;
			v[7] = spot ? std::cos(inner * degrees) : -2.0f;
			v[8] = dir[0]; v[9] = dir[1]; v[10] = dir[2]; v[11] = spot ? std::cos(outer * degrees) : -2.0f;
		}
		return count;
	}
}
