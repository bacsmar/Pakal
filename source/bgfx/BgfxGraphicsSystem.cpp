///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: BgfxGraphicsSystem.cpp
// Original Author: Salvador Noel Romo Garcia.
// Creation Date: January 29, 2026
//
// Purpose: bgfx graphics system implementation
//
///////////////////////////////////////////////////////////////////////////////////////////////////////

#include "BgfxGraphicsSystem.h"
#include "BgfxSceneTarget.h"
#include "WorkShare.h"
#include "BgfxParticleRenderer.h"
#include <atomic>
#include <thread>
#include "IDebugDrawer.h"
#include "OSManager.h"
#include "ComponentFactory.h"
#include "LogMgr.h"
#include "Profiler.h"

#include "SpriteComponent_Bgfx.h"
#include "MeshComponent3D_Bgfx.h"
#include "BgfxCallbacks.h"
#include "ResourceManager.h"
#include "ZipSourceMiniz.h"
#include "IUIManager.h"
#include "CameraComponent_Bgfx.h"
#include "CameraComponent3D_Bgfx.h"
#include "components/SpriteComponent2D.h"
#include "components/CameraComponent2D.h"
#include "components/CameraComponent3D.h"

#include <bgfx/bgfx.h>
#if defined(__ANDROID__)
#include <sys/system_properties.h>
#include <dlfcn.h>
#endif
#include <debugdraw/debugdraw.h>
#include <bx/file.h>
#include <bx/math.h>
#include <bx/readerwriter.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <string>
#include <cstdlib>
#include <cstring>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

namespace
{
	const bgfx::Memory* load_shader_memory(const char* path)
	{
		// from wherever the resource manager finds it (a folder, a zip, the APK)
		const auto bytes = ResourceMgr.read_bytes(path);
		if (!bytes)
		{
			return nullptr;
		}
		const uint32_t size = static_cast<uint32_t>(bytes->size());
		const bgfx::Memory* mem = bgfx::alloc(size + 1);
		if (size) std::memcpy(mem->data, bytes->data(), size);
		mem->data[mem->size - 1] = '\0';
		return mem;
	}

	const char* get_shader_renderer_dir(bgfx::RendererType::Enum type)
	{
		switch (type)
		{
		case bgfx::RendererType::Direct3D11: return "dx11";
		case bgfx::RendererType::Direct3D12: return "dxil";
		case bgfx::RendererType::Metal:      return "metal";
		case bgfx::RendererType::OpenGL:     return "glsl";
		case bgfx::RendererType::OpenGLES:   return "essl";
		case bgfx::RendererType::Vulkan:     return "spirv";
		case bgfx::RendererType::WebGPU:     return "wgsl";
		case bgfx::RendererType::Noop:
		case bgfx::RendererType::Count:
		default:                             return "glsl";
		}
	}

	bgfx::RendererType::Enum parse_renderer_from_env(const char* value)
	{
		if (!value)
		{
			return bgfx::RendererType::Count;
		}

		if (0 == std::strcmp(value, "opengl")) return bgfx::RendererType::OpenGL;
		if (0 == std::strcmp(value, "opengles")) return bgfx::RendererType::OpenGLES;
		if (0 == std::strcmp(value, "vulkan")) return bgfx::RendererType::Vulkan;
		if (0 == std::strcmp(value, "noop")) return bgfx::RendererType::Noop;
		if (0 == std::strcmp(value, "auto")) return bgfx::RendererType::Count;

		return bgfx::RendererType::Count;
	}
}

namespace
{
	// Workers that share a frame's posing (every skinned model's pose is its own work: WorkShare). Made the first time a crowd
	// is posed; one fewer than the cores, at most 6
	Pakal::WorkShare& pose_workers()
	{
		static Pakal::WorkShare workers(Pakal::WorkShare::workers_for_cores(6));
		return workers;
	}
}

namespace Pakal
{
	BgfxGraphicsSystem::BgfxGraphicsSystem(const Settings& settings) : GraphicsSystem(settings),
		m_resized_callback_id(0), m_destroyed_callback_id(0), m_created_callback_id(0),
		m_sprite_program(BGFX_INVALID_HANDLE)
	{
		LOG_INFO("[BgfxGraphicsSystem] Constructing bgfx graphics system");
	}

	BgfxGraphicsSystem::~BgfxGraphicsSystem()
	{
		LOG_INFO("[BgfxGraphicsSystem] Destroying bgfx graphics system");
	}

	void BgfxGraphicsSystem::setup_window_callbacks()
	{
		m_created_callback_id = OSMgr.event_window_created.add_listener([this](const WindowArgs& args)
		{
			LOG_INFO("[BgfxGraphicsSystem] Window created callback");
		});

		m_resized_callback_id = OSMgr.event_window_resized.add_listener([this](const WindowArgs& args)
		{
			on_window_resized(args);
		});

		m_destroyed_callback_id = OSMgr.event_window_destroyed.add_listener([this](const WindowArgs& args)
		{
			LOG_INFO("[BgfxGraphicsSystem] Window destroyed callback");
		});
	}

	void BgfxGraphicsSystem::on_window_resized(const WindowArgs& args)
	{
		LOG_INFO("[BgfxGraphicsSystem] Window resized to %dx%d", args.size_x, args.size_y);
		if (m_auto_render_height > 0 && args.size_y > 0)
		{
			// no taller than the most lines wanted: a maximized window is drawn smaller and scaled up
			m_render_scale = std::min(1.0f, static_cast<float>(m_auto_render_height) / static_cast<float>(args.size_y));
			if (m_render_scale < 1.0f) LOG_INFO("[BgfxGraphicsSystem] Drawing at %.0f%% of the window (PAKAL_RENDER_HEIGHT %u)", m_render_scale * 100.0f, m_auto_render_height);
		}
		if (m_render_scale < 1.0f)
		{
			m_output_width = args.size_x;
			m_output_height = args.size_y;
			m_width = std::max(1u, uint32_t(args.size_x * m_render_scale));
			m_height = std::max(1u, uint32_t(args.size_y * m_render_scale));
		}
		else
		{
			m_width = args.size_x;
			m_height = args.size_y;
			if (m_output_width) { m_output_width = args.size_x; m_output_height = args.size_y; }   // drawn at the window's size
			if (m_auto_render_height > 0) m_render_scale = 1.0f;
		}
		reset_backbuffer();
		bgfx::setViewRect(m_main_view_id, 0, 0, uint16_t(m_width), uint16_t(m_height));
	}

	namespace
	{
		constexpr int kGovernorStartSeconds = 8;
	}

	void BgfxGraphicsSystem::set_governor(bool enabled, unsigned maxFps)
	{
		// (what a game configured stays when it is turned on or off)
		const Governor kept = m_governor;
		m_governor = Governor();
		m_governor.steps = kept.steps;
		m_governor.thermalStepDown = kept.thermalStepDown;
		m_governor.thermalLoadedStepDown = kept.thermalLoadedStepDown;
		m_governor.thermalLoad = kept.thermalLoad;
		m_governor.enabled = enabled;
		m_governor.maxFps = m_governor.cap = maxFps;
		m_governor.baseScale = get_render_scale();
		// the first seconds of a launch are not judged: the menu loads and the driver compiles its first programs
		m_governor.warmup = kGovernorStartSeconds;
		set_target_fps(maxFps);
		LOG_INFO("[Governor] %s, starting at %u FPS, render scale %.0f%%", enabled ? "on" : "off", maxFps, m_governor.baseScale * 100.0f);
	}

	void BgfxGraphicsSystem::set_fsr(bool on)
	{
		// PAKAL_FSR (a launch's debug switch) wins over the game's saved option: a run told "no FSR" stays without it
		// A 2D game (no_3d: sprites) is drawn at its full size with no upscaler: FSR is for a 3D scene, and it only blurs
		// sprites. The game's option asking for it is refused (a launch's PAKAL_FSR, below, still wins)
		if (on && m_settings.no_3d)
		{
			LOG_INFO("[BgfxGraphicsSystem] FSR asked by a 2D game: it is drawn at its full size instead");
			on = false;
		}
		if (const char* forced = std::getenv("PAKAL_FSR"))
		{
			const bool want = std::string(forced) != "0";
			if (want != on) LOG_INFO("[BgfxGraphicsSystem] FSR %s asked, kept %s by PAKAL_FSR", on ? "on" : "off", want ? "on" : "off");
			on = want;
		}
		m_fsr = on;
		m_upscaler = on ? m_edge_upscaler : Upscaler::Bilinear;
		const float scale = std::clamp(start_scale(on), 0.25f, 1.0f);
		m_governor.baseScale = scale;
		set_render_scale(scale);
		LOG_INFO("[BgfxGraphicsSystem] FSR %s: drawing at %.0f%% of the screen, upscaler %s", on ? "on" : "off", scale * 100.0f,
			upscaler_name(m_upscaler));
	}

	bool BgfxGraphicsSystem::upscaler_ready(Upscaler upscaler) const
	{
		// the plain stretch is EASU's program with its bilinear switch
		if (!bgfx::isValid(m_easu_program)) return false;
		if (upscaler == Upscaler::Fsr) return bgfx::isValid(m_rcas_program);
		if (upscaler == Upscaler::Gsr) return bgfx::isValid(m_gsr_program);
		return true;
	}

	void BgfxGraphicsSystem::set_upscaler(Upscaler upscaler)
	{
		const bool gles = bgfx::getRendererType() == bgfx::RendererType::OpenGLES;
		if (!upscaler_allowed(gles, upscaler))
		{
			LOG_WARNING("[BgfxGraphicsSystem] Upscaler %s asked: never on a phone's GPU, %s instead", upscaler_name(upscaler),
				upscaler_name(m_edge_upscaler));
			upscaler = m_edge_upscaler;
		}
		if (!upscaler_ready(upscaler))
		{
			LOG_WARNING("[BgfxGraphicsSystem] Upscaler %s asked, not available here: the plain stretch", upscaler_name(upscaler));
			upscaler = Upscaler::Bilinear;
		}
		m_upscaler = upscaler;
	}

	std::string BgfxGraphicsSystem::governor_status() const
	{
		char text[160];
		std::snprintf(text, sizeof(text), "%s: cap %u, scale %.0f%%, %.0f FPS, work %.1f ms, thermal %d, wait x%.0f",
			m_governor.enabled ? "Governor" : "Governor off", m_governor.cap, get_render_scale() * 100.0f, m_governor.lastFps,
			m_governor.lastWorkMs, m_governor.thermal, m_governor.backoff);
		return text;
	}

	// The system's thermal status (Android 11+: 0 none ... 6 shutdown), looked up at run time; -1 where there is none
	int BgfxGraphicsSystem::read_thermal_status()
	{
#if BX_PLATFORM_ANDROID
		using Acquire = void* (*)();
		using Status = int (*)(void*);
		static void* library = dlopen("libandroid.so", RTLD_NOW);
		static const auto acquire = library ? reinterpret_cast<Acquire>(dlsym(library, "AThermal_acquireManager")) : nullptr;
		static const auto status = library ? reinterpret_cast<Status>(dlsym(library, "AThermal_getCurrentThermalStatus")) : nullptr;
		static void* manager = acquire ? acquire() : nullptr;
		return manager && status ? status(manager) : -1;
#else
		return -1;
#endif
	}

	// Once a second: too slow for 3 seconds in a row -> a step down (60 -> 30 FPS, then 12% less render scale, down to half
	// the screen); room to spare for 20 seconds -> a step up (the scale 30 s after the last step down, the cap last and 2
	// minutes after). A thermal status counts as too slow by set_governor_thermal's rule. The room to spare is the frame's
	// work without the wait for the screen, or the GPU's time when its timer is there (GovernorRules.h): a step up that
	// does not hold for a minute doubles the waits (up to 8 times), so a phone that cannot keep 60 stops trying, and one
	// that can stays there. With everything back and room still to spare, the picture grows past its start, up to the
	// level's renderScale or, when the GPU's time is measured, the platform's plain share (governor_top_scale). Without
	// the GPU's timer, two steps up that do not hold end the tries until the next level (governor_may_climb).
	void BgfxGraphicsSystem::set_governor_steps(std::vector<unsigned> steps)
	{
		steps.erase(std::remove_if(steps.begin(), steps.end(), [](unsigned fps) { return fps < 10 || fps > 240; }), steps.end());
		if (steps.empty()) return;
		std::sort(steps.begin(), steps.end(), std::greater<unsigned>());
		steps.erase(std::unique(steps.begin(), steps.end()), steps.end());
		m_governor.steps = std::move(steps);
	}

	void BgfxGraphicsSystem::set_ao_tuning(unsigned divisor, unsigned taps, float boost)
	{
		m_ao_divisor = std::clamp(divisor, 1u, 8u);
		m_ao_taps = taps == 0 ? 0u : std::clamp(taps, 2u, 8u);
		m_ao_boost = std::clamp(boost, 0.1f, 8.0f);
	}

	void BgfxGraphicsSystem::set_governor_thermal(int stepDown, int loadedStepDown, float load)
	{
		m_governor.thermalStepDown = std::clamp(stepDown, 1, 6);
		m_governor.thermalLoadedStepDown = std::clamp(loadedStepDown, 1, m_governor.thermalStepDown);
		m_governor.thermalLoad = std::clamp(load, 0.1f, 1.0f);
	}

	void BgfxGraphicsSystem::governor_frame(double workMs)
	{
		Governor& g = m_governor;
		++g.frames;
		g.workMs += workMs;
		g.worstMs = std::max(g.worstMs, workMs);
		const auto now = std::chrono::steady_clock::now();
		const double seconds = std::chrono::duration<double>(now - g.windowStart).count();
		if (seconds < 1.0)
		{
			return;
		}
		g.lastFps = g.frames / seconds;
		g.lastWorkMs = g.workMs / std::max(1, g.frames);
		const bool loading = g.worstMs > 120.0;   // a level loading in steps: not the device being slow
		g.frames = 0;
		g.workMs = 0.0;
		g.worstMs = 0.0;
		g.windowStart = now;
		g.secondsSinceDown += seconds;
		g.secondsSinceUp += seconds;
		g.thermal = read_thermal_status();
		// the lowest quality never upscales with FSR: on an old phone's GPU its passes cost more than the pixels they save (a
		// a 2016 phone: 16 FPS with it, 28 stretched plainly), so the picture is stretched plainly from the start, not after the
		// governor's wait and three slow seconds; and it starts at 40% (the S7, fill-bound: 28 FPS at 50%, 41 at 40%: a
		// steady 30 needs that room, a frame a little over 33 ms waits for the next vsync)
		// (unless the game's lowest level says how much of the screen it draws: a light game's low is not an old phone's)
		if (g.enabled && m_quality == Quality::Low && !g.lowestSet && is_upscaling() && m_presets[size_t(Quality::Low)].renderScale <= 0.0f)
		{
			g.lowestSet = true;
			if (is_edge_upscaler(m_upscaler))
			{
				m_upscaler = Upscaler::Bilinear;
				g.fsrDropped = true;
			}
			if (can_upscale() && get_render_scale() > 0.41f)
			{
				set_render_scale(0.4f);
				g.baseScale = 0.4f;
			}
			LOG_INFO("[Governor] the lowest quality: the picture stretched plainly instead of FSR, render scale %.0f%%", g.baseScale * 100.0f);
		}
		if (loading)
		{
			g.warmup = 6;
			g.failedClimbs = 0;   // a new level: its own tries
		}
		const bool warming = g.warmup > 0;
		if (warming) --g.warmup;
		if (!g.enabled || loading || warming || m_governorHeld)
		{
			g.slow = 0;
			return;
		}
		// ATHERMAL_STATUS_MODERATE is 2, SEVERE 3: a warm phone that is not working hard keeps its frame rate, one near its
		// limit (some phones cut their clocks to half) steps down as it warms
		const double budgetMs = 1000.0 / double(std::max(g.cap, 1u));
		const bool loaded = g.lastWorkMs > g.thermalLoad * budgetMs;
		const bool hot = g.thermal >= g.thermalStepDown || (g.thermal >= g.thermalLoadedStepDown && loaded);
		const bool slow = hot || g.lastFps < g.cap * 0.87;
		const float scale = get_render_scale();
		// the next cap down and up among the steps (below the starting cap)
		unsigned lower = 0, higher = 0;
		for (unsigned step : g.steps)
		{
			if (step > g.maxFps) continue;
			if (step < g.cap && step > lower) lower = step;
			if (step > g.cap && (higher == 0 || step < higher)) higher = step;
		}
		if (higher == 0 && g.cap < g.maxFps) higher = g.maxFps;
		// room to spare: the frame's work fits well inside the next step up (its own cap while the picture is smaller)
		const unsigned roomFor = scale < g.baseScale - 0.01f || higher == 0 ? g.cap : higher;
		const bool spare = !hot && g.lastWorkMs < 1000.0 / double(std::max(roomFor, 1u)) * 0.85;
		g.slow = slow ? g.slow + 1 : 0;
		g.spare = spare ? g.spare + 1 : 0;
		if (g.slow >= 3)
		{
			g.slow = g.spare = 0;
			g.secondsSinceDown = 0.0;
			if (g.secondsSinceUp < 60.0)
			{
				// the last step up did not hold
				g.backoff = std::min(8.0, g.backoff * 2.0);
				if (++g.failedClimbs == 2 && !g.gpuMeasured)
					LOG_INFO("[Governor] two steps up did not hold and this GPU has no timer: no more tries until the next level");
			}
			if (lower > 0 && is_edge_upscaler(m_upscaler) && is_upscaling())
			{
				// the cheapest step first: a little sharpness instead of half the frames
				LOG_INFO("[Governor] %.0f FPS (thermal %d): the picture stretched plainly instead of %s", g.lastFps, g.thermal,
					upscaler_name(m_upscaler));
				m_upscaler = Upscaler::Bilinear;
				g.fsrDropped = true;
			}
			else if (!g.cutoutEffectsDropped && ((m_post_active && m_post_msaa) || (m_upscale_active && m_frame_msaa)
				|| (m_ao_active && stable_ssao_enabled())))
			{
				g.cutoutEffectsDropped = true;
				LOG_INFO("[Governor] %.0f FPS (thermal %d): lighter cutout and SSAO rendering", g.lastFps, g.thermal);
			}
			else if (lower > 0)
			{
				g.cap = lower;
				set_target_fps(lower);
				LOG_INFO("[Governor] %.0f FPS (thermal %d): the picture at %u", g.lastFps, g.thermal, lower);
			}
			else if (const float lowest = m_quality == Quality::Low ? 0.4f : 0.5f; can_upscale() && m_fsr && scale > lowest + 0.01f)
			{
				// (the lowest quality may draw smaller still: a 2016 phone, fill-bound, held 28 FPS at 50% and 41 at 40%)
				set_render_scale(std::max(lowest, scale * 0.88f));
				LOG_INFO("[Governor] %.0f FPS at %u (thermal %d): render scale %.0f%%", g.lastFps, g.cap, g.thermal, std::max(lowest, scale * 0.88f) * 100.0f);
			}
		}
		else if (g.spare >= 20 && governor_may_climb(g.gpuMeasured, g.failedClimbs))
		{
			g.spare = 0;
			if (scale < g.baseScale - 0.01f && g.secondsSinceDown > 30.0 * g.backoff)
			{
				g.secondsSinceUp = 0.0;
				set_render_scale(std::min(g.baseScale, scale / 0.88f));
				LOG_INFO("[Governor] room to spare (%.1f ms a frame): render scale %.0f%%", g.lastWorkMs, std::min(g.baseScale, scale / 0.88f) * 100.0f);
			}
			else if (g.cutoutEffectsDropped && scale >= g.baseScale - 0.01f && g.cap == g.maxFps
				&& g.lastFps >= g.cap * 0.95 && g.secondsSinceDown > 120.0 * g.backoff)
			{
				g.cutoutEffectsDropped = false;
				g.secondsSinceUp = 0.0;
				LOG_INFO("[Governor] room to spare: cutout and SSAO quality restored");
			}
			else if (scale >= g.baseScale - 0.01f && higher > 0 && g.secondsSinceDown > 120.0 * g.backoff)
			{
				// one step up (the frame's work fits in it: 'spare')
				g.secondsSinceUp = 0.0;
				g.cap = higher;
				set_target_fps(higher);
				LOG_INFO("[Governor] room to spare (%.1f ms a frame): trying %u FPS", g.lastWorkMs, higher);
			}
			else if (const float top = governor_top_scale(g.baseScale, m_presets[size_t(m_quality)].renderScale, m_settings.plain_scale, g.gpuMeasured);
				can_upscale() && scale >= g.baseScale - 0.01f && scale < top - 0.01f && g.cap >= g.maxFps && !g.cutoutEffectsDropped
				&& g.secondsSinceDown > 60.0 * g.backoff)
			{
				// everything back, and still room: a bigger picture than the start, up to what the level or the GPU's timer allows
				g.secondsSinceUp = 0.0;
				set_render_scale(std::min(top, scale / 0.88f));
				LOG_INFO("[Governor] room to spare (%.1f ms a frame): render scale %.0f%% (above the start)", g.lastWorkMs, std::min(top, scale / 0.88f) * 100.0f);
			}
			else if (g.fsrDropped && m_quality != Quality::Low && g.fsrRetries < 1 && g.cap >= g.maxFps && g.secondsSinceDown > 60.0 * g.backoff)
			{
				g.secondsSinceUp = 0.0;
				g.fsrDropped = false;
				++g.fsrRetries;
				m_upscaler = m_edge_upscaler;
				LOG_INFO("[Governor] room to spare (%.1f ms a frame): %s again", g.lastWorkMs, upscaler_name(m_upscaler));
			}
		}
	}

	// A new render scale: the picture's size changes, the back buffer's does not (the targets are made again for it)
	void BgfxGraphicsSystem::apply_render_scale()
	{
		if (m_pending_render_scale <= 0.0f)
		{
			return;
		}
		const float scale = std::clamp(m_pending_render_scale, 0.25f, 1.0f);
		m_pending_render_scale = 0.0f;
		const uint32_t outW = get_output_width(), outH = get_output_height();
		m_output_width = outW;
		m_output_height = outH;
		m_width = std::max(1u, uint32_t(std::lround(outW * scale)));
		m_height = std::max(1u, uint32_t(std::lround(outH * scale)));
		if (m_render_scale < 1.0f || scale < 1.0f) m_render_scale = scale; // a desktop window keeps it when resized
		LOG_INFO("[BgfxGraphicsSystem] Drawing at %ux%u of %ux%u (%.0f%%)", m_width, m_height, outW, outH, scale * 100.0f);
	}

	void BgfxGraphicsSystem::reset_backbuffer(void* newWindow)
	{
		// the main window's swap chain at the output's size; a new native window (Android's surface after a resume) moves it
		// there, keeping the device and every GPU resource
		bgfx::SwapChain swapChain;
		swapChain.width = get_output_width();
		swapChain.height = get_output_height();
		swapChain.nwh = newWindow;
		bgfx::reset(m_reset_flags, &swapChain);
	}

