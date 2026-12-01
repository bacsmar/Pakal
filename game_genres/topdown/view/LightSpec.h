///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: LightSpec.h
// Purpose: A local light as a game's data (docs/LIGHTS.md): a lantern in a village, a torch a character carries, the
//          player's light at night, a shot's flash. Read from JSON; placed each frame at a point of the level (an actor's,
//          a prop's) as the LocalLight the graphics system draws (GraphicsSystem::set_local_lights). Nothing is fixed in
//          code: the kind, color, intensity, range, cone, height, offset, flicker and the hours it shines are all data.
//
//   { "type": "point" | "spot", "color": [r, g, b], "intensity": 1.6, "range": 7,
//     "height": 1.8,              meters over the floor where it hangs
//     "offset": [right, ahead],   meters from its owner's place, turned with its owner (a torch held to one side)
//     "inner": 20, "outer": 35,   a spot's cone (half angles, degrees)
//     "tilt": 50,                 a spot's axis: degrees down from the owner's facing (90: straight down)
//     "flicker": { "amount": 0.15, "speed": 7 },   a flame's waver: its share of the intensity, how fast
//     "hours": { "from": 19.5, "to": 6, "fade": 1 } only between these hours (over midnight when 'from' > 'to'),
//                                                   fading in and out over 'fade' hours }
///////////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "LocalLights.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <string>

namespace Pakal::TopDown
{
	struct LightSpec
	{
		LocalLight light;           // its kind, color, intensity, range and cone
		float height = 1.8f;
		float offset[2] = { 0.0f, 0.0f };   // right, ahead of its owner (meters)
		float tilt = 60.0f;         // a spot: degrees down from the owner's facing
		float flickerAmount = 0.0f, flickerSpeed = 6.0f;
		bool hasHours = false;
		float from = 0.0f, to = 24.0f, fade = 1.0f;

		// Reads it; false (and why) when the entry is not a light
		static bool from_json(const nlohmann::json& json, LightSpec& out, std::string& error)
		{
			if (!json.is_object()) { error = "a light is an object"; return false; }
			LightSpec spec;
			const std::string type = json.value("type", std::string("point"));
			if (type != "point" && type != "spot") { error = "a light's type is point or spot, not '" + type + "'"; return false; }
			spec.light.type = type == "spot" ? LocalLight::Type::Spot : LocalLight::Type::Point;
			if (json.contains("color") && json["color"].is_array() && json["color"].size() >= 3)
				for (int i = 0; i < 3; ++i) spec.light.color[i] = json["color"][i].get<float>();
			spec.light.intensity = json.value("intensity", spec.light.intensity);
			spec.light.range = json.value("range", spec.light.range);
			if (spec.light.range <= 0.0f) { error = "a light's range is more than 0"; return false; }
			spec.light.innerAngle = json.value("inner", spec.light.innerAngle);
			spec.light.outerAngle = json.value("outer", spec.light.outerAngle);
			spec.height = json.value("height", spec.height);
			if (json.contains("offset") && json["offset"].is_array() && json["offset"].size() >= 2)
				for (int i = 0; i < 2; ++i) spec.offset[i] = json["offset"][i].get<float>();
			spec.tilt = json.value("tilt", spec.tilt);
			if (json.contains("flicker") && json["flicker"].is_object())
			{
				spec.flickerAmount = std::clamp(json["flicker"].value("amount", 0.0f), 0.0f, 1.0f);
				spec.flickerSpeed = json["flicker"].value("speed", spec.flickerSpeed);
			}
			if (json.contains("hours") && json["hours"].is_object())
			{
				spec.hasHours = true;
				spec.from = json["hours"].value("from", 0.0f);
				spec.to = json["hours"].value("to", 24.0f);
				spec.fade = std::max(0.0f, json["hours"].value("fade", 1.0f));
			}
			out = spec;
			return true;
		}

		// How much it shines at this hour of the day (0..24): 1 within its hours, 0 outside, fading over 'fade' hours at each
		// end; always 1 without hours (a negative hour: no clock, always on)
		float hour_weight(float hour) const
		{
			if (!hasHours || hour < 0.0f) return 1.0f;
			auto wrap = [](float h) { h = std::fmod(h, 24.0f); return h < 0.0f ? h + 24.0f : h; };
			const float span = wrap(to - from);                 // its hours' length (over midnight too)
			if (span == 0.0f && to != from) return 1.0f;        // from 0 to 24 (the defaults), or any whole day: all day
			const float into = wrap(hour - from);               // hours since it came on
			if (into > span) return 0.0f;
			if (fade <= 0.0f) return 1.0f;
			return std::clamp(std::min(into, span - into) / fade, 0.0f, 1.0f);
		}

		// The light at an owner standing at (x, y) of the level (meters, x east, y north), its floor at 'floor' meters, facing
		// 'yaw' (radians, counter-clockwise from east); 'time' seconds for the flicker (each light its own 'seed' so they do
		// not waver together); 'hour' of the day for its hours (-1: no clock). Render space: x east, y up, z south.
		LocalLight at(float x, float y, float floor, float yaw, float time, float hour, float seed = 0.0f) const
		{
			LocalLight out = light;
			const float c = std::cos(yaw), s = std::sin(yaw);
			// ahead is the facing, right is the facing turned a quarter clockwise
			const float px = x + c * offset[1] + s * offset[0];
			const float py = y + s * offset[1] - c * offset[0];
			out.position[0] = px; out.position[1] = floor + height; out.position[2] = -py;
			const float down = tilt * 3.14159265f / 180.0f;
			out.direction[0] = c * std::cos(down); out.direction[1] = -std::sin(down); out.direction[2] = -s * std::cos(down);
			float waver = 1.0f;
			if (flickerAmount > 0.0f)
			{
				const float t = time * flickerSpeed + seed * 17.0f;
				waver = 1.0f - flickerAmount * (0.5f + 0.3f * std::sin(t) + 0.2f * std::sin(t * 2.7f + 1.3f));
			}
			out.intensity = light.intensity * waver * hour_weight(hour);
			return out;
		}
	};
}
