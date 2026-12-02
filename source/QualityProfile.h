#pragma once
///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: QualityProfile.h
// Purpose: A game's quality levels, read from its data, with what each platform changes (docs/QUALITY.md)
///////////////////////////////////////////////////////////////////////////////////////////////////////
//
// No backend here: a game reads its quality file into a QualityProfile and hands it to
// GraphicsSystem::set_quality_profile. Each game has its own levels (a light game's "low" can draw everything at full
// size); the engine only lays the platform's keys over them and picks where a device starts.

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace Pakal
{
	// The levels a game's options offer, cheapest first. Extreme is only ever asked for (the options, PAKAL_QUALITY),
	// never a device's default.
	enum class Quality { Low, Medium, High, Ultra, Extreme };
	constexpr int kQualityLevels = 5;

	const char* quality_name(Quality quality);   // "low" ... "extreme"
	// "low" ... "extreme" -> its index; anything else -1
	int quality_index(const std::string& name);

	// The largest shadow map a quality file may ask for (a larger number is read as this one)
	constexpr uint32_t kMostShadowMap = 16384;

	// What one level draws. The engine's defaults (default_quality_preset) are the base a game's keys go over.
	struct QualityPreset
	{
		uint32_t shadowMapMin = 0;     // the shadow map is the size the level asks for, kept within these (0: no bound)
		uint32_t shadowMapMax = 0;
		uint32_t movingOnlyMap = 0;    // under a lightmap, the map holds only what moves, at most this size (0: all of it)
		int shadowTaps = 2;            // the shadow's filter: taps on each side (1: a single filtered read; 2: four reads; up to 4)
		float shadowSpacing = 1.0f;    // and their spacing in texels (1: an edge over 3x3 texels, 2: over 4x4)
		bool fullCasters = false;      // characters and trees cast with all their triangles (else simplified)
		float postQuality = 1.0f;      // the most of the post-process's samples (0..1)
		bool antialias = false;        // the edges smoothed (FXAA)
		bool bloom = false;            // the bright parts glow (when the look has bloom)
		bool clouds = false;           // the clouds' shadows (when the look has them)
		bool cutoutMsaa = false;       // 4x scene MSAA and cutout coverage on compatible offscreen targets
		bool stableSsao = false;       // reject background SSAO at thin geometry and fixed sample orientation
		bool hexTiling = false;        // grounds with detile="a b" read three times over a hex grid, never lining up (three reads
		                               // with derivatives instead of two: measure it on a phone before turning it on there)
		float reflections = 0.0f;      // the sky's reflections on shiny and metal surfaces (image-based lighting), their
		                               // strength: 0 off (the flat sky sheen), 1 as the sky is; a cube of the sky made again
		                               // when it changes, one read more per lit pixel
		// The share of the screen this level draws at while it upscales (the player's "FSR" option), and the most the frame
		// governor goes back up to. 0: the platform's own (on a phone, two thirds of the screen up to 720 or 1080 lines).
		// A light game says 1 and is never drawn smaller than it needs; at the lowest level it also keeps the governor
		// from starting at 40% (the start meant for heavy games on old phones).
		float renderScale = 0.0f;
		float contactShadows = 0.0f;   // shadows in screen space where things touch (a foot on the floor, a fold), their
		                               // strength: 0 off; drawn in the ambient occlusion's pass, which then runs (needs
		                               // the post-process)
	};
	QualityPreset default_quality_preset(Quality quality);

	// Lays a level's keys over 'preset' (a JSON object's text or an already parsed one: see the .cpp). The keys:
	// shadowMap [min, max] (or shadowMapMin, shadowMapMax), movingOnlyMap, shadowTaps, shadowSpacing, fullCasters,
	// postQuality, fxaa (or antialias), bloom, clouds, cutoutMsaa, stableSsao, hexTiling, reflections, contactShadows, renderScale. Others are left alone (they
	// are the game's own: QualityProfile::resolved keeps them).
	bool read_quality_preset(const std::string& json, QualityPreset& preset, std::string* error = nullptr);
	std::string quality_preset_json(const QualityPreset& preset);

	// The keys of the platform this build runs on, general first: {"android"}, {"desktop", "windows"},
	// {"desktop", "linux"}, {"desktop", "mac"}, {"ios"}
	std::vector<std::string> platform_keys();

	// A game's quality file, read for one platform:
	//   {
	//     "start": "high",                                   the level a device starts at (else the device's own)
	//     "levels": { "ultra": { "shadowMap": [0, 2048], "renderScale": 1, ... }, ... },
	//     "governor": { "steps": [60, 30], "thermal": { "stepDown": 3, "loadedStepDown": 2, "load": 0.7 } },
	//     "ssao": { "divisor": 2, "taps": 0, "boost": 1 },
	//     "platforms": {
	//       "android": { "levels": { "ultra": { "shadowMap": [0, 1024] } }, "start": "medium" },
	//       "desktop": { ... }, "windows": { ... }
	//     }
	//   }
	// Each of the platform's keys (platform_keys, general first) is laid over the whole file: objects merge key by key,
	// anything else is replaced. A level the file does not name keeps the engine's defaults.
	struct QualityProfile
	{
		std::array<QualityPreset, kQualityLevels> presets;   // the engine's defaults with the file's keys over them
		std::array<bool, kQualityLevels> named{};            // the file named this level
		int start = -1;                                      // the level a device starts at; -1: the device's own

		std::vector<unsigned> governorSteps;                 // the frame caps, highest first; empty: the engine's
		bool thermalGiven = false;
		int thermalStepDown = 3, thermalLoadedStepDown = 2;
		float thermalLoad = 0.7f;
		bool aoGiven = false;
		unsigned aoDivisor = 2, aoTaps = 0;
		float aoBoost = 1.0f;

		// the file as read for this platform (platforms laid over, "platforms" itself removed): the game's own keys
		// (a level's "drawScale", say) are read from here
		std::string resolved;

		// false (and 'error' says why) when the text is not a JSON object; the profile is then the engine's defaults
		bool read(const std::string& text, const std::vector<std::string>& platforms, std::string* error = nullptr);
		bool read(const std::string& text, std::string* error = nullptr) { return read(text, platform_keys(), error); }
	};

	// The level a device starts at: PAKAL_QUALITY's (a launch's switch, any name quality_index knows) wins, then the
	// game's profile, then the device's own
	Quality starting_quality(const char* forced, int profileStart, Quality deviceDefault);
}