	void BgfxGraphicsSystem::on_init_graphics(const WindowArgs& args)
	{
		LOG_INFO("[BgfxGraphicsSystem] Initializing bgfx graphics system");
		// the resource manager's zip source (miniz comes with bimg, which this backend links); the resource manager is
		// initialized by now (the engine's run)
		if (!ResourceMgr.has_source_factory<ZipSource>())
		{
			ResourceMgr.register_source<ZipSource>([]() -> ZipSource* { return new ZipSourceMiniz(); });
		}
		// PAKAL_MOUNT_ZIP=<a.zip>[;<b.zip>...]: their files read as if they were on the disk (a pack, a mod, a test)
		if (const char* zips = std::getenv("PAKAL_MOUNT_ZIP"))
		{
			std::stringstream list(zips);
			for (std::string zip; std::getline(list, zip, ';');)
			{
				if (!zip.empty()) ResourceMgr.add_source<ZipSource>(zip, true, std::string());
			}
		}
		LOG_INFO("[BgfxGraphicsSystem] Window ID: %u, Resolution: %dx%d", args.windowId, args.size_x, args.size_y);

		m_width = args.size_x;
		m_height = args.size_y;
		// Drawn smaller than the screen and scaled up: the settings' output size (Android), or PAKAL_RENDER_SCALE on desktops
		// (the same size counts: nothing is scaled until the render scale goes down, but it can)
		if (m_settings.output_resolution.x >= int(m_width) && m_settings.output_resolution.y >= int(m_height) && m_settings.output_resolution.x > 0)
		{
			m_output_width = uint32_t(m_settings.output_resolution.x);
			m_output_height = uint32_t(m_settings.output_resolution.y);
		}
		else if (const char* scale = std::getenv("PAKAL_RENDER_SCALE"))
		{
			m_render_scale = std::clamp(static_cast<float>(std::atof(scale)), 0.25f, 1.0f);
			if (m_render_scale < 1.0f)
			{
				m_output_width = m_width;
				m_output_height = m_height;
				m_width = std::max(1u, uint32_t(m_width * m_render_scale));
				m_height = std::max(1u, uint32_t(m_height * m_render_scale));
			}
		}
#if !BX_PLATFORM_ANDROID
		else
		{
			// A desktop window: drawn at its own size, or up to PAKAL_RENDER_HEIGHT lines and scaled up past that
			const char* lines = std::getenv("PAKAL_RENDER_HEIGHT");
			m_auto_render_height = lines ? static_cast<uint32_t>(std::max(0, std::atoi(lines))) : 0u;
			if (m_auto_render_height > 0)
			{
				m_output_width = m_width;
				m_output_height = m_height;
				m_render_scale = std::min(1.0f, static_cast<float>(m_auto_render_height) / static_cast<float>(std::max(1u, m_height)));
				m_width = std::max(1u, uint32_t(m_width * m_render_scale));
				m_height = std::max(1u, uint32_t(m_height * m_render_scale));
			}
		}
#endif
		// stops below the most sharpening; "off": none, and no RCAS pass at all (EASU writes the screen)
		if (const char* sharp = std::getenv("PAKAL_SHARPNESS")) m_sharpness = std::string(sharp) == "off" ? -1.0f : static_cast<float>(std::atof(sharp));
		if (is_upscaling())
		{
			LOG_INFO("[BgfxGraphicsSystem] Drawing at %ux%u, scaled up to %ux%u", m_width, m_height, m_output_width, m_output_height);
		}

		// Setup bgfx initialization parameters
		bgfx::Init init;
		const char* renderer_env = std::getenv("PAKAL_BGFX_RENDERER");
		init.type = parse_renderer_from_env(renderer_env);
#if BX_PLATFORM_ANDROID
		// The Android build has OpenGL ES only (the shaders are compiled for it)
		if (init.type == bgfx::RendererType::Count) init.type = bgfx::RendererType::OpenGLES;
#elif defined(PAKAL_LINUX_PLATFORM)
        // The Linux build compiles the engine shaders for OpenGL.
        if (init.type == bgfx::RendererType::Count) init.type = bgfx::RendererType::OpenGL;
#elif defined(PAKAL_WIN32_PLATFORM)
		// The Windows build compiles the engine shaders for Direct3D 11 (bgfx would pick Direct3D 12 by itself since 2026)
		if (init.type == bgfx::RendererType::Count) init.type = bgfx::RendererType::Direct3D11;
#endif
		// Which GPU on a computer with two (a laptop's integrated one and a dedicated one): PAKAL_GPU=integrated|intel,
		// discrete (the default: NVIDIA, else the system's choice), nvidia, amd. Direct3D picks the adapter by vendor.
		init.vendorId = BGFX_PCI_ID_NVIDIA;
		if (const char* gpu = std::getenv("PAKAL_GPU"))
		{
			const std::string want = gpu;
			if (want == "integrated" || want == "intel") init.vendorId = BGFX_PCI_ID_INTEL;
			else if (want == "amd") init.vendorId = BGFX_PCI_ID_AMD;
			else if (want == "nvidia" || want == "discrete") init.vendorId = BGFX_PCI_ID_NVIDIA;
			else if (want == "any") init.vendorId = BGFX_PCI_ID_NONE;
		}
#if BX_PLATFORM_ANDROID
		init.vendorId = BGFX_PCI_ID_NONE;
#endif
		init.callback = &BgfxCallbacks::instance();

		if (init.type == bgfx::RendererType::Count)
		{
			LOG_INFO("[BgfxGraphicsSystem] Renderer selection: auto");
		}
		else
		{
			LOG_INFO("[BgfxGraphicsSystem] Renderer selection from env '%s': %s",
				renderer_env ? renderer_env : "<null>",
				bgfx::getRendererName(init.type));
		}
		
		// Set platform data - for X11 we need both display and window
		#if BX_PLATFORM_ANDROID
			init.swapChain.nwh = args.native_window;
			init.swapChain.ndt = nullptr;
		#elif BX_PLATFORM_LINUX
			init.swapChain.ndt = args.native_display; // X11 Display* (may be null in non-X11 sessions)
			init.swapChain.nwh = (void*)(uintptr_t)args.windowId; // X11 Window
			LOG_INFO("[BgfxGraphicsSystem] Using X11: Display=%p, Window=%u", args.native_display, args.windowId);
		#else
			init.swapChain.nwh = (void*)(uintptr_t)args.windowId;
			init.swapChain.ndt = nullptr;
		#endif
		
		// Set resolution
#if defined(PAKAL_LINUX_PLATFORM)
		// The X11 window uses the desktop's opaque RGB visual (OpenGL only; Vulkan picks its own surface format).
		if (init.type == bgfx::RendererType::OpenGL)
		{
			init.swapChain.formatColor = bgfx::TextureFormat::RGB8;
		}
#endif
		init.swapChain.width = get_output_width();
		init.swapChain.height = get_output_height();
		init.reset = m_settings.vsync ? BGFX_RESET_VSYNC : BGFX_RESET_NONE;
		m_reset_flags = init.reset;

		LOG_INFO("[BgfxGraphicsSystem] Calling bgfx::init()...");
		
		// Initialize bgfx
		if (!bgfx::init(init))
		{
			LOG_ERROR("[BgfxGraphicsSystem] Failed to initialize bgfx!");
			return;
		}

		LOG_INFO("[BgfxGraphicsSystem] bgfx initialized successfully (quality %s)", quality_name(m_quality));
		// (a launch's switch holds before any quality level is applied: a tool that never sets one still compares with it)
		reflections_override(m_reflections);
		contact_shadows_override(m_contact_shadows);
		if (const char* text = std::getenv("PAKAL_HEX_TILING")) MeshComponent3D_Bgfx::set_hex_tiling(std::string(text) != "0");
		// Text overlay for draw_text (HUD and debug messages)
		// Performance runs (PAKAL_FPS_LOG) also time every view on the GPU
		bgfx::setDebug(BGFX_DEBUG_TEXT | (std::getenv("PAKAL_FPS_LOG") ? BGFX_DEBUG_PROFILER : 0));
		LOG_INFO("[BgfxGraphicsSystem] Renderer: %s", bgfx::getRendererName(bgfx::getRendererType()));
		{
			const bgfx::Caps* caps = bgfx::getCaps();
			const uint16_t vendor = caps->vendorId;
			LOG_INFO("[BgfxGraphicsSystem] GPU: %s (vendor 0x%04x, device 0x%04x, %u adapter(s))",
				vendor == BGFX_PCI_ID_NVIDIA ? "NVIDIA" : vendor == BGFX_PCI_ID_AMD ? "AMD" : vendor == BGFX_PCI_ID_INTEL ? "Intel" : "other",
				vendor, caps->deviceId, unsigned(caps->numGPUs));
			// what a profiling session says the device draws with
			char gpu[96];
			std::snprintf(gpu, sizeof(gpu), "%s, vendor 0x%04x, device 0x%04x", bgfx::getRendererName(bgfx::getRendererType()), vendor, caps->deviceId);
			Profiler::get().info("gpu", gpu);
		}

		ddInit();
		LOG_INFO("[BgfxGraphicsSystem] debugdraw initialized");

		// Create sprite shader program
		create_sprite_shader();
		SpriteComponent_Bgfx::create_uniforms();

		// Create 3D mesh shaders, light uniforms and the sky dome
		// (a 2D game, Settings::no_3d: without the 3D programs; a mesh it might still make is not drawn, see register_mesh3d)
		if (!m_settings.no_3d) create_mesh_resources();
		else LOG_INFO("[BgfxGraphicsSystem] 2D only: the 3D programs are not made");
		create_post_resources();
		if (!m_settings.no_3d) create_shadow_resources();
		const char* fsrNames[5] = { "u_fsrCon0", "u_fsrCon1", "u_fsrCon2", "u_fsrCon3", "u_fsrRcas" };
		for (int i = 0; i < 5; ++i) m_u_fsr[i] = bgfx::createUniform(fsrNames[i], bgfx::UniformType::Vec4);
		m_s_fsr_input = bgfx::createUniform("s_fsrInput", bgfx::UniformType::Sampler);
		m_easu_program = load_program("vs_post", "fs_fsr_easu");
		// GSR needs texture gather (ESSL 3.10 on OpenGL ES, whose vertex shader must be of the same version)
		const bool gles = bgfx::getRendererType() == bgfx::RendererType::OpenGLES;
		// FSR's sharpening pass: not on a phone's GPU, where FSR is never used (UpscalerChoice.h, upscaler_allowed)
		if (upscaler_allowed(gles, Upscaler::Fsr)) m_rcas_program = load_program("vs_post", "fs_fsr_rcas");
		m_u_gsr[0] = bgfx::createUniform("u_gsr0", bgfx::UniformType::Vec4);
		m_u_gsr[1] = bgfx::createUniform("u_gsr1", bgfx::UniformType::Vec4);
		m_s_gsr_input = bgfx::createUniform("s_gsrInput", bgfx::UniformType::Sampler);
		if (!gles || (bgfx::getCaps()->supported & BGFX_CAPS_COMPUTE))   // (compute: OpenGL ES 3.1, as gather)
			m_gsr_program = load_program(gles ? "vs_post_es31" : "vs_post", "fs_gsr");
		{
			// the edge upscaler by the GPU's kind (UpscalerChoice.h); PAKAL_UPSCALER=bilinear|fsr|gsr picks one for a launch
			const char* forced = std::getenv("PAKAL_UPSCALER");
			m_edge_upscaler = edge_upscaler(gles, upscaler_ready(Upscaler::Gsr), upscaler_ready(Upscaler::Fsr), forced);
			if (forced || is_edge_upscaler(m_upscaler)) m_upscaler = m_edge_upscaler;
			LOG_INFO("[BgfxGraphicsSystem] Edge upscaler: %s (GSR %s, FSR %s), in use: %s", upscaler_name(m_edge_upscaler),
				upscaler_ready(Upscaler::Gsr) ? "ready" : "missing", upscaler_ready(Upscaler::Fsr) ? "ready" : "missing",
				upscaler_name(m_upscaler));
		}

		// Setup main view
		bgfx::setViewClear(m_main_view_id, 
			BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 
			0x303030ff, // Dark gray background
			1.0f, 
			0);
		bgfx::setViewRect(m_main_view_id, 0, 0, uint16_t(m_width), uint16_t(m_height));

		// Setup window event callbacks
		setup_window_callbacks();

		// The development panels (the game's UI manager is made by GraphicsSystem and initialized after this)
		m_debug_ui.initialize(m_debug_ui_view_id, get_output_height());
		if (m_settings.governor) set_governor(true, m_settings.max_fps);
		m_debug_ui.attach_input(OSMgr.get_input_manager());
	}

	void BgfxGraphicsSystem::on_terminate_graphics()
	{
		LOG_INFO("[BgfxGraphicsSystem] Terminating bgfx graphics system");

		release_preloaded();   // (its textures, before bgfx goes)
		m_scatters.clear();    // (the ground cover a level left: its GPU resources, before bgfx goes)
		m_grass.destroy();     // (the grass fields, and the grass program)
		m_scatterModels.clear();
		m_figures.clear();       // (the figures a game left, then their models)
		m_figureModels.clear();
		m_stageCamera.reset();

		// Clear sprite registrations
		m_sprites.clear();
		m_meshes3d.clear();
		m_active_camera = nullptr;

		// Destroy sprite shader
		if (bgfx::isValid(m_sprite_program))
		{
			bgfx::destroy(m_sprite_program);
		}
		SpriteComponent_Bgfx::destroy_uniforms();

		for (auto& job : m_pictureJobs) release_picture(job);
		m_pictureJobs.clear();
		clear_gi_volume();
		clear_lightmap();
		destroy_shadow_resources();
		destroy_post_resources();
		destroy_upscale_resources();
		destroy_mesh_resources();

		// Remove event listeners
		OSMgr.event_window_created	 -= m_created_callback_id;
		OSMgr.event_window_resized	 -= m_resized_callback_id;
		OSMgr.event_window_destroyed -= m_destroyed_callback_id;

		m_debug_ui.terminate();

		// Shutdown bgfx
		ddShutdown();
		LOG_INFO("[BgfxGraphicsSystem] debugdraw shutdown complete");

		bgfx::shutdown();
		LOG_INFO("[BgfxGraphicsSystem] bgfx shutdown complete");
	}

