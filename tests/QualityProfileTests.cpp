// QualityProfile (source/QualityProfile.h): a game's quality file read for one platform, the presets over the engine's
// defaults, the platform's keys laid over the file, where a device starts. No GPU.

#include "QualityProfile.h"

#include <cmath>
#include <cstdio>
#include <string>

using namespace Pakal;

static int failures = 0;

static void check(const char* what, bool ok)
{
	std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++failures;
}

static const QualityPreset& level(const QualityProfile& p, Quality q) { return p.presets[size_t(q)]; }

int main()
{
	// a heavy game: ASSAO-like keys on desktop ultra, a smaller shadow map on a phone's ultra
	const std::string heavy = R"({
		"levels": {
			"ultra": { "shadowMap": [0, 2048], "stableSsao": true, "drawScale": 0.8 },
			"low": { "postQuality": 0.2 }
		},
		"governor": { "steps": [30, 60, 60, 5], "thermal": { "stepDown": 4, "loadedStepDown": 9, "load": 0.5 } },
		"ssao": { "divisor": 4, "taps": 6, "boost": 1.5 },
		"platforms": {
			"android": { "levels": { "ultra": { "shadowMap": [0, 1024], "stableSsao": false } }, "start": "medium" },
			"desktop": { "levels": { "ultra": { "fxaa": true } } },
			"windows": { "levels": { "ultra": { "fxaa": false, "bloom": true } } }
		}
	})";

	QualityProfile phone;
	check("reads on a phone", phone.read(heavy, { "android" }));
	check("phone: its ultra's shadow map", level(phone, Quality::Ultra).shadowMapMax == 1024);
	check("phone: its ultra without stable SSAO", !level(phone, Quality::Ultra).stableSsao);
	check("phone: starts where its platform says", phone.start == int(Quality::Medium));
	check("phone: the desktop keys are not its own", !level(phone, Quality::Ultra).antialias);

	QualityProfile desktop;
	check("reads on a desktop (windows)", desktop.read(heavy, { "desktop", "windows" }));
	check("desktop: the base ultra's shadow map", level(desktop, Quality::Ultra).shadowMapMax == 2048);
	check("desktop: stable SSAO from the base", level(desktop, Quality::Ultra).stableSsao);
	check("desktop: the specific platform after the group (windows' fxaa false over desktop's true)",
		!level(desktop, Quality::Ultra).antialias && level(desktop, Quality::Ultra).bloom);
	check("desktop: no start, the device's own", desktop.start == -1);
	check("a key the level leaves out keeps the engine's default (ultra's fullCasters)", level(desktop, Quality::Ultra).fullCasters);
	check("a level the file names", desktop.named[size_t(Quality::Low)] && level(desktop, Quality::Low).postQuality == 0.2f);
	check("a level the file does not name: the engine's defaults",
		!desktop.named[size_t(Quality::High)] && level(desktop, Quality::High).shadowSpacing == default_quality_preset(Quality::High).shadowSpacing);
	check("the governor's steps: sorted, unique, sane",
		desktop.governorSteps.size() == 2 && desktop.governorSteps[0] == 60 && desktop.governorSteps[1] == 30);
	check("the thermal rule, clamped (loadedStepDown at most stepDown)",
		desktop.thermalGiven && desktop.thermalStepDown == 4 && desktop.thermalLoadedStepDown == 4 && desktop.thermalLoad == 0.5f);
	check("the occlusion's cost", desktop.aoGiven && desktop.aoDivisor == 4 && desktop.aoTaps == 6 && desktop.aoBoost == 1.5f);
	check("the game's own keys stay in the resolved file",
		desktop.resolved.find("drawScale") != std::string::npos && desktop.resolved.find("platforms") == std::string::npos);

	// a light game: everything at full size, starting high everywhere
	const std::string light = R"({ "start": "high",
		"levels": { "low": { "renderScale": 1 }, "medium": { "renderScale": 1 }, "high": { "renderScale": 1 } } })";
	QualityProfile easy;
	check("a light game reads", easy.read(light, { "android" }));
	check("a light game starts high on a phone", easy.start == int(Quality::High));
	check("its low draws the whole screen", level(easy, Quality::Low).renderScale == 1.0f);
	check("its ultra keeps the platform's scale (0)", level(easy, Quality::Ultra).renderScale == 0.0f);

	// bad data
	QualityProfile bad;
	std::string error;
	check("not JSON: refused", !bad.read("{ nope", { "android" }, &error) && !error.empty());
	check("refused: the engine's defaults", bad.presets[size_t(Quality::Ultra)].shadowMapMin == 4096 && bad.start == -1);
	QualityProfile odd;
	check("odd values read", odd.read(R"({ "start": "extreme", "levels": { "low": { "renderScale": 7, "shadowTaps": 9,
		"postQuality": "much" }, "high": { "renderScale": 0.01 } } })", { "android" }));
	check("extreme is never a device's start (ultra instead)", odd.start == int(Quality::Ultra));
	check("renderScale clamped to the screen", level(odd, Quality::Low).renderScale == 1.0f);
	check("renderScale clamped from below", level(odd, Quality::High).renderScale == 0.25f);
	check("shadowTaps clamped", level(odd, Quality::Low).shadowTaps == 4);
	check("a value of the wrong type is ignored", level(odd, Quality::Low).postQuality == default_quality_preset(Quality::Low).postQuality);
	QualityProfile unknownStart;
	unknownStart.read(R"({ "start": "potato" })", { "android" });
	check("an unknown start: the device's own", unknownStart.start == -1);

	// one preset, as the MCP tools read and write it
	QualityPreset preset = default_quality_preset(Quality::Medium);
	check("a preset reads its legacy keys", read_quality_preset(R"({ "shadowMapMax": 512, "antialias": true })", preset)
		&& preset.shadowMapMax == 512 && preset.antialias);
	QualityPreset round = default_quality_preset(Quality::Low);
	// a negative size is no size: it would wrap to 4294967295 and ask for a 4G shadow map; a huge one stops at the most
	QualityPreset negative = default_quality_preset(Quality::Medium);
	read_quality_preset(R"({ "shadowMap": [-1, 99999], "movingOnlyMap": -512 })", negative);
	check("a negative shadow map size is ignored", negative.shadowMapMin == default_quality_preset(Quality::Medium).shadowMapMin);
	check("a huge shadow map size stops at the most", negative.shadowMapMax == kMostShadowMap);
	check("a negative moving-only map is ignored", negative.movingOnlyMap == default_quality_preset(Quality::Medium).movingOnlyMap);
	QualityPreset negativeKeys = default_quality_preset(Quality::Medium);
	read_quality_preset(R"({ "shadowMapMin": -4, "shadowMapMax": 2048.5 })", negativeKeys);
	check("the legacy keys: a negative size ignored", negativeKeys.shadowMapMin == default_quality_preset(Quality::Medium).shadowMapMin);
	check("the legacy keys: a fraction taken whole", negativeKeys.shadowMapMax == 2048);
	QualityProfile negativeAo;
	negativeAo.read(R"({ "ssao": { "divisor": -2, "taps": -1 } })", { "android" });
	check("the ambient occlusion's negative numbers are ignored", negativeAo.aoDivisor == 2 && negativeAo.aoTaps == 0);
	check("a preset round-trips", read_quality_preset(quality_preset_json(preset), round) && round.shadowMapMax == 512
		&& round.antialias && round.postQuality == preset.postQuality && round.movingOnlyMap == preset.movingOnlyMap);

	// where a device starts
	check("PAKAL_QUALITY wins", starting_quality("low", int(Quality::High), Quality::Ultra) == Quality::Low);
	check("then the profile", starting_quality(nullptr, int(Quality::High), Quality::Low) == Quality::High);
	check("then the device", starting_quality(nullptr, -1, Quality::Low) == Quality::Low);
	check("an unknown PAKAL_QUALITY: the profile", starting_quality("fast", int(Quality::Medium), Quality::Low) == Quality::Medium);

	check("names", quality_index("ultra") == int(Quality::Ultra) && std::string(quality_name(Quality::Low)) == "low"
		&& quality_index("nope") == -1);
	check("this build's platform keys", !platform_keys().empty());

	// the contact shadows' strength: off by default, read per platform, kept within 0..1, carried by the preset's JSON
	QualityProfile shadows;
	const std::string contact = R"({"levels": {"high": {"contactShadows": 0.6}, "ultra": {"contactShadows": 3}},
		"platforms": {"android": {"levels": {"high": {"contactShadows": 0}}}}})";
	check("contact shadows: off by default", default_quality_preset(Quality::High).contactShadows == 0.0f);
	check("contact shadows: a level's strength", shadows.read(contact, { "desktop", "windows" }) && level(shadows, Quality::High).contactShadows == 0.6f);
	check("contact shadows: kept within 0..1", level(shadows, Quality::Ultra).contactShadows == 1.0f);
	check("contact shadows: a platform turns them off", shadows.read(contact, { "android" }) && level(shadows, Quality::High).contactShadows == 0.0f);
	QualityPreset contactRound;
	QualityPreset contactOn;
	contactOn.contactShadows = 0.5f;
	check("contact shadows: the preset's JSON carries them",
		read_quality_preset(quality_preset_json(contactOn), contactRound) && contactRound.contactShadows == 0.5f);

	if (failures) std::printf("%d failed\n", failures);
	else std::printf("all passed\n");
	return failures ? 1 : 0;
}
