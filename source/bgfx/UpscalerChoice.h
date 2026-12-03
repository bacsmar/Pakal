#pragma once
// Which upscaler scales the picture up to the screen when it is drawn smaller (a render scale under 1), by the GPU's kind.
// No bgfx here: the choice is plain logic, tested on its own (tests/UpscalerChoiceTests.cpp).
//
// - Bilinear: a plain stretch, the cheapest (what a phone's compositor does); no edge rebuilt.
// - Fsr: AMD FidelityFX Super Resolution 1, two passes at the screen's size (EASU rebuilds the edges, RCAS sharpens). Good on
//   a computer's GPU. On a phone's (tiled, short of memory bandwidth) its second full-screen pass and its 12 reads a pixel
//   cost more than the smaller picture saves: a Mali-T880 drew 5 FPS with it at 85% where a plain stretch held 60.
// - Gsr: Snapdragon Game Super Resolution 1, one pass that scales and sharpens together; a flat area costs one bilinear read
//   and one gather, only an edge reads more (4 gathers). Written for a phone's GPU (any vendor; it needs texture gather,
//   OpenGL ES 3.1, which every Android build of the engine asks for).

#include <cstring>

namespace Pakal
{
	enum class UpscalerKind { Bilinear, Fsr, Gsr };

	inline const char* upscaler_name(UpscalerKind kind)
	{
		switch (kind)
		{
			case UpscalerKind::Fsr: return "fsr";
			case UpscalerKind::Gsr: return "gsr";
			default: return "bilinear";
		}
	}

	// "bilinear", "fsr" or "gsr"; anything else (or null) gives 'otherwise'
	inline UpscalerKind upscaler_named(const char* name, UpscalerKind otherwise)
	{
		if (!name) return otherwise;
		if (std::strcmp(name, "bilinear") == 0) return UpscalerKind::Bilinear;
		if (std::strcmp(name, "fsr") == 0) return UpscalerKind::Fsr;
		if (std::strcmp(name, "gsr") == 0) return UpscalerKind::Gsr;
		return otherwise;
	}

	// An upscaler that rebuilds edges (what a game's "FSR" option turns on), as opposed to the plain stretch
	inline bool is_edge_upscaler(UpscalerKind kind) { return kind != UpscalerKind::Bilinear; }

	// FSR is never used on a phone's GPU (OpenGL ES), not even asked by name: a Mali-T880 drew 11-13 FPS with it where GSR
	// and the plain stretch held 60, in every game measured. A phone asking for it gets its edge upscaler (GSR) instead.
	inline bool upscaler_allowed(bool phoneGpu, UpscalerKind kind) { return !(phoneGpu && kind == UpscalerKind::Fsr); }

	// The edge upscaler this GPU gets when the game asks for one ("FSR on"):
	// - a phone's GPU (OpenGL ES): GSR, never FSR (see upscaler_allowed);
	// - a computer's: FSR (the better picture, and the GPU has the room), GSR when FSR's shaders are missing.
	// Whatever is missing falls back, down to the plain stretch (always there). 'forced' (PAKAL_UPSCALER: "fsr", "gsr",
	// "bilinear") picks one for a launch when it is there and allowed; a forced "bilinear" leaves no edge upscaler at all.
	inline UpscalerKind edge_upscaler(bool phoneGpu, bool gsrReady, bool fsrReady, const char* forced = nullptr)
	{
		const UpscalerKind wanted = upscaler_named(forced, UpscalerKind::Bilinear);
		if (forced && wanted == UpscalerKind::Bilinear && std::strcmp(forced, "bilinear") == 0) return UpscalerKind::Bilinear;
		if (wanted == UpscalerKind::Gsr && gsrReady) return UpscalerKind::Gsr;
		if (wanted == UpscalerKind::Fsr && fsrReady && upscaler_allowed(phoneGpu, wanted)) return UpscalerKind::Fsr;
		if (phoneGpu) return gsrReady ? UpscalerKind::Gsr : UpscalerKind::Bilinear;
		if (fsrReady) return UpscalerKind::Fsr;
		return gsrReady ? UpscalerKind::Gsr : UpscalerKind::Bilinear;
	}
}