	void BgfxGraphicsSystem::on_update_graphics(long long dt)
	{
		const auto frameStart = std::chrono::steady_clock::now();
		// a quality asked for (set_quality_level: a game's options), on this thread
		// a game's quality profile (set_quality_profile), before a level asked with it
		std::unique_ptr<QualityProfile> profile;
		{
			std::lock_guard<std::mutex> lock(m_profileMutex);
			profile = std::move(m_pendingProfile);
		}
		if (profile)
		{
			m_profileStart = profile->start;
			for (int i = 0; i < kQualityLevels; ++i) m_presets[size_t(i)] = profile->presets[size_t(i)];
			if (!profile->governorSteps.empty()) set_governor_steps(profile->governorSteps);
			if (profile->thermalGiven) set_governor_thermal(profile->thermalStepDown, profile->thermalLoadedStepDown, profile->thermalLoad);
			if (profile->aoGiven) set_ao_tuning(profile->aoDivisor, profile->aoTaps, profile->aoBoost);
			set_quality(m_quality);
			LOG_INFO("[BgfxGraphicsSystem] Quality profile: starts at %s", m_profileStart >= 0 ? quality_name(Quality(m_profileStart)) : "the device's level");
		}
		if (const int asked = m_qualityRequest.exchange(-2); asked != -2)
		{
			set_quality(asked < 0 ? device_quality() : static_cast<Quality>(asked));
		}
        if (m_previousFrame.time_since_epoch().count())
            m_frameTiming.add(std::chrono::duration<double, std::milli>(frameStart - m_previousFrame).count());
        m_previousFrame = frameStart;
		// Clear every frame
		bgfx::setViewClear(
			m_main_view_id,
			BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH,
			0x303030ff,
			1.0f,
			0
		);
		bgfx::setViewRect(m_main_view_id, 0, 0, uint16_t(m_width), uint16_t(m_height));

		// With post-processing the 3D views draw into the post target; otherwise straight onto the screen (or the frame
		// target, when the picture is scaled up)
		apply_render_scale();
		bgfx::setViewRect(m_main_view_id, 0, 0, uint16_t(m_width), uint16_t(m_height));
		const bool postWanted = (m_post.enabled || m_fade[3] > 0.001f || m_sketch > 0.0f) && m_active_camera;
		m_post_active = postWanted && prepare_post_target();
		m_upscale_active = prepare_upscale();
		if (is_upscaling() && !m_upscale_active)
		{
			// The picture cannot be scaled up on this GPU (a target it does not support, or the upscaler's shaders missing):
			// drawn at the screen's size from now on, never in a corner of the screen with the rest left uncleared
			LOG_WARNING("[BgfxGraphicsSystem] The %ux%u picture cannot be scaled up to %ux%u here: drawn at the screen's size",
				m_width, m_height, get_output_width(), get_output_height());
			m_upscale_unavailable = true;
			m_governor.baseScale = 1.0f;
			m_pending_render_scale = 1.0f;
			apply_render_scale();
			bgfx::setViewRect(m_main_view_id, 0, 0, uint16_t(m_width), uint16_t(m_height));
			m_post_active = postWanted && prepare_post_target();
		}
		bgfx::FrameBufferHandle target = get_screen_target();
		if (m_post_active) target = m_post_target;
		bgfx::setViewFrameBuffer(m_main_view_id, target);
		bgfx::setViewFrameBuffer(m_transparent_view_id, target);
		// The whole target cleared before anything: a view clears only its own rectangle, and a camera that keeps its shape
		// (CameraComponent_Bgfx's automatic viewport) leaves bars that would keep old frames when the window changes size
		bgfx::setViewFrameBuffer(m_clear_view_id, target);
		bgfx::setViewClear(m_clear_view_id, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x303030ff, 1.0f, 0);
		bgfx::setViewRect(m_clear_view_id, 0, 0, uint16_t(m_width), uint16_t(m_height));
		bgfx::touch(m_clear_view_id);

		// Solid 3D materials nearest first (MeshComponent3D_Bgfx::set_sort_view): what is hidden fails the depth test before
		// it is shaded. PAKAL_DEPTH_SORT=0 sorts them by program instead (fewer state changes, every pixel shaded).
		static const bool depthSort = !std::getenv("PAKAL_DEPTH_SORT") || std::string(std::getenv("PAKAL_DEPTH_SORT")) != "0";
		bgfx::setViewMode(m_main_view_id, depthSort ? bgfx::ViewMode::DepthAscending : bgfx::ViewMode::Default);

		// Blended 3D materials: same target and camera, no clear, drawn in submission order
		bgfx::setViewClear(m_transparent_view_id, BGFX_CLEAR_NONE);
		bgfx::setViewMode(m_transparent_view_id, bgfx::ViewMode::Sequential);
		bgfx::setViewRect(m_transparent_view_id, 0, 0, uint16_t(m_width), uint16_t(m_height));

		// Apply camera matrices if we have an active camera (held at a pose by a tool: there, whatever the game set)
		if (m_active_camera && m_cameraHeld)
		{
			if (auto* camera = dynamic_cast<CameraComponent3D_Bgfx*>(m_active_camera))
			{
				camera->set_position(m_heldEye[0], m_heldEye[1], m_heldEye[2]);
				camera->look_at(m_heldLook[0], m_heldLook[1], m_heldLook[2]);
				camera->update(0.0f);
			}
		}
		if (m_active_camera)
		{
			m_active_camera->apply_camera(m_main_view_id);
			m_active_camera->apply_camera(m_transparent_view_id);
		}
		else
		{
			static bool camera_warned = false;
			if (!camera_warned)
			{
				LOG_WARNING("[BgfxGraphicsSystem] No active camera set");
				camera_warned = true;
			}
		}

		const float dt_seconds = static_cast<float>(dt) * 0.001f;

		// The sun's view first (view 3 runs before the rest), so the lit meshes can read its depth
		// The interface goes after the upscale (drawn at the screen's size, not scaled up with the picture)
		// The environment's cube (reflections) before everything: the lit meshes read it
		const bgfx::ViewId order[] = { m_environment_view_id, bgfx::ViewId(m_environment_view_id + 1), bgfx::ViewId(m_environment_view_id + 2),
			bgfx::ViewId(m_environment_view_id + 3), bgfx::ViewId(m_environment_view_id + 4), bgfx::ViewId(m_environment_view_id + 5),
			m_shadow_view_id, m_clear_view_id, m_main_view_id, m_transparent_view_id, m_bloom_view_id,
			bgfx::ViewId(m_bloom_view_id + 1), bgfx::ViewId(m_bloom_view_id + 2), bgfx::ViewId(m_bloom_view_id + 3),
			bgfx::ViewId(m_bloom_view_id + 4), m_ao_view_id, bgfx::ViewId(m_ao_view_id + 1), bgfx::ViewId(m_ao_view_id + 2),
			m_post_view_id, m_overlay_view_id, m_easu_view_id, m_rcas_view_id, m_ui_view_id,
			m_debug_ui_view_id };
		bgfx::setViewOrder(0, BX_COUNTOF(order), order);
		prepare_shadow();
		const float giOrigin[4] = { m_gi_origin[0], m_gi_origin[1], m_gi_origin[2], m_gi_enabled ? m_gi_origin[3] : 0.0f };
		MeshComponent3D_Bgfx::set_gi_state(m_gi_texture, giOrigin, m_gi_size);
		MeshComponent3D_Bgfx::set_lightmap_state(m_lightmap_enabled ? m_lightmap_texture : bgfx::TextureHandle(BGFX_INVALID_HANDLE), m_lightmap_shadow,
			m_lightmap_relative);
		MeshComponent3D_Bgfx::set_depth_program(m_shadow_program);
		MeshComponent3D_Bgfx::set_shadow_cutout_program(m_shadow_cutout_program);

		// Sky first (depth test LEQUAL, drawn at the far plane), then the lit 3D meshes
		render_sky();
		m_frameDrawing = take_frame_drawing();
		// Particles go first in the blended view (it keeps the order): a faded building in front of them is drawn after
		{
			PAKAL_PROFILE_SCOPE("gfx.particles");
			render_particles();
		}
		// the GPU's particles: moved in the sun's view (the first to run), drawn with the blended things
		m_gpuParticles.frame(dt_seconds, m_shadow_view_id, m_transparent_view_id);
		{
			PAKAL_PROFILE_SCOPE("gfx.meshes");   // the models' poses and draws (gfx.pose: the poses alone)
			render_meshes3d(dt_seconds);
		}

		// Update and render all registered sprites
		const auto spritesAt = std::chrono::steady_clock::now();
		{
			PAKAL_PROFILE_SCOPE("gfx.sprites");   // the 2D sprites' animation and draws (their textures loaded on first use)
			render_sprites(dt_seconds);
		}
		const auto spritesDoneAt = std::chrono::steady_clock::now();

		// Touch view to ensure it's rendered
		bgfx::touch(m_main_view_id);
		bgfx::touch(m_transparent_view_id);

		// Execute debug drawing
		for (auto* debugDrawer : m_debug_renderers)
		{
			if (debugDrawer)
			{
				debugDrawer->do_debug_draw();
			}
		}

		const std::vector<Line3D>& lines = m_frameDrawing.lines;
		const std::vector<Triangle3D>& triangles = m_frameDrawing.triangles;
		if (!triangles.empty())
		{
			DebugDrawEncoder encoder;
			encoder.begin(m_transparent_view_id);
			encoder.setWireframe(false);
			for (const auto& t : triangles)
			{
				encoder.setState(t.depthTest, false, true);
				encoder.setColor(t.color);
				// both windings: the shape is seen whichever way it faces the camera
				const DdVertex both[6] = { { t.a.x, t.a.y, t.a.z }, { t.b.x, t.b.y, t.b.z }, { t.c.x, t.c.y, t.c.z },
					{ t.a.x, t.a.y, t.a.z }, { t.c.x, t.c.y, t.c.z }, { t.b.x, t.b.y, t.b.z } };
				encoder.drawTriList(6, both);
			}
			encoder.end();
		}
		if (!lines.empty())
		{
			DebugDrawEncoder encoder;
			encoder.begin(m_transparent_view_id);
			for (const auto& line : lines)
			{
				encoder.setState(line.depthTest, false, true);
				encoder.setColor(line.color);
				encoder.moveTo(line.from.x, line.from.y, line.from.z);
				encoder.lineTo(line.to.x, line.to.y, line.to.z);
			}
			encoder.end();
		}

		if (m_post_active)
		{
			m_bloom_active = m_post.enabled && m_post.bloomStrength > 0.0f && prepare_bloom();
			if (m_bloom_active) render_bloom();
			// the occlusion's pass also draws the contact shadows: it runs for either
			m_ao_active = m_post.enabled && (m_post.aoStrength > 0.0f || contact_shadows_on()) && prepare_ao();
			if (m_ao_active) render_ao();
			render_post();
		}

		// Lines in pixels over the finished picture (an orthographic view of the whole screen)
		const std::vector<ScreenLine>& screenLines = m_frameDrawing.screenLines;
		if (!screenLines.empty())
		{
			float identity[16], ortho[16];
			bx::mtxIdentity(identity);
			bx::mtxOrtho(ortho, 0.0f, float(m_width), float(m_height), 0.0f, 0.0f, 10.0f, 0.0f, bgfx::getCaps()->homogeneousDepth);
			bgfx::setViewFrameBuffer(m_overlay_view_id, get_screen_target());
			bgfx::setViewRect(m_overlay_view_id, 0, 0, uint16_t(m_width), uint16_t(m_height));
			bgfx::setViewTransform(m_overlay_view_id, identity, ortho);
			DebugDrawEncoder encoder;
			encoder.begin(m_overlay_view_id);
			encoder.setState(false, false, true);
			for (const auto& line : screenLines)
			{
				encoder.setColor(line.color);
				encoder.moveTo(line.x0, line.y0, 1.0f);
				encoder.lineTo(line.x1, line.y1, 1.0f);
			}
			encoder.end();
		}

		// The game's interface, then the development panels
		const auto uiAt = std::chrono::steady_clock::now();
		if (m_ui_manager)
		{
			PAKAL_PROFILE_SCOPE("gfx.ui");
			m_ui_manager->draw_ui();
			// the build's label (C-ID-7) as debug text while the interface cannot draw it (no font loaded)
			BuildLabelCorner corner = BuildLabelCorner::BottomLeft;
			const std::string label = m_ui_manager->undrawn_build_label(&corner);
			if (!label.empty())
			{
				const bgfx::Stats* stats = bgfx::getStats();
				const int columns = stats->textWidth, rows = stats->textHeight, length = int(label.size());
				const bool top = corner == BuildLabelCorner::TopLeft || corner == BuildLabelCorner::TopRight;
				const bool left = corner == BuildLabelCorner::TopLeft || corner == BuildLabelCorner::BottomLeft;
				if (columns > length && rows > 1)
					draw_text(left ? 1 : columns - length - 1, top ? 0 : rows - 1, label.c_str());
			}
			else if (m_label_as_text)
				bgfx::dbgTextClear();   // debug text stays until cleared: the label drawn by the interface now, or hidden
			m_label_as_text = !label.empty();
		}
		const auto uiDoneAt = std::chrono::steady_clock::now();
		m_debug_ui.render(get_output_width(), get_output_height(), BGFX_INVALID_HANDLE);
		if (m_upscale_active) render_upscale();
		if (!m_pictureJobs.empty()) draw_model_picture();

		// Advance to next frame
		const auto submitAt = std::chrono::steady_clock::now();
		{
			PAKAL_PROFILE_SCOPE("gfx.submit");   // bgfx hands the frame to the driver (and waits for the one before)
			m_frameNumber = bgfx::frame();
		}
		const double submitMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - submitAt).count();
		if (!m_pictureJobs.empty()) finish_model_pictures();
		const double frameMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - frameStart).count();
		// (a frame that holds the screen for long is told in the log, with where its time went: every other thread that calls bgfx waits for it)
		if (frameMs > 300.0)
		{
			const auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
			LOG_INFO("[BgfxGraphicsSystem] a frame took %.0f ms (before the sprites %.0f, the sprites %.0f, the interface %.0f, the submit and the rest %.0f)", frameMs,
				ms(frameStart, spritesAt), ms(spritesAt, spritesDoneAt), ms(uiAt, uiDoneAt), frameMs - ms(frameStart, spritesAt) - ms(spritesAt, spritesDoneAt) - ms(uiAt, uiDoneAt));
		}
		const bool stableAoThisFrame = m_ao_active && stable_ssao_enabled();
		{
			// the governor counts the work, not the wait for the screen (GovernorRules.h)
			const bgfx::Stats* stats = bgfx::getStats();
			const double gpuMs = stats->gpuTimerFreq && stats->gpuTimeEnd > stats->gpuTimeBegin
				? 1000.0 * double(stats->gpuTimeEnd - stats->gpuTimeBegin) / double(stats->gpuTimerFreq) : 0.0;
			if (gpuMs > 0.0) m_governor.gpuMeasured = true;
			governor_frame(governor_work_ms(frameMs, submitMs, gpuMs));
		}
        {
            std::lock_guard<std::mutex> lock(m_performanceMutex);
            const auto& g = m_governor;
            m_performanceStatus = {g.enabled, m_governorHeld.load(), g.warmup > 0,
                g.enabled && (g.cap < g.maxFps || get_render_scale() < g.baseScale - 0.01f || g.fsrDropped || g.cutoutEffectsDropped),
                g.enabled ? g.cap : m_settings.max_fps, m_width, m_height, get_render_scale(), g.thermal};
        }
		log_frame_stats();
		// telemetry (PAKAL_PROFILE): the frame, and what the GPU holds
		Profiler& profiler = Profiler::get();
		if (profiler.enabled())
		{
			static auto previous = std::chrono::steady_clock::now();
			const auto now = std::chrono::steady_clock::now();
			profiler.frame(std::chrono::duration<double, std::milli>(now - previous).count());   // from one frame to the next
			previous = now;
			profiler.add("gfx.frame", frameMs);   // the graphics thread's own work
			// measured live (the engine's tools): the GPU's time per pass too, from the first frame
			if (profiler.live() && !m_gpuProfilerAsked)
			{
				m_gpuProfilerAsked = true;
				set_gpu_profiler(true);
			}
			profile_frame(stableAoThisFrame);
		}
	}

	void BgfxGraphicsSystem::profile_frame(bool stableAoThisFrame)
	{
		Profiler& profiler = Profiler::get();
		const bgfx::Stats* stats = bgfx::getStats();
		profiler.counter("gpu.textures_mb", stats->textureMemoryUsed / (1024.0 * 1024.0));
		profiler.counter("gpu.targets_mb", stats->rtMemoryUsed / (1024.0 * 1024.0));
		profiler.counter("gpu.draws", stats->numDraw);
		// (bgfx has 4096 handles: the frame's instance buffer grows by chunks that each take one, so a level near the limit
		// starves the instanced draws: gpu.grass_dropped)
		profiler.counter("gpu.vertex_buffers", stats->numVertexBuffers);
		uint64_t primitives = 0;
		for (uint32_t topology = 0; topology < bgfx::Topology::Count; ++topology) primitives += stats->numPrims[topology];
		profiler.counter("gpu.primitives", double(primitives));
		profiler.counter("render.width", m_width);
		profiler.counter("render.height", m_height);
		profiler.counter("render.scale", get_render_scale());
		profiler.counter("render.quality", double(int(m_quality)));
		// the upscale in use: the governor trades FSR for a plain stretch on its own (render.fsr_option: the game's setting)
		profiler.counter("render.fsr", is_edge_upscaler(m_upscaler) ? 1.0 : 0.0);
		profiler.counter("render.upscaler", double(int(m_upscaler)));   // 0 bilinear, 1 FSR, 2 GSR
		profiler.counter("render.fsr_option", m_fsr ? 1.0 : 0.0);
		profiler.counter("governor.on", m_governor.enabled ? 1.0 : 0.0);
		const bool sceneMsaa = m_post_active ? m_post_msaa : m_upscale_active && m_frame_msaa;
		profiler.counter("render.scene_msaa", sceneMsaa ? 4.0 : 1.0);
		profiler.counter("render.stable_ssao", stableAoThisFrame ? 1.0 : 0.0);
		profiler.counter("governor.cap_fps", m_governor.cap);
		if (stats->cpuTimerFreq) profiler.counter("cpu.submit_ms", 1000.0 * double(stats->cpuTimeFrame) / double(stats->cpuTimerFreq));
		if (stats->gpuTimerFreq && stats->gpuTimeEnd > stats->gpuTimeBegin)
		{
			profiler.counter("gpu.frame_ms", 1000.0 * double(stats->gpuTimeEnd - stats->gpuTimeBegin) / double(stats->gpuTimerFreq));
		}
		if (m_gpuProfiler && stats->gpuTimerFreq)
		{
			// the passes of several views (bloom, ambient occlusion) summed under one name
			std::map<std::string, double> passes;
			for (uint16_t i = 0; i < stats->numViews; ++i)
			{
				const bgfx::ViewStats& view = stats->viewStats[i];
				if (view.gpuTimeEnd <= view.gpuTimeBegin) continue;
				passes[view_name(view.view)] += 1000.0 * double(view.gpuTimeEnd - view.gpuTimeBegin) / double(stats->gpuTimerFreq);
			}
			for (const auto& [name, ms] : passes) profiler.counter("gpu.view." + name + "_ms", ms);
		}
	}

	void BgfxGraphicsSystem::set_gpu_profiler(bool on)
	{
		m_gpuProfiler = on;
		bgfx::setDebug(BGFX_DEBUG_TEXT | (on || std::getenv("PAKAL_FPS_LOG") ? BGFX_DEBUG_PROFILER : 0));
	}

	void BgfxGraphicsSystem::hold_camera(const float eye[3], const float look[3])
	{
		std::copy(eye, eye + 3, m_heldEye);
		std::copy(look, look + 3, m_heldLook);
		m_cameraHeld = true;
	}

	const char* BgfxGraphicsSystem::view_name(bgfx::ViewId view) const
	{
		if (view == m_main_view_id) return "main";
		if (view == m_transparent_view_id) return "transparent";
		if (view == m_post_view_id) return "post";
		if (view == m_overlay_view_id) return "overlay";
		if (view == m_shadow_view_id) return "shadow";
		if (view == m_ui_view_id) return "ui";
		if (view == m_debug_ui_view_id) return "debug_ui";
		if (view == m_easu_view_id) return m_upscaler == Upscaler::Gsr ? "gsr" : m_upscaler == Upscaler::Fsr ? "fsr_easu" : "stretch";
		if (view == m_rcas_view_id) return "fsr_rcas";
		if (view >= m_bloom_view_id && view < m_bloom_view_id + 5) return "bloom";
		if (view >= m_ao_view_id && view < m_ao_view_id + 3) return "ao";
		if (view == m_picture_view_id || view == m_picture_view_id + 1) return "pictures";
		if (view >= m_environment_view_id && view < m_environment_view_id + 6) return "environment";
		return "other";
	}

	// One line per second with what the last frame cost (PAKAL_FPS_LOG=1): draws and triangles, CPU and GPU time,
	// and the GPU time of each view
	void BgfxGraphicsSystem::log_frame_stats()
	{
		static const bool enabled = std::getenv("PAKAL_FPS_LOG") != nullptr;
		static auto last = std::chrono::steady_clock::now();
		MeshComponent3D_Bgfx::PassStats passes[3];
		MeshComponent3D_Bgfx::take_pass_stats(passes); // per frame: what is logged is the last frame
		// Hitches: a frame much longer than the ones before it is logged at once, with what it drew
		static auto previous = std::chrono::steady_clock::now();
		static double average = 16.0;
		static int frames = 0;          // frames since the last line, and the longest of them
		static double worstMs = 0.0;
		if (enabled)
		{
			const auto now = std::chrono::steady_clock::now();
			const double frameMs = std::chrono::duration<double, std::milli>(now - previous).count();
			previous = now;
			++frames;
			worstMs = std::max(worstMs, frameMs);
			if (frameMs > 50.0 && frameMs > 2.5 * average)
			{
				LOG_INFO("[Hitch] %.0f ms (usual %.0f): shadow %u models, opaque %u, transparent %u", frameMs, average,
					passes[0].models, passes[1].models, passes[2].models);
			}
			average += (std::min(frameMs, 200.0) - average) * 0.05;
		}
		if (!enabled || std::chrono::steady_clock::now() - last < std::chrono::seconds(1))
		{
			return;
		}
		const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - last).count();
		LOG_INFO("[FPS] %.1f (worst frame %.0f ms) at %ux%u", frames / seconds, worstMs, m_width, m_height);
		frames = 0;
		worstMs = 0.0;
		last = std::chrono::steady_clock::now();
		const bgfx::Stats* stats = bgfx::getStats();
		const double cpuMs = stats->cpuTimerFreq ? 1000.0 * double(stats->cpuTimeFrame) / double(stats->cpuTimerFreq) : 0.0;
		const double gpuMs = stats->gpuTimerFreq ? 1000.0 * double(stats->gpuTimeEnd - stats->gpuTimeBegin) / double(stats->gpuTimerFreq) : 0.0;
		std::string views;
		for (uint16_t i = 0; i < stats->numViews; ++i)
		{
			const bgfx::ViewStats& view = stats->viewStats[i];
			const double ms = stats->gpuTimerFreq ? 1000.0 * double(view.gpuTimeEnd - view.gpuTimeBegin) / double(stats->gpuTimerFreq) : 0.0;
			char part[48];
			std::snprintf(part, sizeof(part), " v%u=%.2f", unsigned(view.view), ms);
			views += part;
		}
		LOG_INFO("[GPU] models/tris shadow=%u/%u opaque=%u/%u transparent=%u/%u", passes[0].models, passes[0].triangles,
			passes[1].models, passes[1].triangles, passes[2].models, passes[2].triangles);
		LOG_INFO("[GPU] draws=%u tris=%u cpu=%.2fms gpu=%.2fms submit=%.2fms wait=%.2fms views:%s", stats->numDraw,
			stats->numPrims[bgfx::Topology::TriList], cpuMs, gpuMs,
			stats->cpuTimerFreq ? 1000.0 * double(stats->cpuTimeEnd - stats->cpuTimeBegin) / double(stats->cpuTimerFreq) : 0.0,
			stats->cpuTimerFreq ? 1000.0 * double(stats->waitRender) / double(stats->cpuTimerFreq) : 0.0, views.c_str());
	}

	void BgfxGraphicsSystem::set_native_window(void* window, unsigned width, unsigned height, unsigned outputWidth, unsigned outputHeight)
	{
		execute_block([this, window, width, height, outputWidth, outputHeight]()
		{
			m_width = width;
			m_height = height;
			m_output_width = outputWidth >= width && outputHeight >= height ? outputWidth : 0;
			m_output_height = outputWidth >= width && outputHeight >= height ? outputHeight : 0;
			reset_backbuffer(window);   // (the swap chain moves to the new surface; the device and resources stay)
			bgfx::dbgTextClear(); // text written for the old size would stay where the new layout does not write
			bgfx::setViewRect(m_main_view_id, 0, 0, uint16_t(m_width), uint16_t(m_height));
			LOG_INFO("[BgfxGraphicsSystem] New window %p, %ux%u", window, width, height);
		});
	}

	void BgfxGraphicsSystem::on_pause_graphics()
	{
		LOG_INFO("[BgfxGraphicsSystem] Pausing graphics");
	}

	void BgfxGraphicsSystem::on_resume_graphics()
	{
		LOG_INFO("[BgfxGraphicsSystem] Resuming graphics");
	}

	tmath::vector2du BgfxGraphicsSystem::get_screen_resolution()
	{
		return tmath::vector2du(m_width, m_height);
	}

	void BgfxGraphicsSystem::register_component_factories(std::vector<IComponentFactory*>& factories)
	{
		LOG_INFO("[BgfxGraphicsSystem] Registering bgfx component factories");
		factories.emplace_back(CreateComponentFactory<SpriteComponent2D, SpriteComponent_Bgfx>(this));
		factories.emplace_back(CreateComponentFactory<CameraComponent2D, CameraComponent_Bgfx>(this));
		factories.emplace_back(CreateComponentFactory<CameraComponent3D, CameraComponent3D_Bgfx>(this));
	}

	void BgfxGraphicsSystem::add_debug_drawer(IDebugDrawerClient* debugDrawer)
	{
		if (debugDrawer)
		{
			LOG_INFO("[BgfxGraphicsSystem] Adding debug drawer");
			m_debug_renderers.push_back(debugDrawer);
			
			// Set the renderer info for the debug drawer
			// TODO: Create BgfxRendererInfo when needed
			// For now, passing nullptr is acceptable as debug drawing works without it
			debugDrawer->set_drawer(nullptr);
		}
	}

	void BgfxGraphicsSystem::register_sprite(SpriteComponent_Bgfx* sprite)
	{
		if (sprite)
		{
			std::lock_guard<std::mutex> lock(m_spritesMutex);   // (made on the game's thread while the graphics thread draws the list)
			m_sprites.push_back(sprite);
			// Assign shader program to sprite
			if (bgfx::isValid(m_sprite_program))
			{
				sprite->set_program(m_sprite_program);
			}
		}
	}

	void BgfxGraphicsSystem::unregister_sprite(SpriteComponent_Bgfx* sprite)
	{
		if (sprite)
		{
			std::lock_guard<std::mutex> lock(m_spritesMutex);
			auto it = std::find(m_sprites.begin(), m_sprites.end(), sprite);
			if (it != m_sprites.end())
			{
				m_sprites.erase(it);
			}
		}
	}

	void BgfxGraphicsSystem::register_mesh3d(MeshComponent3D_Bgfx* mesh)
	{
		if (mesh && m_settings.no_3d)
		{
			static bool told = false;
			if (!told) LOG_WARNING("[BgfxGraphicsSystem] a 3D mesh in a game started 2D only (PAKAL_NO_3D): it is not drawn");
			told = true;
		}
		if (mesh)
		{
			m_meshes3d.push_back(mesh);   // drawn one by one until the next regrouping takes it
			if (mesh->scattered()) ++m_meshesVersion;
			m_loose.push_back(mesh);      // ... and walked every frame until the grid takes it
		}
	}

	void BgfxGraphicsSystem::unregister_mesh3d(MeshComponent3D_Bgfx* mesh)
	{
		if (mesh)
		{
			auto it = std::find(m_meshes3d.begin(), m_meshes3d.end(), mesh);
			if (it != m_meshes3d.end())
			{
				m_meshes3d.erase(it);
				// a copy in an instance group: the groups would keep a pointer to it (characters and pickups come and go
				// all the time: those are in none, and the groups stay)
				if (mesh->grouped() || mesh->scattered()) ++m_meshesVersion;   // (and the scattered ones' list)
				// in the grid: it is made again before the next frame walks it; loose: out of the list
				auto loose = std::find(m_loose.begin(), m_loose.end(), mesh);
				if (loose != m_loose.end()) m_loose.erase(loose);
				else m_gridStale = true;
			}
		}
	}

	void BgfxGraphicsSystem::set_directional_light(float dirX, float dirY, float dirZ, float r, float g, float b)
	{
		m_light_dir[0] = dirX;
		m_light_dir[1] = dirY;
		m_light_dir[2] = dirZ;
		m_light_color[0] = r;
		m_light_color[1] = g;
		m_light_color[2] = b;
	}

	void BgfxGraphicsSystem::set_ambient_light(float r, float g, float b)
	{
		m_ambient[0] = r;
		m_ambient[1] = g;
		m_ambient[2] = b;
	}

	void BgfxGraphicsSystem::set_ground_ambient_light(float r, float g, float b)
	{
		m_ambient_ground[0] = r;
		m_ambient_ground[1] = g;
		m_ambient_ground[2] = b;
	}

	void BgfxGraphicsSystem::set_sky_colors(float topR, float topG, float topB, float horizonR, float horizonG, float horizonB)
	{
		m_sky_top[0] = topR;
		m_sky_top[1] = topG;
		m_sky_top[2] = topB;
		m_sky_horizon[0] = horizonR;
		m_sky_horizon[1] = horizonG;
		m_sky_horizon[2] = horizonB;
	}

	void BgfxGraphicsSystem::draw_text(int column, int row, const char* text)
	{
		// Text grid cells (8x16 pixels on screen); drawn each frame, like any debug text
		bgfx::dbgTextPrintf(static_cast<uint16_t>(column), static_cast<uint16_t>(row), 0x0f, "%s", text);
	}

	void BgfxGraphicsSystem::draw_screen_line(float x0, float y0, float x1, float y1, uint32_t color)
	{
		std::lock_guard<std::mutex> lock(m_lineMutex);
		m_pendingScreenLines.push_back({ x0, y0, x1, y1, color });
	}

	void BgfxGraphicsSystem::draw_line3d(const tmath::vector3df& from, const tmath::vector3df& to, uint32_t color, bool depthTest)
	{
		std::lock_guard<std::mutex> lock(m_lineMutex);
		m_pendingLines.push_back({ from, to, color, depthTest });
	}

	void BgfxGraphicsSystem::draw_triangle3d(const tmath::vector3df& a, const tmath::vector3df& b, const tmath::vector3df& c, uint32_t color,
		bool depthTest)
	{
		std::lock_guard<std::mutex> lock(m_lineMutex);
		m_pendingTriangles.push_back({ a, b, c, color, depthTest });
	}

	void BgfxGraphicsSystem::draw_particle(const tmath::vector3df& at, float radius, uint32_t color, bool additive)
	{
		std::lock_guard<std::mutex> lock(m_lineMutex);
		m_pendingParticles.push_back({ at, radius, color, additive });
	}

	void BgfxGraphicsSystem::draw_ground_spot(const tmath::vector3df& at, float radius, uint32_t color, bool additive)
	{
		std::lock_guard<std::mutex> lock(m_lineMutex);
		m_pendingParticles.push_back({ at, radius, color, additive, true });
	}

	void BgfxGraphicsSystem::draw_sprite_particle(const tmath::vector3df& at, float radius, uint32_t color, bool additive, uint16_t sprite, float angle)
	{
		std::lock_guard<std::mutex> lock(m_lineMutex);
		m_pendingParticles.push_back({ at, radius, color, additive, false, sprite, angle });
	}

	void BgfxGraphicsSystem::draw_sprite_spot(const tmath::vector3df& at, float radius, uint32_t color, bool additive, uint16_t sprite, float angle)
	{
		std::lock_guard<std::mutex> lock(m_lineMutex);
		m_pendingParticles.push_back({ at, radius, color, additive, true, sprite, angle });
	}

	void BgfxGraphicsSystem::set_particle_sprites(const std::string& texture, int columns, int rows)
	{
		MeshComponent3D_Bgfx::release_level_texture(m_particle_sheet);   // (the textures' shared cache counts its users: never destroyed here)
		m_particle_sheet = BGFX_INVALID_HANDLE;
		if (texture.empty() || columns < 1 || rows < 1) return;
		m_particle_sheet = MeshComponent3D_Bgfx::load_level_texture(texture);
		m_particle_sheet_size[0] = float(columns);
		m_particle_sheet_size[1] = float(rows);
		LOG_INFO("[BgfxGraphicsSystem] particle sprites: %s (%dx%d)%s", texture.c_str(), columns, rows,
			bgfx::isValid(m_particle_sheet) ? "" : " could not be loaded");
	}

	void BgfxGraphicsSystem::commit_frame_drawing()
	{
		std::lock_guard<std::mutex> lock(m_lineMutex);
		m_commits = true;
		m_lastCommit = std::chrono::steady_clock::now();
		m_committed.lines.swap(m_pendingLines);
		m_committed.triangles.swap(m_pendingTriangles);
		m_committed.screenLines.swap(m_pendingScreenLines);
		m_committed.particles.swap(m_pendingParticles);
		m_pendingLines.clear();
		m_pendingTriangles.clear();
		m_pendingScreenLines.clear();
		m_pendingParticles.clear();
	}

	BgfxGraphicsSystem::Committed BgfxGraphicsSystem::take_frame_drawing()
	{
		std::lock_guard<std::mutex> lock(m_lineMutex);
		// a copy: drawn again if the game has not committed another; a game that stopped committing (it left the level)
		// gets the queue taken again
		if (m_commits && std::chrono::steady_clock::now() - m_lastCommit < std::chrono::milliseconds(250)) return m_committed;
		m_commits = false;
		Committed frame;
		frame.lines.swap(m_pendingLines);
		frame.triangles.swap(m_pendingTriangles);
		frame.screenLines.swap(m_pendingScreenLines);
		frame.particles.swap(m_pendingParticles);
		return frame;
	}

	// The frame's particles as camera-facing quads (vs_particle widens each one in view space): the blended ones sorted
	// farthest first (the flat spots on the floor before them, in their order), then the additive ones (light added in proportion to their alpha). They test depth but do not write it.
	void BgfxGraphicsSystem::render_particles()
	{
		std::vector<Particle>& particles = m_frameDrawing.particles;
		const float* view = nullptr;
		const float* proj = nullptr;
		if (particles.empty() || !bgfx::isValid(m_particle_program) || !m_active_camera || !m_active_camera->get_view_projection(view, proj))
		{
			return;
		}
		auto depth = [view](const Particle& p) { return view[2] * p.at.x + view[6] * p.at.y + view[10] * p.at.z + view[14]; };
		std::stable_sort(particles.begin(), particles.end(), [&depth](const Particle& a, const Particle& b)
		{
			if (a.additive != b.additive) return !a.additive; // blended first
			// the spots on the floor under the rest, in the order they came (the newest on top): by depth two that overlap
			// would swap as the camera moves, and flicker
			if (a.flat != b.flat) return a.flat;
			if (a.flat) return false;
			return depth(a) > depth(b);
		});

		struct Vertex { float x, y, z, u, v, size, pad, sprite, angle, unused0, unused1; uint32_t color; };
		static bgfx::VertexLayout layout;
		if (layout.getStride() == 0)
		{
			layout.begin()
				.add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
				.add(bgfx::Attrib::TexCoord0, 4, bgfx::AttribType::Float)
				.add(bgfx::Attrib::TexCoord1, 4, bgfx::AttribType::Float)
				.add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Uint8, true)
				.end();
		}
		const bool sheet = bgfx::isValid(m_particle_sheet);
		const uint32_t blendedCount = static_cast<uint32_t>(std::count_if(particles.begin(), particles.end(), [](const Particle& p) { return !p.additive; }));
		auto submit = [&](uint32_t first, uint32_t count, uint64_t blend)
		{
			if (count == 0) return;
			count = std::min<uint32_t>(count, 65536 / 4);
			if (bgfx::getAvailTransientVertexBuffer(count * 4, layout) < count * 4 || bgfx::getAvailTransientIndexBuffer(count * 6) < count * 6)
			{
				return;
			}
			bgfx::TransientVertexBuffer tvb;
			bgfx::TransientIndexBuffer tib;
			bgfx::allocTransientVertexBuffer(&tvb, count * 4, layout);
			bgfx::allocTransientIndexBuffer(&tib, count * 6);
			Vertex* vertex = reinterpret_cast<Vertex*>(tvb.data);
			uint16_t* index = reinterpret_cast<uint16_t*>(tib.data);
			static const float corners[4][2] = { { -1.0f, -1.0f }, { 1.0f, -1.0f }, { 1.0f, 1.0f }, { -1.0f, 1.0f } };
			for (uint32_t i = 0; i < count; ++i)
			{
				const Particle& p = particles[first + i];
				for (int c = 0; c < 4; ++c)
				{
					vertex[i * 4 + c] = { p.at.x, p.at.y, p.at.z, corners[c][0], corners[c][1], p.radius, p.flat ? 1.0f : 0.0f,
						sheet ? float(p.sprite) : 0.0f, p.angle, 0.0f, 0.0f, p.color };
				}
				const uint16_t base = static_cast<uint16_t>(i * 4);
				const uint16_t quad[6] = { base, uint16_t(base + 1), uint16_t(base + 2), base, uint16_t(base + 2), uint16_t(base + 3) };
				std::copy(quad, quad + 6, index + i * 6);
			}
			bgfx::setVertexBuffer(0, &tvb);
			bgfx::setIndexBuffer(&tib);
			const float sheetSize[4] = { m_particle_sheet_size[0], m_particle_sheet_size[1], 0.0f, 0.0f };
			bgfx::setUniform(m_u_particle_sheet, sheetSize);
			if (sheet) bgfx::setTexture(0, m_s_particle, m_particle_sheet);
			bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LESS | BGFX_STATE_MSAA | blend);
			bgfx::submit(m_transparent_view_id, m_particle_program);
		};
		submit(0, blendedCount, BGFX_STATE_BLEND_ALPHA);
		submit(blendedCount, static_cast<uint32_t>(particles.size()) - blendedCount, BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_ONE));
	}

	void BgfxGraphicsSystem::request_screenshot(const char* filePath)
	{
		bgfx::requestScreenShot(BGFX_INVALID_HANDLE, filePath);
	}

	namespace
	{
		// A set of textures preloaded: a worker thread takes each one into the sprites' cache (SpriteComponent_Bgfx::acquire_texture)
		// and holds it until the set is gone. The set before it is held until this one is done, so the textures both name are never
		// let go and loaded again in between.
		class TexturePreloadBgfx final : public TexturePreload
		{
		public:
			TexturePreloadBgfx(std::vector<std::string> paths, std::shared_ptr<TexturePreload> previous) :
				m_total(paths.size()), m_previous(std::move(previous))
			{
				m_worker = std::thread([this, paths = std::move(paths)]()
				{
					const auto startedAt = std::chrono::steady_clock::now();
					for (const std::string& path : paths)
					{
						if (m_stop) break;
						std::string key;
						bgfx::TextureHandle handle = BGFX_INVALID_HANDLE;
						int width = 0, height = 0;
						if (SpriteComponent_Bgfx::acquire_texture(path, key, handle, width, height))
						{
							std::lock_guard<std::mutex> lock(m_mutex);
							m_keys.push_back(key);
						}
						++m_done;
					}
					LOG_INFO("[BgfxGraphicsSystem] preloaded %zu of %zu textures in %.0f ms", m_keys.size(), m_total,
						std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startedAt).count());
					std::shared_ptr<TexturePreload> previous;
					{
						std::lock_guard<std::mutex> lock(m_mutex);
						previous.swap(m_previous);
					}
				});
			}

			~TexturePreloadBgfx() override
			{
				m_stop = true;
				if (m_worker.joinable()) m_worker.join();
				for (const std::string& key : m_keys) SpriteComponent_Bgfx::release_cached_texture(key);
			}

			bool ready() const override { return m_done >= m_total; }
			float progress() const override { return m_total ? static_cast<float>(m_done) / static_cast<float>(m_total) : 1.0f; }

		private:
			const size_t m_total;
			std::atomic<size_t> m_done{ 0 };
			std::atomic<bool> m_stop{ false };
			std::mutex m_mutex;
			std::vector<std::string> m_keys;
			std::shared_ptr<TexturePreload> m_previous;
			std::thread m_worker;
		};
	}

	std::shared_ptr<TexturePreload> BgfxGraphicsSystem::preload_textures(const std::vector<std::string>& paths)
	{
		std::lock_guard<std::mutex> lock(m_preloadMutex);
		auto set = std::make_shared<TexturePreloadBgfx>(paths, m_preloaded);
		m_preloaded = set;
		return set;
	}

	void BgfxGraphicsSystem::release_preloaded()
	{
		std::shared_ptr<TexturePreload> gone;
		{
			std::lock_guard<std::mutex> lock(m_preloadMutex);
			gone.swap(m_preloaded);
		}
	}

	bool BgfxGraphicsSystem::take_screenshot(const std::string& path)
	{
		if (path.empty()) return false;
		execute_block([this, path]() { request_screenshot(path.c_str()); });
		return true;
	}

	void BgfxGraphicsSystem::set_active_camera(ICameraComponent_Bgfx* camera)
	{
		m_active_camera = camera;
	}

	void BgfxGraphicsSystem::clear_active_camera(ICameraComponent_Bgfx* camera)
	{
		if (m_active_camera == camera)
		{
			m_active_camera = nullptr;
		}
	}

	void BgfxGraphicsSystem::render_sprites(float dt_seconds)
	{
		std::lock_guard<std::mutex> lock(m_spritesMutex);   // (a sprite is let go of from the game's thread: not while it is drawn)
		if (m_sprites.empty())
		{
			return;
		}

		for (auto* sprite : m_sprites)
		{
			if (sprite)
			{
				sprite->update(dt_seconds);
				sprite->render(m_main_view_id, nullptr);
			}
		}
	}

	bgfx::ProgramHandle BgfxGraphicsSystem::load_compute(const char* csName)
	{
		const char* renderer_dir = get_shader_renderer_dir(bgfx::getRendererType());
		for (const char* root : { "Assets/shaders", "shaders", "bin/Assets/shaders", "bin/shaders", "../bin/Assets/shaders", "../bin/shaders" })
		{
			const std::string path = std::string(root) + "/" + renderer_dir + "/" + csName + ".bin";
			const bgfx::Memory* memory = load_shader_memory(path.c_str());
			if (!memory) continue;
			bgfx::ShaderHandle shader = bgfx::createShader(memory);
			if (!bgfx::isValid(shader)) continue;
			bgfx::setName(shader, csName);
			LOG_INFO("[BgfxGraphicsSystem] Compute program %s loaded (%s)", csName, renderer_dir);
			return bgfx::createProgram(shader, true);
		}
		LOG_WARNING("[BgfxGraphicsSystem] Compute program %s not found for %s", csName, renderer_dir);
		return BGFX_INVALID_HANDLE;
	}

	bgfx::ProgramHandle BgfxGraphicsSystem::load_program(const char* vsName, const char* fsName)
	{
		const char* renderer_dir = get_shader_renderer_dir(bgfx::getRendererType());
		const char* roots[] = {
			"Assets/shaders",
			"shaders",
			"bin/Assets/shaders",
			"bin/shaders",
			"../bin/Assets/shaders",
			"../bin/shaders"
		};

		for (const char* root : roots)
		{
			std::string vs_path = std::string(root) + "/" + renderer_dir + "/" + vsName + ".bin";
			std::string fs_path = std::string(root) + "/" + renderer_dir + "/" + fsName + ".bin";

			const bgfx::Memory* vs_mem = load_shader_memory(vs_path.c_str());
			const bgfx::Memory* fs_mem = load_shader_memory(fs_path.c_str());
			if (!vs_mem || !fs_mem)
			{
				continue;
			}

			bgfx::ShaderHandle vsh = bgfx::createShader(vs_mem);
			bgfx::ShaderHandle fsh = bgfx::createShader(fs_mem);
			if (bgfx::isValid(vsh) && bgfx::isValid(fsh))
			{
				bgfx::setName(vsh, vsName);
				bgfx::setName(fsh, fsName);
				LOG_INFO("[BgfxGraphicsSystem] Shader program %s/%s loaded (%s)", vsName, fsName, renderer_dir);
				// destroyShaders = true: the shader handles go away with the program
				return bgfx::createProgram(vsh, fsh, true);
			}

			if (bgfx::isValid(vsh)) bgfx::destroy(vsh);
			if (bgfx::isValid(fsh)) bgfx::destroy(fsh);
		}

		LOG_WARNING("[BgfxGraphicsSystem] Shader program %s/%s not found for %s", vsName, fsName, renderer_dir);
		return BGFX_INVALID_HANDLE;
	}

	void BgfxGraphicsSystem::create_mesh_resources()
	{
		MeshComponent3D_Bgfx::acquire_graphics_resources();
		m_u_light_dir = bgfx::createUniform("u_lightDir", bgfx::UniformType::Vec4);
		m_u_light_color = bgfx::createUniform("u_lightColor", bgfx::UniformType::Vec4);
		m_u_ambient = bgfx::createUniform("u_ambient", bgfx::UniformType::Vec4);
		m_u_ambient_ground = bgfx::createUniform("u_ambientGround", bgfx::UniformType::Vec4);
		m_u_local_lights = bgfx::createUniform("u_localLights", bgfx::UniformType::Vec4, kMostLocalLights * kLocalLightVec4s);
		m_u_local_count = bgfx::createUniform("u_localLightCount", bgfx::UniformType::Vec4);
		m_u_sky_top = bgfx::createUniform("u_skyTop", bgfx::UniformType::Vec4);
		m_u_sky_horizon = bgfx::createUniform("u_skyHorizon", bgfx::UniformType::Vec4);
		m_u_sky_sun = bgfx::createUniform("u_skySun", bgfx::UniformType::Vec4);
		m_u_sky_sun_color = bgfx::createUniform("u_skySunColor", bgfx::UniformType::Vec4);

		m_mesh_program = load_program("vs_mesh", "fs_mesh");
		m_skin_program = load_program("vs_skin", "fs_mesh");
		m_pbr_program = load_program("vs_pbr", "fs_pbr");
		// the same two with hex-tiling built in, for the grounds a quality level hex-tiles (the plain ones carry none of it)
		m_pbr_hex_program = load_program("vs_pbr", "fs_pbr_hex");
		m_mesh_hex_program = load_program("vs_mesh", "fs_mesh_hex");
		MeshComponent3D_Bgfx::set_hex_programs({ { m_pbr_program, m_pbr_hex_program }, { m_mesh_program, m_mesh_hex_program } });
		// fs_mesh with the plasticine, for the models set_clay shapes (static and skinned: they are never instanced)
		m_mesh_clay_program = load_program("vs_mesh", "fs_mesh_clay");
		m_skin_clay_program = load_program("vs_skin", "fs_mesh_clay");
		update_clay_programs();
		m_skin_pbr_program = load_program("vs_skin_pbr", "fs_pbr");
		m_pbr_inst_program = load_program("vs_pbr_inst", "fs_pbr");
		m_mesh_inst_program = load_program("vs_mesh_inst", "fs_mesh");
		// the grass made on the GPU (instanced: every renderer the engine runs on has it)
		m_grass.create([this]() { return load_program("vs_grass", "fs_grass"); });
		static const bool gpuParticlesWanted = !(std::getenv("PAKAL_GPU_PARTICLES") && std::string(std::getenv("PAKAL_GPU_PARTICLES")) == "0");
		if (gpuParticlesWanted && (bgfx::getCaps()->supported & BGFX_CAPS_COMPUTE))
		{
			m_gpuParticles.create([this]() { return load_compute("cs_particles"); }, [this]() { return load_program("vs_gpu_particle", "fs_particle"); });
			LOG_INFO("[BgfxGraphicsSystem] GPU particles %s", m_gpuParticles.available() ? "on" : "off (the CPU's)");
		}
		m_sky_program = load_program("vs_sky", "fs_sky");
		// the uniforms before the program (GL finds a program's uniforms when it is linked)
		m_u_particle_sheet = bgfx::createUniform("u_particleSheet", bgfx::UniformType::Vec4);
		m_s_particle = bgfx::createUniform("s_texParticle", bgfx::UniformType::Sampler);
		m_particle_program = load_program("vs_particle", "fs_particle_sprite");


		// Unit cube used as sky dome; the sky shader ignores the camera position.
		static const float skyVertices[] = {
			-1.0f, -1.0f, -1.0f,   1.0f, -1.0f, -1.0f,   1.0f,  1.0f, -1.0f,  -1.0f,  1.0f, -1.0f,
			-1.0f, -1.0f,  1.0f,   1.0f, -1.0f,  1.0f,   1.0f,  1.0f,  1.0f,  -1.0f,  1.0f,  1.0f,
		};
		static const uint16_t skyIndices[] = {
			0, 2, 1,  0, 3, 2,
			4, 5, 6,  4, 6, 7,
			0, 1, 5,  0, 5, 4,
			2, 3, 7,  2, 7, 6,
			1, 2, 6,  1, 6, 5,
			0, 4, 7,  0, 7, 3,
		};

		bgfx::VertexLayout skyLayout;
		skyLayout.begin()
			.add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
			.end();
		m_sky_vb = bgfx::createVertexBuffer(bgfx::copy(skyVertices, sizeof(skyVertices)), skyLayout);
		m_sky_ib = bgfx::createIndexBuffer(bgfx::copy(skyIndices, sizeof(skyIndices)));
	}

	void BgfxGraphicsSystem::destroy_mesh_resources()
	{
		auto destroyProgram = [](bgfx::ProgramHandle& h) { if (bgfx::isValid(h)) bgfx::destroy(h); h = BGFX_INVALID_HANDLE; };
		auto destroyUniform = [](bgfx::UniformHandle& h) { if (bgfx::isValid(h)) bgfx::destroy(h); h = BGFX_INVALID_HANDLE; };

		m_gpuParticles.destroy();
		m_environment.destroy();
		m_environment_tried = false;
		destroyProgram(m_mesh_program);
		destroyProgram(m_skin_program);
		destroyProgram(m_pbr_program);
		MeshComponent3D_Bgfx::set_hex_programs({});
		destroyProgram(m_pbr_hex_program);
		destroyProgram(m_mesh_hex_program);
		MeshComponent3D_Bgfx::set_clay_programs({});
		destroyProgram(m_mesh_clay_program);
		destroyProgram(m_skin_clay_program);
		MeshComponent3D_Bgfx::set_lights_programs({});
		MeshComponent3D_Bgfx::set_frame_lights(false);
		for (auto& pair : m_lights_programs) destroyProgram(pair.second);
		m_lights_programs.clear();
		m_lights_stale = true;
		for (auto& pair : m_env_programs) destroyProgram(pair.second);
		m_env_programs.clear();
		destroyProgram(m_pbr_hex_env_program);
		destroyProgram(m_mesh_hex_env_program);
		m_reflecting = false;
		destroyProgram(m_skin_pbr_program);
		destroyProgram(m_pbr_inst_program);
		destroyProgram(m_mesh_inst_program);
		destroyProgram(m_sky_program);
		destroyProgram(m_particle_program);
		destroyUniform(m_u_particle_sheet);
		destroyUniform(m_s_particle);
		MeshComponent3D_Bgfx::release_level_texture(m_particle_sheet);   // (the textures' shared cache counts its users: never destroyed here)
		m_particle_sheet = BGFX_INVALID_HANDLE;
		destroyUniform(m_u_light_dir);
		destroyUniform(m_u_light_color);
		destroyUniform(m_u_local_lights);
		destroyUniform(m_u_local_count);
		destroyUniform(m_u_ambient);
		destroyUniform(m_u_ambient_ground);
		destroyUniform(m_u_sky_top);
		destroyUniform(m_u_sky_horizon);
		destroyUniform(m_u_sky_sun);
		destroyUniform(m_u_sky_sun_color);

		if (bgfx::isValid(m_sky_vb)) bgfx::destroy(m_sky_vb);
		if (bgfx::isValid(m_sky_ib)) bgfx::destroy(m_sky_ib);
		m_sky_vb = BGFX_INVALID_HANDLE;
		m_sky_ib = BGFX_INVALID_HANDLE;
		MeshComponent3D_Bgfx::release_graphics_resources();
	}

	void BgfxGraphicsSystem::create_post_resources()
	{
		for (int i = 0; i < 11; ++i)
		{
			const std::string name = "u_post" + std::to_string(i);
			m_u_post[i] = bgfx::createUniform(name.c_str(), bgfx::UniformType::Vec4);
		}
		m_s_post_color = bgfx::createUniform("s_postColor", bgfx::UniformType::Sampler);
		m_s_post_depth = bgfx::createUniform("s_postDepth", bgfx::UniformType::Sampler);
		m_s_post_bloom = bgfx::createUniform("s_postBloom", bgfx::UniformType::Sampler);
		m_post_program = load_program("vs_post", "fs_post");
		m_post_layout.begin().add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float).end();
		m_u_bloom = bgfx::createUniform("u_bloom", bgfx::UniformType::Vec4);
		m_s_bloom_input = bgfx::createUniform("s_bloomInput", bgfx::UniformType::Sampler);
		for (int i = 0; i < 5; ++i)   // (3 and 4: the contact shadows')
		{
			const std::string name = "u_ao" + std::to_string(i);
			m_u_ao[i] = bgfx::createUniform(name.c_str(), bgfx::UniformType::Vec4);
		}
		m_s_ao_input = bgfx::createUniform("s_aoInput", bgfx::UniformType::Sampler);
		m_s_ao_depth = bgfx::createUniform("s_aoDepth", bgfx::UniformType::Sampler);
		m_s_post_ao = bgfx::createUniform("s_postAo", bgfx::UniformType::Sampler);
		m_post_program = load_program("vs_post", "fs_post");
		m_bloom_down_program = load_program("vs_post", "fs_bloom_down");
		m_bloom_blur_program = load_program("vs_post", "fs_bloom_blur");
		m_ao_program = load_program("vs_post", "fs_ao");
		m_ao_contact_program = load_program("vs_post", "fs_ao_contact");   // the same with the contact shadows
		m_ao_blur_program = load_program("vs_post", "fs_ao_blur");
	}

	void BgfxGraphicsSystem::destroy_post_resources()
	{
		if (bgfx::isValid(m_post_target)) bgfx::destroy(m_post_target); // its textures go with it
		m_post_target = BGFX_INVALID_HANDLE;
		m_post_color = m_post_depth = BGFX_INVALID_HANDLE;
		if (bgfx::isValid(m_post_program)) bgfx::destroy(m_post_program);
		m_post_program = BGFX_INVALID_HANDLE;
		for (auto& uniform : m_u_post)
		{
			if (bgfx::isValid(uniform)) bgfx::destroy(uniform);
			uniform = BGFX_INVALID_HANDLE;
		}
		if (bgfx::isValid(m_s_post_color)) bgfx::destroy(m_s_post_color);
		if (bgfx::isValid(m_s_post_depth)) bgfx::destroy(m_s_post_depth);
		if (bgfx::isValid(m_s_post_bloom)) bgfx::destroy(m_s_post_bloom);
		m_s_post_color = m_s_post_depth = m_s_post_bloom = BGFX_INVALID_HANDLE;
		m_post_width = m_post_height = 0;
		destroy_bloom();
		for (bgfx::ProgramHandle* program : { &m_bloom_down_program, &m_bloom_blur_program })
		{
			if (bgfx::isValid(*program)) bgfx::destroy(*program);
			*program = BGFX_INVALID_HANDLE;
		}
		for (bgfx::UniformHandle* uniform : { &m_u_bloom, &m_s_bloom_input })
		{
			if (bgfx::isValid(*uniform)) bgfx::destroy(*uniform);
			*uniform = BGFX_INVALID_HANDLE;
		}
		destroy_ao();
		for (bgfx::ProgramHandle* program : { &m_ao_program, &m_ao_contact_program, &m_ao_blur_program })
		{
			if (bgfx::isValid(*program)) bgfx::destroy(*program);
			*program = BGFX_INVALID_HANDLE;
		}
		for (bgfx::UniformHandle* uniform : { &m_u_ao[0], &m_u_ao[1], &m_u_ao[2], &m_u_ao[3], &m_u_ao[4], &m_s_ao_input, &m_s_ao_depth, &m_s_post_ao })
		{
			if (bgfx::isValid(*uniform)) bgfx::destroy(*uniform);
			*uniform = BGFX_INVALID_HANDLE;
		}
	}

	bool BgfxGraphicsSystem::prepare_bloom()
	{
		if (!bgfx::isValid(m_bloom_down_program) || !bgfx::isValid(m_bloom_blur_program)) return false;
		const uint32_t width = std::max(1u, m_width / 4), height = std::max(1u, m_height / 4);
		if (bgfx::isValid(m_bloom_target[0]) && m_bloom_width == width && m_bloom_height == height) return true;
		destroy_bloom();
		for (int i = 0; i < 2; ++i)
		{
			m_bloom_color[i] = bgfx::createTexture2D(uint16_t(width), uint16_t(height), false, 1, bgfx::TextureFormat::BGRA8,
				BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP);
			m_bloom_target[i] = bgfx::createFrameBuffer(1, &m_bloom_color[i], true);
		}
		m_bloom_width = width;
		m_bloom_height = height;
		LOG_INFO("[BgfxGraphicsSystem] Bloom targets %ux%u created", width, height);
		return bgfx::isValid(m_bloom_target[0]) && bgfx::isValid(m_bloom_target[1]);
	}

	void BgfxGraphicsSystem::destroy_bloom()
	{
		for (int i = 0; i < 2; ++i)
		{
			if (bgfx::isValid(m_bloom_target[i])) bgfx::destroy(m_bloom_target[i]);   // its texture goes with it
			m_bloom_target[i] = BGFX_INVALID_HANDLE;
			m_bloom_color[i] = BGFX_INVALID_HANDLE;
		}
		m_bloom_width = m_bloom_height = 0;
	}

	// The bright parts a quarter of the size (into the first target), then blurred across and down twice: a step of one
	// texel, then of two (a near glow and a wider one), ending in the first target, which the post pass adds
	void BgfxGraphicsSystem::render_bloom()
	{
		const float bw = float(m_bloom_width), bh = float(m_bloom_height);
		auto pass = [&](bgfx::ViewId view, int target, bgfx::ProgramHandle program, bgfx::TextureHandle input, const float params[4])
		{
			bgfx::setViewName(view, "Bloom");
			bgfx::setViewFrameBuffer(view, m_bloom_target[target]);
			bgfx::setViewClear(view, BGFX_CLEAR_NONE);
			bgfx::setViewRect(view, 0, 0, uint16_t(m_bloom_width), uint16_t(m_bloom_height));
			bgfx::TransientVertexBuffer triangle;
			if (bgfx::getAvailTransientVertexBuffer(3, m_post_layout) < 3) return;
			bgfx::allocTransientVertexBuffer(&triangle, 3, m_post_layout);
			const float corners[9] = { -1.0f, -1.0f, 0.0f, 3.0f, -1.0f, 0.0f, -1.0f, 3.0f, 0.0f };
			std::copy(corners, corners + 9, reinterpret_cast<float*>(triangle.data));
			set_uniform(m_u_bloom, "u_bloom", params);
			bgfx::setVertexBuffer(0, &triangle);
			bgfx::setTexture(0, m_s_bloom_input, input);
			bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
			bgfx::submit(view, program);
		};
		const float down[4] = { 1.0f / float(m_width), 1.0f / float(m_height), m_post.bloomThreshold, std::max(0.01f, m_post.bloomKnee) };
		pass(m_bloom_view_id, 0, m_bloom_down_program, m_post_color, down);
		for (int i = 0; i < 2; ++i)
		{
			const float spread = float(i + 1);
			const float across[4] = { spread / bw, 0.0f, 0.0f, 0.0f };
			const float downward[4] = { 0.0f, spread / bh, 0.0f, 0.0f };
			pass(bgfx::ViewId(m_bloom_view_id + 1 + i * 2), 1, m_bloom_blur_program, m_bloom_color[0], across);
			pass(bgfx::ViewId(m_bloom_view_id + 2 + i * 2), 0, m_bloom_blur_program, m_bloom_color[1], downward);
		}
	}

	bool BgfxGraphicsSystem::prepare_ao()
	{
		if (!bgfx::isValid(m_ao_program) || !bgfx::isValid(m_ao_blur_program) || !bgfx::isValid(m_post_depth)) return false;
		// PAKAL_AO_DIV: how many times smaller than the picture the occlusion is drawn (2: half, the default; 4: a quarter)
		const uint32_t divisor = std::getenv("PAKAL_AO_DIV") ? std::clamp(uint32_t(std::atoi(std::getenv("PAKAL_AO_DIV"))), 1u, 8u) : m_ao_divisor;
		const uint32_t width = std::max(1u, m_width / divisor), height = std::max(1u, m_height / divisor);
		if (bgfx::isValid(m_ao_target[0]) && m_ao_width == width && m_ao_height == height) return true;
		destroy_ao();
		for (int i = 0; i < 2; ++i)
		{
			m_ao_color[i] = bgfx::createTexture2D(uint16_t(width), uint16_t(height), false, 1, bgfx::TextureFormat::BGRA8,
				BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP);
			m_ao_target[i] = bgfx::createFrameBuffer(1, &m_ao_color[i], true);
		}
		m_ao_width = width;
		m_ao_height = height;
		LOG_INFO("[BgfxGraphicsSystem] Occlusion targets %ux%u created", width, height);
		return bgfx::isValid(m_ao_target[0]) && bgfx::isValid(m_ao_target[1]);
	}

	void BgfxGraphicsSystem::destroy_ao()
	{
		for (int i = 0; i < 2; ++i)
		{
			if (bgfx::isValid(m_ao_target[i])) bgfx::destroy(m_ao_target[i]);   // its texture goes with it
			m_ao_target[i] = BGFX_INVALID_HANDLE;
			m_ao_color[i] = BGFX_INVALID_HANDLE;
		}
		m_ao_width = m_ao_height = 0;
	}

	// The occlusion at half the size (into the first target), then blurred across (into the second) and down (back into the
	// first, which the post pass reads)
	// PAKAL_AO_VIEW=1 shows the occlusion alone (after its blur), 2 the raw one (before it): to look for its defects
	static int ao_debug_view()
	{
		static const int view = std::getenv("PAKAL_AO_VIEW") ? std::atoi(std::getenv("PAKAL_AO_VIEW")) : 0;
		return view;
	}

	void BgfxGraphicsSystem::render_ao()
	{
		float scaleX = 1.0f, scaleY = 1.0f, nearPlane = 0.1f, farPlane = 1000.0f;
		if (m_active_camera)
		{
			m_active_camera->get_projection(scaleX, scaleY, nearPlane, farPlane);
		}
		const float ao0[4] = { 1.0f / float(m_width), 1.0f / float(m_height), nearPlane, farPlane };
		const float ao1[4] = { scaleX, scaleY, m_post.aoRadius, m_post.aoBias };
		float taps = std::clamp(std::round(8.0f * m_post.quality), 4.0f, 8.0f);
		if (m_ao_taps > 0) taps = float(m_ao_taps);
		if (const char* text = std::getenv("PAKAL_AO_TAPS")) taps = std::clamp(float(std::atoi(text)), 2.0f, 8.0f);   // to measure
		// the contact shadows (fs_ao_contact): the sun's direction in the view; with the occlusion off, its loop is skipped
		const bool contact = contact_shadows_on();
		if (contact)
		{
			if (m_post.aoStrength <= 0.0f) taps = 0.0f;
			const float* view = nullptr;
			const float* proj = nullptr;
			bx::Vec3 l(-m_light_dir[0], -m_light_dir[1], -m_light_dir[2]);
			// into the view: the dot of the direction with the view matrix's rows as the camera keeps them (bx::mulXyz0 takes
			// its columns, and turned the sun away from the ground: every floor pixel then faced away and drew no shadow)
			if (m_active_camera && m_active_camera->get_view_projection(view, proj) && view)
				l = bx::Vec3(l.x * view[0] + l.y * view[1] + l.z * view[2], l.x * view[4] + l.y * view[5] + l.z * view[6],
					l.x * view[8] + l.y * view[9] + l.z * view[10]);
			l = bx::normalize(l);
			const float ao3[4] = { l.x, l.y, l.z, m_contact_shadows };
			const float ao4[4] = { std::clamp(m_post.contactReach, 0.05f, 4.0f), std::clamp(m_post.contactThickness, 0.05f, 10.0f), 0.0f, 0.0f };
			set_uniform(m_u_ao[3], "u_ao3", ao3);
			set_uniform(m_u_ao[4], "u_ao4", ao4);
		}
		auto pass = [&](bgfx::ViewId view, int target, bgfx::ProgramHandle program, bgfx::TextureHandle input, float stepX, float stepY)
		{
			bgfx::setViewName(view, "Occlusion");
			bgfx::setViewFrameBuffer(view, m_ao_target[target]);
			bgfx::setViewClear(view, BGFX_CLEAR_NONE);
			bgfx::setViewRect(view, 0, 0, uint16_t(m_ao_width), uint16_t(m_ao_height));
			bgfx::TransientVertexBuffer triangle;
			if (bgfx::getAvailTransientVertexBuffer(3, m_post_layout) < 3) return;
			bgfx::allocTransientVertexBuffer(&triangle, 3, m_post_layout);
			const float corners[9] = { -1.0f, -1.0f, 0.0f, 3.0f, -1.0f, 0.0f, -1.0f, 3.0f, 0.0f };
			std::copy(corners, corners + 9, reinterpret_cast<float*>(triangle.data));
			const bool blur = bgfx::isValid(input);
			const float stable = stable_ssao_enabled() ? 1.0f : 0.0f;
			const float ao2[4] = { blur ? stable : m_post.aoStrength * m_ao_boost, taps, blur ? stepX : stable, stepY };
			set_uniform(m_u_ao[0], "u_ao0", ao0);
			set_uniform(m_u_ao[1], "u_ao1", ao1);
			set_uniform(m_u_ao[2], "u_ao2", ao2);
			bgfx::setVertexBuffer(0, &triangle);
			if (bgfx::isValid(input))
			{
				bgfx::setTexture(0, m_s_ao_input, input);
				bgfx::setTexture(1, m_s_ao_depth, m_post_depth);
			}
			else
			{
				bgfx::setTexture(0, m_s_ao_depth, m_post_depth);
			}
			bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
			bgfx::submit(view, program);
		};
		pass(m_ao_view_id, 0, contact ? m_ao_contact_program : m_ao_program, BGFX_INVALID_HANDLE, 0.0f, 0.0f);
		if (ao_debug_view() == 2) return;   // the raw occlusion, as the first pass left it (3, 4: the depth's contours, see fs_post)
		pass(bgfx::ViewId(m_ao_view_id + 1), 1, m_ao_blur_program, m_ao_color[0], 1.0f / float(m_ao_width), 0.0f);
		pass(bgfx::ViewId(m_ao_view_id + 2), 0, m_ao_blur_program, m_ao_color[1], 0.0f, 1.0f / float(m_ao_height));
	}

	bool BgfxGraphicsSystem::cutout_effects_allowed() const
	{
		return !m_governor.enabled || !m_governor.cutoutEffectsDropped;
	}

	bool BgfxGraphicsSystem::stable_ssao_enabled() const
	{
		return cutout_effects_allowed() && m_presets[size_t(m_quality)].stableSsao;
	}

	bool BgfxGraphicsSystem::cutout_msaa_supported(bgfx::TextureFormat::Enum depth, bool sampleDepth) const
	{
		const auto* caps = bgfx::getCaps();
		constexpr auto target = BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER | BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER_MSAA_X4;
		const auto depthFlags = target | (sampleDepth ? BGFX_CAPS_FORMAT_TEXTURE_2D : 0);
		return cutout_effects_allowed() && m_presets[size_t(m_quality)].cutoutMsaa
			&& caps->limits.maxFBAttachments >= 2
			&& (caps->formats[bgfx::TextureFormat::RGBA8] & (target | BGFX_CAPS_FORMAT_TEXTURE_2D))
				== (target | BGFX_CAPS_FORMAT_TEXTURE_2D)
			&& (caps->formats[depth] & depthFlags) == depthFlags;
	}

	bool BgfxGraphicsSystem::prepare_post_target()
	{
		if (!bgfx::isValid(m_post_program))
		{
			return false;
		}
		// A depth format the pass can read (the sampler is a point sampler: depth is not filtered)
		const uint64_t sampling = SceneTarget::kPostDepthFlags;
		const bgfx::TextureFormat::Enum depthFormats[] = { bgfx::TextureFormat::D32F, bgfx::TextureFormat::D24S8, bgfx::TextureFormat::D24 };
		bgfx::TextureFormat::Enum depthFormat = bgfx::TextureFormat::Count;
		for (auto format : depthFormats)
		{
			constexpr auto readable = BGFX_CAPS_FORMAT_TEXTURE_2D | BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER;
			if ((bgfx::getCaps()->formats[format] & readable) == readable)
			{
				depthFormat = format;
				break;
			}
		}
		if (depthFormat == bgfx::TextureFormat::Count)
		{
			static bool warned = false;
			if (!warned) { warned = true; LOG_WARNING("[BgfxGraphicsSystem] No readable depth format: post-processing is off"); }
			m_post.enabled = false;
			return false;
		}
		// Prefer a readable depth format that also supports four samples.
		auto msaaDepth = depthFormat;
		for (auto format : depthFormats)
		{
			if (cutout_msaa_supported(format, true))
			{
				msaaDepth = format;
				break;
			}
		}
		const bool requested = cutout_msaa_supported(msaaDepth, true);
		if (bgfx::isValid(m_post_target) && m_post_width == m_width && m_post_height == m_height
			&& m_post_msaa_requested == requested)
		{
			return true;
		}
		if (bgfx::isValid(m_post_target)) bgfx::destroy(m_post_target);
		auto create = [&](bool msaa)
		{
			const auto format = msaa ? msaaDepth : depthFormat;
			const auto color = msaa ? bgfx::TextureFormat::RGBA8 : bgfx::TextureFormat::BGRA8;
			const uint64_t flags = msaa ? BGFX_TEXTURE_RT_MSAA_X4 : BGFX_TEXTURE_RT;
			m_post_target = create_scene_target(color, format, flags, sampling, m_post_color, m_post_depth);
			return bgfx::isValid(m_post_target);
		};
		m_post_msaa_requested = requested;
		m_post_msaa = requested && create(true);
		if (!m_post_msaa && !create(false)) return false;
		m_post_width = m_width;
		m_post_height = m_height;
		LOG_INFO("[BgfxGraphicsSystem] Post-process target %ux%u created, %ux MSAA", m_width, m_height, m_post_msaa ? 4u : 1u);
		return true;
	}

	// (the formats a scene target is made of, for the log)
	static const char* target_format_name(bgfx::TextureFormat::Enum format)
	{
		switch (format)
		{
		case bgfx::TextureFormat::RGBA8: return "RGBA8";
		case bgfx::TextureFormat::BGRA8: return "BGRA8";
		case bgfx::TextureFormat::D32F: return "D32F";
		case bgfx::TextureFormat::D24S8: return "D24S8";
		case bgfx::TextureFormat::D24: return "D24";
		default: return "another";
		}
	}

	bgfx::FrameBufferHandle BgfxGraphicsSystem::create_scene_target(bgfx::TextureFormat::Enum colorFormat,
		bgfx::TextureFormat::Enum depthFormat, uint64_t flags, uint64_t depthFlags, bgfx::TextureHandle& color, bgfx::TextureHandle& depth)
	{
		const SceneTarget::Result made = SceneTarget::create(uint16_t(m_width), uint16_t(m_height), colorFormat, depthFormat, flags, depthFlags);
		if (made.failure != SceneTarget::Failure::None)
		{
			LOG_INFO("[BgfxGraphicsSystem] A %ux%u scene target (%s color, %s depth, %ux MSAA) could not be made: %s", m_width, m_height,
				target_format_name(colorFormat), target_format_name(depthFormat), (flags & BGFX_TEXTURE_RT_MSAA_MASK) == BGFX_TEXTURE_RT_MSAA_X4 ? 4u : 1u,
				SceneTarget::failure_name(made.failure));
		}
		color = made.color;
		depth = made.depth;
		return made.target;
	}

	bool BgfxGraphicsSystem::prepare_upscale()
	{
		if (!is_upscaling() || !upscaler_ready(m_upscaler))
		{
			return false;
		}
		const uint32_t outW = get_output_width(), outH = get_output_height();
		const bool requested = m_active_camera && !m_post_active && cutout_msaa_supported(bgfx::TextureFormat::D24S8, false);
		// EASU's result at the screen's size, read by RCAS: only FSR with sharpening has that second pass (GSR and the
		// plain stretch write the screen at once). Made when the upscaler needs it, let go when it does not
		const bool easuWanted = m_upscaler == Upscaler::Fsr && m_sharpness >= 0.0f;
		if (bgfx::isValid(m_frame_target) && m_upscale_width == m_width && m_upscale_height == m_height
			&& m_upscale_out_width == outW && m_upscale_out_height == outH && m_frame_msaa_requested == requested)
		{
			if (easuWanted == bgfx::isValid(m_easu_target)) return true;
			if (bgfx::isValid(m_easu_target)) bgfx::destroy(m_easu_target);
			m_easu_target = BGFX_INVALID_HANDLE;
			m_easu_color = BGFX_INVALID_HANDLE;
			if (easuWanted) create_easu_target(outW, outH);
			return !easuWanted || bgfx::isValid(m_easu_target);
		}
		if (bgfx::isValid(m_frame_target)) bgfx::destroy(m_frame_target);
		if (bgfx::isValid(m_easu_target)) bgfx::destroy(m_easu_target);
		m_easu_target = BGFX_INVALID_HANDLE;
		m_easu_color = BGFX_INVALID_HANDLE;
		// With post effects, the upscaler only consumes the single-sample composite.
		auto create = [&](bool msaa)
		{
			bgfx::TextureHandle depth = BGFX_INVALID_HANDLE;
			m_frame_target = create_scene_target(msaa ? bgfx::TextureFormat::RGBA8 : bgfx::TextureFormat::BGRA8,
				bgfx::TextureFormat::D24S8, msaa ? BGFX_TEXTURE_RT_MSAA_X4 : BGFX_TEXTURE_RT,
				SceneTarget::kUpscaleDepthFlags, m_frame_color, depth);
			return bgfx::isValid(m_frame_target);
		};
		m_frame_msaa_requested = requested;
		m_frame_msaa = requested && create(true);
		if (!m_frame_msaa) create(false);
		if (easuWanted) create_easu_target(outW, outH);
		m_upscale_width = m_width;
		m_upscale_height = m_height;
		m_upscale_out_width = outW;
		m_upscale_out_height = outH;
		LOG_INFO("[BgfxGraphicsSystem] Upscale targets: %ux%u -> %ux%u, %ux MSAA, %s", m_width, m_height, outW, outH,
			m_frame_msaa ? 4u : 1u, upscaler_name(m_upscaler));
		return bgfx::isValid(m_frame_target) && (!easuWanted || bgfx::isValid(m_easu_target));
	}

	// EASU's result, read by RCAS a pixel at a time
	void BgfxGraphicsSystem::create_easu_target(uint32_t outW, uint32_t outH)
	{
		m_easu_color = bgfx::createTexture2D(uint16_t(outW), uint16_t(outH), false, 1, bgfx::TextureFormat::BGRA8,
			BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_MIN_POINT | BGFX_SAMPLER_MAG_POINT);
		m_easu_target = bgfx::createFrameBuffer(1, &m_easu_color, true);
	}

	void BgfxGraphicsSystem::destroy_upscale_resources()
	{
		if (bgfx::isValid(m_frame_target)) bgfx::destroy(m_frame_target);
		if (bgfx::isValid(m_easu_target)) bgfx::destroy(m_easu_target);
		m_frame_target = m_easu_target = BGFX_INVALID_HANDLE;
		m_frame_color = m_easu_color = BGFX_INVALID_HANDLE;
		m_upscale_width = m_upscale_height = m_upscale_out_width = m_upscale_out_height = 0;
		if (bgfx::isValid(m_easu_program)) bgfx::destroy(m_easu_program);
		if (bgfx::isValid(m_rcas_program)) bgfx::destroy(m_rcas_program);
		if (bgfx::isValid(m_gsr_program)) bgfx::destroy(m_gsr_program);
		m_easu_program = m_rcas_program = m_gsr_program = BGFX_INVALID_HANDLE;
		for (auto& uniform : m_u_gsr)
		{
			if (bgfx::isValid(uniform)) bgfx::destroy(uniform);
			uniform = BGFX_INVALID_HANDLE;
		}
		if (bgfx::isValid(m_s_gsr_input)) bgfx::destroy(m_s_gsr_input);
		m_s_gsr_input = BGFX_INVALID_HANDLE;
		for (auto& uniform : m_u_fsr)
		{
			if (bgfx::isValid(uniform)) bgfx::destroy(uniform);
			uniform = BGFX_INVALID_HANDLE;
		}
		if (bgfx::isValid(m_s_fsr_input)) bgfx::destroy(m_s_fsr_input);
		m_s_fsr_input = BGFX_INVALID_HANDLE;
	}

	// The finished frame (picture and interface) onto the back buffer at the screen's size: FSR 1 rebuilds the edges (EASU)
	// and sharpens (RCAS); GSR 1 does both in one pass; the bilinear mode stretches it and leaves it as it is
	void BgfxGraphicsSystem::render_upscale()
	{
		if (m_upscaler == Upscaler::Gsr)
		{
			const float outW = float(get_output_width()), outH = float(get_output_height());
			const float inW = float(m_width), inH = float(m_height);
			// sharpness: 0 stops (the most) is GSR's 2, each stop halves what it adds over 1; off is 1 (no sharpening)
			const float sharpen = m_sharpness < 0.0f ? 1.0f : 1.0f + std::exp2(-m_sharpness);
			const float gsr0[4] = { 1.0f / inW, 1.0f / inH, inW, inH };
			const float gsr1[4] = { 1.0f / outW, 1.0f / outH, 8.0f / 255.0f, sharpen };
			bgfx::setViewName(m_easu_view_id, "GSR");
			bgfx::setViewFrameBuffer(m_easu_view_id, BGFX_INVALID_HANDLE);
			bgfx::setViewClear(m_easu_view_id, BGFX_CLEAR_NONE);
			bgfx::setViewRect(m_easu_view_id, 0, 0, uint16_t(outW), uint16_t(outH));
			if (bgfx::getAvailTransientVertexBuffer(3, m_post_layout) < 3) return;
			bgfx::TransientVertexBuffer triangle;
			bgfx::allocTransientVertexBuffer(&triangle, 3, m_post_layout);
			const float corners[9] = { -1.0f, -1.0f, 0.0f, 3.0f, -1.0f, 0.0f, -1.0f, 3.0f, 0.0f };
			std::copy(corners, corners + 9, reinterpret_cast<float*>(triangle.data));
			set_uniform(m_u_gsr[0], "u_gsr0", gsr0);
			set_uniform(m_u_gsr[1], "u_gsr1", gsr1);
			bgfx::setVertexBuffer(0, &triangle);
			bgfx::setTexture(0, m_s_gsr_input, m_frame_color);
			bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
			bgfx::submit(m_easu_view_id, m_gsr_program);
			return;
		}
		const float inW = float(m_width), inH = float(m_height);
		const float outW = float(get_output_width()), outH = float(get_output_height());
		const bool fsr = m_upscaler == Upscaler::Fsr;
		const float con0[4] = { inW / outW, inH / outH, 0.5f * inW / outW - 0.5f, 0.5f * inH / outH - 0.5f };
		const float con1[4] = { 1.0f / inW, 1.0f / inH, 1.0f / inW, -1.0f / inH };
		const float con2[4] = { -1.0f / inW, 2.0f / inH, 1.0f / inW, 2.0f / inH };
		const float con3[4] = { 0.0f, 4.0f / inH, 0.0f, fsr ? 0.0f : 1.0f };
		const float rcas[4] = { 1.0f / outW, 1.0f / outH, fsr ? std::exp2(-m_sharpness) : 0.0f, 0.0f };
		auto pass = [&](bgfx::ViewId view, bgfx::FrameBufferHandle target, bgfx::ProgramHandle program, bgfx::TextureHandle input)
		{
			bgfx::setViewName(view, view == m_easu_view_id ? "EASU" : "RCAS");
			bgfx::setViewFrameBuffer(view, target);
			bgfx::setViewClear(view, BGFX_CLEAR_NONE);
			bgfx::setViewRect(view, 0, 0, uint16_t(outW), uint16_t(outH));
			bgfx::TransientVertexBuffer triangle;
			if (bgfx::getAvailTransientVertexBuffer(3, m_post_layout) < 3) return;
			bgfx::allocTransientVertexBuffer(&triangle, 3, m_post_layout);
			const float corners[9] = { -1.0f, -1.0f, 0.0f, 3.0f, -1.0f, 0.0f, -1.0f, 3.0f, 0.0f };
			std::copy(corners, corners + 9, reinterpret_cast<float*>(triangle.data));
			set_uniform(m_u_fsr[0], "u_fsr0", con0);
			set_uniform(m_u_fsr[1], "u_fsr1", con1);
			set_uniform(m_u_fsr[2], "u_fsr2", con2);
			set_uniform(m_u_fsr[3], "u_fsr3", con3);
			set_uniform(m_u_fsr[4], "u_fsr4", rcas);
			bgfx::setVertexBuffer(0, &triangle);
			bgfx::setTexture(0, m_s_fsr_input, input);
			bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
			bgfx::submit(view, program);
		};
		// without sharpening (a plain stretch, or sharpness off) the first pass writes the screen: one full-screen pass less
		// (and when EASU's target is not there: the upscaler changed on another thread after this frame's targets were made)
		if (!fsr || m_sharpness < 0.0f || !bgfx::isValid(m_easu_target))
		{
			pass(m_easu_view_id, BGFX_INVALID_HANDLE, m_easu_program, m_frame_color);
			return;
		}
		pass(m_easu_view_id, m_easu_target, m_easu_program, m_frame_color);
		pass(m_rcas_view_id, BGFX_INVALID_HANDLE, m_rcas_program, m_easu_color);
	}

	void BgfxGraphicsSystem::set_local_lights(std::vector<LocalLight> lights)
	{
		std::lock_guard<std::mutex> lock(m_local_mutex);
		m_local_lights = std::move(lights);
	}

	void BgfxGraphicsSystem::set_local_light_limits(int most, float reach, float fade)
	{
		std::lock_guard<std::mutex> lock(m_local_mutex);
		m_local_most = std::clamp(most, 0, kMostLocalLights);
		m_local_reach = std::max(0.0f, reach);
		m_local_fade = std::clamp(fade, 0.0f, 1.0f);
	}

	void BgfxGraphicsSystem::pack_frame_lights()
	{
		float focus[3];
		MeshComponent3D_Bgfx::scatter_origin(focus);
		int count = 0;
		{
			std::lock_guard<std::mutex> lock(m_local_mutex);
			count = pack_local_lights(m_local_lights, focus, m_local_most, m_local_reach, m_local_fade, m_local_packed);
		}
		m_local_count[0] = static_cast<float>(count);
		// a frame with a light draws with the _lights programs (made now the first time); one without, with the plain ones
		if (count > 0 && m_lights_stale) load_lights_programs();
		MeshComponent3D_Bgfx::set_frame_lights(count > 0);
		m_grass.set_frame_lights(count > 0);
	}

	void BgfxGraphicsSystem::load_lights_programs()
	{
		m_lights_stale = false;
		struct Source { bgfx::ProgramHandle program; const char* vs; const char* fs; };
		std::vector<Source> sources = {
			{ m_mesh_program, "vs_mesh", "fs_mesh_lights" }, { m_skin_program, "vs_skin", "fs_mesh_lights" },
			{ m_mesh_inst_program, "vs_mesh_inst", "fs_mesh_lights" }, { m_pbr_program, "vs_pbr", "fs_pbr_lights" },
			{ m_skin_pbr_program, "vs_skin_pbr", "fs_pbr_lights" }, { m_pbr_inst_program, "vs_pbr_inst", "fs_pbr_lights" },
			{ m_pbr_hex_program, "vs_pbr", "fs_pbr_hex_lights" }, { m_mesh_hex_program, "vs_mesh", "fs_mesh_hex_lights" },
			{ m_mesh_clay_program, "vs_mesh", "fs_mesh_clay_lights" }, { m_skin_clay_program, "vs_skin", "fs_mesh_clay_lights" },
			{ m_pbr_hex_env_program, "vs_pbr", "fs_pbr_hex_env_lights" }, { m_mesh_hex_env_program, "vs_mesh", "fs_mesh_hex_env_lights" } };
		// the reflections' programs (load_env_programs), found by the plain program they stand for
		const Source reflecting[] = { { m_pbr_program, "vs_pbr", "fs_pbr_env_lights" },
			{ m_skin_pbr_program, "vs_skin_pbr", "fs_pbr_env_lights" }, { m_pbr_inst_program, "vs_pbr_inst", "fs_pbr_env_lights" },
			{ m_mesh_program, "vs_mesh", "fs_mesh_env_lights" }, { m_skin_program, "vs_skin", "fs_mesh_env_lights" },
			{ m_mesh_inst_program, "vs_mesh_inst", "fs_mesh_env_lights" } };
		for (const Source& plain : reflecting)
		{
			for (const auto& [from, env] : m_env_programs)
			{
				if (from.idx == plain.program.idx) sources.push_back({ env, plain.vs, plain.fs });
			}
		}
		for (const Source& source : sources)
		{
			if (!bgfx::isValid(source.program)) continue;
			const bool made = std::any_of(m_lights_programs.begin(), m_lights_programs.end(),
				[&source](const auto& pair) { return pair.first.idx == source.program.idx; });
			if (!made) m_lights_programs.push_back({ source.program, load_program(source.vs, source.fs) });
		}
		MeshComponent3D_Bgfx::set_lights_programs(m_lights_programs);
		if (m_grass.available() && !m_grass.has_lights_program()) m_grass.set_lights_program(load_program("vs_grass", "fs_grass_lights"));
	}

	void BgfxGraphicsSystem::set_light_uniforms()
	{
		set_uniform(m_u_light_dir, "u_lightDir", m_light_dir);
		set_uniform(m_u_light_color, "u_lightColor", m_light_color);
		set_uniform(m_u_ambient, "u_ambient", m_ambient);
		set_uniform(m_u_ambient_ground, "u_ambientGround", m_ambient_ground);
		// only a frame with a light draws with programs that read them (pack_frame_lights)
		if (bgfx::isValid(m_u_local_lights) && m_local_count[0] > 0.0f)
		{
			bgfx::setUniform(m_u_local_lights, m_local_packed, kMostLocalLights * kLocalLightVec4s);
			set_uniform(m_u_local_count, "u_localLightCount", m_local_count);
		}
	}

	void BgfxGraphicsSystem::set_uniform(bgfx::UniformHandle handle, const char* name, const float* value)
	{
		bgfx::setUniform(handle, value);
		if (!m_record_uniforms) return;
		std::lock_guard<std::mutex> lock(m_recorded_mutex);
		m_recorded_uniforms[name] = { value[0], value[1], value[2], value[3] };
	}

	std::map<std::string, std::array<float, 4>> BgfxGraphicsSystem::recorded_uniforms()
	{
		std::lock_guard<std::mutex> lock(m_recorded_mutex);
		return m_recorded_uniforms;
	}

	void BgfxGraphicsSystem::render_post()
	{
		float scaleX = 1.0f, scaleY = 1.0f, nearPlane = 0.1f, farPlane = 1000.0f;
		if (m_active_camera)
		{
			m_active_camera->get_projection(scaleX, scaleY, nearPlane, farPlane);
		}
		// Without post settings (a fade alone) the grading does nothing
		PostSettings neutral;
		neutral.exposure = neutral.contrast = neutral.saturation = 1.0f;
		neutral.gain[0] = neutral.gain[1] = neutral.gain[2] = 1.0f;
		neutral.vignette = neutral.tiltBlur = neutral.aoStrength = 0.0f;
		const PostSettings& s = m_post.enabled ? m_post : neutral;
		const float p0[4] = { s.exposure, s.contrast, s.saturation, s.vignette };
		const float p1[4] = { s.gain[0], s.gain[1], s.gain[2], s.tiltBlur };
		const float p2[4] = { s.tiltFocus, s.tiltBand, m_ao_active ? (ao_debug_view() >= 3 ? float(ao_debug_view()) : ao_debug_view() > 0 ? 2.0f : 1.0f) : 0.0f, s.aoRadius };
		const float p3[4] = { 1.0f / float(m_width), 1.0f / float(m_height), nearPlane, farPlane };
		const float p4[4] = { scaleX, scaleY, s.aoBias, s.aoRange };
		bgfx::setViewFrameBuffer(m_post_view_id, get_screen_target());
		bgfx::setViewClear(m_post_view_id, BGFX_CLEAR_NONE);
		bgfx::setViewRect(m_post_view_id, 0, 0, uint16_t(m_width), uint16_t(m_height));
		// (a touch would discard the uniforms set before it, so the draw state is set after the view is set up)
		set_uniform(m_u_post[0], "u_post0", p0);
		set_uniform(m_u_post[1], "u_post1", p1);
		set_uniform(m_u_post[2], "u_post2", p2);
		set_uniform(m_u_post[3], "u_post3", p3);
		set_uniform(m_u_post[4], "u_post4", p4);
		set_uniform(m_u_post[5], "u_post5", m_fade);
		const float p6[4] = { s.quality, m_sketch, m_antialias ? 1.0f : 0.0f, m_bloom_active ? s.bloomStrength : 0.0f };
		set_uniform(m_u_post[6], "u_post6", p6);
		// the view's translation: where the world's origin is in the view (the sketch's strokes are fixed to the scene)
		float p7[4] = { 0.0f, 0.0f, 0.0f, stable_ssao_enabled() ? 1.0f : 0.0f };
		const float* view = nullptr;
		const float* proj = nullptr;
		if (m_active_camera && m_active_camera->get_view_projection(view, proj) && view)
		{
			p7[0] = view[12];
			p7[1] = view[13];
			p7[2] = view[14];
		}
		set_uniform(m_u_post[7], "u_post7", p7);
		const float p8[4] = { s.fogColor[0], s.fogColor[1], s.fogColor[2], m_post.enabled ? s.fogDensity : 0.0f };
		const float p9[4] = { s.fogStart, s.fogMax, s.fogSky, s.fogHorizon };
		set_uniform(m_u_post[8], "u_post8", p8);
		set_uniform(m_u_post[9], "u_post9", p9);
		const float p10[4] = { m_sky_horizon[0], m_sky_horizon[1], m_sky_horizon[2], 0.0f };
		set_uniform(m_u_post[10], "u_post10", p10);

		bgfx::TransientVertexBuffer triangle;
		if (bgfx::getAvailTransientVertexBuffer(3, m_post_layout) < 3)
		{
			return;
		}
		bgfx::allocTransientVertexBuffer(&triangle, 3, m_post_layout);
		float* v = reinterpret_cast<float*>(triangle.data);
		const float corners[9] = { -1.0f, -1.0f, 0.0f, 3.0f, -1.0f, 0.0f, -1.0f, 3.0f, 0.0f };
		std::copy(corners, corners + 9, v);
		bgfx::setVertexBuffer(0, &triangle);
		bgfx::setTexture(0, m_s_post_color, m_post_color);
		bgfx::setTexture(1, m_s_post_depth, m_post_depth);
		// (a sampler is always bound: without bloom, the frame itself, unread)
		bgfx::setTexture(2, m_s_post_bloom, m_bloom_active ? m_bloom_color[0] : m_post_color);
		bgfx::setTexture(3, m_s_post_ao, m_ao_active ? m_ao_color[0] : m_post_color);
		bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
		bgfx::submit(m_post_view_id, m_post_program);
	}

	void BgfxGraphicsSystem::set_gi_volume(const uint8_t* rgba, uint16_t nx, uint16_t ny, uint16_t nz, const float origin[3], const float size[3], float strength,
		float yaw)
	{
		clear_gi_volume();
		const uint64_t flags = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_W_CLAMP;
		m_gi_texture = bgfx::createTexture3D(nx, ny, nz, false, bgfx::TextureFormat::RGBA8, flags,
			bgfx::copy(rgba, uint32_t(nx) * ny * nz * 4));
		if (!bgfx::isValid(m_gi_texture))
		{
			LOG_WARNING("[BgfxGraphicsSystem] The baked ambient light could not be loaded");
			return;
		}
		std::copy(origin, origin + 3, m_gi_origin);
		std::copy(size, size + 3, m_gi_size);
		m_gi_origin[3] = strength;
		m_gi_size[3] = yaw;
		LOG_INFO("[BgfxGraphicsSystem] Baked ambient light %ux%ux%u loaded", nx, ny, nz);
	}

	void BgfxGraphicsSystem::clear_gi_volume()
	{
		if (bgfx::isValid(m_gi_texture)) bgfx::destroy(m_gi_texture);
		m_gi_texture = BGFX_INVALID_HANDLE;
		m_gi_origin[3] = 0.0f;
	}

	bool BgfxGraphicsSystem::set_lightmap(const std::string& path, float shadowStrength, bool relative)
	{
		clear_lightmap();
		m_lightmap_texture = MeshComponent3D_Bgfx::load_level_texture(path);
		if (!bgfx::isValid(m_lightmap_texture))
		{
			LOG_WARNING("[BgfxGraphicsSystem] The lightmap '%s' could not be loaded", path.c_str());
			return false;
		}
		m_lightmap_shadow = shadowStrength;
		m_lightmap_relative = relative;
		apply_quality();
		LOG_INFO("[BgfxGraphicsSystem] Lightmap '%s' loaded", path.c_str());
		return true;
	}

	void BgfxGraphicsSystem::clear_lightmap()
	{
		MeshComponent3D_Bgfx::release_level_texture(m_lightmap_texture);
		m_lightmap_texture = BGFX_INVALID_HANDLE;
		apply_quality();
	}

	void BgfxGraphicsSystem::create_shadow_resources()
	{
		m_shadow_program = load_program("vs_shadow", "fs_shadow");
		m_shadow_skin_program = load_program("vs_shadow_skin", "fs_shadow");
		m_shadow_inst_program = load_program("vs_shadow_inst", "fs_shadow");
		m_shadow_cutout_program = load_program("vs_shadow_cutout", "fs_shadow_cutout");
	}

	void BgfxGraphicsSystem::destroy_shadow_resources()
	{
		if (bgfx::isValid(m_shadow_target)) bgfx::destroy(m_shadow_target); // its depth texture goes with it
		m_shadow_target = BGFX_INVALID_HANDLE;
		m_shadow_depth = BGFX_INVALID_HANDLE;
		if (bgfx::isValid(m_shadow_program)) bgfx::destroy(m_shadow_program);
		if (bgfx::isValid(m_shadow_skin_program)) bgfx::destroy(m_shadow_skin_program);
		if (bgfx::isValid(m_shadow_inst_program)) bgfx::destroy(m_shadow_inst_program);
		if (bgfx::isValid(m_shadow_cutout_program)) bgfx::destroy(m_shadow_cutout_program);
		m_shadow_cutout_program = BGFX_INVALID_HANDLE;
		m_shadow_program = m_shadow_skin_program = m_shadow_inst_program = BGFX_INVALID_HANDLE;
		m_shadow_size = 0;
	}

	void BgfxGraphicsSystem::prepare_shadow()
	{
		{
			// the clouds' shadows, carried by the wind (the clock wraps: the noise does not repeat, its coordinates stay small)
			static const auto clockStart = std::chrono::steady_clock::now();
			const float seconds = std::fmod(std::chrono::duration<float>(std::chrono::steady_clock::now() - clockStart).count(), 20000.0f);
			const float clouds[4] = { m_shadows.cloudStrength, 1.0f / std::max(1.0f, m_shadows.cloudSize),
				m_shadows.cloudWind[0] * seconds, m_shadows.cloudWind[1] * seconds };
			MeshComponent3D_Bgfx::set_clouds(clouds);
		}
		m_shadow_active = false;
		const float off[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		float identity[16];
		bx::mtxIdentity(identity);
		if (!m_shadows.enabled || !m_active_camera || !bgfx::isValid(m_shadow_program))
		{
			MeshComponent3D_Bgfx::set_shadow_state(BGFX_INVALID_HANDLE, identity, off, off);
			return;
		}
		float fx = 0.0f, fy = 0.0f, fz = 0.0f;
		if (!m_active_camera->get_focus(fx, fy, fz))
		{
			MeshComponent3D_Bgfx::set_shadow_state(BGFX_INVALID_HANDLE, identity, off, off);
			return;
		}

		// A depth-only target the size of the map (made again when the size changes)
		if (!bgfx::isValid(m_shadow_target) || m_shadow_size != m_shadows.mapSize)
		{
			if (bgfx::isValid(m_shadow_target)) bgfx::destroy(m_shadow_target);
			// sampled with comparison and filtering (the shaders' shadow2D: the hardware's PCF)
			const uint64_t flags = BGFX_TEXTURE_RT | BGFX_SAMPLER_COMPARE_LEQUAL | BGFX_SAMPLER_MIP_POINT
				| BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
			m_shadow_depth = bgfx::createTexture2D(uint16_t(m_shadows.mapSize), uint16_t(m_shadows.mapSize), false, 1, bgfx::TextureFormat::D32F, flags);
			m_shadow_target = bgfx::createFrameBuffer(1, &m_shadow_depth, true);
			m_shadow_size = m_shadows.mapSize;
			if (!bgfx::isValid(m_shadow_target))
			{
				LOG_WARNING("[BgfxGraphicsSystem] The shadow map could not be created: shadows are off");
				m_shadows.enabled = false;
				return;
			}
			LOG_INFO("[BgfxGraphicsSystem] Shadow map %ux%u created", m_shadow_size, m_shadow_size);
		}

		// The sun's view looks along the light, centered on what the camera looks at; the map is shifted in whole texels
		// so shadows do not shimmer when the focus moves
		const float len = std::sqrt(m_light_dir[0] * m_light_dir[0] + m_light_dir[1] * m_light_dir[1] + m_light_dir[2] * m_light_dir[2]);
		const bx::Vec3 dir = len > 0.0001f ? bx::Vec3(m_light_dir[0] / len, m_light_dir[1] / len, m_light_dir[2] / len) : bx::Vec3(0.0f, -1.0f, 0.0f);
		const float reach = 120.0f;
		const bx::Vec3 at(fx, fy, fz);
		const bx::Vec3 eye(fx - dir.x * reach, fy - dir.y * reach, fz - dir.z * reach);
		const bx::Vec3 up = std::fabs(dir.y) > 0.95f ? bx::Vec3(0.0f, 0.0f, 1.0f) : bx::Vec3(0.0f, 1.0f, 0.0f);
		float view[16], proj[16];
		bx::mtxLookAt(view, eye, at, up);
		const bgfx::Caps* caps = bgfx::getCaps();
		float centerX = 0.0f, centerY = 0.0f, half = m_shadows.extent;
		if (m_shadows.fitToCamera)
		{
			fit_shadow_to_camera(view, fy, centerX, centerY, half);
		}
		bx::mtxOrtho(proj, centerX - half, centerX + half, centerY - half, centerY + half, 0.1f, 2.0f * reach, 0.0f, caps->homogeneousDepth);
		{
			// where the focus lands in the map, rounded to a texel
			float viewProj[16];
			bx::mtxMul(viewProj, view, proj);
			const float cx = viewProj[12], cy = viewProj[13];
			const float texel = 2.0f / float(m_shadow_size);
			proj[12] += std::round(cx / texel) * texel - cx;
			proj[13] += std::round(cy / texel) * texel - cy;
		}

		// a shadow goes this far sideways per meter of height: the casters whose shadow cannot reach the picture are left out
		const float sideways = std::sqrt(dir.x * dir.x + dir.z * dir.z);
		MeshComponent3D_Bgfx::set_shadow_reach(std::fabs(dir.y) > 0.05f ? std::min(20.0f, sideways / std::fabs(dir.y)) : 20.0f);

		bgfx::setViewFrameBuffer(m_shadow_view_id, m_shadow_target);
		bgfx::setViewClear(m_shadow_view_id, BGFX_CLEAR_DEPTH, 0, 1.0f, 0);
		bgfx::setViewRect(m_shadow_view_id, 0, 0, uint16_t(m_shadow_size), uint16_t(m_shadow_size));
		bgfx::setViewTransform(m_shadow_view_id, view, proj);
		bgfx::touch(m_shadow_view_id);

		// World to map texture coordinates (and depth): the light's view and projection, then the offset and scale to 0..1
		const float sy = caps->originBottomLeft ? 0.5f : -0.5f;
		const float sz = caps->homogeneousDepth ? 0.5f : 1.0f;
		const float tz = caps->homogeneousDepth ? 0.5f : 0.0f;
		const float crop[16] = { 0.5f, 0.0f, 0.0f, 0.0f, 0.0f, sy, 0.0f, 0.0f, 0.0f, 0.0f, sz, 0.0f, 0.5f, 0.5f, tz, 1.0f };
		float lightViewProj[16], shadowMatrix[16];
		bx::mtxMul(lightViewProj, view, proj);
		bx::mtxMul(shadowMatrix, lightViewProj, crop);
		const float params[4] = { m_shadows.strength, m_shadows.bias, 1.0f / float(m_shadow_size), m_shadows.normalOffset };
		const float filter[4] = { float(m_shadow_taps), m_shadow_spacing, 0.0f, 0.0f };
		MeshComponent3D_Bgfx::set_shadow_state(m_shadow_depth, shadowMatrix, params, filter);
		MeshComponent3D_Bgfx::set_cull_frustum(1, lightViewProj, caps->homogeneousDepth);
		m_shadow_active = true;
	}

	// The part of the camera's view that can receive shadows (between the focus's height, minus a little, and
	// 'receiverHeight' over it), seen from the light: a square around it, in whole meters so it keeps its size while the
	// camera only moves. Leaves the defaults (the whole extent around the focus) when the camera has no matrices.
	void BgfxGraphicsSystem::fit_shadow_to_camera(const float lightView[16], float focusY, float& centerX, float& centerY, float& half) const
	{
		const float* camView = nullptr;
		const float* camProj = nullptr;
		if (!m_active_camera || !m_active_camera->get_view_projection(camView, camProj))
		{
			return;
		}
		float viewProj[16], inverse[16];
		bx::mtxMul(viewProj, camView, camProj);
		bx::mtxInverse(inverse, viewProj);
		const float nearZ = bgfx::getCaps()->homogeneousDepth ? -1.0f : 0.0f;
		const float low = focusY - 1.0f, high = focusY + m_shadows.receiverHeight;
		float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
		int points = 0;
		for (int corner = 0; corner < 4; ++corner)
		{
			const float sx = (corner & 1) ? 1.0f : -1.0f, sy = (corner & 2) ? 1.0f : -1.0f;
			const bx::Vec3 a = bx::mulH(bx::Vec3(sx, sy, nearZ), inverse);
			const bx::Vec3 b = bx::mulH(bx::Vec3(sx, sy, 1.0f), inverse);
			// The corner's ray clipped to the slab of heights that receive shadows
			float t0 = 0.0f, t1 = 1.0f;
			const float dy = b.y - a.y;
			if (std::fabs(dy) < 1e-6f)
			{
				if (a.y < low || a.y > high) continue;
			}
			else
			{
				float ta = (low - a.y) / dy, tb = (high - a.y) / dy;
				if (ta > tb) std::swap(ta, tb);
				t0 = std::max(t0, ta);
				t1 = std::min(t1, tb);
				if (t0 > t1) continue;
			}
			for (const float t : { t0, t1 })
			{
				const bx::Vec3 world(a.x + (b.x - a.x) * t, a.y + dy * t, a.z + (b.z - a.z) * t);
				const bx::Vec3 light = bx::mul(world, lightView);
				minX = std::min(minX, light.x); maxX = std::max(maxX, light.x);
				minY = std::min(minY, light.y); maxY = std::max(maxY, light.y);
				++points;
			}
		}
		if (points == 0)
		{
			return;
		}
		// Clamped to the extent around the focus (the light's view is centered on it)
		const float limit = m_shadows.extent;
		minX = std::max(minX, -limit); maxX = std::min(maxX, limit);
		minY = std::max(minY, -limit); maxY = std::min(maxY, limit);
		if (minX >= maxX || minY >= maxY)
		{
			return;
		}
		half = std::min(limit, std::ceil(0.5f * std::max(maxX - minX, maxY - minY) + 1.0f));
		centerX = 0.5f * (minX + maxX);
		centerY = 0.5f * (minY + maxY);
		static float logged = 0.0f;
		if (half != logged)
		{
			logged = half;
			LOG_INFO("[BgfxGraphicsSystem] Shadow map fitted to the camera: %.0f m across", 2.0f * half);
		}
	}

	BgfxGraphicsSystem::Quality BgfxGraphicsSystem::default_quality()
	{
		if (const char* text = std::getenv("PAKAL_QUALITY"))
		{
			if (const int index = quality_index(text); index >= 0) return static_cast<Quality>(index);
		}
#if defined(__ANDROID__)
		// The system's version stands for the phone's age: Android 8-9 low, 10-13 high, 14 and later ultra
		char sdk[PROP_VALUE_MAX] = {};
		const int level = __system_property_get("ro.build.version.sdk", sdk) > 0 ? std::atoi(sdk) : 0;
		if (level < 29) return Quality::Low;
		if (level < 34) return Quality::High;
		return Quality::Ultra;
#else
		return Quality::Ultra;
#endif
	}

	BgfxGraphicsSystem::Quality BgfxGraphicsSystem::device_quality() const
	{
		return starting_quality(std::getenv("PAKAL_QUALITY"), m_profileStart, default_quality());
	}

	void BgfxGraphicsSystem::set_quality_profile(const QualityProfile& profile)
	{
		std::lock_guard<std::mutex> lock(m_profileMutex);
		m_pendingProfile = std::make_unique<QualityProfile>(profile);
	}

	void BgfxGraphicsSystem::set_quality(Quality quality)
	{
		const float before = m_presets[size_t(m_quality)].renderScale;
		m_quality = quality;
		apply_quality();
		// a level that says how much of the screen it draws (or the one before it did): the picture starts there again
		if ((before > 0.0f || m_presets[size_t(m_quality)].renderScale > 0.0f) && can_upscale()) set_fsr(m_fsr);
	}

	float BgfxGraphicsSystem::start_scale(bool upscaling) const
	{
		const float level = m_presets[size_t(m_quality)].renderScale;
		if (upscaling && level > 0.0f) return level;
		return upscaling ? m_settings.fsr_scale : m_settings.plain_scale;
	}

	void BgfxGraphicsSystem::apply_quality()
	{
		Profiler::get().info("quality", quality_name(m_quality));
		m_shadows = m_shadowsWanted;
		m_post = m_postWanted;
		m_shadow_moving_only = false;
		const QualityPreset& preset = m_presets[size_t(m_quality)];
		if (preset.shadowMapMax > 0) m_shadows.mapSize = std::min(m_shadows.mapSize, preset.shadowMapMax);
		if (preset.shadowMapMin > 0) m_shadows.mapSize = std::max(m_shadows.mapSize, preset.shadowMapMin);
		// with a lightmap the fixed scene's shadow on the floor is baked: the map can hold only what moves (characters, props
		// that break), smaller
		if (preset.movingOnlyMap > 0 && bgfx::isValid(m_lightmap_texture) && m_lightmap_enabled)
		{
			m_shadow_moving_only = true;
			m_shadows.mapSize = std::min(m_shadows.mapSize, preset.movingOnlyMap);
		}
		m_post.quality = std::min(m_post.quality, preset.postQuality);
		m_shadow_taps = std::clamp(preset.shadowTaps, 1, 4);
		m_shadow_spacing = std::max(0.25f, preset.shadowSpacing);
		bool fullCasters = preset.fullCasters;
		// to measure what each costs: PAKAL_SHADOW_FILTER=wide|narrow|<taps>x<spacing> (3x1: nine taps a texel apart),
		// PAKAL_SHADOW_CASTERS=full|simple, PAKAL_SHADOW_MAX=<texels>
		if (const char* text = std::getenv("PAKAL_SHADOW_FILTER"))
		{
			const std::string filter(text);
			int taps = 0;
			float spacing = 1.0f;
			if (filter == "wide") taps = 4;
			else if (filter == "narrow") taps = 2;
			else std::sscanf(text, "%dx%f", &taps, &spacing);
			if (taps >= 1 && taps <= 4)
			{
				m_shadow_taps = taps;
				m_shadow_spacing = std::max(0.25f, spacing);
			}
		}
		if (const char* text = std::getenv("PAKAL_SHADOW_CASTERS")) fullCasters = std::string(text) == "full";
		if (const char* text = std::getenv("PAKAL_SHADOW_MAX")) m_shadows.mapSize = std::min<uint32_t>(m_shadows.mapSize, std::max(256, std::atoi(text)));
		MeshComponent3D_Bgfx::set_full_shadows(fullCasters);
		// hex-tiling on the detiled grounds; PAKAL_HEX_TILING=0|1 to compare
		bool hexTiling = preset.hexTiling;
		if (const char* text = std::getenv("PAKAL_HEX_TILING")) hexTiling = std::string(text) != "0";
		MeshComponent3D_Bgfx::set_hex_tiling(hexTiling);
		// the sky's reflections and their strength; PAKAL_REFLECTIONS=<strength> (0: off) to compare
		m_reflections = preset.reflections;
		reflections_override(m_reflections);
		m_contact_shadows = preset.contactShadows;
		contact_shadows_override(m_contact_shadows);
		m_antialias = preset.antialias;
		if (!preset.bloom) m_post.bloomStrength = 0.0f;
		if (!preset.clouds) m_shadows.cloudStrength = 0.0f;
	}

	void BgfxGraphicsSystem::contact_shadows_override(float& strength)
	{
		if (const char* text = std::getenv("PAKAL_CONTACT_SHADOWS")) strength = std::clamp(float(std::atof(text)), 0.0f, 1.0f);
	}

	void BgfxGraphicsSystem::reflections_override(float& strength)
	{
		if (const char* text = std::getenv("PAKAL_REFLECTIONS")) strength = std::clamp(float(std::atof(text)), 0.0f, 2.0f);
	}

	void BgfxGraphicsSystem::update_environment(const float sun[4], const float sunColor[4])
	{
		// made the first time a level asks for reflections (a game that never does pays nothing)
		if (!m_environment_tried)
		{
			m_environment_tried = true;
			const bool gles = bgfx::getRendererType() == bgfx::RendererType::OpenGLES;
			load_env_programs();
			m_environment.create(gles ? 64 : 128, [this](const char* vs, const char* fs) { return load_program(vs, fs); }, m_sky_vb, m_sky_ib,
				m_environment_view_id);
		}
		EnvironmentInputs inputs;
		for (int i = 0; i < 3; ++i)
		{
			inputs.skyTop[i] = m_sky_top[i];
			inputs.skyHorizon[i] = m_sky_horizon[i];
			inputs.sunDir[i] = sun[i];
			inputs.sunColor[i] = sunColor[i];
			inputs.ground[i] = m_ambient_ground[i];
		}
		inputs.clouds = m_sky_clouds;
		m_environment.update(inputs);
		if (m_environment.ready())
		{
			MeshComponent3D_Bgfx::set_environment_state(m_environment.texture(), m_reflections, m_environment.last_mip());
			m_reflecting = true;
		}
	}

	void BgfxGraphicsSystem::render_sky()
	{
		// no reflections unless this frame's sky makes them (a 2D view, a level without them)
		MeshComponent3D_Bgfx::set_environment_state(BGFX_INVALID_HANDLE, 0.0f, 0.0f);
		m_reflecting = false;
		if (!bgfx::isValid(m_sky_program) || !bgfx::isValid(m_sky_vb))
		{
			return;
		}
		// The sky belongs to a 3D view: a 2D game (an orthographic camera) draws its own backdrop, and with no camera at all (a screen
		// changing, a game still loading) there is nothing to show it behind: the clear color, not a sky that was never asked for
		float scaleX, scaleY, nearPlane, farPlane;
		if (!m_active_camera || !m_active_camera->get_projection(scaleX, scaleY, nearPlane, farPlane)) return;

		set_uniform(m_u_sky_top, "u_skyTop", m_sky_top);
		set_uniform(m_u_sky_horizon, "u_skyHorizon", m_sky_horizon);
		{
			// the sun where the light comes from, and the time the clouds drift with
			static const auto clockStart = std::chrono::steady_clock::now();
			const float seconds = std::fmod(std::chrono::duration<float>(std::chrono::steady_clock::now() - clockStart).count(), 100000.0f);
			const float lx = -m_light_dir[0], ly = -m_light_dir[1], lz = -m_light_dir[2];
			const float length = std::max(1e-4f, std::sqrt(lx * lx + ly * ly + lz * lz));
			const float sun[4] = { lx / length, ly / length, lz / length, seconds };
			// the light's color brought down to a color (its intensity may be over 1), and the clouds' cover
			const float peak = std::max(1.0f, std::max(m_light_color[0], std::max(m_light_color[1], m_light_color[2])));
			const float sunColor[4] = { m_light_color[0] / peak, m_light_color[1] / peak, m_light_color[2] / peak, m_sky_clouds };
			set_uniform(m_u_sky_sun, "u_skySun", sun);
			set_uniform(m_u_sky_sun_color, "u_skySunColor", sunColor);
			if (m_reflections > 0.0f) update_environment(sun, sunColor);
		}
		bgfx::setVertexBuffer(0, m_sky_vb);
		bgfx::setIndexBuffer(m_sky_ib);
		bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_DEPTH_TEST_LEQUAL);
		bgfx::submit(m_main_view_id, m_sky_program);
	}

	void BgfxGraphicsSystem::update_grid()
	{
		// a phone walked the thousands of models of a town every frame (a box test and a pointer each, twice with the sun's
		// view) to draw the few hundred in view
		PAKAL_PROFILE_SCOPE("gfx.grid");
		const float kGridCell = 32.0f;
		static const bool enabled = [] { const char* text = std::getenv("PAKAL_GRID"); return !text || std::string(text) != "0"; }();
		if (!enabled)
		{
			// PAKAL_GRID=0: every model walked every frame (to measure what the grid saves)
			m_loose.assign(m_meshes3d.begin(), m_meshes3d.end());
			m_frameMeshes.assign(m_meshes3d.begin(), m_meshes3d.end());
			return;
		}
		if (MeshComponent3D_Bgfx::take_grid_moved()) m_gridStale = true;
		if (m_gridStale || ++m_gridAge > 30)
		{
			m_gridStale = false;
			m_gridAge = 0;
			m_gridCells.clear();
			m_loose.clear();
			std::unordered_map<int64_t, size_t> cellOf;
			std::vector<std::array<float, 6>> bounds;   // each cell's lowest and highest corner
			for (auto* mesh : m_meshes3d)
			{
				if (!mesh) continue;
				// in it: what did not move since the grid was made last (a second ago), so what moves stays loose
				const uint32_t moves = mesh->moves();
				const bool still = mesh->grid_candidate() && moves == mesh->grid_moves();
				mesh->set_gridded(still, moves);
				if (!still)
				{
					m_loose.push_back(mesh);
					continue;
				}
				float center[3], extent[3];
				mesh->get_world_box(center, extent);
				const int64_t cx = static_cast<int64_t>(std::floor(center[0] / kGridCell));
				const int64_t cz = static_cast<int64_t>(std::floor(center[2] / kGridCell));
				const int64_t key = (cx << 32) ^ (cz & 0xffffffff);
				auto found = cellOf.find(key);
				if (found == cellOf.end())
				{
					found = cellOf.emplace(key, m_gridCells.size()).first;
					m_gridCells.emplace_back();
					bounds.push_back({ center[0] - extent[0], center[1] - extent[1], center[2] - extent[2],
						center[0] + extent[0], center[1] + extent[1], center[2] + extent[2] });
				}
				std::array<float, 6>& box = bounds[found->second];
				for (int axis = 0; axis < 3; ++axis)
				{
					box[axis] = std::min(box[axis], center[axis] - extent[axis]);
					box[3 + axis] = std::max(box[3 + axis], center[axis] + extent[axis]);
				}
				m_gridCells[found->second].meshes.push_back(mesh);
			}
			for (size_t i = 0; i < m_gridCells.size(); ++i)
			{
				for (int axis = 0; axis < 3; ++axis)
				{
					m_gridCells[i].center[axis] = 0.5f * (bounds[i][axis] + bounds[i][3 + axis]);
					m_gridCells[i].extent[axis] = 0.5f * (bounds[i][3 + axis] - bounds[i][axis]);
				}
			}
		}

		// this frame's: the loose ones, and the squares the camera sees or whose shadows can fall in its view (the test each
		// model makes, on the square's box)
		m_frameMeshes.assign(m_loose.begin(), m_loose.end());
		const float reach = MeshComponent3D_Bgfx::shadow_reach();
		for (const GridCell& cell : m_gridCells)
		{
			bool seen = !MeshComponent3D_Bgfx::box_outside_frustum(0, cell.center, cell.extent);
			if (!seen && m_shadow_active && !MeshComponent3D_Bgfx::box_outside_frustum(1, cell.center, cell.extent))
			{
				if (reach < 0.0f) seen = true;
				else
				{
					const float grow = std::max(0.0f, cell.center[1] + cell.extent[1]) * reach + 0.5f;
					const float grown[3] = { cell.extent[0] + grow, cell.extent[1] + grow, cell.extent[2] + grow };
					seen = !MeshComponent3D_Bgfx::box_outside_frustum(0, cell.center, grown);
				}
			}
			if (seen) m_frameMeshes.insert(m_frameMeshes.end(), cell.meshes.begin(), cell.meshes.end());
		}
	}

	void BgfxGraphicsSystem::render_meshes3d(float dt_seconds)
	{
		const bool alphaToCoverage = m_post_active ? m_post_msaa : m_upscale_active && m_frame_msaa;
		update_grid();
		// A crowd on screen (more than kFullRatePoses skinned models): the ones that carry nothing are posed every other
		// frame, half of them each frame (their clips' clocks go on every frame). On a phone at 30 FPS posing was a third of
		// the meshes' time with a horde in view
		const int kFullRatePoses = 16;
		int skinned = 0;
		for (auto* mesh : m_loose) if (mesh && mesh->is_skinned() && mesh->drawn_in_main_view()) ++skinned;
		const bool halve = skinned > kFullRatePoses;
		static unsigned frameParity = 0;
		++frameParity;
		pack_frame_lights();
		unsigned crowdIndex = 0;

		// The grass made on the GPU (solid blades by tiles, lit by the sun). First of the instanced draws: they all take the
		// frame's instance buffer, and the grass's few bytes a tile must not wait behind thousands of copies and plants (a
		// busy frame left the nearest grass out). The main view sorts the draws by depth all the same.
		if (m_grass.available() && m_grass.count() > 0)
		{
			m_grass.set_scale(m_grassReachScale.load(std::memory_order_relaxed), m_grassDensityScale.load(std::memory_order_relaxed));
			m_grass.set_shadows(m_grassShadows.load(std::memory_order_relaxed));
			set_light_uniforms();
			float eye[3];
			MeshComponent3D_Bgfx::camera_eye(eye);
			BgfxGrass::Frame frame;
			frame.culled = MeshComponent3D_Bgfx::main_frustum(frame.planes);
			MeshComponent3D_Bgfx::scatter_origin(frame.focus);
			MeshComponent3D_Bgfx::wind(frame.wind);
			frame.shadow = MeshComponent3D_Bgfx::sun_shadow(frame.shadowMap, frame.shadowMatrix, frame.shadowParams);
			frame.white = MeshComponent3D_Bgfx::white_texture();
			m_grass.render(m_main_view_id, eye, std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(), frame);
			Profiler::get().counter("gpu.grass_dropped", m_grass.dropped_tiles());
		}

		// GPU instancing: the static copies of one model (a town's palms, lamps, benches, plants: the same model hundreds of
		// times) in one draw per material instead of one per copy. Copies that are faded, tinted, lightmapped or few (under
		// kMinInstances) are drawn one by one as before. Off on Android unless PAKAL_INSTANCING=1: on a Kirin 980 sending draws
		// was not what cost (walking and testing the models was), and grouping them cost more than it saved (p95 41 -> 46 ms);
		// PAKAL_INSTANCING=0 turns it off on desktop
		const int kMinInstances = 4;
		static const bool instancingWanted = []
		{
			const char* text = std::getenv("PAKAL_INSTANCING");
			if (text) return std::string(text) != "0";
#if defined(__ANDROID__)
			// (but at the lowest quality, an old phone: a 2016 phone's CPU pays for each draw, and grouping a cemetery's
			// plants took 1132 draws to 872, 26.7 -> 28.3 FPS, p95 73 -> 62 ms)
			return default_quality() == Quality::Low;
#else
			return true;
#endif
		}();
		const bool instancing = instancingWanted   /* (every renderer instances since bgfx raised its baseline) */
			&& bgfx::isValid(m_pbr_inst_program) && bgfx::isValid(m_mesh_inst_program);
		++m_instanceFrame;
		if (instancing)
		{
			PAKAL_PROFILE_SCOPE("gfx.instances");
			// the groups: rebuilt when a grouped copy went away, and every 4 s for new models and the ones that finished
			// loading (meanwhile they are drawn one by one)
			if (m_groupsVersion != m_meshesVersion || ++m_groupsAge > 240)
			{
				m_groupsVersion = m_meshesVersion;
				m_groupsAge = 0;
				std::unordered_map<uint16_t, std::vector<MeshComponent3D_Bgfx*>> byModel;
				for (auto* mesh : m_meshes3d)
				{
					if (!mesh) continue;
					mesh->set_grouped(false);
					if (mesh->instanceable()) byModel[mesh->instance_key()].push_back(mesh);
				}
				m_instanceGroups.clear();
				for (auto& entry : byModel)
				{
					if (entry.second.size() < static_cast<size_t>(kMinInstances)) continue;
					for (auto* mesh : entry.second) mesh->set_grouped(true);
					m_instanceGroups.push_back(std::move(entry.second));
				}
			}
			std::vector<MeshComponent3D_Bgfx*> taken, seen;
			for (const auto& copies : m_instanceGroups)
			{
				// this frame's: the copies still drawn as their model is (one faded or hidden now goes one by one)
				taken.clear();
				for (auto* copy : copies)
				{
					if (copy->instanceable()) taken.push_back(copy);
				}
				if (taken.size() < static_cast<size_t>(kMinInstances)) continue;
				bool drawn = true;
				if (m_shadow_active && bgfx::isValid(m_shadow_inst_program))
				{
					seen.clear();
					for (auto* copy : taken)
					{
						if (!(m_shadow_moving_only && copy->shadow_baked()) && copy->drawn_in_depth_view()) seen.push_back(copy);
					}
					drawn = MeshComponent3D_Bgfx::render_instances(m_shadow_view_id, m_shadow_inst_program, seen, true);
				}
				seen.clear();
				for (auto* copy : taken)
				{
					if (copy->drawn_in_main_view()) seen.push_back(copy);
				}
				if (!seen.empty() && drawn)
				{
					set_light_uniforms();
					drawn = MeshComponent3D_Bgfx::render_instances(m_main_view_id,
						lit_program(taken.front()->uses_pbr() ? m_pbr_inst_program : m_mesh_inst_program), seen, false, alphaToCoverage);
				}
				// bgfx out of room for instances this frame: these copies are drawn one by one below
				if (drawn)
				{
					for (auto* copy : taken) copy->mark_instanced(m_instanceFrame);
				}
			}
		}

		// The scattered models (ground cover: a patch's grass in one draw), instanced on every renderer that has the programs,
		// grouping or not; no shadow
		if (bgfx::isValid(m_pbr_inst_program) && bgfx::isValid(m_mesh_inst_program))
		{
			PAKAL_PROFILE_SCOPE("gfx.scatter");
			const uint64_t version = (uint64_t(m_meshesVersion) << 32) | MeshComponent3D_Bgfx::scatter_version();
			if (version != m_scatteredVersion)
			{
				m_scatteredVersion = version;
				m_scattered.clear();
				for (auto* mesh : m_meshes3d)
				{
					if (mesh && mesh->scattered()) m_scattered.push_back(mesh);
				}
			}
			bool lit = false;
			for (auto* mesh : m_scattered)
			{
				if (!mesh->drawn_in_main_view()) continue;
				if (!lit)
				{
					set_light_uniforms();
					lit = true;
				}
				if (mesh->render_scatter(m_main_view_id, lit_program(mesh->uses_pbr() ? m_pbr_inst_program : m_mesh_inst_program), alphaToCoverage))
				{
					mesh->mark_instanced(m_instanceFrame);
				}
			}
		}

		// Animation advances once per frame, whether or not the mesh is drawn (a model without bones has none: thousands of
		// them in a town, not timed one by one). The skinned models' poses are each their own work: shared among the workers
		// (PoseWorkers), their clips' marks held and reported here after; one on another's bone is posed after it, below
		{
			PAKAL_PROFILE_SCOPE("gfx.pose");
			m_posing.clear();
			m_posingFull.clear();
			for (auto* mesh : m_frameMeshes)
			{
				if (!mesh || !mesh->is_skinned() || mesh->attached() || mesh->instanced_in(m_instanceFrame)) continue;
				m_posing.push_back(mesh);
				m_posingFull.push_back(!halve || mesh->carries() || ((crowdIndex++ + frameParity) % 2 == 0));
			}
			pose_workers().run(m_posing.size(), [this, dt_seconds](size_t i)
			{
				m_posing[i]->defer_marks(true);
				m_posing[i]->update(dt_seconds, m_posingFull[i] != 0);
				m_posing[i]->defer_marks(false);
			});
			for (auto* mesh : m_posing) mesh->flush_marks();
		}

		for (auto* mesh : m_frameMeshes)
		{
			if (!mesh || mesh->instanced_in(m_instanceFrame))
			{
				continue;
			}

			// (one on another model's bone: posed now, after that one)
			if (mesh->is_skinned() && mesh->attached())
			{
				PAKAL_PROFILE_SCOPE("gfx.pose");
				mesh->update(dt_seconds, true);
			}
			if (m_shadow_active && !(m_shadow_moving_only && mesh->shadow_baked()))
			{
				mesh->render_depth(m_shadow_view_id, mesh->is_skinned() ? m_shadow_skin_program : m_shadow_program);
			}

			bgfx::ProgramHandle program = program_for(*mesh);
			if (!bgfx::isValid(program))
			{
				continue;
			}

			// Light uniforms are set before each draw, so every mesh gets the same values (only for the ones drawn: most of a
			// town is out of the frame)
			if (!mesh->drawn_in_main_view()) continue;
			set_light_uniforms();
			mesh->render(m_main_view_id, program, false, alphaToCoverage);
		}

		// Blended materials after every opaque one, so they see the full depth buffer; a faded model (a building or tree
		// hiding the player) draws all its materials here. Farthest first, by the nearest point of each box (a building can
		// wrap the camera): a faded building writes its depth before its color, which would hide a faded tree behind it
		// drawn later.
		std::vector<std::pair<float, MeshComponent3D_Bgfx*>> blended;
		const float* view = nullptr;
		const float* proj = nullptr;
		const bool sorted = m_active_camera && m_active_camera->get_view_projection(view, proj);
		for (auto* mesh : m_frameMeshes)
		{
			if (!mesh || !mesh->needs_transparent_pass())
			{
				continue;
			}
			float center[3] = { 0.0f, 0.0f, 0.0f }, extent[3] = { 0.0f, 0.0f, 0.0f };
			if (sorted) mesh->get_world_box(center, extent);
			const float depth = sorted ? view[2] * center[0] + view[6] * center[1] + view[10] * center[2] + view[14]
				- (std::fabs(view[2]) * extent[0] + std::fabs(view[6]) * extent[1] + std::fabs(view[10]) * extent[2]) : 0.0f;
			blended.push_back({ depth, mesh });
		}
		std::stable_sort(blended.begin(), blended.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
		for (const auto& entry : blended)
		{
			MeshComponent3D_Bgfx* mesh = entry.second;
			bgfx::ProgramHandle program = program_for(*mesh);
			if (!bgfx::isValid(program))
			{
				continue;
			}
			set_light_uniforms();
			mesh->render(m_transparent_view_id, program, true);
		}
	}

	void BgfxGraphicsSystem::create_sprite_shader()
	{
		const char* renderer_dir = get_shader_renderer_dir(bgfx::getRendererType());
		// Prefer custom RGBA sprite shaders; keep fallbacks for robustness.
		const char* vs_names[] = { "vs_sprite_simple", "vs_sprite", "vs_cubes" };
		const char* fs_names[] = { "fs_sprite_simple", "fs_sprite", "fs_cubes" };

		const char* roots[] = {
			"Assets/shaders",
			"shaders",
			"bin/Assets/shaders",
			"bin/shaders",
			"../bin/Assets/shaders",
			"../bin/shaders"
		};
		// Try candidate shader names in priority order
		constexpr int NUM_SHADER_VARIANTS = 3;
		for (int vi = 0; vi < NUM_SHADER_VARIANTS && !bgfx::isValid(m_sprite_program); ++vi)
		{
			const char* vs_name = vs_names[vi];
			const char* fs_name = fs_names[vi];

			for (const char* root : roots)
			{
				std::string vs_path = std::string(root) + "/" + renderer_dir + "/" + vs_name + ".bin";
				std::string fs_path = std::string(root) + "/" + renderer_dir + "/" + fs_name + ".bin";

				const bgfx::Memory* vs_mem = load_shader_memory(vs_path.c_str());
				const bgfx::Memory* fs_mem = load_shader_memory(fs_path.c_str());

				if (vs_mem && fs_mem)
				{
					bgfx::ShaderHandle vsh = bgfx::createShader(vs_mem);
					bgfx::ShaderHandle fsh = bgfx::createShader(fs_mem);

					if (bgfx::isValid(vsh) && bgfx::isValid(fsh))
					{
						bgfx::setName(vsh, vs_name);
						bgfx::setName(fsh, fs_name);
						m_sprite_program = bgfx::createProgram(vsh, fsh, true);
						LOG_INFO("[BgfxGraphicsSystem] Sprite shader selected: %s/%s (%s)", vs_name, fs_name, renderer_dir);
						break;
					}
					else
					{
						if (bgfx::isValid(vsh)) bgfx::destroy(vsh);
						if (bgfx::isValid(fsh)) bgfx::destroy(fsh);
					}
				}
			}
		}

		if (bgfx::isValid(m_sprite_program))
		{
			LOG_INFO("[BgfxGraphicsSystem] Sprite shader program created successfully");
		}
		else
		{
			LOG_ERROR("[BgfxGraphicsSystem] Failed to create sprite shader program (missing binaries?)");
		}
	}
	bgfx::ProgramHandle BgfxGraphicsSystem::program_for(const MeshComponent3D_Bgfx& mesh) const
	{
		if (mesh.is_skinned()) return lit_program(mesh.uses_pbr() && bgfx::isValid(m_skin_pbr_program) ? m_skin_pbr_program : m_skin_program);
		return lit_program(mesh.uses_pbr() && bgfx::isValid(m_pbr_program) ? m_pbr_program : m_mesh_program);
	}

	bgfx::ProgramHandle BgfxGraphicsSystem::lit_program(bgfx::ProgramHandle plain) const
	{
		// this frame reflects the sky (render_sky): the variant with the reflections built in, where it was made
		if (!m_reflecting) return plain;
		for (const auto& [from, to] : m_env_programs)
		{
			if (from.idx == plain.idx) return bgfx::isValid(to) ? to : plain;
		}
		return plain;
	}

	void BgfxGraphicsSystem::update_clay_programs()
	{
		// the plain and the reflections' fs_mesh programs both give way to the plasticine's (it shows no reflection)
		std::vector<std::pair<bgfx::ProgramHandle, bgfx::ProgramHandle>> clay = { { m_mesh_program, m_mesh_clay_program },
			{ m_skin_program, m_skin_clay_program } };
		for (const auto& [plain, env] : m_env_programs)
		{
			if (plain.idx == m_mesh_program.idx) clay.push_back({ env, m_mesh_clay_program });
			if (plain.idx == m_skin_program.idx) clay.push_back({ env, m_skin_clay_program });
		}
		MeshComponent3D_Bgfx::set_clay_programs(std::move(clay));
	}

	void BgfxGraphicsSystem::load_env_programs()
	{
		// made the first time a level asks for reflections: the lit programs with them built in (fs_pbr_env, fs_mesh_env)
		auto make = [this](bgfx::ProgramHandle plain, const char* vs, const char* fs)
		{
			m_env_programs.push_back({ plain, bgfx::isValid(plain) ? load_program(vs, fs) : bgfx::ProgramHandle(BGFX_INVALID_HANDLE) });
		};
		make(m_pbr_program, "vs_pbr", "fs_pbr_env");
		make(m_skin_pbr_program, "vs_skin_pbr", "fs_pbr_env");
		make(m_pbr_inst_program, "vs_pbr_inst", "fs_pbr_env");
		make(m_mesh_program, "vs_mesh", "fs_mesh_env");
		make(m_skin_program, "vs_skin", "fs_mesh_env");
		make(m_mesh_inst_program, "vs_mesh_inst", "fs_mesh_env");
		m_pbr_hex_env_program = load_program("vs_pbr", "fs_pbr_hex_env");
		m_mesh_hex_env_program = load_program("vs_mesh", "fs_mesh_hex_env");
		MeshComponent3D_Bgfx::set_hex_programs({ { m_pbr_program, m_pbr_hex_program }, { m_mesh_program, m_mesh_hex_program },
			{ m_env_programs[0].second, m_pbr_hex_env_program }, { m_env_programs[3].second, m_mesh_hex_env_program } });
		update_clay_programs();
		m_lights_stale = true;   // their twins with the local lights, the next frame that has one
	}

	GraphicsSystem::FigureHandle BgfxGraphicsSystem::create_figure(const std::string& modelPath)
	{
		const FigureHandle handle = m_nextFigure++;
		execute_block([this, handle, modelPath]()
		{
			Figure& figure = m_figures[handle];
			auto model = m_figureModels.find(modelPath);
			if (model == m_figureModels.end())
			{
				std::unique_ptr<MeshComponent3D_Bgfx> prototype = MeshComponent3D_Bgfx::decode(modelPath);
				if (!prototype || !prototype->upload())
				{
					LOG_WARNING("[BgfxGraphicsSystem] figure: model not read: %s", modelPath.c_str());
					return;
				}
				model = m_figureModels.emplace(modelPath, std::move(prototype)).first;
			}
			figure.mesh = std::make_unique<MeshComponent3D_Bgfx>(this);
			figure.mesh->share_from(*model->second);
			std::vector<std::pair<std::string, float>> clips;
			for (int i = 0; i < figure.mesh->get_animation_count(); ++i)
				clips.emplace_back(figure.mesh->get_animation_name(i), float(figure.mesh->get_clip_length_seconds(i)));
			std::lock_guard<std::mutex> lock(m_figureClipsLock);
			m_figureClips[handle] = std::move(clips);
		});
		return handle;
	}

	void BgfxGraphicsSystem::destroy_figure(FigureHandle figure)
	{
		execute_block([this, figure]() { m_figures.erase(figure); });
		std::lock_guard<std::mutex> lock(m_figureClipsLock);
		m_figureClips.erase(figure);
	}

	void BgfxGraphicsSystem::place_figure(FigureHandle figure, float x, float y, float z, float yaw, float scale, float pitch, float roll)
	{
		execute_block([this, figure, x, y, z, yaw, scale, pitch, roll]()
		{
			auto found = m_figures.find(figure);
			if (found == m_figures.end() || !found->second.mesh) return;
			found->second.mesh->set_position(x, y, z);
			found->second.mesh->set_rotation(pitch, yaw, roll);
			found->second.mesh->set_scale(scale);
		});
	}

	void BgfxGraphicsSystem::play_figure_clip(FigureHandle figure, const std::string& clip, bool loop, float speed)
	{
		execute_block([this, figure, clip, loop, speed]()
		{
			auto found = m_figures.find(figure);
			if (found == m_figures.end() || !found->second.mesh) return;
			MeshComponent3D_Bgfx& mesh = *found->second.mesh;
			const int index = mesh.find_animation(clip);
			if (index < 0)
			{
				if (found->second.unknownClips.insert(clip).second)
					LOG_WARNING("[BgfxGraphicsSystem] figure %u: no clip '%s'", figure, clip.c_str());
				return;
			}
			mesh.set_animation_speed(speed);
			mesh.play_animation(index, loop);
		});
	}

	void BgfxGraphicsSystem::show_figure(FigureHandle figure, bool shown)
	{
		execute_block([this, figure, shown]()
		{
			auto found = m_figures.find(figure);
			if (found != m_figures.end() && found->second.mesh) found->second.mesh->set_visible(shown);
		});
	}

	void BgfxGraphicsSystem::tint_figure(FigureHandle figure, float r, float g, float b)
	{
		execute_block([this, figure, r, g, b]()
		{
			auto found = m_figures.find(figure);
			if (found != m_figures.end() && found->second.mesh) found->second.mesh->set_color(r, g, b);
		});
	}

	std::vector<std::pair<std::string, float>> BgfxGraphicsSystem::figure_clips(FigureHandle figure) const
	{
		std::lock_guard<std::mutex> lock(m_figureClipsLock);
		auto found = m_figureClips.find(figure);
		return found == m_figureClips.end() ? std::vector<std::pair<std::string, float>>() : found->second;
	}

	void BgfxGraphicsSystem::set_stage_camera(const float eye[3], const float look[3], float fovYDegrees)
	{
		const std::array<float, 7> pose = { eye[0], eye[1], eye[2], look[0], look[1], look[2], fovYDegrees };
		execute_block([this, pose]()
		{
			if (!m_stageCamera) m_stageCamera = std::make_unique<CameraComponent3D_Bgfx>(this);
			m_stageCamera->set_perspective(pose[6], 0.1f, 500.0f);
			m_stageCamera->set_position(pose[0], pose[1], pose[2]);
			m_stageCamera->look_at(pose[3], pose[4], pose[5]);
			set_active_camera(m_stageCamera.get());
		});
	}

	void BgfxGraphicsSystem::set_stage_backdrop(float r, float g, float b)
	{
		// the sky in one colour, top to horizon, without clouds
		execute_block([this, r, g, b]()
		{
			set_sky_colors(r, g, b, r, g, b);
			set_sky_clouds(0.0f);
		});
	}

	void BgfxGraphicsSystem::set_render_scale_hint(float scale, bool sharpen)
	{
		execute_block([this, scale, sharpen]()
		{
			if (scale > 0.0f)
			{
				set_fsr(sharpen);
				set_render_scale(scale);
			}
			hold_governor(scale > 0.0f);
		});
	}

	void BgfxGraphicsSystem::set_stage_look(const StageLook& look)
	{
		execute_block([this, look]()
		{
			set_directional_light(look.sunDirection[0], look.sunDirection[1], look.sunDirection[2], look.sunColor[0], look.sunColor[1], look.sunColor[2]);
			set_ambient_light(look.ambient[0], look.ambient[1], look.ambient[2]);
			set_ground_ambient_light(look.ambientGround[0], look.ambientGround[1], look.ambientGround[2]);
			MeshComponent3D_Bgfx::set_style(look.gloss, 40.0f);
			ShadowSettings shadows;
			shadows.enabled = look.shadows;
			shadows.strength = look.shadowStrength;
			shadows.extent = look.shadowExtent;
			shadows.mapSize = look.shadowMapSize;
			shadows.receiverHeight = 3.0f;   // a table: nothing stands tall
			set_shadows(shadows);
			PostSettings post;
			post.enabled = look.exposure != 1.0f || look.contrast != 1.0f || look.saturation != 1.0f || look.vignette > 0.0f
				|| look.occlusion > 0.0f || look.glow > 0.0f;
			post.exposure = look.exposure;
			post.contrast = look.contrast;
			post.saturation = look.saturation;
			post.vignette = look.vignette;
			post.aoStrength = look.occlusion;
			post.aoRadius = look.occlusionRadius;
			post.aoRange = look.occlusionRadius * 2.5f;
			post.bloomStrength = look.glow;
			post.bloomThreshold = look.glowThreshold;
			set_post_process(post);
		});
	}

	GraphicsSystem::ScatterHandle BgfxGraphicsSystem::create_scatter(const std::string& modelPath, std::vector<float> matrices, float reach, float grow)
	{
		if (matrices.size() < 16 || modelPath.empty()) return 0;
		const ScatterHandle handle = m_nextScatter++;
		// (a std::function is copied: the matrices go in a shared vector, moved into the patch once there)
		auto copies = std::make_shared<std::vector<float>>(std::move(matrices));
		execute_block([this, handle, modelPath, copies, reach, grow]()
		{
			auto model = m_scatterModels.find(modelPath);
			if (model == m_scatterModels.end())
			{
				// (the model's first patch decodes it here, on the graphics thread: a level makes its cover while it loads)
				std::unique_ptr<MeshComponent3D_Bgfx> prototype = MeshComponent3D_Bgfx::decode(modelPath);
				if (!prototype || !prototype->upload())
				{
					LOG_WARNING("[BgfxGraphicsSystem] ground cover: model not read: %s", modelPath.c_str());
					return;
				}
				model = m_scatterModels.emplace(modelPath, ScatterModel{ std::move(prototype), 0 }).first;
			}
			auto mesh = std::make_unique<MeshComponent3D_Bgfx>(this);
			mesh->share_from(*model->second.prototype);
			mesh->set_scatter(std::move(*copies), reach, grow);
			++model->second.patches;
			m_scatters[handle] = { &model->second, modelPath, std::move(mesh) };
		});
		return handle;
	}

	void BgfxGraphicsSystem::destroy_scatter(ScatterHandle handle)
	{
		if (handle == 0) return;
		execute_block([this, handle]()
		{
			auto it = m_scatters.find(handle);
			if (it == m_scatters.end()) return;
			ScatterModel* model = it->second.model;
			const std::string path = std::move(it->second.path);
			m_scatters.erase(it);   // (the patch before the prototype it shares)
			if (model && --model->patches == 0) m_scatterModels.erase(path);   // the model with the last patch of it
		});
	}

	GraphicsSystem::GrassHandle BgfxGraphicsSystem::create_grass(GrassField field)
	{
		if (!(field.maxX > field.minX) || !(field.maxZ > field.minZ)) return 0;
		const GrassHandle handle = m_nextGrass++;
		// (a std::function is copied: the field's maps go in a shared copy)
		auto data = std::make_shared<GrassField>(std::move(field));
		execute_block([this, handle, data]() { m_grass.add(handle, *data); });
		return handle;
	}

	void BgfxGraphicsSystem::destroy_grass(GrassHandle handle)
	{
		if (handle == 0) return;
		execute_block([this, handle]() { m_grass.remove(handle); });
	}

	void BgfxGraphicsSystem::set_grass_scale(float reach, float density)
	{
		m_grassReachScale = std::max(0.0f, reach);
		m_grassDensityScale = std::max(0.0f, density);
	}

	void BgfxGraphicsSystem::set_scatter_focus(float x, float y, float z) { MeshComponent3D_Bgfx::set_scatter_focus(x, y, z); }
	void BgfxGraphicsSystem::set_scatter_scale(float scale) { MeshComponent3D_Bgfx::set_scatter_scale(scale); }
	void BgfxGraphicsSystem::set_scatter_density(float density) { MeshComponent3D_Bgfx::set_scatter_density(density); }
	void BgfxGraphicsSystem::set_foliage_lod(float nearMeters, float farMeters, float farShare, float nearShare)
	{
		MeshComponent3D_Bgfx::set_foliage_lod(nearMeters, farMeters, farShare, nearShare);
	}

	IParticleRenderer* BgfxGraphicsSystem::particle_renderer()
	{
		if (!m_particleRenderer) m_particleRenderer = std::make_unique<BgfxParticleRenderer>(*this);
		return m_particleRenderer.get();
	}
}
