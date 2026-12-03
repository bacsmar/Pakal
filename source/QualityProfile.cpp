///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: QualityProfile.cpp
// Purpose: A game's quality levels, read from its data, with what each platform changes (see QualityProfile.h)
///////////////////////////////////////////////////////////////////////////////////////////////////////

#include "QualityProfile.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <functional>
#include <limits>
#include <type_traits>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace Pakal
{
	namespace
	{
		const char* const kNames[kQualityLevels] = { "low", "medium", "high", "ultra", "extreme" };

		template <typename T> void take(const nlohmann::json& in, const char* name, T& value)
		{
			const auto it = in.find(name);
			if (it == in.end()) return;
			if constexpr (std::is_same_v<T, bool>)
			{
				if (it->is_boolean()) value = it->get<bool>();
			}
			else if constexpr (std::is_unsigned_v<T>)
			{
				// a negative number is no size or count (it would wrap to 4294967295): ignored
				const double number = it->is_number() ? it->template get<double>() : -1.0;
				if (number >= 0.0) value = static_cast<T>(std::min(number, double(std::numeric_limits<T>::max())));
			}
			else if (it->is_number())
			{
				value = it->get<T>();
			}
		}

		uint32_t map_size(const nlohmann::json& in, uint32_t was)
		{
			if (!in.is_number() || in.get<double>() < 0.0) return was;
			return static_cast<uint32_t>(std::min(in.get<double>(), double(kMostShadowMap)));
		}

		void lay_preset(const nlohmann::json& in, QualityPreset& p)
		{
			if (!in.is_object()) return;
			const auto map = in.find("shadowMap");
			if (map != in.end() && map->is_array() && map->size() == 2 && (*map)[0].is_number() && (*map)[1].is_number())
			{
				p.shadowMapMin = map_size((*map)[0], p.shadowMapMin);
				p.shadowMapMax = map_size((*map)[1], p.shadowMapMax);
			}
			take(in, "shadowMapMin", p.shadowMapMin);
			take(in, "shadowMapMax", p.shadowMapMax);
			take(in, "movingOnlyMap", p.movingOnlyMap);
			p.shadowMapMin = std::min(p.shadowMapMin, kMostShadowMap);
			p.shadowMapMax = std::min(p.shadowMapMax, kMostShadowMap);
			p.movingOnlyMap = std::min(p.movingOnlyMap, kMostShadowMap);
			take(in, "shadowTaps", p.shadowTaps);
			take(in, "shadowSpacing", p.shadowSpacing);
			take(in, "fullCasters", p.fullCasters);
			take(in, "postQuality", p.postQuality);
			take(in, "fxaa", p.antialias);
			take(in, "antialias", p.antialias);
			take(in, "bloom", p.bloom);
			take(in, "clouds", p.clouds);
			take(in, "cutoutMsaa", p.cutoutMsaa);
			take(in, "stableSsao", p.stableSsao);
			take(in, "hexTiling", p.hexTiling);
			take(in, "reflections", p.reflections);
			take(in, "contactShadows", p.contactShadows);
			take(in, "renderScale", p.renderScale);
			p.shadowTaps = std::clamp(p.shadowTaps, 1, 4);
			p.postQuality = std::clamp(p.postQuality, 0.0f, 1.0f);
			p.reflections = std::clamp(p.reflections, 0.0f, 2.0f);
			p.contactShadows = std::clamp(p.contactShadows, 0.0f, 1.0f);
			p.renderScale = p.renderScale <= 0.0f ? 0.0f : std::clamp(p.renderScale, 0.25f, 1.0f);
		}
	}

	const char* quality_name(Quality quality)
	{
		const int index = static_cast<int>(quality);
		return index >= 0 && index < kQualityLevels ? kNames[index] : "ultra";
	}

	int quality_index(const std::string& name)
	{
		for (int i = 0; i < kQualityLevels; ++i)
		{
			if (name == kNames[i]) return i;
		}
		return -1;
	}

	// The built-in presets. Four reads of the shadow map at every level: sixteen looked the same and a screen of leaves
	// paid ~8 fps for them on a tablet. Cutout MSAA and the stable SSAO: off unless a game asks for them (they change how
	// a level looks).
	QualityPreset default_quality_preset(Quality quality)
	{
		QualityPreset preset;
		switch (quality)
		{
		case Quality::Low:
			preset.shadowMapMax = 2048;
			preset.movingOnlyMap = 1024;
			preset.postQuality = 0.3f;
			break;
		case Quality::Medium:
			preset.shadowMapMax = 2048;
			preset.postQuality = 0.5f;
			break;
		case Quality::High:
			preset.shadowSpacing = 2.0f;
			preset.fullCasters = true;
			break;
		case Quality::Ultra:
			preset.shadowMapMin = 4096;
			preset.shadowSpacing = 2.0f;
			preset.fullCasters = true;
			break;
		case Quality::Extreme:
			preset.shadowMapMin = 4096;
			preset.shadowSpacing = 2.0f;
			preset.fullCasters = true;
			preset.antialias = preset.bloom = preset.clouds = true;
			break;
		}
		return preset;
	}

	bool read_quality_preset(const std::string& json, QualityPreset& preset, std::string* error)
	{
		const nlohmann::json in = nlohmann::json::parse(json, nullptr, false);
		if (in.is_discarded() || !in.is_object())
		{
			if (error) *error = "not a JSON object";
			return false;
		}
		lay_preset(in, preset);
		return true;
	}

	std::string quality_preset_json(const QualityPreset& p)
	{
		nlohmann::json out = {
			{ "shadowMap", { p.shadowMapMin, p.shadowMapMax } }, { "movingOnlyMap", p.movingOnlyMap },
			{ "shadowTaps", p.shadowTaps }, { "shadowSpacing", p.shadowSpacing }, { "fullCasters", p.fullCasters },
			{ "postQuality", p.postQuality }, { "fxaa", p.antialias }, { "bloom", p.bloom }, { "clouds", p.clouds },
			{ "cutoutMsaa", p.cutoutMsaa }, { "stableSsao", p.stableSsao }, { "hexTiling", p.hexTiling }, { "reflections", p.reflections }, { "contactShadows", p.contactShadows }, { "renderScale", p.renderScale } };
		return out.dump();
	}

	std::vector<std::string> platform_keys()
	{
#if defined(__ANDROID__)
		return { "android" };
#elif defined(__APPLE__)
#if TARGET_OS_IPHONE
		return { "ios" };
#else
		return { "desktop", "mac" };
#endif
#elif defined(_WIN32)
		return { "desktop", "windows" };
#else
		return { "desktop", "linux" };
#endif
	}

	bool QualityProfile::read(const std::string& text, const std::vector<std::string>& platforms, std::string* error)
	{
		*this = QualityProfile();
		for (int i = 0; i < kQualityLevels; ++i) presets[size_t(i)] = default_quality_preset(static_cast<Quality>(i));
		nlohmann::json file = nlohmann::json::parse(text, nullptr, false);
		if (file.is_discarded() || !file.is_object())
		{
			if (error) *error = "not a JSON object";
			return false;
		}
		// each platform's keys over the whole file, general first
		const nlohmann::json overlays = file.value("platforms", nlohmann::json::object());
		file.erase("platforms");
		if (overlays.is_object())
		{
			for (const std::string& key : platforms)
			{
				const auto it = overlays.find(key);
				if (it != overlays.end() && it->is_object()) file.merge_patch(*it);
			}
		}
		resolved = file.dump();

		const nlohmann::json levels = file.value("levels", nlohmann::json::object());
		if (levels.is_object())
		{
			for (int i = 0; i < kQualityLevels; ++i)
			{
				const auto it = levels.find(kNames[i]);
				if (it == levels.end() || !it->is_object()) continue;
				named[size_t(i)] = true;
				lay_preset(*it, presets[size_t(i)]);
			}
		}
		const auto startIt = file.find("start");
		if (startIt != file.end() && startIt->is_string()) start = quality_index(startIt->get<std::string>());
		if (start == static_cast<int>(Quality::Extreme)) start = static_cast<int>(Quality::Ultra);   // never a device's default

		const nlohmann::json governor = file.value("governor", nlohmann::json::object());
		if (governor.is_object())
		{
			for (const auto& step : governor.value("steps", nlohmann::json::array()))
			{
				if (step.is_number_unsigned() || (step.is_number_integer() && step.get<int>() > 0))
				{
					const unsigned fps = step.get<unsigned>();
					if (fps >= 10 && fps <= 240) governorSteps.push_back(fps);
				}
			}
			std::sort(governorSteps.begin(), governorSteps.end(), std::greater<unsigned>());
			governorSteps.erase(std::unique(governorSteps.begin(), governorSteps.end()), governorSteps.end());
			const nlohmann::json thermal = governor.value("thermal", nlohmann::json());
			if (thermal.is_object())
			{
				thermalGiven = true;
				take(thermal, "stepDown", thermalStepDown);
				take(thermal, "loadedStepDown", thermalLoadedStepDown);
				take(thermal, "load", thermalLoad);
				thermalStepDown = std::clamp(thermalStepDown, 1, 6);
				thermalLoadedStepDown = std::clamp(thermalLoadedStepDown, 1, thermalStepDown);
				thermalLoad = std::clamp(thermalLoad, 0.1f, 1.0f);
			}
		}
		const nlohmann::json ao = file.value("ssao", nlohmann::json());
		if (ao.is_object())
		{
			aoGiven = true;
			take(ao, "divisor", aoDivisor);
			take(ao, "taps", aoTaps);
			take(ao, "boost", aoBoost);
		}
		return true;
	}

	Quality starting_quality(const char* forced, int profileStart, Quality deviceDefault)
	{
		if (forced)
		{
			const int index = quality_index(forced);
			if (index >= 0) return static_cast<Quality>(index);
		}
		if (profileStart >= 0 && profileStart < kQualityLevels) return static_cast<Quality>(profileStart);
		return deviceDefault;
	}
}
