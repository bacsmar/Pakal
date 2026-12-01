///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: MeshComponent3D_Bgfx.cpp
//
// Purpose: 3D mesh rendering component using bgfx - Implementation
//
///////////////////////////////////////////////////////////////////////////////////////////////////////

#include "MeshComponent3D_Bgfx.h"
#include "GltfPbr.h"
#include "BgfxGraphicsSystem.h"
#include "LogMgr.h"
#include <cstdlib>
#include <persist/pugixml/pugixml.hpp>

#include <assimp/Importer.hpp>
#include <assimp/IOStream.hpp>
#include <assimp/IOSystem.hpp>
#include "ResourceManager.h"
#include "AssimpResourceIO.h"
#include "CharacterAssembly.h"
#include <chrono>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <assimp/GltfMaterial.h>
#include <nlohmann/json.hpp>

#include <bgfx/bgfx.h>
#include <bimg/decode.h>
#include <bx/allocator.h>
#include <bx/math.h>
#include <meshoptimizer.h>

#include <algorithm>
#include <map>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <mutex>

namespace fs = std::filesystem;

namespace Pakal
{
	namespace
	{
		bgfx::UniformHandle s_texColorSampler = BGFX_INVALID_HANDLE;
		bgfx::UniformHandle s_tintUniform = BGFX_INVALID_HANDLE;     // u_tint: color multiplier
		bgfx::UniformHandle s_uvScrollUniform = BGFX_INVALID_HANDLE; // u_uvScroll: xy, the texture's offset now; z, w: water, its clock
		bgfx::UniformHandle s_waterColorsUniform = BGFX_INVALID_HANDLE;   // u_waterColors[3]: water deep, between, shallow
		bgfx::UniformHandle s_groundUniform = BGFX_INVALID_HANDLE;   // u_ground: x, y: the ground's detiling and macro variation
		bgfx::UniformHandle s_groundMixUniform[2] = { BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE };   // u_groundMix0, 1
		bgfx::UniformHandle s_groundMixSampler[2] = { BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE };   // s_groundMix0, 1
		bgfx::UniformHandle s_shadowMtxUniform = BGFX_INVALID_HANDLE;    // u_shadowMtx
		bgfx::UniformHandle s_shadowParamsUniform = BGFX_INVALID_HANDLE; // u_shadowParams
		bgfx::UniformHandle s_shadowFilterUniform = BGFX_INVALID_HANDLE; // u_shadowFilter
		bgfx::UniformHandle s_cloudsUniform = BGFX_INVALID_HANDLE;       // u_clouds
		bgfx::UniformHandle s_shadowSampler = BGFX_INVALID_HANDLE;       // s_shadowMap
		bgfx::UniformHandle s_normalSampler = BGFX_INVALID_HANDLE;       // s_texNormal
		bgfx::UniformHandle s_ormSampler = BGFX_INVALID_HANDLE;          // s_texOrm
		bgfx::UniformHandle s_pbrUniform = BGFX_INVALID_HANDLE;          // u_pbr
		bgfx::UniformHandle s_giSampler = BGFX_INVALID_HANDLE;           // s_giVolume
		bgfx::UniformHandle s_giOriginUniform = BGFX_INVALID_HANDLE;     // u_giOrigin
		bgfx::UniformHandle s_giSizeUniform = BGFX_INVALID_HANDLE;       // u_giSize
		bgfx::TextureHandle s_giVolume = BGFX_INVALID_HANDLE;
		bgfx::UniformHandle s_envSampler = BGFX_INVALID_HANDLE;          // s_envMap
		bgfx::UniformHandle s_envUniform = BGFX_INVALID_HANDLE;          // u_env
		bgfx::TextureHandle s_envCube = BGFX_INVALID_HANDLE;             // set_environment_state
		float s_env[4] = {};
		float s_giOrigin[4] = {};
		float s_giSize[4] = {};
		bgfx::UniformHandle s_lightmapSampler = BGFX_INVALID_HANDLE;     // s_lightmap
		bgfx::UniformHandle s_lightmapUniform = BGFX_INVALID_HANDLE;     // u_lightmap
		bgfx::UniformHandle s_styleUniform = BGFX_INVALID_HANDLE;        // u_style
		bgfx::UniformHandle s_paintSampler = BGFX_INVALID_HANDLE;        // s_texPaint: where the walls and roof are (set_paint)
		bgfx::UniformHandle s_paintWallUniform = BGFX_INVALID_HANDLE;    // u_paintWall: rgb, w 1 painted
		bgfx::UniformHandle s_paintRoofUniform = BGFX_INVALID_HANDLE;    // u_paintRoof
		float s_style[4] = { 0.0f, 32.0f, 0.0f, 0.0f };
		bgfx::TextureHandle s_lightmapAtlas = BGFX_INVALID_HANDLE;
		float s_lightmapShadow = 0.0f;
		bool s_lightmapRelative = false;   // set_lightmap_state
		bgfx::TextureHandle s_flatNormalTexture = BGFX_INVALID_HANDLE;   // a normal map that changes nothing
		bgfx::TextureHandle s_plainOrmTexture = BGFX_INVALID_HANDLE;     // occlusion 1, roughness 1, metal 0
		// A 1x1x1 volume for the light volume's sampler when the level has none: a draw whose 3D sampler has nothing bound
		// draws nothing on some OpenGL ES drivers
		bgfx::TextureHandle s_dummyVolume = BGFX_INVALID_HANDLE;
		// What the shadow sampler holds when there is no map: a depth texture it can compare against (the shaders sample it
		// only with shadows on, but a comparison sampler left with nothing, or a color texture, made a phone's driver slow
		// every draw down)
		bgfx::TextureHandle s_dummyShadow = BGFX_INVALID_HANDLE;
		bgfx::ProgramHandle s_depthProgram = BGFX_INVALID_HANDLE; // owned by the graphics system
		bgfx::ProgramHandle s_shadowCutoutProgram = BGFX_INVALID_HANDLE;   // ... and this one (set_shadow_cutout_program)
		bgfx::TextureHandle s_shadowMap = BGFX_INVALID_HANDLE;
		float s_shadowMatrix[16] = {};
		float s_shadowParams[4] = {};
		float s_shadowFilter[4] = { 2.0f, 1.0f, 0.0f, 0.0f };
		float s_clouds[4] = {};   // set_clouds

		struct CullFrustum
		{
			bool valid = false;
			float planes[6][4] = {};
		};
		CullFrustum s_cullFrusta[2];
		// The camera's axis (the view matrix's third row): a point's distance in front of it
		float s_sortRow[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		bool s_sortValid = false;
		float s_shadowReach = -1.0f;   // negative: every model in the sun's view casts
		bool s_fullShadows = false;    // set_full_shadows
		bool s_hexTiling = false;      // set_hex_tiling
		// the programs with hex-tiling built in (fs_pbr_hex, fs_mesh_hex), by the plain one they stand for (set_hex_programs)
		std::vector<std::pair<bgfx::ProgramHandle, bgfx::ProgramHandle>> s_hexPrograms;
		// the programs with the plasticine built in (fs_mesh_clay), by the ones they stand for (set_clay_programs)
		std::vector<std::pair<bgfx::ProgramHandle, bgfx::ProgramHandle>> s_clayPrograms;
		std::atomic<bool> s_keepPick{ false };   // set_keep_pick_geometry
		float s_cullEye[3] = { 0.0f, 0.0f, 0.0f };   // the camera's position (from its view matrix)
		// (set by the game's thread, read by the graphics thread's frame: atomics, each value whole)
		std::atomic<float> s_scatterScale{ 1.0f };   // set_scatter_scale
		std::atomic<float> s_scatterDensity{ 1.0f };   // set_scatter_density
		std::atomic<float> s_scatterFocus[3] = { 0.0f, 0.0f, 0.0f };   // set_scatter_focus
		std::atomic<bool> s_scatterFocused{ false };
		// set_foliage_lod (farShare 1: off)
		std::atomic<float> s_foliageNear{ 15.0f }, s_foliageFar{ 35.0f }, s_foliageShare{ 1.0f }, s_foliageNearShare{ 1.0f };
		constexpr int kThinSteps = 16;
		// where the reach is measured from, into 'out': the focus once set, else the eye
		const float* scatter_from(float out[3])
		{
			if (!s_scatterFocused) return s_cullEye;
			for (int i = 0; i < 3; ++i) out[i] = s_scatterFocus[i].load(std::memory_order_relaxed);
			return out;
		}
		uint32_t s_scatterVersion = 0;   // set_scatter
		float s_drawPerMeter = 0.0f, s_drawMinimum = 0.0f;   // set_draw_distance: 0, off
		std::atomic<bool> s_gridMoved{ false };   // a model in the graphics system's grid moved (take_grid_moved)
		// The shadow casters: positions only
		bgfx::VertexLayout s_positionLayout;
		// What each pass drew since the last take_pass_stats: shadow, opaque, transparent
		MeshComponent3D_Bgfx::PassStats s_passStats[3];
		bgfx::UniformHandle s_materialUniform = BGFX_INVALID_HANDLE; // u_material: alpha ref, keep alpha, unlit
		bgfx::UniformHandle s_cutUniform = BGFX_INVALID_HANDLE;      // u_cut: a model cut away (set_fade_cut)
		bgfx::UniformHandle s_cutColorUniform = BGFX_INVALID_HANDLE; // u_cutColor: its rim's color
		bgfx::UniformHandle s_windUniform = BGFX_INVALID_HANDLE;     // u_wind: the foliage's bend (set_wind)
		float s_wind[2] = { 0.0f, 0.0f };                            // bend, speed (0: no wind)
		bool s_cullOpaque = false;                                   // set_cull_opaque
		uint32_t s_meshInstanceCount = 0;
		bgfx::TextureHandle s_whiteTexture = BGFX_INVALID_HANDLE;

		const float kOverlayBlendSeconds = 0.1f; // an overlay clip blends in and out over this long

		// Bone palette size; must match BGFX_CONFIG_MAX_BONES in shaders/vs_skin.sc
		const size_t kMaxPaletteEntries = 64;
		const std::string s_emptyName;

		void acquire_shared_handles()
		{
			if (s_meshInstanceCount++ == 0)
			{
				s_texColorSampler = bgfx::createUniform("s_texColor", bgfx::UniformType::Sampler);
				s_tintUniform = bgfx::createUniform("u_tint", bgfx::UniformType::Vec4);
				s_uvScrollUniform = bgfx::createUniform("u_uvScroll", bgfx::UniformType::Vec4);
				s_groundUniform = bgfx::createUniform("u_ground", bgfx::UniformType::Vec4);
				s_waterColorsUniform = bgfx::createUniform("u_waterColors", bgfx::UniformType::Vec4, 3);
				s_groundMixUniform[0] = bgfx::createUniform("u_groundMix0", bgfx::UniformType::Vec4);
				s_groundMixUniform[1] = bgfx::createUniform("u_groundMix1", bgfx::UniformType::Vec4);
				s_groundMixSampler[0] = bgfx::createUniform("s_groundMix0", bgfx::UniformType::Sampler);
				s_groundMixSampler[1] = bgfx::createUniform("s_groundMix1", bgfx::UniformType::Sampler);
				s_shadowMtxUniform = bgfx::createUniform("u_shadowMtx", bgfx::UniformType::Mat4);
				s_shadowParamsUniform = bgfx::createUniform("u_shadowParams", bgfx::UniformType::Vec4);
				s_shadowFilterUniform = bgfx::createUniform("u_shadowFilter", bgfx::UniformType::Vec4);
				s_cloudsUniform = bgfx::createUniform("u_clouds", bgfx::UniformType::Vec4);
				s_shadowSampler = bgfx::createUniform("s_shadowMap", bgfx::UniformType::Sampler);
				s_normalSampler = bgfx::createUniform("s_texNormal", bgfx::UniformType::Sampler);
				s_giSampler = bgfx::createUniform("s_giVolume", bgfx::UniformType::Sampler);
				s_giOriginUniform = bgfx::createUniform("u_giOrigin", bgfx::UniformType::Vec4);
				s_giSizeUniform = bgfx::createUniform("u_giSize", bgfx::UniformType::Vec4);
				s_envSampler = bgfx::createUniform("s_envMap", bgfx::UniformType::Sampler);
				s_envUniform = bgfx::createUniform("u_env", bgfx::UniformType::Vec4);
				s_ormSampler = bgfx::createUniform("s_texOrm", bgfx::UniformType::Sampler);
				s_pbrUniform = bgfx::createUniform("u_pbr", bgfx::UniformType::Vec4);
				s_lightmapSampler = bgfx::createUniform("s_lightmap", bgfx::UniformType::Sampler);
				s_lightmapUniform = bgfx::createUniform("u_lightmap", bgfx::UniformType::Vec4);
				s_styleUniform = bgfx::createUniform("u_style", bgfx::UniformType::Vec4);
				s_paintSampler = bgfx::createUniform("s_texPaint", bgfx::UniformType::Sampler);
				s_paintWallUniform = bgfx::createUniform("u_paintWall", bgfx::UniformType::Vec4);
				s_paintRoofUniform = bgfx::createUniform("u_paintRoof", bgfx::UniformType::Vec4);
				{
					const uint8_t flat[4] = { 128, 128, 255, 255 };
					const uint8_t plain[4] = { 255, 255, 255, 255 };   // (u_pbr's factors say how metal and rough: the default none)
					s_flatNormalTexture = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_NONE, bgfx::copy(flat, 4));
					s_plainOrmTexture = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_NONE, bgfx::copy(plain, 4));
					const uint8_t white4[4] = { 255, 255, 255, 255 };
					// (3D textures: every renderer has them since bgfx raised its baseline)
					{
						s_dummyVolume = bgfx::createTexture3D(1, 1, 1, false, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_NONE, bgfx::copy(white4, 4));
					}
				}
				s_dummyShadow = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::D16, BGFX_TEXTURE_RT | BGFX_SAMPLER_COMPARE_LEQUAL);
				s_materialUniform = bgfx::createUniform("u_material", bgfx::UniformType::Vec4);
				s_cutUniform = bgfx::createUniform("u_cut", bgfx::UniformType::Vec4);
				s_cutColorUniform = bgfx::createUniform("u_cutColor", bgfx::UniformType::Vec4);
				s_windUniform = bgfx::createUniform("u_wind", bgfx::UniformType::Vec4);
				const uint32_t white = 0xffffffff;
				s_whiteTexture = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8,
					BGFX_TEXTURE_NONE, bgfx::copy(&white, sizeof(white)));
			}
		}

		void release_shared_handles()
		{
			if (s_meshInstanceCount == 0)
			{
				return;
			}
			if (--s_meshInstanceCount == 0)
			{
				if (bgfx::isValid(s_texColorSampler)) bgfx::destroy(s_texColorSampler);
				if (bgfx::isValid(s_tintUniform)) bgfx::destroy(s_tintUniform);
				if (bgfx::isValid(s_shadowMtxUniform)) bgfx::destroy(s_shadowMtxUniform);
				if (bgfx::isValid(s_shadowParamsUniform)) bgfx::destroy(s_shadowParamsUniform);
				if (bgfx::isValid(s_shadowFilterUniform)) bgfx::destroy(s_shadowFilterUniform);
				if (bgfx::isValid(s_cloudsUniform)) bgfx::destroy(s_cloudsUniform);
				s_cloudsUniform = BGFX_INVALID_HANDLE;
				if (bgfx::isValid(s_shadowSampler)) bgfx::destroy(s_shadowSampler);
				if (bgfx::isValid(s_giSampler)) bgfx::destroy(s_giSampler);
				if (bgfx::isValid(s_giOriginUniform)) bgfx::destroy(s_giOriginUniform);
				if (bgfx::isValid(s_giSizeUniform)) bgfx::destroy(s_giSizeUniform);
				s_giSampler = s_giOriginUniform = s_giSizeUniform = BGFX_INVALID_HANDLE;
				if (bgfx::isValid(s_envSampler)) bgfx::destroy(s_envSampler);
				if (bgfx::isValid(s_envUniform)) bgfx::destroy(s_envUniform);
				s_envSampler = s_envUniform = BGFX_INVALID_HANDLE;
				s_envCube = BGFX_INVALID_HANDLE;
				if (bgfx::isValid(s_lightmapSampler)) bgfx::destroy(s_lightmapSampler);
				if (bgfx::isValid(s_lightmapUniform)) bgfx::destroy(s_lightmapUniform);
				if (bgfx::isValid(s_styleUniform)) bgfx::destroy(s_styleUniform);
				s_styleUniform = BGFX_INVALID_HANDLE;
				if (bgfx::isValid(s_paintSampler)) bgfx::destroy(s_paintSampler);
				if (bgfx::isValid(s_paintWallUniform)) bgfx::destroy(s_paintWallUniform);
				if (bgfx::isValid(s_paintRoofUniform)) bgfx::destroy(s_paintRoofUniform);
				s_paintSampler = s_paintWallUniform = s_paintRoofUniform = BGFX_INVALID_HANDLE;
				s_lightmapSampler = s_lightmapUniform = BGFX_INVALID_HANDLE;
				if (bgfx::isValid(s_normalSampler)) bgfx::destroy(s_normalSampler);
				if (bgfx::isValid(s_ormSampler)) bgfx::destroy(s_ormSampler);
				if (bgfx::isValid(s_pbrUniform)) bgfx::destroy(s_pbrUniform);
				s_pbrUniform = BGFX_INVALID_HANDLE;
				if (bgfx::isValid(s_flatNormalTexture)) bgfx::destroy(s_flatNormalTexture);
				if (bgfx::isValid(s_plainOrmTexture)) bgfx::destroy(s_plainOrmTexture);
				if (bgfx::isValid(s_dummyVolume)) bgfx::destroy(s_dummyVolume);
				s_dummyVolume = BGFX_INVALID_HANDLE;
				if (bgfx::isValid(s_dummyShadow)) bgfx::destroy(s_dummyShadow);
				s_dummyShadow = BGFX_INVALID_HANDLE;
				s_shadowMtxUniform = s_shadowParamsUniform = s_shadowFilterUniform = s_shadowSampler = BGFX_INVALID_HANDLE;
				s_normalSampler = s_ormSampler = BGFX_INVALID_HANDLE;
				s_flatNormalTexture = s_plainOrmTexture = BGFX_INVALID_HANDLE;
				if (bgfx::isValid(s_materialUniform)) bgfx::destroy(s_materialUniform);
				if (bgfx::isValid(s_cutUniform)) bgfx::destroy(s_cutUniform);
				if (bgfx::isValid(s_cutColorUniform)) bgfx::destroy(s_cutColorUniform);
				s_cutUniform = s_cutColorUniform = BGFX_INVALID_HANDLE;
				if (bgfx::isValid(s_windUniform)) bgfx::destroy(s_windUniform);
				s_windUniform = BGFX_INVALID_HANDLE;
				if (bgfx::isValid(s_uvScrollUniform)) bgfx::destroy(s_uvScrollUniform);
				s_uvScrollUniform = BGFX_INVALID_HANDLE;
				if (bgfx::isValid(s_groundUniform)) bgfx::destroy(s_groundUniform);
				if (bgfx::isValid(s_waterColorsUniform)) bgfx::destroy(s_waterColorsUniform);
				s_waterColorsUniform = BGFX_INVALID_HANDLE;
				s_groundUniform = BGFX_INVALID_HANDLE;
				for (int i = 0; i < 2; ++i)
				{
					if (bgfx::isValid(s_groundMixUniform[i])) bgfx::destroy(s_groundMixUniform[i]);
					if (bgfx::isValid(s_groundMixSampler[i])) bgfx::destroy(s_groundMixSampler[i]);
					s_groundMixUniform[i] = s_groundMixSampler[i] = BGFX_INVALID_HANDLE;
				}
				s_tintUniform = BGFX_INVALID_HANDLE;
				s_materialUniform = BGFX_INVALID_HANDLE;
				if (bgfx::isValid(s_whiteTexture)) bgfx::destroy(s_whiteTexture);
				s_texColorSampler = BGFX_INVALID_HANDLE;
				s_whiteTexture = BGFX_INVALID_HANDLE;
			}
		}

		// Lower-case file extension of a path, with the dot (".gltf")
		std::string lower_extension(const std::string& path)
		{
			std::string extension = std::filesystem::path(path).extension().string();
			for (char& c : extension)
			{
				c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			}
			return extension;
		}

		bgfx::TextureHandle load_texture_memory(const uint8_t* bytes, size_t size);
		bimg::ImageContainer* parse_image(const uint8_t* bytes, size_t size);
		bimg::ImageContainer* parse_image_file(const std::string& path);
		bgfx::TextureHandle create_texture(bimg::ImageContainer* image);
		bgfx::TextureHandle create_texture_from(const bimg::ImageContainer* image);

		// Textures loaded from files, shared by every model that names the same file (models merged by area share their
		// textures): the handle and how many submeshes use it
		struct CachedTexture
		{
			bgfx::TextureHandle handle;
			int users;
		};
		std::mutex s_textureMutex;
		std::map<std::string, CachedTexture> s_textureCache;

		// Where loading time goes (MeshComponent3D_Bgfx::take_load_stats)
		struct LoadStats
		{
			double total = 0, import = 0, textures = 0, shadow = 0;
			int models = 0, textures_decoded = 0;
			std::vector<std::pair<double, std::string>> slowest;   // the slowest models (ms, file), the most kSlowestKept
		};
		constexpr size_t kSlowestKept = 5;
		LoadStats s_stats;
		std::mutex s_statsMutex;   // models decode on several threads at once (AssetCache)
		struct StatTimer
		{
			double& into;
			std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
			explicit StatTimer(double& target) : into(target) {}
			~StatTimer()
			{
				const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
				std::lock_guard<std::mutex> lock(s_statsMutex);
				into += ms;
			}
		};
		// A model's whole load (its file read, built, its textures), kept among the slowest: the loading's log names them
		struct SlowestTimer
		{
			const std::string& path;
			std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
			explicit SlowestTimer(const std::string& file) : path(file) {}
			~SlowestTimer()
			{
				const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
				std::lock_guard<std::mutex> lock(s_statsMutex);
				auto& list = s_stats.slowest;
				if (list.size() >= kSlowestKept && ms <= list.back().first) return;
				list.emplace_back(ms, path);
				std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
				if (list.size() > kSlowestKept) list.pop_back();
			}
		};

		void count_stat(int& counter)
		{
			std::lock_guard<std::mutex> lock(s_statsMutex);
			++counter;
		}

		bgfx::TextureHandle decode_texture_file(const std::string& path);

		// Decodes an image file (PNG, DDS, KTX, ...) into a texture, or gives the one already loaded from that file.
		// Returns an invalid handle on failure. release_texture() gives it back.
		bgfx::TextureHandle load_texture_file(const std::string& path)
		{
			std::lock_guard<std::mutex> lock(s_textureMutex);
			auto found = s_textureCache.find(path);
			if (found != s_textureCache.end())
			{
				++found->second.users;
				return found->second.handle;
			}
			const bgfx::TextureHandle handle = decode_texture_file(path);
			if (bgfx::isValid(handle))
			{
				s_textureCache[path] = { handle, 1 };
			}
			return handle;
		}

		// An image file decoded for models being loaded in the background: the first model that names it decodes it, the ones
		// that name it meanwhile wait for that and share it; the first upload makes the texture and caches it
		struct SharedImage
		{
			bimg::ImageContainer* image = nullptr;
			~SharedImage() { if (image) bimg::imageFree(image); }
		};
		std::mutex s_decodingMutex;
		std::map<std::string, std::shared_future<std::shared_ptr<SharedImage>>> s_decoding;

		std::shared_ptr<SharedImage> decode_shared(const std::string& path)
		{
			std::promise<std::shared_ptr<SharedImage>> promise;
			std::shared_future<std::shared_ptr<SharedImage>> future;
			bool mine = false;
			{
				std::lock_guard<std::mutex> lock(s_decodingMutex);
				auto found = s_decoding.find(path);
				if (found != s_decoding.end())
				{
					future = found->second;
				}
				else
				{
					future = promise.get_future().share();
					s_decoding[path] = future;
					mine = true;
				}
			}
			if (mine)
			{
				auto shared = std::make_shared<SharedImage>();
				shared->image = parse_image_file(path);
				promise.set_value(shared);
			}
			return future.get();
		}

		bool texture_cached(const std::string& path)
		{
			std::lock_guard<std::mutex> lock(s_textureMutex);
			return s_textureCache.count(path) != 0;
		}

		// The texture of a file for a model being uploaded: the one already loaded, or one from its decoded image (or read
		// now when there is none: the one cached while it decoded is gone)
		bgfx::TextureHandle cache_texture(const std::string& path, const SharedImage* image)
		{
			std::lock_guard<std::mutex> lock(s_textureMutex);
			auto found = s_textureCache.find(path);
			if (found != s_textureCache.end())
			{
				++found->second.users;
				return found->second.handle;
			}
			const bgfx::TextureHandle handle = image && image->image ? create_texture_from(image->image) : decode_texture_file(path);
			if (bgfx::isValid(handle))
			{
				s_textureCache[path] = { handle, 1 };
			}
			// cached now: the next models take it from the cache, not from a decoded image
			std::lock_guard<std::mutex> decoding(s_decodingMutex);
			s_decoding.erase(path);
			return handle;
		}

		// A texture is destroyed when its last user lets it go (one decoded from memory has only one user)
		void release_texture(bgfx::TextureHandle handle)
		{
			std::lock_guard<std::mutex> lock(s_textureMutex);
			for (auto it = s_textureCache.begin(); it != s_textureCache.end(); ++it)
			{
				if (it->second.handle.idx == handle.idx)
				{
					if (--it->second.users <= 0)
					{
						bgfx::destroy(handle);
						s_textureCache.erase(it);
					}
					return;
				}
			}
			bgfx::destroy(handle);
		}

		bgfx::TextureHandle decode_texture_file(const std::string& path)
		{
			// from wherever the resource manager finds it (a folder, a zip, the APK)
			const auto data = ResourceMgr.read_bytes(path);
			if (!data || data->empty())
			{
				return BGFX_INVALID_HANDLE;
			}
			return load_texture_memory(data->data(), data->size());
		}

		// Decodes an image held in memory (a file's bytes, or a texture embedded in a model)
		bgfx::TextureHandle load_texture_memory(const uint8_t* bytes, size_t size)
		{
			bimg::ImageContainer* image = parse_image(bytes, size);
			if (!image) return BGFX_INVALID_HANDLE;
			return create_texture(image);
		}

		// Decodes an image (any thread). imageFree() gives it back; create_texture() does too.
		bimg::ImageContainer* parse_image(const uint8_t* bytes, size_t size)
		{
			static bx::DefaultAllocator allocator;   // the image keeps it until it is freed
			StatTimer timer(s_stats.textures);
			count_stat(s_stats.textures_decoded);
			return bimg::imageParse(&allocator, bytes, static_cast<uint32_t>(size));
		}

		bimg::ImageContainer* parse_image_file(const std::string& path)
		{
			const auto data = ResourceMgr.read_bytes(path);
			if (!data || data->empty()) return nullptr;
			return parse_image(data->data(), data->size());
		}

		// A texture from a decoded image (the graphics thread); the image is freed
		bgfx::TextureHandle create_texture(bimg::ImageContainer* image)
		{
			const bgfx::TextureHandle texture = create_texture_from(image);
			bimg::imageFree(image);
			return texture;
		}

		// ... and one that leaves the image as it is
		bgfx::TextureHandle create_texture_from(const bimg::ImageContainer* image)
		{
			const bgfx::Memory* mem = bgfx::copy(image->m_data, image->m_size);
			// A color map of a few texels (a palette: each face samples one cell of 32x32) is read without filtering: blended,
			// the cells bleed into each other
			const bool palette = image->m_width <= 64 && image->m_height <= 64;
			bgfx::TextureHandle texture = bgfx::createTexture2D(
				static_cast<uint16_t>(image->m_width),
				static_cast<uint16_t>(image->m_height),
				image->m_numMips > 1,
				image->m_numLayers,
				static_cast<bgfx::TextureFormat::Enum>(image->m_format),
				palette ? uint64_t(BGFX_SAMPLER_POINT) : uint64_t(BGFX_TEXTURE_NONE),
				mem);
			return texture;
		}

		// Resolves a texture path from the model. Exporters write absolute or foreign paths, so
		// the file name is also tried next to the model. A packed copy, the same name with .ktx
		// added (compressed, with mips: android/pack_textures.py), wins over the original, which
		// the package may leave out.
		std::string resolve_texture_path(const fs::path& modelDir, const std::string& texturePath)
		{
			// lexically normal: models that share a texture folder (meshes/<model>/../_shared/...) name the same file, and the
			// texture cache is keyed by this path
			for (const fs::path candidate : { (modelDir / fs::path(texturePath).relative_path()).lexically_normal(),
					(modelDir / fs::path(texturePath).filename()).lexically_normal() })
			{
				fs::path packed = candidate;
				packed += ".ktx";
				if (ResourceMgr.exists(packed.generic_string()))
				{
					return packed.generic_string();
				}
				if (ResourceMgr.exists(candidate.generic_string()))
				{
					return candidate.generic_string();
				}
			}
			return std::string();
		}

		// Column-major float matrix (bgfx / bx layout) from an Assimp row-major matrix.
		void write_column_major(const aiMatrix4x4& m, float* out)
		{
			for (int c = 0; c < 4; ++c)
			{
				for (int r = 0; r < 4; ++r)
				{
					out[c * 4 + r] = m[r][c];
				}
			}
		}

		aiMatrix4x4 read_column_major(const float* in)
		{
			aiMatrix4x4 m;
			for (int c = 0; c < 4; ++c)
			{
				for (int r = 0; r < 4; ++r)
				{
					m[r][c] = in[c * 4 + r];
				}
			}
			return m;
		}

		// Linear interpolation between keys. Returns the first or last key outside the key range.
		aiVector3D sample_vector(const aiVectorKey* keys, unsigned int count, double time, const aiVector3D& fallback)
		{
			if (count == 0)
			{
				return fallback;
			}
			if (count == 1 || time <= keys[0].mTime)
			{
				return keys[0].mValue;
			}
			if (time >= keys[count - 1].mTime)
			{
				return keys[count - 1].mValue;
			}

			unsigned int i = 0;
			while (i + 1 < count && time >= keys[i + 1].mTime)
			{
				++i;
			}
			const double span = keys[i + 1].mTime - keys[i].mTime;
			const float f = span > 0.0 ? static_cast<float>((time - keys[i].mTime) / span) : 0.0f;
			const aiVector3D& a = keys[i].mValue;
			const aiVector3D& b = keys[i + 1].mValue;
			return aiVector3D(a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, a.z + (b.z - a.z) * f);
		}

		aiQuaternion sample_rotation(const aiQuatKey* keys, unsigned int count, double time, const aiQuaternion& fallback)
		{
			if (count == 0)
			{
				return fallback;
			}
			if (count == 1 || time <= keys[0].mTime)
			{
				return keys[0].mValue;
			}
			if (time >= keys[count - 1].mTime)
			{
				return keys[count - 1].mValue;
			}

			unsigned int i = 0;
			while (i + 1 < count && time >= keys[i + 1].mTime)
			{
				++i;
			}
			const double span = keys[i + 1].mTime - keys[i].mTime;
			const float f = span > 0.0 ? static_cast<float>((time - keys[i].mTime) / span) : 0.0f;
			aiQuaternion out;
			aiQuaternion::Interpolate(out, keys[i].mValue, keys[i + 1].mValue, f);
			out.Normalize();
			return out;
		}
	}

	struct MeshComponent3D_Bgfx::PendingUpload
	{
		std::vector<Vertex> staticVertices;
		std::vector<SkinnedVertex> skinnedVertices;
		std::vector<uint32_t> indices;
		std::vector<float> shadowVertices;
		std::vector<uint32_t> shadowIndices;
		// A submesh's texture ('slot' 0 color, 1 normal, 2 ORM): its file (cached by it) and the decoded image shared with
		// the other models of that file (none: take the cached one), or an image embedded in the model, its own
		struct Texture
		{
			size_t sub = 0;
			int slot = 0;
			std::string path;
			std::shared_ptr<SharedImage> shared;
			bimg::ImageContainer* image = nullptr;
		};
		std::vector<Texture> textures;

		~PendingUpload()
		{
			for (auto& texture : textures)
			{
				if (texture.image) bimg::imageFree(texture.image);
			}
		}
	};

	bgfx::VertexLayout MeshComponent3D_Bgfx::Vertex::ms_layout;
	bgfx::VertexLayout MeshComponent3D_Bgfx::SkinnedVertex::ms_layout;

	void MeshComponent3D_Bgfx::Vertex::init()
	{
		ms_layout
			.begin()
			.add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
			.add(bgfx::Attrib::Normal, 3, bgfx::AttribType::Float)
			.add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
			.add(bgfx::Attrib::Tangent, 3, bgfx::AttribType::Float)
			.add(bgfx::Attrib::TexCoord1, 2, bgfx::AttribType::Float)
			.end();
	}

	// The solid materials of a static model as one mesh for the sun's shadow map: positions only, welded (texture seams
	// do not split it) and simplified, since the map is coarser than the screen. One draw instead of one per material.
	void MeshComponent3D_Bgfx::build_shadow_mesh(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices, const std::string& path)
	{
		StatTimer timer(s_stats.shadow);
		std::vector<uint32_t> solid;
		// At High (whole casters) a model's one thinnable submesh of leaf cards goes last and whole, in its shuffled order, so the
		// map can take a share of them as the screen does (set_foliage_lod); the rest is simplified as before
		const SubMesh* cards = nullptr;
		if (s_fullShadows)
		{
			// (a split tree: its crown; else the one thinnable submesh)
			int thinnable = 0;
			const SubMesh* crown = nullptr;
			for (const auto& sub : m_subMeshes)
			{
				if (sub.thinCounts.empty()) continue;
				++thinnable;
				cards = &sub;
				if (sub.sharesFrom >= 0) crown = &sub;
			}
			if (crown) cards = crown;
			else if (thinnable != 1) cards = nullptr;
		}
		for (const auto& sub : m_subMeshes)
		{
			if (&sub != cards && (sub.blend == MaterialBlend::Opaque || sub.blend == MaterialBlend::AlphaTest))
			{
				solid.insert(solid.end(), indices.begin() + sub.indexStart, indices.begin() + sub.indexStart + sub.indexCount);
			}
		}
		const size_t restCount = solid.size();
		if (cards) solid.insert(solid.end(), indices.begin() + cards->indexStart, indices.begin() + cards->indexStart + cards->indexCount);
		if (solid.empty())
		{
			return;
		}
		std::vector<float> positions(vertices.size() * 3);
		for (size_t i = 0; i < vertices.size(); ++i)
		{
			positions[i * 3 + 0] = vertices[i].x;
			positions[i * 3 + 1] = vertices[i].y;
			positions[i * 3 + 2] = vertices[i].z;
		}
		std::vector<uint32_t> remap(vertices.size());
		const size_t unique = meshopt_generateVertexRemap(remap.data(), solid.data(), solid.size(), positions.data(), vertices.size(), sizeof(float) * 3);
		std::vector<float> welded(unique * 3);
		meshopt_remapVertexBuffer(welded.data(), positions.data(), vertices.size(), sizeof(float) * 3, remap.data());
		meshopt_remapIndexBuffer(solid.data(), solid.data(), solid.size(), remap.data());

		// Models with few triangles keep them all; bigger ones go down to a quarter, with at most 1% of their size of error
		const size_t sourceTriangles = solid.size() / 3;
		std::vector<uint32_t> cardPart;
		if (cards)
		{
			cardPart.assign(solid.begin() + restCount, solid.end());
			solid.resize(restCount);
		}
		if (sourceTriangles > 2000 && solid.size() >= 3)
		{
			std::vector<uint32_t> simplified(solid.size());
			const size_t count = meshopt_simplify(simplified.data(), solid.data(), solid.size(), welded.data(), unique, sizeof(float) * 3,
				solid.size() / 4, 0.01f, 0, nullptr);
			if (count >= 3)
			{
				simplified.resize(count);
				solid.swap(simplified);
			}
			// Loose cards (a tree's leaves) share no edges to collapse and stay nearly whole: below High those are clustered
			// instead, a blob of the crown is enough for the map
			const size_t target = sourceTriangles * 3 / 4;
			if (!s_fullShadows && solid.size() > target * 3 / 2)
			{
				std::vector<uint32_t> sloppy(solid.size());
				const size_t sloppyCount = meshopt_simplifySloppy(sloppy.data(), solid.data(), solid.size(), welded.data(), unique,
					sizeof(float) * 3, nullptr, target, 0.08f, nullptr);
				if (sloppyCount >= 3)
				{
					sloppy.resize(sloppyCount);
					solid.swap(sloppy);
				}
			}
		}
		if (cards)
		{
			m_shadowCardStart = static_cast<uint32_t>(solid.size());
			m_shadowCardThin = cards->thinCounts;
			solid.insert(solid.end(), cardPart.begin(), cardPart.end());
		}
		std::vector<float> compact(unique * 3);
		const size_t used = meshopt_optimizeVertexFetch(compact.data(), solid.data(), solid.size(), welded.data(), unique, sizeof(float) * 3);
		compact.resize(used * 3);

		m_shadowIndexCount = static_cast<uint32_t>(solid.size());
		if (sourceTriangles > 2000)
		{
			LOG_INFO("[MeshComponent3D_Bgfx] '%s' casts shadows with %zu of its %zu triangles", path.c_str(), solid.size() / 3, sourceTriangles);
		}
		if (m_pending)
		{
			m_pending->shadowVertices = std::move(compact);
			m_pending->shadowIndices = std::move(solid);
			return;
		}
		if (s_positionLayout.getStride() == 0)
		{
			s_positionLayout.begin().add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float).end();
		}
		m_shadowVertexBuffer = bgfx::createVertexBuffer(bgfx::copy(compact.data(), static_cast<uint32_t>(compact.size() * sizeof(float))), s_positionLayout);
		m_shadowIndexBuffer = bgfx::createIndexBuffer(bgfx::copy(solid.data(), static_cast<uint32_t>(solid.size() * sizeof(uint32_t))), BGFX_BUFFER_INDEX32);
	}

	// A skinned model's shadow: its solid triangles simplified over its own vertices (welded by position first, so texture
	// seams do not stop the simplification), skinned by the same palette. The characters cast a map coarser than they are
	// drawn: a town's crowd went into the sun's map with every triangle (a phone skinned them all twice a frame)
	void MeshComponent3D_Bgfx::build_skinned_shadow(const std::vector<SkinnedVertex>& vertices, const std::vector<uint32_t>& indices, const std::string& path)
	{
		StatTimer timer(s_stats.shadow);
		std::vector<uint32_t> solid;
		for (const auto& sub : m_subMeshes)
		{
			if (sub.blend == MaterialBlend::Opaque || sub.blend == MaterialBlend::AlphaTest)
			{
				solid.insert(solid.end(), indices.begin() + sub.indexStart, indices.begin() + sub.indexStart + sub.indexCount);
			}
		}
		const size_t sourceTriangles = solid.size() / 3;
		if (sourceTriangles <= 2000 || vertices.empty())
		{
			return;   // drawn whole, by its materials
		}
		std::vector<uint32_t> welded(solid.size());
		meshopt_generateShadowIndexBuffer(welded.data(), solid.data(), solid.size(), &vertices[0].x, vertices.size(), sizeof(float) * 3,
			sizeof(SkinnedVertex));
		std::vector<uint32_t> simplified(welded.size());
		const size_t count = meshopt_simplify(simplified.data(), welded.data(), welded.size(), &vertices[0].x, vertices.size(),
			sizeof(SkinnedVertex), welded.size() / 4, 0.01f, 0, nullptr);
		if (count < 3)
		{
			return;
		}
		simplified.resize(count);
		// A character is many loose pieces (clothes over the body, their borders): too few shared edges to collapse. Those
		// are clustered instead, down to a quarter: the map sees a silhouette some texels wide
		const size_t target = sourceTriangles / 4;
		if (simplified.size() / 3 > target * 3 / 2)
		{
			std::vector<uint32_t> sloppy(simplified.size());
			const size_t sloppyCount = meshopt_simplifySloppy(sloppy.data(), simplified.data(), simplified.size(), &vertices[0].x,
				vertices.size(), sizeof(SkinnedVertex), nullptr, target * 3, 0.02f, nullptr);
			if (sloppyCount >= 3)
			{
				sloppy.resize(sloppyCount);
				simplified.swap(sloppy);
			}
		}
		m_shadowIndexCount = static_cast<uint32_t>(simplified.size());
		LOG_INFO("[MeshComponent3D_Bgfx] '%s' casts shadows with %zu of its %zu triangles", path.c_str(), simplified.size() / 3, sourceTriangles);
		if (m_pending)
		{
			m_pending->shadowIndices = std::move(simplified);
			return;
		}
		m_shadowIndexBuffer = bgfx::createIndexBuffer(bgfx::copy(simplified.data(), static_cast<uint32_t>(simplified.size() * sizeof(uint32_t))), BGFX_BUFFER_INDEX32);
	}

	void MeshComponent3D_Bgfx::SkinnedVertex::init()
	{
		ms_layout
			.begin()
			.add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
			.add(bgfx::Attrib::Normal, 3, bgfx::AttribType::Float)
			.add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
			.add(bgfx::Attrib::Tangent, 3, bgfx::AttribType::Float)
			.add(bgfx::Attrib::Indices, 4, bgfx::AttribType::Float)
			.add(bgfx::Attrib::Weight, 4, bgfx::AttribType::Float)
			.end();
	}

	void MeshComponent3D_Bgfx::acquire_graphics_resources() { acquire_shared_handles(); }
	void MeshComponent3D_Bgfx::release_graphics_resources() { release_shared_handles(); }

	MeshComponent3D_Bgfx::MeshComponent3D_Bgfx(BgfxGraphicsSystem* graphicsSystem) : MeshComponent3D_Bgfx(Detached{})
	{
		m_graphics_system = graphicsSystem;
		m_attached = true;
		acquire_shared_handles();
		if (m_graphics_system)
		{
			m_graphics_system->register_mesh3d(this);
		}
	}

	// Without the graphics system: no shared handle, not drawn (decode)
	MeshComponent3D_Bgfx::MeshComponent3D_Bgfx(Detached) :
		m_graphics_system(nullptr),
		m_vertexBuffer(BGFX_INVALID_HANDLE),
		m_indexBuffer(BGFX_INVALID_HANDLE),
		m_loaded(false),
		m_skinned(false),
		m_boundsMin{ 0.0f, 0.0f, 0.0f },
		m_boundsMax{ 0.0f, 0.0f, 0.0f },
		m_scene(nullptr),
		m_ticksPerSecond(1.0),
		m_timelineEndTicks(0.0),
		m_currentAnimation(-1),
		m_animationLoop(true),
		m_animationElapsedTicks(0.0),
		m_position{ 0.0f, 0.0f, 0.0f },
		m_rotation{ 0.0f, 0.0f, 0.0f },
		m_scale(1.0f),
		m_transform{ 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f }
	{
		// once, also when models decode on several threads
		static const bool layoutInitialized = []()
		{
			Vertex::init();
			SkinnedVertex::init();
			return true;
		}();
		(void)layoutInitialized;
		m_attached = false;
	}

	// A model freed from another thread than the graphics one waits for the graphics thread to release it, which runs other
	// threads' work once a frame: freeing many one by one costs a frame each (a level's leftovers took 2 s to go on a phone).
	// Those waits are added up and told in the log, at most once every few seconds, with the way out: free them together
	// inside one execute_block (on the graphics thread nothing waits).
	void MeshComponent3D_Bgfx::tell_waited_release(double ms)
	{
		static std::mutex mutex;
		static int count = 0;
		static double total = 0.0;
		static auto windowFrom = std::chrono::steady_clock::now();
		static auto toldAt = std::chrono::steady_clock::time_point();
		std::lock_guard<std::mutex> lock(mutex);
		const auto now = std::chrono::steady_clock::now();
		if (now - windowFrom > std::chrono::seconds(2)) { count = 0; total = 0.0; windowFrom = now; }
		++count;
		total += ms;
		if (count >= 8 && total >= 100.0 && now - toldAt > std::chrono::seconds(5))
		{
			LOG_WARNING("[MeshComponent3D_Bgfx] %d models freed one by one from another thread waited %.0f ms for the graphics thread "
				"(about a frame each): free them together inside one execute_block", count, total);
			toldAt = now;
		}
	}

	MeshComponent3D_Bgfx::~MeshComponent3D_Bgfx()
	{
		auto releaseResources = [this]()
		{
			if (m_graphics_system)
			{
				m_graphics_system->unregister_mesh3d(this);
			}
			release_resources();
			if (m_attached) release_shared_handles();
		};

		if (m_graphics_system)
		{
			auto state = m_graphics_system->get_state();
			if (state == SystemState::Running || state == SystemState::Paused)
			{
				const auto waitFrom = std::chrono::steady_clock::now();
				auto task = m_graphics_system->execute_block(releaseResources);
				if (task)
				{
					task->wait();
				}
				tell_waited_release(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - waitFrom).count());
				return;
			}
		}

		releaseResources();
	}

	void MeshComponent3D_Bgfx::share_from(const MeshComponent3D_Bgfx& source)
	{
		release_resources();
		m_ownsResources = false;
		m_vertexBuffer = source.m_vertexBuffer;
		m_indexBuffer = source.m_indexBuffer;
		m_shadowVertexBuffer = source.m_shadowVertexBuffer;
		m_shadowIndexBuffer = source.m_shadowIndexBuffer;
		m_shadowIndexCount = source.m_shadowIndexCount;
		m_shadowCardStart = source.m_shadowCardStart;
		m_shadowCardThin = source.m_shadowCardThin;
		m_geometry = source.m_geometry;
		m_shape = source.m_shape;
		m_pick = source.m_pick;
		m_nodeParts = source.m_nodeParts;
		m_spins.clear();
		m_subMeshes = source.m_subMeshes;
		for (auto& sub : m_subMeshes)
		{
			sub.ownsTexture = false;
			sub.ownsExtraTextures = false;
			sub.ownsMix = false;
		}
		m_pbr = source.m_pbr;
		std::copy(source.m_boundsMin, source.m_boundsMin + 3, m_boundsMin);
		std::copy(source.m_boundsMax, source.m_boundsMax + 3, m_boundsMax);
		m_skinned = source.m_skinned;
		m_loaded = source.m_loaded;
		m_hasTransparent = source.m_hasTransparent;
		if (m_skinned)
		{
			// The skeleton and the clips are read from the source's scene (animating only reads it); the pose is this one's
			m_scene = source.m_scene;
			m_palette = source.m_palette;
			m_nodesByName = source.m_nodesByName;
			m_channelsByNode = source.m_channelsByNode;
			m_clipChannels = source.m_clipChannels;
			m_borrowed = source.m_borrowed;   // (the channels those maps point at)
			m_activeChannels = nullptr;
			m_ticksPerSecond = source.m_ticksPerSecond;
			m_timelineEndTicks = source.m_timelineEndTicks;
			m_animations = source.m_animations;
			m_motionRoot = source.m_motionRoot;
			update(0.0f); // bind pose, so the palette exists before the first frame
		}
	}

	void MeshComponent3D_Bgfx::release_resources()
	{
		{
			std::lock_guard<std::mutex> lock(m_watchedMutex);
			m_watched.clear(); // their nodes belong to the scene that goes away
		}
		if (bgfx::isValid(m_paintMask))
		{
			release_texture(m_paintMask);
			m_paintMask = BGFX_INVALID_HANDLE;
		}
		for (auto& sub : m_subMeshes)
		{
			if (m_ownsResources && sub.ownsTexture && bgfx::isValid(sub.texture))
			{
				release_texture(sub.texture);
			}
			if (m_ownsResources && sub.ownsExtraTextures)
			{
				if (bgfx::isValid(sub.normalTexture)) release_texture(sub.normalTexture);
				if (bgfx::isValid(sub.ormTexture)) release_texture(sub.ormTexture);
			}
			if (m_ownsResources && sub.ownsMix)
			{
				for (auto texture : sub.mixTexture)
				{
					if (bgfx::isValid(texture)) release_texture(texture);
				}
			}
		}
		m_subMeshes.clear();
		m_geometry.reset();
		m_nodeParts.reset();
		m_spins.clear();
		m_shape = ModelShape();
		m_pbr = false;
		m_hasTransparent = false;

		if (m_ownsResources)
		{
			if (bgfx::isValid(m_vertexBuffer)) bgfx::destroy(m_vertexBuffer);
			if (bgfx::isValid(m_indexBuffer)) bgfx::destroy(m_indexBuffer);
			if (bgfx::isValid(m_shadowVertexBuffer)) bgfx::destroy(m_shadowVertexBuffer);
			if (bgfx::isValid(m_shadowIndexBuffer)) bgfx::destroy(m_shadowIndexBuffer);
		}
		m_ownsResources = true;
		m_vertexBuffer = BGFX_INVALID_HANDLE;
		m_indexBuffer = BGFX_INVALID_HANDLE;
		m_shadowVertexBuffer = BGFX_INVALID_HANDLE;
		m_shadowIndexBuffer = BGFX_INVALID_HANDLE;
		m_shadowIndexCount = 0;
		m_shadowCardStart = 0;
		m_shadowCardThin.clear();

		m_palette.clear();
		m_nodesByName.clear();
		m_nodeGlobal.clear();
		m_paletteMatrices.clear();
		m_channelsByNode.clear();
		m_clipChannels.clear();
		m_activeChannels = nullptr;
		m_borrowed.clear();
		m_animations.clear();
		m_scene = nullptr;
		m_importer.reset();
		m_ownedScene.reset();
		m_motionRoot = nullptr;
		m_currentAnimation = -1;
		m_skinned = false;
		m_loaded = false;
	}

	std::string MeshComponent3D_Bgfx::take_load_stats()
	{
		std::lock_guard<std::mutex> lock(s_statsMutex);
		char text[256];
		std::snprintf(text, sizeof(text), "%d models in %.0f ms: import %.0f, %d textures %.0f, shadow casters %.0f", s_stats.models,
			s_stats.total, s_stats.import, s_stats.textures_decoded, s_stats.textures, s_stats.shadow);
		std::string out = text;
		// the slowest, by file name: what to look at when a loading is slow (a phone's)
		for (size_t i = 0; i < s_stats.slowest.size(); ++i)
		{
			std::snprintf(text, sizeof(text), "%s%s %.0f", i == 0 ? "; slowest: " : ", ",
				fs::path(s_stats.slowest[i].second).filename().string().c_str(), s_stats.slowest[i].first);
			out += text;
		}
		s_stats = LoadStats();
		return out;
	}

	bool MeshComponent3D_Bgfx::load_model(const std::string& path)
	{
		return load_model(path, false);
	}

	std::unique_ptr<MeshComponent3D_Bgfx> MeshComponent3D_Bgfx::decode(const std::string& path)
	{
		std::unique_ptr<MeshComponent3D_Bgfx> model(new MeshComponent3D_Bgfx(Detached{}));
		return model->load_model(path, true) ? std::move(model) : nullptr;
	}

	bgfx::TextureHandle MeshComponent3D_Bgfx::request_texture(size_t sub, int slot, const std::string& path, const uint8_t* bytes, size_t size, bool& ok)
	{
		if (!m_pending)
		{
			const bgfx::TextureHandle handle = path.empty() ? load_texture_memory(bytes, size) : load_texture_file(path);
			ok = bgfx::isValid(handle);
			return handle;
		}
		PendingUpload::Texture request;
		request.sub = sub;
		request.slot = slot;
		request.path = path;
		if (path.empty())
		{
			request.image = parse_image(bytes, size);
			if (!request.image)
			{
				ok = false;
				return BGFX_INVALID_HANDLE;
			}
		}
		else if (!texture_cached(path))
		{
			request.shared = decode_shared(path);
			if (!request.shared || !request.shared->image)
			{
				ok = false;
				return BGFX_INVALID_HANDLE;
			}
		}
		m_pending->textures.push_back(request);
		ok = true;
		return BGFX_INVALID_HANDLE;   // made by upload()
	}

	bool MeshComponent3D_Bgfx::upload()
	{
		if (!m_pending)
		{
			return m_loaded;
		}
		if (!m_attached)
		{
			acquire_shared_handles();
			m_attached = true;
		}
		PendingUpload& pending = *m_pending;
		for (auto& request : pending.textures)
		{
			bgfx::TextureHandle handle = BGFX_INVALID_HANDLE;
			if (request.path.empty())
			{
				handle = create_texture(request.image);
				request.image = nullptr;   // freed with its texture made
			}
			else
			{
				handle = cache_texture(request.path, request.shared.get());
			}
			SubMesh& sub = m_subMeshes[request.sub];
			(request.slot == 0 ? sub.texture : request.slot == 1 ? sub.normalTexture : request.slot == 2 ? sub.ormTexture
				: sub.mixTexture[request.slot - 8]) = handle;
		}
		for (auto& sub : m_subMeshes)
		{
			if (!sub.ownsTexture || !bgfx::isValid(sub.texture))
			{
				sub.texture = s_whiteTexture;
				sub.ownsTexture = false;
			}
		}
		// a crown split off at load draws with its parent's textures
		for (auto& sub : m_subMeshes)
		{
			if (sub.sharesFrom < 0 || size_t(sub.sharesFrom) >= m_subMeshes.size()) continue;
			const SubMesh& from = m_subMeshes[size_t(sub.sharesFrom)];
			sub.texture = from.texture;
			sub.normalTexture = from.normalTexture;
			sub.ormTexture = from.ormTexture;
			std::copy(from.pbr, from.pbr + 4, sub.pbr);
			sub.mixTexture[0] = from.mixTexture[0];
			sub.mixTexture[1] = from.mixTexture[1];
		}
		if (m_skinned)
		{
			m_vertexBuffer = bgfx::createVertexBuffer(
				bgfx::copy(pending.skinnedVertices.data(), static_cast<uint32_t>(pending.skinnedVertices.size() * sizeof(SkinnedVertex))),
				SkinnedVertex::ms_layout);
		}
		else
		{
			m_vertexBuffer = bgfx::createVertexBuffer(
				bgfx::copy(pending.staticVertices.data(), static_cast<uint32_t>(pending.staticVertices.size() * sizeof(Vertex))),
				Vertex::ms_layout);
		}
		m_indexBuffer = bgfx::createIndexBuffer(
			bgfx::copy(pending.indices.data(), static_cast<uint32_t>(pending.indices.size() * sizeof(uint32_t))),
			BGFX_BUFFER_INDEX32);
		if (!pending.shadowIndices.empty() && pending.shadowVertices.empty())
		{
			// a skinned model's: indices over its own vertices
			m_shadowIndexBuffer = bgfx::createIndexBuffer(bgfx::copy(pending.shadowIndices.data(), static_cast<uint32_t>(pending.shadowIndices.size() * sizeof(uint32_t))), BGFX_BUFFER_INDEX32);
		}
		else if (!pending.shadowIndices.empty())
		{
			if (s_positionLayout.getStride() == 0)
			{
				s_positionLayout.begin().add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float).end();
			}
			m_shadowVertexBuffer = bgfx::createVertexBuffer(bgfx::copy(pending.shadowVertices.data(), static_cast<uint32_t>(pending.shadowVertices.size() * sizeof(float))), s_positionLayout);
			m_shadowIndexBuffer = bgfx::createIndexBuffer(bgfx::copy(pending.shadowIndices.data(), static_cast<uint32_t>(pending.shadowIndices.size() * sizeof(uint32_t))), BGFX_BUFFER_INDEX32);
		}
		m_pending.reset();
		m_loaded = bgfx::isValid(m_vertexBuffer) && bgfx::isValid(m_indexBuffer);
		return m_loaded;
	}

	bool MeshComponent3D_Bgfx::load_character(const CharacterRecipe& recipe)
	{
		AssembledCharacter character;
		std::string error;
		if (!assemble_character(recipe, character, error, kMaxPaletteEntries))
		{
			LOG_ERROR("[MeshComponent3D_Bgfx] character not assembled: %s", error.c_str());
			release_resources();
			return false;
		}
		LOG_INFO("[MeshComponent3D_Bgfx] character assembled: %s", character.report.c_str());
		m_assembleInput = std::move(character.scene);
		m_assembleFlipV = character.flipV;
		m_assembleClipsFrom = character.clipsFrom;
		return load_model(character.label, false);
	}

	std::unique_ptr<MeshComponent3D_Bgfx> MeshComponent3D_Bgfx::decode_character(const CharacterRecipe& recipe)
	{
		AssembledCharacter character;
		std::string error;
		if (!assemble_character(recipe, character, error, kMaxPaletteEntries))
		{
			LOG_ERROR("[MeshComponent3D_Bgfx] character not assembled: %s", error.c_str());
			return nullptr;
		}
		LOG_INFO("[MeshComponent3D_Bgfx] character assembled: %s", character.report.c_str());
		std::unique_ptr<MeshComponent3D_Bgfx> model(new MeshComponent3D_Bgfx(Detached{}));
		model->m_assembleInput = std::move(character.scene);
		model->m_assembleFlipV = character.flipV;
		model->m_assembleClipsFrom = character.clipsFrom;
		return model->load_model(character.label, true) ? std::move(model) : nullptr;
	}

	bool MeshComponent3D_Bgfx::load_model(const std::string& path, bool deferGpu)
	{
		// an assembled character (load_character) is loaded from its scene instead of the file 'path' stands for
		std::unique_ptr<aiScene> assembled = std::move(m_assembleInput);
		const std::string clipsFrom = assembled ? std::move(m_assembleClipsFrom) : std::string();
		m_assembleClipsFrom.clear();
		release_resources();
		m_pending = deferGpu ? std::make_unique<PendingUpload>() : nullptr;

		// glTF models come with their V axis up (OpenGL), while their PNG textures are stored top-down: V is
		// flipped for them. The level's Collada models use bottom-up TGA files and keep their V as is.
		std::string extension = fs::path(path).extension().string();
		std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		const bool flipV = assembled ? m_assembleFlipV : extension == ".gltf" || extension == ".glb";

		StatTimer totalTimer(s_stats.total);
		SlowestTimer slowestTimer(path);
		count_stat(s_stats.models);
		if (assembled)
		{
			m_ownedScene = std::move(assembled);
			m_scene = m_ownedScene.get();
		}
		else
		{
			m_importer = std::make_unique<Assimp::Importer>();
			m_importer->SetIOHandler(new ResourceIOSystem());   // the importer owns it
			StatTimer importTimer(s_stats.import);
			m_scene = m_importer->ReadFile(path,
				aiProcess_Triangulate | aiProcess_GenSmoothNormals | aiProcess_JoinIdenticalVertices | aiProcess_LimitBoneWeights
				| aiProcess_CalcTangentSpace);
		}
		if (!m_scene || !m_scene->mRootNode)
		{
			LOG_ERROR("[MeshComponent3D_Bgfx] Unable to load model '%s': %s", path.c_str(), m_importer ? m_importer->GetErrorString() : "no scene");
			release_resources();
			return false;
		}

		const fs::path modelDir = fs::path(path).parent_path();

		// Node lookup and the root transform inverse used by skinning
		std::function<void(const aiNode*)> indexNodes = [&](const aiNode* node)
		{
			m_nodesByName[node->mName.C_Str()] = node;
			for (unsigned int i = 0; i < node->mNumChildren; ++i)
			{
				indexNodes(node->mChildren[i]);
			}
		};
		indexNodes(m_scene->mRootNode);

		m_skinned = false;
		for (unsigned int mi = 0; mi < m_scene->mNumMeshes; ++mi)
		{
			if (m_scene->mMeshes[mi]->HasBones())
			{
				m_skinned = true;
				break;
			}
		}

		// Palette layout: one entry per bone (in first-seen order), then one per unskinned mesh node
		std::unordered_map<std::string, uint32_t> boneIndex;
		if (m_skinned)
		{
			for (unsigned int mi = 0; mi < m_scene->mNumMeshes; ++mi)
			{
				const aiMesh* mesh = m_scene->mMeshes[mi];
				for (unsigned int bi = 0; bi < mesh->mNumBones; ++bi)
				{
					const aiBone* bone = mesh->mBones[bi];
					const std::string name = bone->mName.C_Str();
					if (boneIndex.count(name))
					{
						continue;
					}
					auto nodeIt = m_nodesByName.find(name);
					boneIndex[name] = static_cast<uint32_t>(m_palette.size());
					m_palette.push_back({ nodeIt != m_nodesByName.end() ? nodeIt->second : nullptr, bone->mOffsetMatrix });
				}
			}
		}

		std::vector<Vertex> staticVertices;
		std::vector<SkinnedVertex> skinnedVertices;
		uint32_t vertexCount = 0;
		// Indices grouped by material, so every material becomes one submesh.
		std::vector<std::vector<uint32_t>> indicesByMaterial(m_scene->mNumMaterials);
		// A static model's meshes as placed (their material and where in its bucket) and its nodes over them (spin_node)
		struct MeshRun { unsigned material; uint32_t offset, count; };
		std::vector<MeshRun> meshRuns;
		auto parts = std::make_shared<NodeParts>();

		// Walks the node hierarchy. Static meshes get their node transform baked into the vertices;
		// skinned models keep bind-pose vertices and the palette moves them.
		std::function<void(const aiNode*, const aiMatrix4x4&)> collect = [&](const aiNode* node, const aiMatrix4x4& parent)
		{
			const aiMatrix4x4 global = parent * node->mTransformation;
			const aiMatrix3x3 normalMatrix(global);
			const bool mirrored = global.Determinant() < 0.0f;
			// a named node of a static model: its runs are the ones its meshes and children add now
			size_t partIndex = SIZE_MAX;
			if (!m_skinned && node->mName.length > 0 && !parts->byName.count(node->mName.C_Str()))
			{
				partIndex = parts->parts.size();
				parts->byName.emplace(node->mName.C_Str(), partIndex);
				NodePart part;
				part.name = node->mName.C_Str();
				part.first = static_cast<uint32_t>(meshRuns.size());
				for (int c = 0; c < 3; ++c)
				{
					aiVector3D axis(normalMatrix[0][c], normalMatrix[1][c], normalMatrix[2][c]);
					if (axis.Length() > 1e-8f) axis.Normalize();
					part.basis[c * 3 + 0] = axis.x; part.basis[c * 3 + 1] = axis.y; part.basis[c * 3 + 2] = axis.z;
				}
				parts->parts.push_back(std::move(part));
			}

			for (unsigned int mi = 0; mi < node->mNumMeshes; ++mi)
			{
				const aiMesh* mesh = m_scene->mMeshes[node->mMeshes[mi]];
				const uint32_t base = vertexCount;

				if (!m_skinned)
				{
					for (unsigned int vi = 0; vi < mesh->mNumVertices; ++vi)
					{
						const aiVector3D pos = global * mesh->mVertices[vi];
						aiVector3D normal = mesh->HasNormals() ? normalMatrix * mesh->mNormals[vi] : aiVector3D(0.0f, 0.0f, 1.0f);
						normal.Normalize();
						const aiVector3D uv = mesh->HasTextureCoords(0) ? mesh->mTextureCoords[0][vi] : aiVector3D(0.0f, 0.0f, 0.0f);

						Vertex v;
						v.x = pos.x; v.y = pos.y; v.z = pos.z;
						v.nx = normal.x; v.ny = normal.y; v.nz = normal.z;
						v.u = uv.x; v.v = flipV ? 1.0f - uv.y : uv.y;
						aiVector3D tangent = mesh->HasTangentsAndBitangents() ? normalMatrix * mesh->mTangents[vi] : aiVector3D(1.0f, 0.0f, 0.0f);
						tangent.Normalize();
						v.tx = tangent.x; v.ty = tangent.y; v.tz = tangent.z;
						const aiVector3D uv1 = mesh->HasTextureCoords(1) ? mesh->mTextureCoords[1][vi] : aiVector3D(0.0f, flipV ? 1.0f : 0.0f, 0.0f);
						v.u1 = uv1.x; v.v1 = flipV ? 1.0f - uv1.y : uv1.y;
						staticVertices.push_back(v);
					}
				}
				else
				{
					// Per-vertex influences: up to four (bone, weight) pairs
					std::vector<std::array<std::pair<uint32_t, float>, 4>> influences(mesh->mNumVertices);
					for (auto& vi : influences)
					{
						vi.fill({ 0u, 0.0f });
					}

					if (mesh->HasBones())
					{
						for (unsigned int bi = 0; bi < mesh->mNumBones; ++bi)
						{
							const aiBone* bone = mesh->mBones[bi];
							const uint32_t paletteIndex = boneIndex[bone->mName.C_Str()];
							for (unsigned int wi = 0; wi < bone->mNumWeights; ++wi)
							{
								const aiVertexWeight& w = bone->mWeights[wi];
								auto& slots = influences[w.mVertexId];
								// Use the free slot, or replace the weakest one
								auto weakest = std::min_element(slots.begin(), slots.end(),
									[](const std::pair<uint32_t, float>& a, const std::pair<uint32_t, float>& b) { return a.second < b.second; });
								if (w.mWeight > weakest->second)
								{
									*weakest = { paletteIndex, w.mWeight };
								}
							}
						}
					}
					else
					{
						// Unskinned mesh inside a skinned model: follows its node through a palette entry of its own
						const uint32_t nodeEntry = static_cast<uint32_t>(m_palette.size());
						m_palette.push_back({ node, aiMatrix4x4() });
						for (auto& slots : influences)
						{
							slots[0] = { nodeEntry, 1.0f };
						}
					}

					for (unsigned int vi = 0; vi < mesh->mNumVertices; ++vi)
					{
						auto& slots = influences[vi];
						float total = 0.0f;
						for (const auto& s : slots) total += s.second;
						if (total <= 0.0f)
						{
							slots[0] = { 0u, 1.0f };
							total = 1.0f;
						}

						const aiVector3D pos = mesh->mVertices[vi];
						aiVector3D normal = mesh->HasNormals() ? mesh->mNormals[vi] : aiVector3D(0.0f, 0.0f, 1.0f);
						normal.Normalize();
						const aiVector3D uv = mesh->HasTextureCoords(0) ? mesh->mTextureCoords[0][vi] : aiVector3D(0.0f, 0.0f, 0.0f);

						aiVector3D tangent = mesh->HasTangentsAndBitangents() ? mesh->mTangents[vi] : aiVector3D(1.0f, 0.0f, 0.0f);
						tangent.Normalize();

						SkinnedVertex v;
						v.x = pos.x; v.y = pos.y; v.z = pos.z;
						v.nx = normal.x; v.ny = normal.y; v.nz = normal.z;
						v.u = uv.x; v.v = flipV ? 1.0f - uv.y : uv.y;
						v.tx = tangent.x; v.ty = tangent.y; v.tz = tangent.z;
						for (int s = 0; s < 4; ++s)
						{
							v.boneIndex[s] = static_cast<float>(slots[s].first);
							v.boneWeight[s] = slots[s].second / total;
						}
						skinnedVertices.push_back(v);
					}
				}
				vertexCount += mesh->mNumVertices;

				auto& bucket = indicesByMaterial[mesh->mMaterialIndex];
				const uint32_t runStart = static_cast<uint32_t>(bucket.size());
				for (unsigned int fi = 0; fi < mesh->mNumFaces; ++fi)
				{
					const aiFace& face = mesh->mFaces[fi];
					if (face.mNumIndices != 3)
					{
						continue;
					}
					// A mirrored transform flips the winding, so swap two indices to keep faces front-facing.
					// Skinned vertices are not transformed here, so their winding is kept as exported.
					const bool flip = !m_skinned && mirrored;
					bucket.push_back(base + face.mIndices[0]);
					bucket.push_back(base + face.mIndices[flip ? 2 : 1]);
					bucket.push_back(base + face.mIndices[flip ? 1 : 2]);
				}
				if (!m_skinned) meshRuns.push_back({ mesh->mMaterialIndex, runStart, static_cast<uint32_t>(bucket.size()) - runStart });
			}

			for (unsigned int ci = 0; ci < node->mNumChildren; ++ci)
			{
				collect(node->mChildren[ci], global);
			}
			if (partIndex != SIZE_MAX) parts->parts[partIndex].end = static_cast<uint32_t>(meshRuns.size());
		};
		collect(m_scene->mRootNode, aiMatrix4x4());

		if (m_palette.size() > kMaxPaletteEntries)
		{
			LOG_ERROR("[MeshComponent3D_Bgfx] Model '%s' has %zu bones, more than the %zu supported", path.c_str(), m_palette.size(), kMaxPaletteEntries);
			release_resources();
			return false;
		}

		std::vector<uint32_t> indices;
		std::vector<std::string> subMaterialNames; // one per submesh, for the material overrides
		for (unsigned int mi = 0; mi < m_scene->mNumMaterials; ++mi)
		{
			const auto& bucket = indicesByMaterial[mi];
			if (bucket.empty())
			{
				continue;
			}
			aiString materialName;
			m_scene->mMaterials[mi]->Get(AI_MATKEY_NAME, materialName);
			subMaterialNames.push_back(materialName.C_Str());

			const size_t subIndex = m_subMeshes.size();
			SubMesh sub{};
			sub.material = mi;
			sub.materialName = materialName.C_Str();
			sub.indexStart = static_cast<uint32_t>(indices.size());
			sub.indexCount = static_cast<uint32_t>(bucket.size());
			sub.texture = s_whiteTexture;
			sub.ownsTexture = false;

			aiString texPath;
			if (m_scene->mMaterials[mi]->GetTexture(aiTextureType_DIFFUSE, 0, &texPath) == AI_SUCCESS)
			{
				// A texture inside the model file (glTF, "*0"): its compressed bytes decode like a file
				const aiTexture* embedded = m_scene->GetEmbeddedTexture(texPath.C_Str());
				const std::string resolved = embedded ? std::string() : resolve_texture_path(modelDir, texPath.C_Str());
				if (embedded)
				{
					bool ok = false;
					bgfx::TextureHandle tex = BGFX_INVALID_HANDLE;
					if (embedded->mHeight == 0) // compressed image (PNG): mWidth is its size in bytes
					{
						tex = request_texture(subIndex, 0, std::string(), reinterpret_cast<const uint8_t*>(embedded->pcData), embedded->mWidth, ok);
					}
					if (ok)
					{
						sub.texture = tex;
						sub.ownsTexture = true;
					}
					else
					{
						LOG_WARNING("[MeshComponent3D_Bgfx] Unable to decode the texture inside '%s', using white", path.c_str());
					}
				}
				else if (!resolved.empty())
				{
					bool ok = false;
					bgfx::TextureHandle tex = request_texture(subIndex, 0, resolved, nullptr, 0, ok);
					if (ok)
					{
						sub.texture = tex;
						sub.ownsTexture = true;
						sub.textureName = fs::path(resolved).stem().string();   // the atlas a paint mask is for (set_paint)
					}
					else
					{
						LOG_WARNING("[MeshComponent3D_Bgfx] Unable to decode texture '%s', using white", resolved.c_str());
					}
				}
				else
				{
					LOG_WARNING("[MeshComponent3D_Bgfx] Texture '%s' not found next to '%s', using white", texPath.C_Str(), path.c_str());
				}
			}

			// glTF: the normal map and the ORM texture (static and skinned models draw with them: vs_pbr, vs_skin_pbr), and
			// how the material blends
			{
				auto load_reference = [&](const aiString& reference, int slot, bool& ok) -> bgfx::TextureHandle
				{
					ok = false;
					if (reference.length == 0) return BGFX_INVALID_HANDLE;
					if (const aiTexture* embedded = m_scene->GetEmbeddedTexture(reference.C_Str()))
					{
						if (embedded->mHeight != 0) return BGFX_INVALID_HANDLE;
						return request_texture(subIndex, slot, std::string(), reinterpret_cast<const uint8_t*>(embedded->pcData), embedded->mWidth, ok);
					}
					const std::string resolved = resolve_texture_path(modelDir, reference.C_Str());
					if (resolved.empty()) return BGFX_INVALID_HANDLE;
						return request_texture(subIndex, slot, resolved, nullptr, 0, ok);
				};
				bool normalOk = false, ormOk = false;
				aiString normalReference;
				m_scene->mMaterials[mi]->GetTexture(aiTextureType_NORMALS, 0, &normalReference);
				sub.normalTexture = load_reference(normalReference, 1, normalOk);
				// glTF's metal and roughness (GltfPbr.h: where assimp keeps them, the red channel, the factors)
				if (flipV)
				{
					const GltfPbr pbr = read_gltf_pbr(*m_scene->mMaterials[mi]);
					// PAKAL_GLTF_ORM=0: the metallic-roughness texture left unread (to measure what its read costs)
					static const bool readOrm = !(std::getenv("PAKAL_GLTF_ORM") && std::strcmp(std::getenv("PAKAL_GLTF_ORM"), "0") == 0);
					if (readOrm) sub.ormTexture = load_reference(aiString(pbr.metallicRoughness), 2, ormOk);
					sub.pbr[0] = ormOk && pbr.redIsOcclusion ? 1.0f : 0.0f;
					sub.pbr[1] = pbr.metallic;
					sub.pbr[2] = pbr.roughness;
				}
				sub.ownsExtraTextures = true;
				if (normalOk) m_pbr = true;
			}
			if (flipV)
			{
				aiString mode;
				if (m_scene->mMaterials[mi]->Get(AI_MATKEY_GLTF_ALPHAMODE, mode) == AI_SUCCESS)
				{
					if (std::string(mode.C_Str()) == "BLEND") sub.blend = MaterialBlend::Alpha;
					else if (std::string(mode.C_Str()) == "MASK") sub.blend = MaterialBlend::AlphaTest;
				}
				int twoSided = 0; // leaves and other cards are seen from both sides
				if (m_scene->mMaterials[mi]->Get(AI_MATKEY_TWOSIDED, twoSided) == AI_SUCCESS && twoSided != 0) sub.doubleSided = true;
			}

			// A glTF material's base color factor: its plain color with no texture, and (as glTF says) a multiplier of its
			// texture with one (a darker sand, a tinted glass)
			if (flipV)
			{
				aiColor4D color;
				if (m_scene->mMaterials[mi]->Get(AI_MATKEY_BASE_COLOR, color) == AI_SUCCESS
					|| m_scene->mMaterials[mi]->Get(AI_MATKEY_COLOR_DIFFUSE, color) == AI_SUCCESS)
				{
					sub.tint[0] = color.r;
					sub.tint[1] = color.g;
					sub.tint[2] = color.b;
				}
			}

			indices.insert(indices.end(), bucket.begin(), bucket.end());
			m_subMeshes.push_back(sub);
		}
		load_material_overrides(path, subMaterialNames);
		// The materials that blend decide whether there is a transparent pass (the overrides file may not exist)
		for (const auto& sub : m_subMeshes)
		{
			if (sub.blend == MaterialBlend::Alpha || sub.blend == MaterialBlend::Additive || sub.blend == MaterialBlend::Multiply)
			{
				m_hasTransparent = true;
			}
		}

		if (vertexCount == 0 || indices.empty())
		{
			LOG_ERROR("[MeshComponent3D_Bgfx] Model '%s' has no triangles", path.c_str());
			release_resources();
			return false;
		}

		// An alpha-tested submesh of many small pieces (leaf cards): the pieces (triangles joined by shared vertices) put in a
		// random order, and the index counts of its shares kept, for set_foliage_lod to draw a share of them far away. In a
		// static model the pieces wholly above a third of its height (a tree's crown, sharing one material with the trunk)
		// go to a submesh of their own, the one thinned: a model cut away (set_fade_cut) then skips the whole crown
		std::vector<SubMesh> crowns;
		const size_t subCount = m_subMeshes.size();
		for (size_t si = 0; si < subCount; ++si)
		{
			SubMesh& sub = m_subMeshes[si];
			if (sub.blend != MaterialBlend::AlphaTest || sub.indexCount < 3 * 64) continue;
			uint32_t first = sub.indexStart, count = sub.indexCount;
			std::unordered_map<uint32_t, uint32_t> parent;
			std::function<uint32_t(uint32_t)> root = [&](uint32_t v) -> uint32_t
			{
				uint32_t r = v;
				while (parent[r] != r) r = parent[r];
				while (parent[v] != r) { const uint32_t next = parent[v]; parent[v] = r; v = next; }
				return r;
			};
			// (in a static model, vertices at the same place are one: a flat-shaded trunk gives each face vertices of its own,
			// and without this each face would be a piece of its own, thinned as a card)
			std::unordered_map<uint32_t, uint32_t> same;
			if (!m_skinned)
			{
				std::unordered_map<uint64_t, uint32_t> at;
				for (uint32_t i = first; i < first + count; ++i)
				{
					const Vertex& v = staticVertices[indices[i]];
					auto q = [](float f) { return uint64_t(uint32_t(int32_t(std::lround(f * 1000.0f)) & 0x1FFFFF)); };
					const uint64_t key = (q(v.x) << 42) | (q(v.y) << 21) | q(v.z);
					same.emplace(indices[i], at.emplace(key, indices[i]).first->second);
				}
			}
			auto place = [&same](uint32_t v) { const auto it = same.find(v); return it == same.end() ? v : it->second; };
			for (uint32_t i = first; i < first + count; ++i) parent.emplace(place(indices[i]), place(indices[i]));
			for (uint32_t i = first; i + 2 < first + count; i += 3)
			{
				const uint32_t a = root(place(indices[i])), b = root(place(indices[i + 1])), c = root(place(indices[i + 2]));
				parent[b] = a;
				parent[root(c)] = a;
			}
			std::unordered_map<uint32_t, uint32_t> pieceOf;
			std::vector<std::vector<uint32_t>> pieces;
			for (uint32_t i = first; i + 2 < first + count; i += 3)
			{
				const uint32_t r = root(place(indices[i]));
				auto found = pieceOf.find(r);
				if (found == pieceOf.end()) { found = pieceOf.emplace(r, uint32_t(pieces.size())).first; pieces.emplace_back(); }
				auto& piece = pieces[found->second];
				piece.insert(piece.end(), { indices[i], indices[i + 1], indices[i + 2] });
			}
			// The pieces written at 'at' in thinning order: the solid ones first, always drawn (a trunk, a root, a branch: more
			// than a few triangles; leaving out some would leave holes), then the cards shuffled, so the first share of them
			// is an even share of the crown; 'target' keeps how many indices each step of thinning draws
			auto write_thinned = [&indices](std::vector<std::vector<uint32_t>>& list, SubMesh& target, uint32_t from, uint32_t& at)
			{
				const size_t solidEnd = size_t(std::stable_partition(list.begin(), list.end(),
					[](const std::vector<uint32_t>& piece) { return piece.size() > 12; }) - list.begin());
				for (size_t k = 0; k < solidEnd; ++k) { std::copy(list[k].begin(), list[k].end(), indices.begin() + at); at += uint32_t(list[k].size()); }
				const size_t cards = list.size() - solidEnd;
				uint32_t seed = 0x9E3779B9u ^ uint32_t(list.size());
				for (size_t k = cards; k > 1; --k)
				{
					seed = seed * 1664525u + 1013904223u;
					std::swap(list[solidEnd + k - 1], list[solidEnd + (seed >> 8) % k]);
				}
				target.thinCounts.assign(kThinSteps + 1, at - from);   // (at step 0, the solid pieces still)
				size_t done = 0;
				for (int s = 1; s <= kThinSteps; ++s)
				{
					const size_t upTo = (cards * size_t(s) + kThinSteps - 1) / kThinSteps;
					for (; done < upTo; ++done)
					{
						const auto& piece = list[solidEnd + done];
						std::copy(piece.begin(), piece.end(), indices.begin() + at);
						at += uint32_t(piece.size());
					}
					target.thinCounts[size_t(s)] = at - from;
				}
			};
			// a few big pieces (a mesh of joined leaves) cannot be thinned evenly: left as they are
			if (pieces.size() < 32) continue;
			SubMesh* thinned = &sub;
			if (!m_skinned)
			{
				float low = 1.0e30f, high = -1.0e30f;
				std::vector<float> pieceLow(pieces.size(), 1.0e30f);
				for (size_t p = 0; p < pieces.size(); ++p)
				{
					for (uint32_t v : pieces[p])
					{
						const float y = staticVertices[v].y;
						pieceLow[p] = std::min(pieceLow[p], y);
						low = std::min(low, y);
						high = std::max(high, y);
					}
				}
				const float split = low + (high - low) / 3.0f;
				std::vector<std::vector<uint32_t>> below, above;
				for (size_t p = 0; p < pieces.size(); ++p) (pieceLow[p] >= split ? above : below).push_back(std::move(pieces[p]));
				if (!below.empty() && above.size() >= 32)
				{
					// the rest first (its cards thinned too when it has enough of them); the crown after it, a submesh of the same
					// material
					uint32_t at = first;
					if (below.size() >= 32) write_thinned(below, sub, first, at);
					else for (const auto& piece : below) { std::copy(piece.begin(), piece.end(), indices.begin() + at); at += uint32_t(piece.size()); }
					SubMesh crown = sub;
					crown.ownsTexture = crown.ownsExtraTextures = crown.ownsMix = false;
					crown.sharesFrom = int(si);
					crown.indexStart = at;
					crown.indexCount = first + count - at;
					sub.indexCount = at - first;
					crowns.push_back(std::move(crown));
					thinned = &crowns.back();
					first = thinned->indexStart;
					count = thinned->indexCount;
					pieces = std::move(above);
				}
				else
				{
					pieces = std::move(below);
					for (auto& piece : above) pieces.push_back(std::move(piece));
				}
			}
			uint32_t at = first;
			write_thinned(pieces, *thinned, first, at);
		}

		// the crowns split off above (their textures follow their parent's: a deferred load gives them to it by index)
		for (auto& crown : crowns) m_subMeshes.push_back(std::move(crown));

		// Each submesh's box in the model's own space (static models: their vertices are where they are drawn from)
		if (!m_skinned)
		{
			for (auto& sub : m_subMeshes)
			{
				if (sub.indexCount == 0) continue;
				for (int a = 0; a < 3; ++a) { sub.boxMin[a] = 1.0e30f; sub.boxMax[a] = -1.0e30f; }
				for (uint32_t i = sub.indexStart; i < sub.indexStart + sub.indexCount; ++i)
				{
					const Vertex& v = staticVertices[indices[i]];
					const float p[3] = { v.x, v.y, v.z };
					for (int a = 0; a < 3; ++a) { sub.boxMin[a] = std::min(sub.boxMin[a], p[a]); sub.boxMax[a] = std::max(sub.boxMax[a], p[a]); }
				}
				sub.boxed = true;
			}
		}


		// The nodes spin_node can turn: each mesh's run in its material's submesh (the first one of that material: crowns
		// split off later), none in a submesh the foliage pass reordered; each node with meshes under it, and its box's centre
		if (!m_skinned)
		{
			std::vector<int> subOfMaterial(m_scene->mNumMaterials, -1);
			std::vector<bool> reordered(m_subMeshes.size(), false);
			for (size_t si = 0; si < m_subMeshes.size(); ++si)
			{
				const SubMesh& sub = m_subMeshes[si];
				if (sub.sharesFrom < 0 && subOfMaterial[sub.material] < 0) subOfMaterial[sub.material] = int(si);
				if (!sub.thinCounts.empty()) reordered[sub.sharesFrom >= 0 ? size_t(sub.sharesFrom) : si] = true;
			}
			for (const MeshRun& run : meshRuns)
			{
				const int si = subOfMaterial[run.material];
				const bool kept = si >= 0 && !reordered[size_t(si)] && run.count > 0;
				parts->ranges.push_back({ kept ? uint32_t(si) : 0u, kept ? m_subMeshes[size_t(si)].indexStart + run.offset : 0u, kept ? run.count : 0u });
			}
			std::vector<NodePart> kept;
			for (NodePart& part : parts->parts)
			{
				float lo[3] = { 1.0e30f, 1.0e30f, 1.0e30f }, hi[3] = { -1.0e30f, -1.0e30f, -1.0e30f };
				bool any = false;
				for (uint32_t r = part.first; r < part.end; ++r)
				{
					const NodeRange& range = parts->ranges[r];
					for (uint32_t i = range.start; i < range.start + range.count; ++i)
					{
						const Vertex& v = staticVertices[indices[i]];
						const float p[3] = { v.x, v.y, v.z };
						for (int a = 0; a < 3; ++a) { lo[a] = std::min(lo[a], p[a]); hi[a] = std::max(hi[a], p[a]); }
						any = true;
					}
				}
				if (!any) continue;
				for (int a = 0; a < 3; ++a) part.center[a] = 0.5f * (lo[a] + hi[a]);
				kept.push_back(std::move(part));
			}
			parts->parts = std::move(kept);
			parts->byName.clear();
			for (size_t p = 0; p < parts->parts.size(); ++p) parts->byName.emplace(parts->parts[p].name, p);
			if (!parts->parts.empty()) m_nodeParts = std::move(parts);
		}

		// Bounds of the bind pose (before the object transform)
		float minB[3] = { 0.0f, 0.0f, 0.0f };
		float maxB[3] = { 0.0f, 0.0f, 0.0f };
		bool first = true;
		auto extend = [&](float x, float y, float z)
		{
			const float p[3] = { x, y, z };
			for (int i = 0; i < 3; ++i)
			{
				if (first) { minB[i] = maxB[i] = p[i]; }
				else { minB[i] = std::min(minB[i], p[i]); maxB[i] = std::max(maxB[i], p[i]); }
			}
			first = false;
		};
		if (m_skinned)
		{
			for (const auto& v : skinnedVertices) extend(v.x, v.y, v.z);
		}
		else
		{
			for (const auto& v : staticVertices) extend(v.x, v.y, v.z);
		}
		std::copy(minB, minB + 3, m_boundsMin);
		std::copy(maxB, maxB + 3, m_boundsMax);

		if (!m_pending)
		{
			if (m_skinned)
			{
				m_vertexBuffer = bgfx::createVertexBuffer(
					bgfx::copy(skinnedVertices.data(), static_cast<uint32_t>(skinnedVertices.size() * sizeof(SkinnedVertex))),
					SkinnedVertex::ms_layout);
			}
			else
			{
				m_vertexBuffer = bgfx::createVertexBuffer(
					bgfx::copy(staticVertices.data(), static_cast<uint32_t>(staticVertices.size() * sizeof(Vertex))),
					Vertex::ms_layout);
			}
			m_indexBuffer = bgfx::createIndexBuffer(
				bgfx::copy(indices.data(), static_cast<uint32_t>(indices.size() * sizeof(uint32_t))),
				BGFX_BUFFER_INDEX32);
		}
		if (m_skinned)
		{
			build_skinned_shadow(skinnedVertices, indices, path);
		}
		else
		{
			build_shadow_mesh(staticVertices, indices, path);
			m_shape.columns = build_columns(staticVertices, indices);
			if (s_keepPick)
			{
				auto pick = std::make_shared<PickGeometry>();
				pick->positions.reserve(staticVertices.size() * 3);
				for (const auto& v : staticVertices)
				{
					pick->positions.push_back(v.x);
					pick->positions.push_back(v.y);
					pick->positions.push_back(v.z);
				}
				pick->indices = indices;
				m_pick = std::move(pick);
			}
			if (staticVertices.size() <= kKeptGeometry)
			{
				auto kept = std::make_shared<StaticGeometry>();
				kept->vertices = staticVertices;
				kept->indices = indices;
				m_geometry = std::move(kept);
			}
		}

		// One timeline for the whole file: exporters split a motion into several animation
		// entries (one per node, or per property), so every channel is kept under its node name.
		m_ticksPerSecond = 1.0;
		m_timelineEndTicks = 0.0;
		for (unsigned int ai = 0; ai < m_scene->mNumAnimations; ++ai)
		{
			const aiAnimation* anim = m_scene->mAnimations[ai];
			if (ai == 0 && anim->mTicksPerSecond > 0.0)
			{
				m_ticksPerSecond = anim->mTicksPerSecond;
			}
			m_timelineEndTicks = std::max(m_timelineEndTicks, anim->mDuration);
			for (unsigned int ci = 0; ci < anim->mNumChannels; ++ci)
			{
				const aiNodeAnim* channel = anim->mChannels[ci];
				m_channelsByNode[channel->mNodeName.C_Str()].push_back(channel);
			}
		}

		// glTF: every animation is a clip of its own, with its own channels
		if (lower_extension(path) == ".gltf" || lower_extension(path) == ".glb")
		{
			m_clipChannels.assign(m_scene->mNumAnimations, ChannelMap());
			for (unsigned int ai = 0; ai < m_scene->mNumAnimations; ++ai)
			{
				const aiAnimation* anim = m_scene->mAnimations[ai];
				for (unsigned int ci = 0; ci < anim->mNumChannels; ++ci)
				{
					const aiNodeAnim* channel = anim->mChannels[ci];
					m_clipChannels[ai][channel->mNodeName.C_Str()].push_back(channel);
				}
			}
		}

		load_clips(path);
		borrow_clips(path);
		if (!clipsFrom.empty()) borrow_clips_from(clipsFrom, false, {}, path);   // (an assembled character: its skeleton's)

		// Root of the motion: the top-most node (breadth first) whose position really changes.
		// Exporters may sample every channel, so a channel with many keys can still be constant.
		m_motionRoot = nullptr;
		{
			std::vector<const aiNode*> queue{ m_scene->mRootNode };
			for (size_t qi = 0; qi < queue.size() && !m_motionRoot; ++qi)
			{
				const aiNode* node = queue[qi];
				auto channels = m_channelsByNode.find(node->mName.C_Str());
				if (channels != m_channelsByNode.end())
				{
					for (const aiNodeAnim* channel : channels->second)
					{
						for (unsigned int k = 1; k < channel->mNumPositionKeys; ++k)
						{
							const aiVector3D d = channel->mPositionKeys[k].mValue - channel->mPositionKeys[0].mValue;
							if (d.SquareLength() > 1e-6f)
							{
								m_motionRoot = node;
								break;
							}
						}
						if (m_motionRoot) break;
					}
				}
				for (unsigned int ci = 0; ci < node->mNumChildren; ++ci)
				{
					queue.push_back(node->mChildren[ci]);
				}
			}
		}

		// (decoding, the model counts as loaded for the bind pose below; upload() makes it so)
		m_loaded = m_pending ? true : bgfx::isValid(m_vertexBuffer) && bgfx::isValid(m_indexBuffer);
		if (m_skinned)
		{
			update(0.0f); // bind pose, so the palette exists before the first frame

			// Bounds of the skinned bind pose, in the same frame the model is drawn in (the raw
			// vertices can sit in another frame: bind shape matrices, file up axis and unit)
			first = true;
			for (const auto& v : skinnedVertices)
			{
				float out[3] = { 0.0f, 0.0f, 0.0f };
				for (int s = 0; s < 4; ++s)
				{
					const float* m = &m_paletteMatrices[static_cast<size_t>(v.boneIndex[s]) * 16];
					const float w = v.boneWeight[s];
					out[0] += w * (m[0] * v.x + m[4] * v.y + m[8] * v.z + m[12]);
					out[1] += w * (m[1] * v.x + m[5] * v.y + m[9] * v.z + m[13]);
					out[2] += w * (m[2] * v.x + m[6] * v.y + m[10] * v.z + m[14]);
				}
				extend(out[0], out[1], out[2]);
			}
			std::copy(minB, minB + 3, m_boundsMin);
			std::copy(maxB, maxB + 3, m_boundsMax);
		}

		update_shape();
		LOG_INFO("[MeshComponent3D_Bgfx] Loaded '%s': %u vertices, %zu triangles, %zu submeshes, %s, %zu palette entries, %zu animations, bounds (%.2f %.2f %.2f) .. (%.2f %.2f %.2f)",
			path.c_str(), vertexCount, indices.size() / 3, m_subMeshes.size(), m_skinned ? "skinned" : "static",
			m_palette.size(), m_animations.size(),
			minB[0], minB[1], minB[2], maxB[0], maxB[1], maxB[2]);
		if (m_pending)
		{
			m_pending->staticVertices = std::move(staticVertices);
			m_pending->skinnedVertices = std::move(skinnedVertices);
			m_pending->indices = std::move(indices);
			m_loaded = false;   // until upload()
			return true;
		}
		return m_loaded;
	}

	const std::string& MeshComponent3D_Bgfx::get_animation_name(int index) const
	{
		if (index < 0 || index >= static_cast<int>(m_animations.size()))
		{
			return s_emptyName;
		}
		return m_animations[index].name;
	}

	int MeshComponent3D_Bgfx::find_animation(const std::string& name) const
	{
		for (size_t i = 0; i < m_animations.size(); ++i)
		{
			if (m_animations[i].name == name)
			{
				return static_cast<int>(i);
			}
		}
		return -1;
	}

	void MeshComponent3D_Bgfx::play_animation(int index, bool loop, double startSeconds)
	{
		if (index < 0 || index >= static_cast<int>(m_animations.size()))
		{
			LOG_WARNING("[MeshComponent3D_Bgfx] Animation index %d out of range (%zu clips)", index, m_animations.size());
			return;
		}
		m_currentAnimation = index;
		m_animationLoop = loop;
		m_animationElapsedTicks = 0.0;
		m_settledClip = -1;
		const double length = m_animations[index].endTicks - m_animations[index].startTicks;
		if (startSeconds > 0.0 && length > 0.0 && m_ticksPerSecond > 0.0)
		{
			const double ticks = startSeconds * m_ticksPerSecond;
			m_animationElapsedTicks = loop ? std::fmod(ticks, length) : std::min(ticks, length);
		}
		m_activeChannels = m_clipChannels.empty() ? nullptr : &m_clipChannels[static_cast<size_t>(index)];
	}

	void MeshComponent3D_Bgfx::play_overlay(int index, const std::string& fromNode, bool loop, float speed, double startSeconds)
	{
		if (index < 0 || index >= static_cast<int>(m_animations.size()))
		{
			return;
		}
		auto node = m_nodesByName.find(fromNode);
		if (node == m_nodesByName.end())
		{
			LOG_WARNING("[MeshComponent3D_Bgfx] play_overlay: no node '%s'", fromNode.c_str());
			return;
		}
		if (index != m_overlay || m_overlayEnding || !loop)
		{
			m_overlayElapsedTicks = std::max(0.0, startSeconds) * m_ticksPerSecond;
		}
		m_overlay = index;
		m_overlayLoop = loop;
		m_overlayEnding = false;
		m_overlaySpeed = speed;
		m_overlayRoot = node->second;
	}

	void MeshComponent3D_Bgfx::stop_overlay()
	{
		if (m_overlay >= 0)
		{
			m_overlayEnding = true; // fades out
		}
	}

	double MeshComponent3D_Bgfx::get_clip_length_seconds(int index) const
	{
		if (index < 0 || index >= static_cast<int>(m_animations.size()) || m_ticksPerSecond <= 0.0)
		{
			return 0.0;
		}
		return (m_animations[index].endTicks - m_animations[index].startTicks) / m_ticksPerSecond;
	}

	void MeshComponent3D_Bgfx::add_clip_mark(int index, double seconds, const std::string& name)
	{
		if (index < 0 || index >= static_cast<int>(m_animations.size()))
		{
			return;
		}
		auto& marks = m_clipMarks[index];
		marks.push_back({ seconds * m_ticksPerSecond, name });
		std::stable_sort(marks.begin(), marks.end(), [](const AnimationMark& a, const AnimationMark& b) { return a.at < b.at; });
	}

	void MeshComponent3D_Bgfx::update(float dt_seconds, bool pose)
	{
		if (!m_loaded || !m_skinned || hidden())
		{
			return;
		}

		// The overlay clip runs on its own clock and blends in and out over a moment
		if (m_overlay >= 0)
		{
			const AnimationClip& clip = m_animations[m_overlay];
			const double length = clip.endTicks - clip.startTicks;
			m_overlayElapsedTicks += dt_seconds * m_overlaySpeed * m_ticksPerSecond;
			if (!m_overlayLoop && m_overlayElapsedTicks >= length)
			{
				m_overlayEnding = true;
			}
			const double offset = length <= 0.0 ? 0.0
				: (m_overlayLoop ? std::fmod(m_overlayElapsedTicks, length) : std::min(m_overlayElapsedTicks, length));
			m_overlayTimeTicks = clip.startTicks + offset;
			const float blend = std::min(1.0f, dt_seconds / kOverlayBlendSeconds);
			m_overlayWeight = m_overlayEnding ? std::max(0.0f, m_overlayWeight - blend) : std::min(1.0f, m_overlayWeight + blend);
			if (m_overlayEnding && m_overlayWeight <= 0.0f)
			{
				m_overlay = -1;
			}
		}

		bool animated = false;
		bool settled = false;   // a clip played once, at its end
		double timeTicks = 0.0;
		int markedClip = -1;
		std::vector<std::string> passedMarks;
		if (m_currentAnimation >= 0)
		{
			const AnimationClip& clip = m_animations[m_currentAnimation];
			const double length = clip.endTicks - clip.startTicks;
			const double before = m_animationElapsedTicks;
			m_animationElapsedTicks += dt_seconds * m_animationSpeed * m_ticksPerSecond;
			if (onClipMark)
			{
				auto marks = m_clipMarks.find(m_currentAnimation);
				if (marks != m_clipMarks.end())
				{
					// reported once the pose is done: the handler may add marks or play another clip
					markedClip = m_currentAnimation;
					for (const AnimationMark* mark : marks_passed(marks->second, before, m_animationElapsedTicks, length, m_animationLoop))
					{
						passedMarks.push_back(mark->name);
					}
				}
			}

			if (length > 0.0)
			{
				// a negative speed plays the clip backwards
				double offset = m_animationLoop
					? std::fmod(m_animationElapsedTicks, length)
					: std::clamp(m_animationElapsedTicks, 0.0, length);
				if (offset < 0.0) offset += length;
				timeTicks = clip.startTicks + offset;
				settled = !m_animationLoop && (m_animationSpeed >= 0.0f ? m_animationElapsedTicks >= length : m_animationElapsedTicks <= 0.0) && m_overlay < 0;
			}
			else
			{
				timeTicks = clip.startTicks;
			}
			animated = true;
		}

		// Out of the camera's view and of the shadow's: the clip's clock and its marks go on, the pose is worked out when it
		// is seen again (once there is a palette to draw with)
		const bool unseen = !m_paletteMatrices.empty() && s_cullFrusta[0].valid && outside_frustum(0) && !casts_into_view();
		if (unseen)
		{
			m_marks.report(markedClip, passedMarks, onClipMark);
			return;
		}
		// Not posed this frame, or its clip settled at its end and already posed there: last bones where the model is now
		// (the palette carries its place)
		if ((!pose || (settled && m_settledClip == m_currentAnimation)) && !m_paletteMatrices.empty())
		{
			set_transform();
			build_palette();
			m_marks.report(markedClip, passedMarks, onClipMark);
			return;
		}
		set_transform();
		// Nodes without a channel keep their bind-pose transform
		compute_node_transforms(m_scene->mRootNode, aiMatrix4x4(), animated, timeTicks);
		m_settledClip = settled ? m_currentAnimation : -1;
		apply_reach();
		build_palette();
		m_marks.report(markedClip, passedMarks, onClipMark);
	}

	void MeshComponent3D_Bgfx::set_reach(const std::string& upper, const std::string& lower, const std::string& end,
		const std::string& anchor, const float offset[3], float weight)
	{
		if (weight <= 0.0f || !m_scene || !m_scene->mRootNode)
		{
			m_reach.weight = 0.0f;
			return;
		}
		// (looked up again when a bone was missing: a look that names another rig's bones does not keep a null one)
		if (!m_reach.upper || !m_reach.anchor || m_reach.upper->mName.C_Str() != upper || m_reach.anchor->mName.C_Str() != anchor)
		{
			m_reach.upper = m_scene->mRootNode->FindNode(upper.c_str());
			m_reach.lower = m_scene->mRootNode->FindNode(lower.c_str());
			m_reach.end = m_scene->mRootNode->FindNode(end.c_str());
			m_reach.anchor = m_scene->mRootNode->FindNode(anchor.c_str());
		}
		m_reach.offset = aiVector3D(offset[0], offset[1], offset[2]);
		m_reach.weight = (m_reach.upper && m_reach.lower && m_reach.end && m_reach.anchor) ? std::min(1.0f, weight) : 0.0f;
	}

	void MeshComponent3D_Bgfx::transform_subtree(const aiNode* node, const aiMatrix4x4& delta)
	{
		auto it = m_nodeGlobal.find(node);
		if (it != m_nodeGlobal.end()) it->second = delta * it->second;
		for (unsigned i = 0; i < node->mNumChildren; ++i) transform_subtree(node->mChildren[i], delta);
	}

	namespace
	{
		aiVector3D origin_of(const aiMatrix4x4& m) { return aiVector3D(m.a4, m.b4, m.c4); }

		// The rotation that turns direction 'from' into 'to' (both normalized), about the point 'pivot'
		aiMatrix4x4 turn_about(const aiVector3D& pivot, aiVector3D from, aiVector3D to)
		{
			from.Normalize();
			to.Normalize();
			aiMatrix4x4 rotation;
			const float cosine = std::clamp(from * to, -1.0f, 1.0f);
			aiVector3D axis = from ^ to;
			if (axis.Length() < 1.0e-6f) return aiMatrix4x4();   // already there (or exactly opposite: left alone)
			axis.Normalize();
			aiMatrix4x4::Rotation(std::acos(cosine), axis, rotation);
			aiMatrix4x4 there, back;
			aiMatrix4x4::Translation(pivot, there);
			aiMatrix4x4::Translation(-pivot, back);
			return there * rotation * back;
		}
	}

	// Two-bone IK on the pose just computed (model space): the shoulder turns so the elbow lands where the arm's two lengths
	// reach the target, in the plane of the clip's bend; then the elbow turns so the end lands on it
	void MeshComponent3D_Bgfx::apply_reach()
	{
		Reach& r = m_reach;
		if (r.weight <= 0.0f) return;
		auto global = [this](const aiNode* node) { auto it = m_nodeGlobal.find(node); return it != m_nodeGlobal.end() ? it->second : aiMatrix4x4(); };
		const aiVector3D a = origin_of(global(r.upper)), b = origin_of(global(r.lower)), c = origin_of(global(r.end));
		const aiVector3D goal = global(r.anchor) * r.offset;
		const aiVector3D target = c + r.weight * (goal - c);
		const float upperLength = (b - a).Length(), lowerLength = (c - b).Length();
		aiVector3D toTarget = target - a;
		const float reach = std::clamp(toTarget.Length(), std::fabs(upperLength - lowerLength) + 1.0e-4f, upperLength + lowerLength - 1.0e-4f);
		if (toTarget.Length() < 1.0e-6f || upperLength < 1.0e-6f || lowerLength < 1.0e-6f) return;
		const aiVector3D u = toTarget.Normalize();
		// the bend: the clip's elbow off the shoulder-target line (or any side when the arm is straight)
		aiVector3D side = (b - a) - ((b - a) * u) * u;
		if (side.Length() < 1.0e-5f) side = std::fabs(u.y) < 0.9f ? (u ^ aiVector3D(0.0f, 1.0f, 0.0f)) : (u ^ aiVector3D(1.0f, 0.0f, 0.0f));
		side.Normalize();
		const float cosShoulder = std::clamp((upperLength * upperLength + reach * reach - lowerLength * lowerLength) / (2.0f * upperLength * reach), -1.0f, 1.0f);
		const aiVector3D elbow = a + upperLength * (cosShoulder * u + std::sqrt(1.0f - cosShoulder * cosShoulder) * side);
		const aiMatrix4x4 shoulderTurn = turn_about(a, b - a, elbow - a);
		transform_subtree(r.upper, shoulderTurn);
		const aiVector3D movedEnd = origin_of(global(r.end));
		transform_subtree(r.lower, turn_about(elbow, movedEnd - elbow, (a + reach * u) - elbow));
	}

	double MeshComponent3D_Bgfx::get_animation_length_seconds() const
	{
		if (m_currentAnimation < 0 || m_ticksPerSecond <= 0.0)
		{
			return 0.0;
		}
		const AnimationClip& clip = m_animations[m_currentAnimation];
		return (clip.endTicks - clip.startTicks) / m_ticksPerSecond;
	}

	// Local transform of a node at a given time. Each component (position, rotation, scale) comes
	// from the channel of the node with the most keys of it; components without a channel keep the
	// value of the node's bind-pose transform. Under the overlay's root node, the overlay clip is
	// blended over the main one by its weight.
	const std::vector<MeshComponent3D_Bgfx::NodeChannels>& MeshComponent3D_Bgfx::node_channels(const void* map)
	{
		// (clips borrowed or shared later change the maps: the channels found before are let go)
		const auto now = std::make_tuple(static_cast<const void*>(m_clipChannels.data()), m_clipChannels.size(), m_channelsByNode.size());
		if (now != m_nodeChannelsFor)
		{
			m_nodeChannels.clear();
			m_nodeChannelsFor = now;
		}
		auto found = m_nodeChannels.find(map);
		if (found != m_nodeChannels.end()) return found->second;
		const ChannelMap& channels = *static_cast<const ChannelMap*>(map);
		std::vector<NodeChannels> out;
		out.reserve(m_nodeBind.size());
		// (depth first, children in order: compute_nodes' order)
		std::function<void(const aiNode*)> visit = [&](const aiNode* node)
		{
			NodeChannels picked;
			auto it = channels.find(node->mName.C_Str());
			if (it != channels.end())
			{
				picked.found = true;
				// A file can split one node's motion over several channels, and each channel also carries the components it
				// does not animate as a constant (one or few keys). The channel with the most keys of a component animates it.
				for (const aiNodeAnim* channel : it->second)
				{
					if (channel->mNumPositionKeys > 0 && (!picked.pos || channel->mNumPositionKeys > picked.pos->mNumPositionKeys)) picked.pos = channel;
					if (channel->mNumRotationKeys > 0 && (!picked.rot || channel->mNumRotationKeys > picked.rot->mNumRotationKeys)) picked.rot = channel;
					if (channel->mNumScalingKeys > 0 && (!picked.scale || channel->mNumScalingKeys > picked.scale->mNumScalingKeys)) picked.scale = channel;
				}
			}
			out.push_back(picked);
			for (unsigned i = 0; i < node->mNumChildren; ++i) visit(node->mChildren[i]);
		};
		visit(m_scene->mRootNode);
		return m_nodeChannels.emplace(map, std::move(out)).first->second;
	}

	void MeshComponent3D_Bgfx::compute_node_transforms(const aiNode* node, const aiMatrix4x4& parent, bool animated, double timeTicks, bool inOverlay)
	{
		// each node's bind pose decomposed once (by the nodes' order)
		if (m_nodeBindScene != m_scene || m_nodeBind.empty())
		{
			m_nodeBind.clear();
			std::function<void(const aiNode*)> visit = [&](const aiNode* n)
			{
				NodeBind bind;
				n->mTransformation.Decompose(bind.scale, bind.rot, bind.pos);
				m_nodeBind.push_back(bind);
				for (unsigned i = 0; i < n->mNumChildren; ++i) visit(n->mChildren[i]);
			};
			visit(m_scene->mRootNode);
			m_nodeBindScene = m_scene;
			m_nodeChannels.clear();
		}
		size_t index = 0;
		compute_nodes(node, parent, animated, timeTicks, inOverlay, index);
	}

	void MeshComponent3D_Bgfx::compute_nodes(const aiNode* node, const aiMatrix4x4& parent, bool animated, double timeTicks, bool inOverlay, size_t& index)
	{
		const size_t at = index++;
		aiMatrix4x4 local = node->mTransformation;
		inOverlay = inOverlay || (m_overlay >= 0 && node == m_overlayRoot);

		const NodeBind& bind = m_nodeBind[at];
		const aiVector3D bindScale = bind.scale, bindPos = bind.pos;
		const aiQuaternion bindRot = bind.rot;

		// Samples this node in a set of channels; false when the set has no channel for it
		auto sample = [&](const ChannelMap& channels, double ticks, aiVector3D& pos, aiQuaternion& rot, aiVector3D& scl)
		{
			const NodeChannels& picked = node_channels(&channels)[at];
			if (!picked.found) return false;
			pos = picked.pos ? sample_vector(picked.pos->mPositionKeys, picked.pos->mNumPositionKeys, ticks, bindPos) : bindPos;
			rot = picked.rot ? sample_rotation(picked.rot->mRotationKeys, picked.rot->mNumRotationKeys, ticks, bindRot) : bindRot;
			scl = picked.scale ? sample_vector(picked.scale->mScalingKeys, picked.scale->mNumScalingKeys, ticks, bindScale) : bindScale;
			return true;
		};

		aiVector3D pos = bindPos, scl = bindScale;
		aiQuaternion rot = bindRot;
		bool posed = false;
		if (animated && sample(m_activeChannels ? *m_activeChannels : m_channelsByNode, timeTicks, pos, rot, scl))
		{
			posed = true;
			if (m_inPlace && node == m_motionRoot)
			{
				// Keep only the motion along the scene's up axis (Y), seen from the parent's frame
				aiMatrix3x3 parentRotation(parent);
				parentRotation.Inverse();
				aiVector3D up = parentRotation * aiVector3D(0.0f, 1.0f, 0.0f);
				up.Normalize();
				const aiVector3D delta = pos - bindPos;
				pos = bindPos + up * (delta * up);
			}
		}
		if (inOverlay && m_overlayWeight > 0.0f)
		{
			const ChannelMap& overlayChannels = m_clipChannels.empty() ? m_channelsByNode : m_clipChannels[static_cast<size_t>(m_overlay)];
			aiVector3D overlayPos, overlayScl;
			aiQuaternion overlayRot;
			if (sample(overlayChannels, m_overlayTimeTicks, overlayPos, overlayRot, overlayScl))
			{
				const float w = m_overlayWeight;
				aiQuaternion blended;
				aiQuaternion::Interpolate(blended, rot, overlayRot, w);
				rot = blended.Normalize();
				pos = pos + (overlayPos - pos) * w;
				scl = scl + (overlayScl - scl) * w;
				posed = true;
			}
		}
		if (posed)
		{
			aiMatrix4x4 T;
			aiMatrix4x4::Translation(pos, T);
			aiMatrix4x4 R(rot.GetMatrix());
			aiMatrix4x4 S;
			aiMatrix4x4::Scaling(scl, S);
			local = T * R * S;
		}

		const aiMatrix4x4 global = parent * local;
		m_nodeGlobal[node] = global;
		for (unsigned int i = 0; i < node->mNumChildren; ++i)
		{
			compute_nodes(node->mChildren[i], global, animated, timeTicks, inOverlay, index);
		}
	}

	// Named clips from the <animation_clip> entries of the file (start and end in seconds).
	// A file without them gets one clip covering the whole timeline.
	std::shared_ptr<const MeshComponent3D_Bgfx::Columns> MeshComponent3D_Bgfx::build_columns(const std::vector<Vertex>& vertices,
		const std::vector<uint32_t>& indices)
	{
		if (vertices.empty() || indices.size() < 3) return nullptr;
		float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
		for (const auto& v : vertices)
		{
			lo[0] = std::min(lo[0], v.x); lo[1] = std::min(lo[1], v.y); lo[2] = std::min(lo[2], v.z);
			hi[0] = std::max(hi[0], v.x); hi[1] = std::max(hi[1], v.y); hi[2] = std::max(hi[2], v.z);
		}
		if (hi[1] - lo[1] < 2.0f) return nullptr;   // short things: their box is close enough
		auto columns = std::make_shared<Columns>();
		const float span = std::max(hi[0] - lo[0], hi[2] - lo[2]);
		columns->cell = std::max(span / 64.0f, 1e-3f);
		columns->x0 = lo[0];
		columns->z0 = lo[2];
		columns->nx = std::max(1, int(std::ceil((hi[0] - lo[0]) / columns->cell)));
		columns->nz = std::max(1, int(std::ceil((hi[2] - lo[2]) / columns->cell)));
		const size_t count = size_t(columns->nx) * size_t(columns->nz);
		columns->low.assign(count, 1e30f);
		columns->high.assign(count, -1e30f);
		auto mark = [&](float x, float y, float z)
		{
			const int i = std::clamp(int((x - columns->x0) / columns->cell), 0, columns->nx - 1);
			const int k = std::clamp(int((z - columns->z0) / columns->cell), 0, columns->nz - 1);
			const size_t c = size_t(k) * size_t(columns->nx) + size_t(i);
			columns->low[c] = std::min(columns->low[c], y);
			columns->high[c] = std::max(columns->high[c], y);
		};
		// each triangle sampled at half a column apart (its corners, edges and inside)
		const float step = columns->cell * 0.5f;
		for (size_t t = 0; t + 2 < indices.size(); t += 3)
		{
			const Vertex& a = vertices[indices[t]];
			const Vertex& b = vertices[indices[t + 1]];
			const Vertex& c = vertices[indices[t + 2]];
			auto length = [](const Vertex& p, const Vertex& q) { return std::sqrt((p.x - q.x) * (p.x - q.x) + (p.z - q.z) * (p.z - q.z)); };
			const float edge = std::max({ length(a, b), length(b, c), length(c, a) });
			const int n = std::clamp(int(std::ceil(edge / step)), 1, 256);
			for (int i = 0; i <= n; ++i)
			{
				for (int j = 0; i + j <= n; ++j)
				{
					const float u = float(i) / float(n), w = float(j) / float(n), r = 1.0f - u - w;
					mark(a.x * r + b.x * u + c.x * w, a.y * r + b.y * u + c.y * w, a.z * r + b.z * u + c.z * w);
				}
			}
		}
		return columns;
	}

	void MeshComponent3D_Bgfx::load_mix_layer(size_t subIndex, int layer, const std::string& modelPath, const char* text)
	{
		std::string resolved;
		float values[4];
		if (!parse_mix_layer(modelPath, text, resolved, values)) return;
		bool ok = false;
		SubMesh& sub = m_subMeshes[subIndex];
		sub.mixTexture[layer] = request_texture(subIndex, 8 + layer, resolved, nullptr, 0, ok);
		if (!ok) return;
		sub.ownsMix = true;
		std::copy(values, values + 4, sub.mix[layer]);
	}

	bool MeshComponent3D_Bgfx::parse_mix_layer(const std::string& modelPath, const char* text, std::string& texture, float values[4])
	{
		if (!*text) return false;
		char name[512] = {};
		float repeat = 4.0f, coverage = 0.0f, patch = 8.0f, softness = 0.08f;
		if (std::sscanf(text, "%511s %f %f %f %f", name, &repeat, &coverage, &patch, &softness) < 3 || coverage <= 0.0f) return false;
		texture = resolve_texture_path(fs::path(modelPath).parent_path(), name);
		if (texture.empty())
		{
			LOG_WARNING("[MeshComponent3D_Bgfx] '%s': no texture '%s' for a ground layer", modelPath.c_str(), name);
			return false;
		}
		// the share of the ground it covers, as the noise above which it shows (ground_patches' noise, measured: it gathers
		// round 0.5, so a share is not its own threshold)
		static const float shares[][2] = { { 0.0f, 0.965f }, { 0.01f, 0.797f }, { 0.02f, 0.769f }, { 0.05f, 0.723f },
			{ 0.1f, 0.679f }, { 0.2f, 0.620f }, { 0.3f, 0.575f }, { 0.4f, 0.536f }, { 0.5f, 0.498f }, { 0.6f, 0.461f },
			{ 0.7f, 0.421f }, { 0.8f, 0.376f }, { 0.9f, 0.318f }, { 0.95f, 0.274f }, { 0.98f, 0.228f }, { 1.0f, 0.037f } };
		coverage = std::min(coverage, 1.0f);
		float edge = shares[0][1];
		for (size_t k = 1; k < sizeof(shares) / sizeof(shares[0]); ++k)
		{
			if (coverage <= shares[k][0])
			{
				const float t = (coverage - shares[k - 1][0]) / (shares[k][0] - shares[k - 1][0]);
				edge = shares[k - 1][1] + t * (shares[k][1] - shares[k - 1][1]);
				break;
			}
		}
		values[0] = 1.0f / std::max(repeat, 0.01f);
		values[1] = edge;
		// A patch size of -1 modulates a baked ground color map with repeating detail.
		values[2] = patch == -1.0f ? -1.0f : 1.0f / std::max(patch, 0.1f);
		static const bool terrainDetail = []
		{
			const char* mode = std::getenv("PAKAL_TERRAIN_DETAIL");
			return !mode || std::strcmp(mode, "0") != 0;
		}();
		values[3] = patch == -1.0f && !terrainDetail ? 0.0f : std::max(softness, 0.005f);
		return true;
	}

	std::vector<MeshComponent3D_Bgfx::MaterialInfo> MeshComponent3D_Bgfx::get_materials() const
	{
		std::vector<MaterialInfo> materials;
		for (const SubMesh& sub : m_subMeshes)
		{
			MaterialInfo& info = materials.emplace_back();
			info.material = sub.material;
			info.name = sub.materialName;
			info.blend = sub.blend == MaterialBlend::AlphaTest ? "alphatest" : sub.blend == MaterialBlend::Alpha ? "alpha"
				: sub.blend == MaterialBlend::Additive ? "additive" : sub.blend == MaterialBlend::Multiply ? "multiply" : "opaque";
			std::copy(sub.tint, sub.tint + 4, info.tint);
			info.doubleSided = sub.doubleSided;
		}
		return materials;
	}

	std::vector<std::vector<std::pair<std::string, std::string>>> MeshComponent3D_Bgfx::read_material_overrides(const std::string& modelPath)
	{
		std::vector<std::vector<std::pair<std::string, std::string>>> materials;
		pugi::xml_document doc;
		const auto overrides = ResourceMgr.read_bytes(modelPath + ".materials.xml");
		if (!overrides || !doc.load_buffer(overrides->data(), overrides->size())) return materials;
		for (pugi::xml_node material : doc.child("materials").children("material"))
		{
			auto& attributes = materials.emplace_back();
			for (pugi::xml_attribute attribute : material.attributes()) attributes.emplace_back(attribute.name(), attribute.value());
		}
		return materials;
	}

	void MeshComponent3D_Bgfx::load_material_overrides(const std::string& modelPath, const std::vector<std::string>& materialNames)
	{
		m_hasTransparent = false;
		pugi::xml_document doc;
		const auto overrides = ResourceMgr.read_bytes(modelPath + ".materials.xml");
		if (!overrides || !doc.load_buffer(overrides->data(), overrides->size()))
		{
			return;
		}

		for (pugi::xml_node material : doc.child("materials").children("material"))
		{
			const std::string name = material.attribute("name").value();
			const std::string blend = material.attribute("blend").value();
			MaterialBlend mode = MaterialBlend::Opaque;
			if (blend == "alphatest") mode = MaterialBlend::AlphaTest;
			else if (blend == "alpha") mode = MaterialBlend::Alpha;
			else if (blend == "additive") mode = MaterialBlend::Additive;
			else if (blend == "multiply") mode = MaterialBlend::Multiply;

			float tint[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
			const char* tintText = material.attribute("tint").value();
			if (*tintText)
			{
				std::sscanf(tintText, "%f %f %f %f", &tint[0], &tint[1], &tint[2], &tint[3]);
			}

			bool matched = false;
			for (size_t i = 0; i < m_subMeshes.size() && i < materialNames.size(); ++i)
			{
				if (materialNames[i] != name)
				{
					continue;
				}
				matched = true;
				SubMesh& sub = m_subMeshes[i];
				// only what the entry says: the rest stays as the model has it (its color factor, its blend)
				if (*blend.c_str()) sub.blend = mode;
				if (material.attribute("doubleSided")) sub.doubleSided = material.attribute("doubleSided").as_bool(false);
				if (*tintText) std::copy(tint, tint + 4, sub.tint);
				const char* scrollText = material.attribute("scroll").value();
				if (*scrollText) std::sscanf(scrollText, "%f %f", &sub.scroll[0], &sub.scroll[1]);
				if (material.attribute("water")) sub.water = material.attribute("water").as_float(0.0f);
				// The shallow color's spare channel holds the depth over which the shore becomes opaque.
				if (material.attribute("waterShoreFade"))
					sub.waterColors[2][3] = std::max(0.0f, material.attribute("waterShoreFade").as_float(0.0f));
				const char* waterNames[3] = { "waterDeep", "waterMid", "waterShallow" };
				for (int w = 0; w < 3; ++w)
				{
					const char* text = material.attribute(waterNames[w]).value();
					if (*text) std::sscanf(text, "%f %f %f", &sub.waterColors[w][0], &sub.waterColors[w][1], &sub.waterColors[w][2]);
				}
				if (material.attribute("lightmap")) sub.lightmap = std::string(material.attribute("lightmap").value()) != "off";
				const char* detileText = material.attribute("detile").value();
				if (*detileText) std::sscanf(detileText, "%f %f %f", &sub.detile[0], &sub.detile[1], &sub.detile[2]);
				load_mix_layer(i, 0, modelPath, material.attribute("mix").value());
				load_mix_layer(i, 1, modelPath, material.attribute("mix2").value());
			}
			if (!matched)
			{
				std::string known;
				for (const auto& materialName : materialNames) known += (known.empty() ? "" : ", ") + materialName;
				LOG_WARNING("[MeshComponent3D_Bgfx] '%s': override for material '%s' matches none of the model's (%s)", modelPath.c_str(), name.c_str(), known.c_str());
			}
		}

		for (const auto& sub : m_subMeshes)
		{
			if (sub.blend == MaterialBlend::Alpha || sub.blend == MaterialBlend::Additive || sub.blend == MaterialBlend::Multiply)
			{
				m_hasTransparent = true;
			}
		}
	}

	struct MeshComponent3D_Bgfx::BorrowedClips
	{
		std::vector<std::unique_ptr<aiNodeAnim>> channels;   // the copies the maps point at
		std::vector<ChannelMap> clipChannels;
		std::vector<AnimationClip> clips;
		double ticksPerSecond = 1.0;
	};

	void MeshComponent3D_Bgfx::borrow_clips(const std::string& path)
	{
		const auto text = ResourceMgr.read_bytes(path + ".clips.json");
		if (!text) return;
		if (m_animations.size() != m_clipChannels.size())
		{
			LOG_ERROR("[MeshComponent3D_Bgfx] %s.clips.json: the model's own clips are not glTF's, none borrowed", path.c_str());
			return;
		}
		const nlohmann::json spec = nlohmann::json::parse(text->begin(), text->end(), nullptr, false);
		if (!spec.is_object() || !spec.contains("from") || !spec["from"].is_string())
		{
			LOG_ERROR("[MeshComponent3D_Bgfx] %s.clips.json: no \"from\"", path.c_str());
			return;
		}
		const std::string from = (fs::path(path).parent_path() / spec["from"].get<std::string>()).lexically_normal().generic_string();
		const bool filter = spec.contains("translate") && spec["translate"].is_object();
		std::map<std::string, float> translate;
		if (filter)
		{
			for (auto it = spec["translate"].begin(); it != spec["translate"].end(); ++it)
			{
				if (it.value().is_number()) translate[it.key()] = it.value().get<float>();
			}
		}
		borrow_clips_from(from, filter, translate, path + ".clips.json");
	}

	void MeshComponent3D_Bgfx::borrow_clips_from(const std::string& from, bool filter, const std::map<std::string, float>& translate, const std::string& who)
	{
		if (m_animations.size() != m_clipChannels.size())
		{
			LOG_ERROR("[MeshComponent3D_Bgfx] %s: the model's own clips are not glTF's, none borrowed", who.c_str());
			return;
		}
		std::string key = from + (filter ? "|" : "|*");
		for (const auto& [node, scale] : translate) key += node + "=" + std::to_string(scale) + ";";

		static std::mutex cacheMutex;
		static std::map<std::string, std::weak_ptr<const BorrowedClips>> cache;
		std::shared_ptr<const BorrowedClips> borrowed;
		{
			std::lock_guard<std::mutex> lock(cacheMutex);
			borrowed = cache[key].lock();
		}
		if (!borrowed)
		{
			Assimp::Importer importer;
			importer.SetIOHandler(new ResourceIOSystem());
			const aiScene* scene = importer.ReadFile(from, 0);
			if (!scene || scene->mNumAnimations == 0)
			{
				LOG_ERROR("[MeshComponent3D_Bgfx] %s: no clips in '%s'", who.c_str(), from.c_str());
				return;
			}
			auto made = std::make_shared<BorrowedClips>();
			made->ticksPerSecond = scene->mAnimations[0]->mTicksPerSecond > 0.0 ? scene->mAnimations[0]->mTicksPerSecond : 1.0;
			made->clipChannels.resize(scene->mNumAnimations);
			for (unsigned int ai = 0; ai < scene->mNumAnimations; ++ai)
			{
				const aiAnimation* anim = scene->mAnimations[ai];
				std::string name = anim->mName.C_Str();
				made->clips.push_back({ name.empty() ? "animation" + std::to_string(ai) : name, 0.0, anim->mDuration });
				for (unsigned int ci = 0; ci < anim->mNumChannels; ++ci)
				{
					const aiNodeAnim* source = anim->mChannels[ci];
					const auto kept = translate.find(source->mNodeName.C_Str());
					const bool keepMoves = !filter || kept != translate.end();
					const float moveScale = filter && kept != translate.end() ? kept->second : 1.0f;
					auto copy = std::make_unique<aiNodeAnim>();
					copy->mNodeName = source->mNodeName;
					copy->mPreState = source->mPreState;
					copy->mPostState = source->mPostState;
					if (source->mNumRotationKeys > 0)
					{
						copy->mNumRotationKeys = source->mNumRotationKeys;
						copy->mRotationKeys = new aiQuatKey[source->mNumRotationKeys];
						std::copy(source->mRotationKeys, source->mRotationKeys + source->mNumRotationKeys, copy->mRotationKeys);
					}
					if (keepMoves && source->mNumPositionKeys > 0)
					{
						copy->mNumPositionKeys = source->mNumPositionKeys;
						copy->mPositionKeys = new aiVectorKey[source->mNumPositionKeys];
						for (unsigned int k = 0; k < source->mNumPositionKeys; ++k)
						{
							copy->mPositionKeys[k] = source->mPositionKeys[k];
							copy->mPositionKeys[k].mValue *= moveScale;
						}
					}
					if (!filter && source->mNumScalingKeys > 0)
					{
						copy->mNumScalingKeys = source->mNumScalingKeys;
						copy->mScalingKeys = new aiVectorKey[source->mNumScalingKeys];
						std::copy(source->mScalingKeys, source->mScalingKeys + source->mNumScalingKeys, copy->mScalingKeys);
					}
					if (copy->mNumRotationKeys + copy->mNumPositionKeys + copy->mNumScalingKeys == 0) continue;
					made->clipChannels[ai][copy->mNodeName.C_Str()].push_back(copy.get());
					made->channels.push_back(std::move(copy));
				}
			}
			borrowed = made;
			std::lock_guard<std::mutex> lock(cacheMutex);
			cache[key] = borrowed;
		}
		if (m_animations.empty()) m_ticksPerSecond = borrowed->ticksPerSecond;
		for (size_t i = 0; i < borrowed->clips.size(); ++i)
		{
			m_animations.push_back(borrowed->clips[i]);
			m_clipChannels.push_back(borrowed->clipChannels[i]);
			m_timelineEndTicks = std::max(m_timelineEndTicks, borrowed->clips[i].endTicks);
			for (const auto& [node, list] : borrowed->clipChannels[i])
			{
				auto& all = m_channelsByNode[node];
				all.insert(all.end(), list.begin(), list.end());
			}
		}
		m_borrowed.push_back(std::move(borrowed));
	}

	void MeshComponent3D_Bgfx::load_clips(const std::string& path)
	{
		m_animations.clear();

		// glTF has no clip list of its own: every animation of the scene is one clip, by its name
		const std::string extension = lower_extension(path);
		if (extension == ".gltf" || extension == ".glb")
		{
			for (unsigned int ai = 0; ai < m_scene->mNumAnimations; ++ai)
			{
				const aiAnimation* anim = m_scene->mAnimations[ai];
				std::string name = anim->mName.C_Str();
				if (name.empty())
				{
					name = "animation" + std::to_string(ai);
				}
				m_animations.push_back({ name, 0.0, anim->mDuration });
			}
			if (!m_animations.empty())
			{
				return;
			}
		}

		pugi::xml_document doc;
		const auto clips = ResourceMgr.read_bytes(path);
		if (clips && doc.load_buffer(clips->data(), clips->size()))
		{
			std::function<void(pugi::xml_node)> visit = [&](pugi::xml_node node)
			{
				for (pugi::xml_node child = node.first_child(); child; child = child.next_sibling())
				{
					if (std::strcmp(child.name(), "animation_clip") == 0)
					{
						AnimationClip clip;
						clip.name = child.attribute("id").value();
						clip.startTicks = child.attribute("start").as_double() * m_ticksPerSecond;
						clip.endTicks = child.attribute("end").as_double() * m_ticksPerSecond;
						if (clip.endTicks > clip.startTicks)
						{
							m_animations.push_back(clip);
						}
					}
					visit(child);
				}
			};
			visit(doc);
		}

		if (m_animations.empty() && m_timelineEndTicks > 0.0)
		{
			m_animations.push_back({ "animation", 0.0, m_timelineEndTicks });
		}
	}

	void MeshComponent3D_Bgfx::watch_node(const std::string& name)
	{
		if (!m_scene || !m_scene->mRootNode)
		{
			return;
		}
		const aiNode* node = m_scene->mRootNode->FindNode(name.c_str());
		if (!node)
		{
			LOG_WARNING("[MeshComponent3D_Bgfx] no node '%s' to follow", name.c_str());
			return;
		}
		std::lock_guard<std::mutex> lock(m_watchedMutex);
		m_watched.push_back({ name, node });
	}

	bool MeshComponent3D_Bgfx::get_node_world(const std::string& name, float out[16]) const
	{
		std::lock_guard<std::mutex> lock(m_watchedMutex);
		for (const auto& watched : m_watched)
		{
			if (watched.name == name && watched.known)
			{
				std::copy(watched.world.begin(), watched.world.end(), out);
				return true;
			}
		}
		return false;
	}

	void MeshComponent3D_Bgfx::build_palette()
	{
		m_paletteMatrices.resize(m_palette.size() * 16);
		const aiMatrix4x4 object = read_column_major(m_transform);
		{
			std::lock_guard<std::mutex> lock(m_watchedMutex);
			for (auto& watched : m_watched)
			{
				auto it = m_nodeGlobal.find(watched.node);
				if (it != m_nodeGlobal.end())
				{
					write_column_major(object * it->second, watched.world.data());
					watched.known = true;
				}
			}
		}

		for (size_t i = 0; i < m_palette.size(); ++i)
		{
			aiMatrix4x4 nodeGlobal;
			if (m_palette[i].node)
			{
				auto it = m_nodeGlobal.find(m_palette[i].node);
				if (it != m_nodeGlobal.end())
				{
					nodeGlobal = it->second;
				}
			}

			// object * node(animated, root included) * inverse bind (offset). Keeping the root's
			// transform puts skinned models in the scene frame Assimp builds (Y up, meters), the same
			// frame static models are baked into, whatever the up axis or unit of the file.
			const aiMatrix4x4 final = object * nodeGlobal * m_palette[i].offset;
			write_column_major(final, &m_paletteMatrices[i * 16]);
		}
	}

	void MeshComponent3D_Bgfx::set_position(float x, float y, float z)
	{
		m_position[0] = x;
		m_position[1] = y;
		m_position[2] = z;
		mark_moved();
	}

	void MeshComponent3D_Bgfx::set_rotation(float pitch, float yaw, float roll)
	{
		m_rotation[0] = pitch;
		m_rotation[1] = yaw;
		m_rotation[2] = roll;
		mark_moved();
	}

	void MeshComponent3D_Bgfx::set_scale(float uniform)
	{
		m_scale = uniform;
		mark_moved();
	}

	void MeshComponent3D_Bgfx::mark_moved()
	{
		m_transformDirty = true;
		++m_moves;
		if (m_gridded) s_gridMoved = true;
	}

	bool MeshComponent3D_Bgfx::take_grid_moved()
	{
		return s_gridMoved.exchange(false);
	}

	float MeshComponent3D_Bgfx::shadow_reach()
	{
		return s_shadowReach;
	}

	bool MeshComponent3D_Bgfx::box_outside_frustum(int slot, const float center[3], const float extent[3])
	{
		const CullFrustum& frustum = s_cullFrusta[slot];
		if (!frustum.valid) return false;
		for (const auto& plane : frustum.planes)
		{
			const float distance = plane[0] * center[0] + plane[1] * center[1] + plane[2] * center[2] + plane[3];
			const float radius = std::fabs(plane[0]) * extent[0] + std::fabs(plane[1]) * extent[1] + std::fabs(plane[2]) * extent[2];
			if (distance + radius < 0.0f) return true;
		}
		return false;
	}

	void MeshComponent3D_Bgfx::update_shape()
	{
		std::copy(m_boundsMin, m_boundsMin + 3, m_shape.lo);
		std::copy(m_boundsMax, m_boundsMax + 3, m_shape.hi);
		// the crown split off at load (a submesh sharing its parent's material): its lowest point
		m_shape.crownBase = std::numeric_limits<float>::quiet_NaN();
		for (const auto& sub : m_subMeshes)
		{
			if (sub.sharesFrom < 0 || sub.indexCount == 0 || !sub.boxed) continue;
			m_shape.crownBase = m_shape.has_crown() ? std::min(m_shape.crownBase, sub.boxMin[1]) : sub.boxMin[1];
		}
	}

	void MeshComponent3D_Bgfx::get_bounds(float min[3], float max[3]) const
	{
		std::copy(m_boundsMin, m_boundsMin + 3, min);
		std::copy(m_boundsMax, m_boundsMax + 3, max);
	}

	void MeshComponent3D_Bgfx::set_matrix(const float* matrix16)
	{
		std::copy(matrix16, matrix16 + 16, m_matrix);
		m_hasMatrix = true;
		mark_moved();
	}

	void MeshComponent3D_Bgfx::attach_to(MeshComponent3D_Bgfx* parent, const std::string& node, const float local[16])
	{
		m_attachParent = parent;
		mark_moved();
		m_attachNode = node;
		std::copy(local, local + 16, m_attachLocal.begin());
		if (parent)
		{
			parent->watch_node(node);
		}
	}

	void MeshComponent3D_Bgfx::set_transform()
	{
		if (m_attachParent)
		{
			float bone[16];
			if (m_attachParent->get_node_world(m_attachNode, bone))
			{
				// transform = bone * local (column-major)
				for (int c = 0; c < 4; ++c)
					for (int r = 0; r < 4; ++r)
					{
						float sum = 0.0f;
						for (int k = 0; k < 4; ++k) sum += bone[k * 4 + r] * m_attachLocal[c * 4 + k];
						m_transform[c * 4 + r] = sum;
					}
			}
			else
			{
				std::fill(m_transform, m_transform + 16, 0.0f); // the bone is not placed yet: draw nothing
			}
			return;
		}
		if (!m_transformDirty) return;
		m_transformDirty = false;
		if (m_hasMatrix)
		{
			std::copy(m_matrix, m_matrix + 16, m_transform);
			return;
		}
		bx::mtxSRT(m_transform,
			m_scale, m_scale, m_scale,
			m_rotation[0], m_rotation[1], m_rotation[2],
			m_position[0], m_position[1], m_position[2]);
	}

	void MeshComponent3D_Bgfx::get_world_matrix(float out16[16])
	{
		set_transform();
		std::copy(m_transform, m_transform + 16, out16);
	}

	void MeshComponent3D_Bgfx::set_environment_state(bgfx::TextureHandle cube, float strength, float lastMip)
	{
		s_envCube = cube;
		s_env[0] = bgfx::isValid(cube) ? strength : 0.0f;
		s_env[1] = lastMip;
	}

	void MeshComponent3D_Bgfx::set_gi_state(bgfx::TextureHandle volume, const float origin[4], const float size[4])
	{
		s_giVolume = volume;
		std::copy(origin, origin + 4, s_giOrigin);
		std::copy(size, size + 4, s_giSize);
	}

	void MeshComponent3D_Bgfx::set_style(float gloss, float shininess)
	{
		s_style[0] = gloss;
		s_style[1] = shininess;
	}

	void MeshComponent3D_Bgfx::set_lightmap_state(bgfx::TextureHandle atlas, float shadowStrength, bool relative)
	{
		s_lightmapAtlas = atlas;
		s_lightmapShadow = shadowStrength;
		s_lightmapRelative = relative;
	}

	bgfx::TextureHandle MeshComponent3D_Bgfx::load_level_texture(const std::string& path)
	{
		const fs::path file(path);
		const std::string resolved = resolve_texture_path(file.parent_path(), file.filename().string());
		return resolved.empty() ? bgfx::TextureHandle(BGFX_INVALID_HANDLE) : load_texture_file(resolved);
	}

	bool MeshComponent3D_Bgfx::set_paint(const std::string& atlas, const std::string& mask, const float wall[3], const float roof[3])
	{
		const bool used = std::any_of(m_subMeshes.begin(), m_subMeshes.end(), [&atlas](const SubMesh& sub) { return sub.textureName == atlas; });
		if (!used) return false;
		const bgfx::TextureHandle texture = load_level_texture(mask);
		if (!bgfx::isValid(texture)) return false;
		if (bgfx::isValid(m_paintMask)) release_texture(m_paintMask);
		m_paintMask = texture;
		m_paintAtlas = atlas;
		std::copy(wall, wall + 3, m_paintWall);
		std::copy(roof, roof + 3, m_paintRoof);
		m_paintWall[3] = m_paintRoof[3] = 1.0f;
		return true;
	}

	void MeshComponent3D_Bgfx::release_level_texture(bgfx::TextureHandle texture)
	{
		if (bgfx::isValid(texture))
		{
			release_texture(texture);
		}
	}

	void MeshComponent3D_Bgfx::set_shadow_cutout_program(bgfx::ProgramHandle program)
	{
		s_shadowCutoutProgram = program;
	}

	void MeshComponent3D_Bgfx::set_depth_program(bgfx::ProgramHandle program)
	{
		s_depthProgram = program;
	}

	void MeshComponent3D_Bgfx::set_shadow_state(bgfx::TextureHandle map, const float matrix[16], const float params[4],
		const float filter[4])
	{
		s_shadowMap = map;
		std::copy(matrix, matrix + 16, s_shadowMatrix);
		std::copy(params, params + 4, s_shadowParams);
		std::copy(filter, filter + 4, s_shadowFilter);
	}

	int MeshComponent3D_Bgfx::foliage_step()
	{
		const float farShare = s_foliageShare.load(std::memory_order_relaxed), nearShare = s_foliageNearShare.load(std::memory_order_relaxed);
		if (farShare >= 1.0f && nearShare >= 1.0f) return kThinSteps;
		float center[3], extent[3], focus[3];
		get_world_box(center, extent);
		const float* from = scatter_from(focus);
		const float dx = center[0] - from[0], dz = center[2] - from[2];
		const float nearM = s_foliageNear.load(std::memory_order_relaxed), farM = s_foliageFar.load(std::memory_order_relaxed);
		const float x = std::clamp((std::sqrt(dx * dx + dz * dz) - nearM) / std::max(0.1f, farM - nearM), 0.0f, 1.0f);
		const float share = nearShare + (farShare - nearShare) * x;
		return std::clamp(int(std::ceil(share * kThinSteps)), 1, kThinSteps);
	}

	void MeshComponent3D_Bgfx::set_cull_frustum(int slot, const float m[16], bool homogeneousDepth)
	{
		// The planes are the rows of the matrix combined: row3 +- row0 (sides), row3 +- row1 (top and bottom), near, far
		auto row = [m](int r, float out[4]) { for (int i = 0; i < 4; ++i) out[i] = m[i * 4 + r]; };
		float r0[4], r1[4], r2[4], r3[4];
		row(0, r0); row(1, r1); row(2, r2); row(3, r3);
		CullFrustum& frustum = s_cullFrusta[slot];
		for (int i = 0; i < 4; ++i)
		{
			frustum.planes[0][i] = r3[i] + r0[i];
			frustum.planes[1][i] = r3[i] - r0[i];
			frustum.planes[2][i] = r3[i] + r1[i];
			frustum.planes[3][i] = r3[i] - r1[i];
			frustum.planes[4][i] = homogeneousDepth ? r3[i] + r2[i] : r2[i];
			frustum.planes[5][i] = r3[i] - r2[i];
		}
		frustum.valid = true;
	}

	std::unique_ptr<MeshComponent3D_Bgfx> MeshComponent3D_Bgfx::merge(BgfxGraphicsSystem* graphics, const std::vector<MeshComponent3D_Bgfx*>& copies)
	{
		if (copies.empty() || !copies.front()->m_geometry) return nullptr;
		const MeshComponent3D_Bgfx& first = *copies.front();
		const StaticGeometry& shape = *first.m_geometry;
		for (const auto* copy : copies)
		{
			if (!copy->m_loaded || copy->m_skinned || copy->m_geometry != first.m_geometry) return nullptr;
		}
		const size_t vertexCount = shape.vertices.size();
		std::vector<Vertex> vertices;
		vertices.reserve(vertexCount * copies.size());
		for (auto* copy : copies)
		{
			copy->set_transform();
			const float* t = copy->m_transform;   // column-major
			auto turn = [t](float x, float y, float z, float& ox, float& oy, float& oz)
			{
				ox = t[0] * x + t[4] * y + t[8] * z;
				oy = t[1] * x + t[5] * y + t[9] * z;
				oz = t[2] * x + t[6] * y + t[10] * z;
				const float length = std::sqrt(ox * ox + oy * oy + oz * oz);
				if (length > 1e-8f) { ox /= length; oy /= length; oz /= length; }
			};
			for (Vertex v : shape.vertices)
			{
				const float x = v.x, y = v.y, z = v.z;
				v.x = t[0] * x + t[4] * y + t[8] * z + t[12];
				v.y = t[1] * x + t[5] * y + t[9] * z + t[13];
				v.z = t[2] * x + t[6] * y + t[10] * z + t[14];
				turn(v.nx, v.ny, v.nz, v.nx, v.ny, v.nz);
				turn(v.tx, v.ty, v.tz, v.tx, v.ty, v.tz);
				vertices.push_back(v);
			}
		}
		// each material's triangles together, copy after copy: one draw per material
		std::vector<uint32_t> indices;
		indices.reserve(shape.indices.size() * copies.size());
		auto merged = std::make_unique<MeshComponent3D_Bgfx>(graphics);
		merged->m_subMeshes = first.m_subMeshes;
		for (auto& sub : merged->m_subMeshes)
		{
			const uint32_t start = sub.indexStart, count = sub.indexCount;
			sub.indexStart = static_cast<uint32_t>(indices.size());
			for (size_t c = 0; c < copies.size(); ++c)
			{
				const uint32_t base = static_cast<uint32_t>(c * vertexCount);
				for (uint32_t i = start; i < start + count; ++i) indices.push_back(base + shape.indices[i]);
			}
			sub.indexCount = static_cast<uint32_t>(indices.size()) - sub.indexStart;
			sub.ownsTexture = false;   // the model's: it outlives the merged one (the asset cache keeps it)
			sub.ownsExtraTextures = false;
			sub.ownsMix = false;
		}
		merged->m_pbr = first.m_pbr;
		merged->m_hasTransparent = first.m_hasTransparent;
		float low[3] = { 1e30f, 1e30f, 1e30f }, high[3] = { -1e30f, -1e30f, -1e30f };
		for (const auto& v : vertices)
		{
			low[0] = std::min(low[0], v.x); low[1] = std::min(low[1], v.y); low[2] = std::min(low[2], v.z);
			high[0] = std::max(high[0], v.x); high[1] = std::max(high[1], v.y); high[2] = std::max(high[2], v.z);
		}
		std::copy(low, low + 3, merged->m_boundsMin);
		std::copy(high, high + 3, merged->m_boundsMax);
		merged->update_shape();
		merged->m_vertexBuffer = bgfx::createVertexBuffer(bgfx::copy(vertices.data(), static_cast<uint32_t>(vertices.size() * sizeof(Vertex))), Vertex::ms_layout);
		merged->m_indexBuffer = bgfx::createIndexBuffer(bgfx::copy(indices.data(), static_cast<uint32_t>(indices.size() * sizeof(uint32_t))), BGFX_BUFFER_INDEX32);
		merged->build_shadow_mesh(vertices, indices, "merged");
		merged->m_loaded = bgfx::isValid(merged->m_vertexBuffer) && bgfx::isValid(merged->m_indexBuffer);
		merged->set_position(0.0f, 0.0f, 0.0f);
		merged->set_scale(1.0f);
		return merged;
	}

	void MeshComponent3D_Bgfx::set_sort_view(const float view[16])
	{
		s_sortRow[0] = view[2];
		s_sortRow[1] = view[6];
		s_sortRow[2] = view[10];
		s_sortRow[3] = view[14];
		s_sortValid = true;
		// the eye: minus the view's translation turned back by its rotation (column-major)
		for (int i = 0; i < 3; ++i) s_cullEye[i] = -(view[i * 4] * view[12] + view[i * 4 + 1] * view[13] + view[i * 4 + 2] * view[14]);
	}

	void MeshComponent3D_Bgfx::set_draw_distance(float perMeter, float minimum)
	{
		s_drawPerMeter = perMeter;
		s_drawMinimum = minimum;
	}

	// In the sun's view, and its shadow can reach the camera's: its top's height over the ground times how far a shadow goes
	// sideways per meter (without a camera or that reach, whatever the sun sees)
	bool MeshComponent3D_Bgfx::casts_into_view()
	{
		if (!s_cullFrusta[1].valid || outside_frustum(1)) return false;
		if (s_shadowReach < 0.0f || !s_cullFrusta[0].valid) return true;
		float center[3], extent[3];
		get_world_box(center, extent);
		const float top = std::max(0.0f, center[1] + extent[1]);
		return !outside_frustum(0, top * s_shadowReach + 0.5f);
	}

	void MeshComponent3D_Bgfx::set_clouds(const float clouds[4])
	{
		std::copy(clouds, clouds + 4, s_clouds);
	}

	void MeshComponent3D_Bgfx::set_full_shadows(bool full)
	{
		s_fullShadows = full;
	}

	void MeshComponent3D_Bgfx::set_hex_tiling(bool on)
	{
		s_hexTiling = on;
	}

	void MeshComponent3D_Bgfx::set_hex_programs(std::vector<std::pair<bgfx::ProgramHandle, bgfx::ProgramHandle>> programs)
	{
		s_hexPrograms = std::move(programs);
	}

	void MeshComponent3D_Bgfx::set_clay_programs(std::vector<std::pair<bgfx::ProgramHandle, bgfx::ProgramHandle>> programs)
	{
		s_clayPrograms = std::move(programs);
	}

	bgfx::ProgramHandle MeshComponent3D_Bgfx::variant_for(bgfx::ProgramHandle program, const SubMesh& sub) const
	{
		// a model of plasticine draws with the program that has it (never instanced: can_instance); else hex-tiling's choice
		if (m_clay > 0.0f)
		{
			for (const auto& [plain, clay] : s_clayPrograms)
			{
				if (plain.idx == program.idx && bgfx::isValid(clay)) return clay;
			}
		}
		return with_hex(program, sub);
	}

	bgfx::ProgramHandle MeshComponent3D_Bgfx::with_hex(bgfx::ProgramHandle program, const SubMesh& sub)
	{
		// only a ground hex-tiled now (a detiled texture or mix layers, at a level with hexTiling) pays for it
		if (!s_hexTiling || !(sub.detile[0] > 0.0f || bgfx::isValid(sub.mixTexture[0]) || bgfx::isValid(sub.mixTexture[1]))) return program;
		for (const auto& [plain, hex] : s_hexPrograms)
		{
			if (plain.idx == program.idx && bgfx::isValid(hex)) return hex;
		}
		return program;
	}

	void MeshComponent3D_Bgfx::ground_uniform(const float detile[3], bool hexTiling, float out[4])
	{
		out[0] = detile[0];
		out[1] = detile[1];
		out[2] = hexTiling && detile[0] > 0.0f ? 1.0f + std::clamp(detile[2], 0.0f, 1.0f) : 0.0f;
		// the mix layers (mix="...", the detail layer) take it on any ground: they are read over the world
		out[3] = hexTiling ? 1.0f + std::clamp(detile[2], 0.0f, 1.0f) : 0.0f;
	}

	void MeshComponent3D_Bgfx::set_shadow_reach(float perMeter)
	{
		s_shadowReach = perMeter;
	}

	void MeshComponent3D_Bgfx::clear_cull_frustum(int slot)
	{
		s_cullFrusta[slot].valid = false;
	}

	// The model's box (moved by its transform) lies completely outside one plane of the frustum. A skinned model's pose
	// moves it out of the box of its bind pose (a body lying down, an arm reaching): its box is a cube as wide as the bind
	// pose's largest side, around its middle, a little larger.
	void MeshComponent3D_Bgfx::set_cull_opaque(bool cull)
	{
		s_cullOpaque = cull;
	}

	void MeshComponent3D_Bgfx::set_wind(float bend, float speed)
	{
		s_wind[0] = std::max(0.0f, bend);
		s_wind[1] = speed;
	}

	void MeshComponent3D_Bgfx::set_fade_cut(float keep, float rim, const float rimColor[3], float floor)
	{
		m_fadeCut = true;
		m_cutKeep = keep;
		m_cutRim = rim;
		m_cutFloor = floor;
		std::copy(rimColor, rimColor + 3, m_cutColor);
	}

	void MeshComponent3D_Bgfx::get_world_box(float center[3], float extent[3])
	{
		set_transform();
		const float* t = m_transform;
		const float cx = 0.5f * (m_boundsMin[0] + m_boundsMax[0]), cy = 0.5f * (m_boundsMin[1] + m_boundsMax[1]), cz = 0.5f * (m_boundsMin[2] + m_boundsMax[2]);
		const float ex = 0.5f * (m_boundsMax[0] - m_boundsMin[0]), ey = 0.5f * (m_boundsMax[1] - m_boundsMin[1]), ez = 0.5f * (m_boundsMax[2] - m_boundsMin[2]);
		for (int axis = 0; axis < 3; ++axis)
		{
			center[axis] = t[axis] * cx + t[4 + axis] * cy + t[8 + axis] * cz + t[12 + axis];
			extent[axis] = std::fabs(t[axis]) * ex + std::fabs(t[4 + axis]) * ey + std::fabs(t[8 + axis]) * ez;
		}
	}

	bool MeshComponent3D_Bgfx::outside_frustum(int slot, float margin)
	{
		const CullFrustum& frustum = s_cullFrusta[slot];
		if (!frustum.valid)
		{
			return false;
		}
		set_transform();
		const float* t = m_transform;
		const float cx = 0.5f * (m_boundsMin[0] + m_boundsMax[0]), cy = 0.5f * (m_boundsMin[1] + m_boundsMax[1]), cz = 0.5f * (m_boundsMin[2] + m_boundsMax[2]);
		float ex = 0.5f * (m_boundsMax[0] - m_boundsMin[0]), ey = 0.5f * (m_boundsMax[1] - m_boundsMin[1]), ez = 0.5f * (m_boundsMax[2] - m_boundsMin[2]);
		if (m_skinned)
		{
			ex = ey = ez = 1.15f * std::max(ex, std::max(ey, ez));
		}
		const float grow = margin / std::max(0.0001f, m_scale);   // the extents are in the model's units
		ex += grow;
		ey += grow;
		ez += grow;
		float center[3], extent[3];
		for (int axis = 0; axis < 3; ++axis)
		{
			center[axis] = t[axis] * cx + t[4 + axis] * cy + t[8 + axis] * cz + t[12 + axis];
			extent[axis] = std::fabs(t[axis]) * ex + std::fabs(t[4 + axis]) * ey + std::fabs(t[8 + axis]) * ez;
		}
		// the camera's own draw distance by size: a model farther than its size times s_drawPerMeter (never nearer than
		// s_drawMinimum) is a few pixels; left out (a camera low over the floor looks across the whole level)
		if (slot == 0 && s_drawPerMeter > 0.0f)
		{
			const float size = 2.0f * std::max(extent[0], std::max(extent[1], extent[2]));
			const float dx = center[0] - s_cullEye[0], dy = center[1] - s_cullEye[1], dz = center[2] - s_cullEye[2];
			const float reach = std::max(s_drawMinimum, size * s_drawPerMeter);
			if (dx * dx + dy * dy + dz * dz > reach * reach) return true;
		}
		for (const auto& plane : frustum.planes)
		{
			const float distance = plane[0] * center[0] + plane[1] * center[1] + plane[2] * center[2] + plane[3];
			const float radius = std::fabs(plane[0]) * extent[0] + std::fabs(plane[1]) * extent[1] + std::fabs(plane[2]) * extent[2];
			if (distance + radius < 0.0f)
			{
				return true;
			}
		}
		return false;
	}

	bool MeshComponent3D_Bgfx::drawn_in_depth_view()
	{
		if (hidden() || !m_loaded || !m_castsShadow || !m_scatter.empty()
			|| (m_boundsMax[1] - m_boundsMin[1]) * m_scale < 0.35f && !m_skinned && !m_shadowOnly || outside_frustum(1))
		{
			return false;
		}
		return casts_into_view();
	}

	void MeshComponent3D_Bgfx::render_depth(bgfx::ViewId viewId, bgfx::ProgramHandle program)
	{
		if (!bgfx::isValid(program) || !drawn_in_depth_view()) return;
		uint32_t transformCache = 0;
		uint16_t transformCount = 1;
		if (m_skinned)
		{
			transformCount = static_cast<uint16_t>(m_palette.size());
			transformCache = bgfx::setTransform(m_paletteMatrices.data(), transformCount);
		}
		else
		{
			set_transform();
			transformCache = bgfx::setTransform(m_transform);
		}
		// A shadow proxy (set_shadow_only): its quads by their materials, their texture's alpha cut out, so the map gets the
		// crown's silhouette and not the quads
		if (m_shadowOnly && !m_skinned && bgfx::isValid(s_shadowCutoutProgram))
		{
			for (const auto& sub : m_subMeshes)
			{
				if (sub.blend != MaterialBlend::Opaque && sub.blend != MaterialBlend::AlphaTest) continue;
				bgfx::setTransform(transformCache, transformCount);
				bgfx::setVertexBuffer(0, m_vertexBuffer);
				bgfx::setIndexBuffer(m_indexBuffer, sub.indexStart, sub.indexCount);
				bgfx::setTexture(0, s_texColorSampler, bgfx::isValid(sub.texture) ? sub.texture : s_whiteTexture);
				bgfx::setState(BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LESS);
				bgfx::submit(viewId, s_shadowCutoutProgram);
				s_passStats[0].triangles += sub.indexCount / 3;
			}
			++s_passStats[0].models;
			return;
		}
		// (a character casts its simplified mesh below High, else all its triangles, by its materials)
		if (m_shadowIndexCount > 0 && !(m_skinned && s_fullShadows))
		{
			bgfx::setTransform(transformCache, transformCount);
			bgfx::setVertexBuffer(0, m_skinned ? m_vertexBuffer : m_shadowVertexBuffer);
			// its leaf cards thinned as they are drawn (set_foliage_lod)
			uint32_t casting = m_shadowIndexCount;
			if (!m_shadowCardThin.empty())
			{
				const int step = foliage_step();
				if (step < kThinSteps) casting = m_shadowCardStart + m_shadowCardThin[size_t(step)];
			}
			bgfx::setIndexBuffer(m_shadowIndexBuffer, 0, casting);
			bgfx::setState(BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LESS);
			bgfx::submit(viewId, program);
			s_passStats[0].triangles += casting / 3;
			++s_passStats[0].models;
			return;
		}
		for (const auto& sub : m_subMeshes)
		{
			if (sub.blend != MaterialBlend::Opaque && sub.blend != MaterialBlend::AlphaTest)
			{
				continue;
			}
			bgfx::setTransform(transformCache, transformCount);
			bgfx::setVertexBuffer(0, m_vertexBuffer);
			bgfx::setIndexBuffer(m_indexBuffer, sub.indexStart, sub.indexCount);
			bgfx::setState(BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LESS);
			bgfx::submit(viewId, program);
			s_passStats[0].triangles += sub.indexCount / 3;
		}
		++s_passStats[0].models;
	}

	void MeshComponent3D_Bgfx::take_pass_stats(PassStats out[3])
	{
		for (int i = 0; i < 3; ++i)
		{
			out[i] = s_passStats[i];
			s_passStats[i] = PassStats{};
		}
	}

	// What a submesh's draw needs besides its geometry, transform and state: its textures and the uniforms (shared by the
	// draw of one copy and the instanced draw of many)
	void MeshComponent3D_Bgfx::bind_material(const SubMesh& sub, bool faded, const float material[4]) const
	{
		bgfx::setTexture(0, s_texColorSampler, sub.texture);
		const float tint[4] = { sub.tint[0] * m_color[0], sub.tint[1] * m_color[1], sub.tint[2] * m_color[2],
			sub.tint[3] * (faded ? m_opacity : 1.0f) };
		bgfx::setUniform(s_tintUniform, tint);
		bgfx::setUniform(s_materialUniform, material);
		{
			// cut away (set_fade_cut) only while faded: an instanced draw or a solid copy sets it off
			static const float off[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
			const bool cut = m_fadeCut && m_opacity < 0.995f;
			bgfx::setUniform(s_cutUniform, cut ? m_cutUniform : off);
			const float color[4] = { m_cutColor[0], m_cutColor[1], m_cutColor[2], 1.0f };
			bgfx::setUniform(s_cutColorUniform, color);
		}
		{
			// a material that flows (water): its texture slides at its speed, on a clock of its own (wrapped, so the
			// offset stays small)
			static const auto clockStart = std::chrono::steady_clock::now();
			const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - clockStart).count();
			// z: water (its strength), w: the clock for its ripples (wrapped every 10 minutes: whole turns of their sines)
			const float scroll[4] = { static_cast<float>(std::fmod(seconds * sub.scroll[0], 1.0)),
				static_cast<float>(std::fmod(seconds * sub.scroll[1], 1.0)), sub.water, static_cast<float>(std::fmod(seconds, 600.0)) };
			bgfx::setUniform(s_uvScrollUniform, scroll);
			if (sub.water > 0.0f) bgfx::setUniform(s_waterColorsUniform, sub.waterColors, 3);
			// the wind bends what is alpha-tested (leaves, palms, grass): the same clock
			const bool windy = sub.blend == MaterialBlend::AlphaTest && s_wind[0] > 0.0f;
			const float wind[4] = { s_wind[0], s_wind[1], static_cast<float>(std::fmod(seconds, 600.0)), windy ? 1.0f : 0.0f };
			bgfx::setUniform(s_windUniform, wind);
			float ground[4];
			ground_uniform(sub.detile, s_hexTiling, ground);
			bgfx::setUniform(s_groundUniform, ground);
			static const float noMix[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
			for (int i = 0; i < 2; ++i)
			{
				const bool layer = bgfx::isValid(sub.mixTexture[i]);
				bgfx::setUniform(s_groundMixUniform[i], layer ? sub.mix[i] : noMix);
				if (layer) bgfx::setTexture(uint8_t(8 + i), s_groundMixSampler[i], sub.mixTexture[i]);
			}
		}
		if (m_pbr)
		{
			bgfx::setTexture(1, s_normalSampler, bgfx::isValid(sub.normalTexture) ? sub.normalTexture : s_flatNormalTexture);
			bgfx::setTexture(2, s_ormSampler, bgfx::isValid(sub.ormTexture) ? sub.ormTexture : s_plainOrmTexture);
			bgfx::setUniform(s_pbrUniform, sub.pbr);
		}
		bgfx::setUniform(s_giOriginUniform, s_giOrigin);
		if (s_giOrigin[3] > 0.0f)
		{
			bgfx::setUniform(s_giSizeUniform, s_giSize);
			bgfx::setTexture(5, s_giSampler, s_giVolume);
		}
		else if (bgfx::isValid(s_dummyVolume))
		{
			bgfx::setTexture(5, s_giSampler, s_dummyVolume);
		}
		// the environment's reflections (u_env.x: their strength, 0 off; y: the cube's last mip)
		// (only while a frame reflects: the plain programs declare neither, and a bind a draw is driver work on a phone)
		if (s_env[0] > 0.0f && bgfx::isValid(s_envCube))
		{
			bgfx::setUniform(s_envUniform, s_env);
			bgfx::setTexture(10, s_envSampler, s_envCube);
		}
		// u_lightmap: xyz the place in the atlas, w: 0 no lightmap, 1 + how much the baked shadow darkens
		// (water keeps the probes' light: the bake sees its surface as floor; so do the decals a material turns it off for)
		const bool lightmapped = m_lightmapRect[0] > 0.0f && bgfx::isValid(s_lightmapAtlas) && sub.water <= 0.0f && sub.lightmap;
		const float lightmap[4] = { m_lightmapRect[0], m_lightmapRect[1], m_lightmapRect[2],
			lightmapped ? (s_lightmapRelative ? -1.0f : 1.0f) * (1.0f + s_lightmapShadow) : 0.0f };
		bgfx::setUniform(s_lightmapUniform, lightmap);
		// the dents are drawn in the model's own units: per meter, times its scale
		static const bool matteFoliage = []
		{
			const char* mode = std::getenv("PAKAL_FOLIAGE_MATTE");
			return mode && std::strcmp(mode, "1") == 0;
		}();
		const float gloss = matteFoliage && sub.blend == MaterialBlend::AlphaTest ? -1.0f : s_style[0];
		const float style[4] = { gloss, s_style[1], m_clay, m_clayDents * std::max(m_scale, 0.0001f) };
		bgfx::setUniform(s_styleUniform, style);
		bgfx::setTexture(6, s_lightmapSampler, lightmapped ? s_lightmapAtlas : s_whiteTexture);
		// its paint, on the materials of the atlas the mask lies over (a sampler is always bound: an unbound one draws
		// nothing on some GLES drivers)
		const bool paintHere = bgfx::isValid(m_paintMask) && sub.textureName == m_paintAtlas;
		static const float unpainted[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		bgfx::setTexture(7, s_paintSampler, paintHere ? m_paintMask : s_whiteTexture);
		bgfx::setUniform(s_paintWallUniform, paintHere ? m_paintWall : unpainted);
		bgfx::setUniform(s_paintRoofUniform, paintHere ? m_paintRoof : unpainted);
		static const bool foliageReceivesShadows = []
		{
			const char* mode = std::getenv("PAKAL_FOLIAGE_SELF_SHADOW");
			return !mode || std::strcmp(mode, "0") != 0;
		}();
		const float noShadow[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		const bool receiveSunShadow = s_shadowParams[0] > 0.0f
			&& (foliageReceivesShadows || sub.blend != MaterialBlend::AlphaTest);
		bgfx::setUniform(s_shadowParamsUniform, receiveSunShadow ? s_shadowParams : noShadow);
		bgfx::setUniform(s_cloudsUniform, s_clouds);
		if (receiveSunShadow)
		{
			bgfx::setUniform(s_shadowMtxUniform, s_shadowMatrix);
			bgfx::setUniform(s_shadowFilterUniform, s_shadowFilter);
			bgfx::setTexture(4, s_shadowSampler, s_shadowMap);
		}
		else if (bgfx::isValid(s_dummyShadow))
		{
			bgfx::setTexture(4, s_shadowSampler, s_dummyShadow);
		}
	}

	bool MeshComponent3D_Bgfx::render_instances(bgfx::ViewId viewId, bgfx::ProgramHandle program,
		const std::vector<MeshComponent3D_Bgfx*>& copies, bool depth, bool alphaToCoverage)
	{
		if (copies.empty() || !bgfx::isValid(program)) return true;
		const uint16_t stride = 64;   // a 4x4 matrix: i_data0..3, its columns
		const uint32_t count = static_cast<uint32_t>(copies.size());
		if (bgfx::getAvailInstanceDataBuffer(count, stride) < count) return false;
		bgfx::InstanceDataBuffer instances;
		bgfx::allocInstanceDataBuffer(&instances, count, stride);
		float* out = reinterpret_cast<float*>(instances.data);
		for (MeshComponent3D_Bgfx* copy : copies)
		{
			copy->set_transform();
			std::copy(copy->m_transform, copy->m_transform + 16, out);
			out += 16;
		}
		const MeshComponent3D_Bgfx& first = *copies.front();
		const int pass = depth ? 0 : 1;
		if (depth && first.m_shadowIndexCount > 0)
		{
			bgfx::setInstanceDataBuffer(&instances);
			bgfx::setVertexBuffer(0, first.m_shadowVertexBuffer);
			bgfx::setIndexBuffer(first.m_shadowIndexBuffer);
			bgfx::setState(BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LESS);
			bgfx::submit(viewId, program);
			s_passStats[0].triangles += first.m_shadowIndexCount / 3 * count;
			s_passStats[0].models += count;
			return true;
		}
		static const bool noCull = std::getenv("PAKAL_NO_CULL") != nullptr;
		for (const auto& sub : first.m_subMeshes)
		{
			if (sub.blend != MaterialBlend::Opaque && sub.blend != MaterialBlend::AlphaTest) continue;
			bgfx::setInstanceDataBuffer(&instances);
			bgfx::setVertexBuffer(0, first.m_vertexBuffer);
			bgfx::setIndexBuffer(first.m_indexBuffer, sub.indexStart, sub.indexCount);
			if (depth)
			{
				bgfx::setState(BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LESS);
			}
			else
			{
				const bool cutout = sub.blend == MaterialBlend::AlphaTest;
				const bool coverage = cutout && alphaToCoverage;
				const float material[4] = { cutout ? 0.5f : 0.0f, 0.0f, 0.0f, coverage ? -1.0f : 0.0f };
				first.bind_material(sub, false, material);
				bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LESS
					| (coverage ? BGFX_STATE_BLEND_ALPHA_TO_COVERAGE : 0) | BGFX_STATE_MSAA | ((sub.doubleSided && !(s_cullOpaque && sub.blend == MaterialBlend::Opaque)) || noCull ? 0ull : BGFX_STATE_CULL_CW));
			}
			bgfx::submit(viewId, with_hex(program, sub));
			s_passStats[pass].triangles += sub.indexCount / 3 * count;
		}
		s_passStats[pass].models += count;
		return true;
	}

	void MeshComponent3D_Bgfx::set_scatter(std::vector<float> matrices, float reach, float grow)
	{
		m_scatter = std::move(matrices);
		m_scatter.resize(m_scatter.size() / 16 * 16);
		m_scatterReach = std::max(0.0f, reach);
		m_scatterGrow = std::clamp(grow, 0.0f, m_scatterReach);
		m_scatterBoxed = false;
		static const float identity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
		set_matrix(identity);
		++s_scatterVersion;
	}

	void MeshComponent3D_Bgfx::set_scatter_scale(float scale)
	{
		s_scatterScale = std::max(0.0f, scale);
	}

	void MeshComponent3D_Bgfx::set_foliage_lod(float nearMeters, float farMeters, float farShare, float nearShare)
	{
		s_foliageNearShare = std::clamp(nearShare, 1.0f / kThinSteps, 1.0f);
		s_foliageNear = std::max(0.0f, nearMeters);
		s_foliageFar = std::max(s_foliageNear.load() + 0.1f, farMeters);
		s_foliageShare = std::clamp(farShare, 1.0f / kThinSteps, 1.0f);
	}

	void MeshComponent3D_Bgfx::set_scatter_density(float density)
	{
		s_scatterDensity = std::clamp(density, 0.0f, 1.0f);
	}

	void MeshComponent3D_Bgfx::set_scatter_focus(float x, float y, float z)
	{
		s_scatterFocus[0] = x;
		s_scatterFocus[1] = y;
		s_scatterFocus[2] = z;
		s_scatterFocused = true;
	}

	bool MeshComponent3D_Bgfx::main_frustum(float planes[6][4])
	{
		if (!s_cullFrusta[0].valid) return false;
		for (int p = 0; p < 6; ++p) for (int i = 0; i < 4; ++i) planes[p][i] = s_cullFrusta[0].planes[p][i];
		return true;
	}

	void MeshComponent3D_Bgfx::scatter_origin(float out[3])
	{
		float focus[3];
		const float* from = scatter_from(focus);
		for (int i = 0; i < 3; ++i) out[i] = from[i];
	}

	void MeshComponent3D_Bgfx::camera_eye(float out[3])
	{
		for (int i = 0; i < 3; ++i) out[i] = s_cullEye[i];
	}

	bool MeshComponent3D_Bgfx::sun_shadow(bgfx::TextureHandle& map, float matrix[16], float params[4])
	{
		map = s_shadowMap;
		std::copy(s_shadowMatrix, s_shadowMatrix + 16, matrix);
		std::copy(s_shadowParams, s_shadowParams + 4, params);
		return bgfx::isValid(s_shadowMap) && s_shadowParams[0] > 0.0f;
	}

	bgfx::TextureHandle MeshComponent3D_Bgfx::white_texture()
	{
		return s_whiteTexture;
	}

	void MeshComponent3D_Bgfx::wind(float out[2])
	{
		out[0] = s_wind[0];
		out[1] = s_wind[1];
	}

	uint32_t MeshComponent3D_Bgfx::scatter_version()
	{
		return s_scatterVersion;
	}

	// The box around every copy (each one a sphere round its model's middle, as wide as the model's box, times its scale),
	// once the model is loaded and its box known
	void MeshComponent3D_Bgfx::scatter_box()
	{
		if (m_scatterBoxed || !m_loaded) return;
		m_scatterBoxed = true;
		const float ex = 0.5f * (m_boundsMax[0] - m_boundsMin[0]), ey = 0.5f * (m_boundsMax[1] - m_boundsMin[1]), ez = 0.5f * (m_boundsMax[2] - m_boundsMin[2]);
		m_scatterRadius = std::sqrt(ex * ex + ey * ey + ez * ez);
		const float c[3] = { 0.5f * (m_boundsMin[0] + m_boundsMax[0]), 0.5f * (m_boundsMin[1] + m_boundsMax[1]), 0.5f * (m_boundsMin[2] + m_boundsMax[2]) };
		for (int axis = 0; axis < 3; ++axis)
		{
			m_scatterMin[axis] = 1.0e30f;
			m_scatterMax[axis] = -1.0e30f;
		}
		for (size_t k = 0; k + 16 <= m_scatter.size(); k += 16)
		{
			const float* m = &m_scatter[k];
			const float scale = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
			for (int axis = 0; axis < 3; ++axis)
			{
				const float at = m[axis] * c[0] + m[4 + axis] * c[1] + m[8 + axis] * c[2] + m[12 + axis];
				m_scatterMin[axis] = std::min(m_scatterMin[axis], at - m_scatterRadius * scale);
				m_scatterMax[axis] = std::max(m_scatterMax[axis], at + m_scatterRadius * scale);
			}
		}
	}

	// Its box in the camera's frustum, and some of it within reach of the focus (set_scatter_focus)
	bool MeshComponent3D_Bgfx::scatter_seen()
	{
		scatter_box();
		if (!m_scatterBoxed || m_scatter.empty()) return false;
		float center[3], extent[3];
		for (int axis = 0; axis < 3; ++axis)
		{
			center[axis] = 0.5f * (m_scatterMin[axis] + m_scatterMax[axis]);
			extent[axis] = 0.5f * (m_scatterMax[axis] - m_scatterMin[axis]);
		}
		const CullFrustum& frustum = s_cullFrusta[0];
		if (!frustum.valid) return true;
		const float reach = m_scatterReach * s_scatterScale.load(std::memory_order_relaxed);
		float focus[3];
		const float* from = scatter_from(focus);
		float nearest = 0.0f;   // the focus to the box, squared
		for (int axis = 0; axis < 3; ++axis)
		{
			const float d = std::max(0.0f, std::fabs(from[axis] - center[axis]) - extent[axis]);
			nearest += d * d;
		}
		if (reach <= 0.0f || nearest > reach * reach) return false;
		for (const auto& plane : frustum.planes)
		{
			const float distance = plane[0] * center[0] + plane[1] * center[1] + plane[2] * center[2] + plane[3];
			const float radius = std::fabs(plane[0]) * extent[0] + std::fabs(plane[1]) * extent[1] + std::fabs(plane[2]) * extent[2];
			if (distance + radius < 0.0f) return false;
		}
		return true;
	}

	bool MeshComponent3D_Bgfx::render_scatter(bgfx::ViewId viewId, bgfx::ProgramHandle program, bool alphaToCoverage)
	{
		// (the caller tested drawn_in_main_view)
		if (m_scatter.empty() || !bgfx::isValid(program) || !m_scatterBoxed) return true;
		const CullFrustum& frustum = s_cullFrusta[0];
		const float scale = s_scatterScale.load(std::memory_order_relaxed);
		const float reach = m_scatterReach * scale, grow = m_scatterGrow * scale;
		const float c[3] = { 0.5f * (m_boundsMin[0] + m_boundsMax[0]), 0.5f * (m_boundsMin[1] + m_boundsMax[1]), 0.5f * (m_boundsMin[2] + m_boundsMax[2]) };
		// the copies seen, each with how grown it is (1 inside the reach's last 'grow' meters, down to 0 at the reach) and its
		// distance from the focus
		struct Seen { uint32_t k; float grown, d; };
		thread_local std::vector<Seen> seen;
		seen.clear();
		float focus[3];
		const float* from = scatter_from(focus);
		// the planes the copies are tested against: none when the patch's box is wholly inside the frustum (each plane's
		// length once, not per copy)
		float planes[6][4];
		int planeCount = 0;
		if (frustum.valid)
		{
			float center[3], extent[3];
			for (int axis = 0; axis < 3; ++axis)
			{
				center[axis] = 0.5f * (m_scatterMin[axis] + m_scatterMax[axis]);
				extent[axis] = 0.5f * (m_scatterMax[axis] - m_scatterMin[axis]);
			}
			for (const auto& plane : frustum.planes)
			{
				const float distance = plane[0] * center[0] + plane[1] * center[1] + plane[2] * center[2] + plane[3];
				const float radius = std::fabs(plane[0]) * extent[0] + std::fabs(plane[1]) * extent[1] + std::fabs(plane[2]) * extent[2];
				if (distance - radius >= 0.0f) continue;   // the whole box on its inner side
				const float len = std::sqrt(plane[0] * plane[0] + plane[1] * plane[1] + plane[2] * plane[2]);
				if (len <= 0.0f) continue;
				for (int i = 0; i < 4; ++i) planes[planeCount][i] = plane[i] / len;
				++planeCount;
			}
		}
		const float density = s_scatterDensity.load(std::memory_order_relaxed);
		for (size_t k = 0; k + 16 <= m_scatter.size(); k += 16)
		{
			// the density's share of the copies: a hash of its place in the list, the same every frame
			if (density < 1.0f && ((static_cast<uint32_t>(k / 16) * 2654435761u) >> 8) * (1.0f / 16777216.0f) >= density) continue;
			const float* m = &m_scatter[k];
			const float dx = m[12] - from[0], dy = m[13] - from[1], dz = m[14] - from[2];
			const float d2 = dx * dx + dy * dy + dz * dz;
			if (d2 > reach * reach) continue;
			const float scale = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
			const float at[3] = { m[0] * c[0] + m[4] * c[1] + m[8] * c[2] + m[12], m[1] * c[0] + m[5] * c[1] + m[9] * c[2] + m[13],
				m[2] * c[0] + m[6] * c[1] + m[10] * c[2] + m[14] };
			bool outside = false;
			for (int p = 0; p < planeCount && !outside; ++p)
			{
				outside = planes[p][0] * at[0] + planes[p][1] * at[1] + planes[p][2] * at[2] + planes[p][3] < -m_scatterRadius * scale;
			}
			if (outside) continue;
			const float d = std::sqrt(d2);
			const float grown = grow > 0.0f ? std::clamp((reach - d) / grow, 0.0f, 1.0f) : 1.0f;
			if (grown <= 0.01f) continue;
			seen.push_back({ static_cast<uint32_t>(k), grown, d });
		}
		if (seen.empty()) return true;
		// Nearest first: the near plants write depth before the far ones behind them are shaded, so the far ones fail the
		// depth test instead of running the cutout shader (on a phone among dense grass: 31.5 to 31.0 ms a frame)
		std::sort(seen.begin(), seen.end(), [](const Seen& a, const Seen& b) { return a.d < b.d; });
		// The patch's place in the main view's nearest-first order (its nearest corner, in centimeters): sorted among the
		// other models, not ahead of them all (sort key 0), so trees and characters in front of it hide its pixels
		uint32_t sortDepth = 0;
		if (s_sortValid)
		{
			float nearest = 4.0e7f;
			for (int corner = 0; corner < 8; ++corner)
			{
				const float p[3] = { (corner & 1) ? m_scatterMax[0] : m_scatterMin[0], (corner & 2) ? m_scatterMax[1] : m_scatterMin[1],
					(corner & 4) ? m_scatterMax[2] : m_scatterMin[2] };
				nearest = std::min(nearest, std::fabs(s_sortRow[0] * p[0] + s_sortRow[1] * p[1] + s_sortRow[2] * p[2] + s_sortRow[3]));
			}
			sortDepth = static_cast<uint32_t>(std::clamp(nearest * 100.0f, 0.0f, 4.0e9f));
		}
		const uint16_t stride = 64;
		const uint32_t count = static_cast<uint32_t>(seen.size());
		if (bgfx::getAvailInstanceDataBuffer(count, stride) < count) return false;
		bgfx::InstanceDataBuffer instances;
		bgfx::allocInstanceDataBuffer(&instances, count, stride);
		float* out = reinterpret_cast<float*>(instances.data);
		for (const Seen& copy : seen)
		{
			const float* m = &m_scatter[copy.k];
			const float grown = copy.grown;
			const float g = grown < 1.0f ? grown * grown * (3.0f - 2.0f * grown) : 1.0f;   // (smooth)
			for (int i = 0; i < 12; ++i) out[i] = m[i] * g;   // its axes shrunk: it grows out of its foot
			for (int i = 12; i < 16; ++i) out[i] = m[i];
			out += 16;
		}
		static const bool noCull = std::getenv("PAKAL_NO_CULL") != nullptr;
		for (const auto& sub : m_subMeshes)
		{
			if (sub.blend != MaterialBlend::Opaque && sub.blend != MaterialBlend::AlphaTest) continue;
			bgfx::setInstanceDataBuffer(&instances);
			bgfx::setVertexBuffer(0, m_vertexBuffer);
			bgfx::setIndexBuffer(m_indexBuffer, sub.indexStart, sub.indexCount);
			const bool cutout = sub.blend == MaterialBlend::AlphaTest;
			const bool coverage = cutout && alphaToCoverage;
			const float material[4] = { cutout ? 0.5f : 0.0f, 0.0f, 0.0f, coverage ? -1.0f : 0.0f };
			bind_material(sub, false, material);
			// the cover reads the sun's shadow once a pixel, not through the filter (a phone is held by the cover's pixels;
			// PAKAL_COVER_SHADOW_FILTER=1 keeps the filter, to compare)
			static const bool coverFilter = std::getenv("PAKAL_COVER_SHADOW_FILTER") && std::string(std::getenv("PAKAL_COVER_SHADOW_FILTER")) == "1";
			if (!coverFilter)
			{
				const float single[4] = { 1.0f, s_shadowFilter[1], s_shadowFilter[2], s_shadowFilter[3] };
				bgfx::setUniform(s_shadowFilterUniform, single);
			}
			bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LESS
				| (coverage ? BGFX_STATE_BLEND_ALPHA_TO_COVERAGE : 0)
				| BGFX_STATE_MSAA | ((sub.doubleSided && !(s_cullOpaque && sub.blend == MaterialBlend::Opaque)) || noCull ? 0ull : BGFX_STATE_CULL_CW));
			bgfx::submit(viewId, variant_for(program, sub), sortDepth);
			s_passStats[1].triangles += sub.indexCount / 3 * count;
		}
		s_passStats[1].models += count;
		return true;
	}

	void MeshComponent3D_Bgfx::render(bgfx::ViewId viewId, bgfx::ProgramHandle program, bool transparentPass, bool alphaToCoverage)
	{
		// blended in the transparent pass (one cut away stays solid: its cut, not its alpha, fades it)
		const bool faded = m_opacity < 0.995f && !m_fadeDither && !m_fadeCut;
		const bool dithered = m_opacity < 0.995f && m_fadeDither;  // solid, with a share of its pixels left out
		if (m_fadeCut && m_opacity < 0.995f && !transparentPass)
		{
			// solid, cut at a height that falls from its top to 'keep' over its base as it fades
			float center[3], extent[3];
			get_world_box(center, extent);
			const float base = center[1] - extent[1], top = center[1] + extent[1];
			const float t = std::clamp((1.0f - m_opacity) / std::max(0.01f, 1.0f - m_cutFloor), 0.0f, 1.0f);
			const float height = top - t * (top - std::min(top, base + m_cutKeep));
			m_cutUniform[0] = height;
			m_cutUniform[1] = m_cutRim;
			m_cutUniform[2] = 0.0f;
			m_cutUniform[3] = 1.0f;
		}
		if (hidden() || !m_loaded || m_shadowOnly || !bgfx::isValid(program) || (transparentPass && !m_hasTransparent && !faded)
			|| !m_scatter.empty() || outside_frustum(0))
		{
			return;
		}

		// The transform goes into bgfx's per-frame cache once; every submesh points at it.
		// submit() discards the draw state, so transform and vertex buffer are set for each submesh.
		uint32_t transformCache = 0;
		uint16_t transformCount = 1;
		if (m_skinned)
		{
			// Palette already includes the object transform
			transformCount = static_cast<uint16_t>(m_palette.size());
			transformCache = bgfx::setTransform(m_paletteMatrices.data(), transformCount);
		}
		else
		{
			set_transform();
			transformCache = bgfx::setTransform(m_transform);
		}
		// Front faces are counter-clockwise (right-handed camera); PAKAL_NO_CULL is a debug override
		static const bool noCull = std::getenv("PAKAL_NO_CULL") != nullptr;
		const uint64_t cullState = noCull ? 0ull : BGFX_STATE_CULL_CW;
		// Its distance in front of the camera, in centimeters: the main view draws the nearest first
		uint32_t sortDepth = 0;
		if (s_sortValid && !transparentPass)
		{
			float center[3], extent[3];
			get_world_box(center, extent);
			const float along = s_sortRow[0] * center[0] + s_sortRow[1] * center[1] + s_sortRow[2] * center[2] + s_sortRow[3];
			sortDepth = static_cast<uint32_t>(std::clamp(std::fabs(along) * 100.0f, 0.0f, 4.0e9f));
		}

		// Foliage thinned with distance from the cover's focus (set_foliage_lod): the share of its leaf cards drawn, in steps
		const int foliageStep = transparentPass ? kThinSteps : foliage_step();
		const bool cutOn = m_fadeCut && m_opacity < 0.995f && !transparentPass;
		// the turned nodes' matrices (spin_node): the model's times each node's turn, in the frame's cache once
		thread_local std::vector<uint32_t> spinCaches;
		thread_local std::vector<IndexRun> runs;
		spinCaches.clear();
		if (!m_skinned)
		{
			for (const Spin& spin : m_spins)
			{
				float world[16];
				bx::mtxMul(world, spin.matrix, m_transform);   // (bx: the left one applies first)
				spinCaches.push_back(bgfx::setTransform(world));
			}
		}

		// A faded model draws its solid materials blended, without writing depth: a depth pass of its own first would hide
		// whatever blended thing is behind it (a faded tree, particles, glass). A tree's crown split off at load (sharesFrom)
		// is drawn first: seen from above it hides most of the rest, whose pixels the depth test then spares
		thread_local std::vector<const SubMesh*> order;
		order.clear();
		for (const auto& sub : m_subMeshes) if (sub.sharesFrom >= 0) order.push_back(&sub);
		for (const auto& sub : m_subMeshes) if (sub.sharesFrom < 0) order.push_back(&sub);
		for (const SubMesh* drawnSub : order)
		{
			const SubMesh& sub = *drawnSub;
			// A faded instance draws its solid materials blended too, in the transparent pass
			const bool fadedSolid = faded && (sub.blend == MaterialBlend::Opaque || sub.blend == MaterialBlend::AlphaTest);
			const bool blended = fadedSolid || sub.blend == MaterialBlend::Alpha || sub.blend == MaterialBlend::Additive
				|| sub.blend == MaterialBlend::Multiply;
			if (blended != transparentPass)
			{
				continue;
			}

			// both sides: as the material says (but an opaque one when the game culls them, set_cull_opaque), and always while
			// cut away (its walls' inside shows)
			const bool cutAway = m_fadeCut && m_opacity < 0.995f;
			const bool bothSides = cutAway || (sub.doubleSided && !(s_cullOpaque && sub.blend == MaterialBlend::Opaque));
			uint64_t state = BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LESS | BGFX_STATE_MSAA
				| (bothSides ? 0ull : cullState);
			// u_material: x = alpha test reference (0 = off), y = keep the texture alpha, z = unlit, w = dithered opacity (0 = off)
			float material[4] = { 0.0f, 0.0f, 0.0f, dithered ? std::max(0.05f, m_opacity) : 0.0f };
			switch (sub.blend)
			{
			case MaterialBlend::Opaque:
			case MaterialBlend::AlphaTest:
				if (fadedSolid)
				{
					state |= BGFX_STATE_BLEND_ALPHA; // no depth write: what is behind shows through
					material[0] = sub.blend == MaterialBlend::AlphaTest ? 0.5f : 0.0f;
					material[1] = 1.0f;
					// mostly see-through: the shader's flat, cheap lighting (a building that fills the screen blends layers of it)
					static const bool fullLight = std::getenv("PAKAL_FADE_FULL_LIGHT") != nullptr;   // debug: the old cost
					if (m_opacity < 0.7f && !fullLight) material[2] = 2.0f;
					break;
				}
				state |= BGFX_STATE_WRITE_A | BGFX_STATE_WRITE_Z;
				material[0] = sub.blend == MaterialBlend::AlphaTest ? 0.5f : 0.0f;
				if (alphaToCoverage && material[0] > 0.0f && !dithered && !cutAway)
				{
					state |= BGFX_STATE_BLEND_ALPHA_TO_COVERAGE;
					material[3] = -1.0f;
				}
				break;
			case MaterialBlend::Alpha:
				state |= BGFX_STATE_BLEND_ALPHA;
				material[1] = 1.0f;
				break;
			case MaterialBlend::Additive:
				state |= BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_ONE);
				material[1] = 1.0f;
				material[2] = 1.0f;
				break;
			case MaterialBlend::Multiply:
				state |= BGFX_STATE_BLEND_MULTIPLY;
				material[2] = 1.0f;
				break;
			}

			// cut away: a submesh wholly above the cut is not drawn at all (a tree's crown of thousands of cards, each pixel of
			// which the shader would discard); it still casts its shadow (render_depth)
			if (cutOn && sub.boxed && !m_skinned)
			{
				// the box's lowest world height: the transform's height row against each axis's nearer end
				float lowest = m_transform[13];
				for (int a = 0; a < 3; ++a) lowest += std::min(m_transform[a * 4 + 1] * sub.boxMin[a], m_transform[a * 4 + 1] * sub.boxMax[a]);
				if (lowest >= m_cutUniform[0]) continue;
			}
			// a turned node's indices with its own matrix (spin_node), the rest with the model's
			if (!spinCaches.empty())
			{
				runs_of(size_t(drawnSub - m_subMeshes.data()), runs);
				if (!runs.empty())
				{
					for (const IndexRun& run : runs)
					{
						bgfx::setTransform(run.spin < 0 ? transformCache : spinCaches[size_t(run.spin)], 1);
						bgfx::setVertexBuffer(0, m_vertexBuffer);
						bgfx::setIndexBuffer(m_indexBuffer, run.start, run.count);
						bind_material(sub, faded, material);
						bgfx::setState(state);
						bgfx::submit(viewId, variant_for(program, sub), sortDepth);
					}
					s_passStats[transparentPass ? 2 : 1].triangles += sub.indexCount / 3;
					continue;
				}
			}
			// a far tree's leaf cards: a share of them (set_foliage_lod)
			uint32_t drawnIndices = sub.indexCount;
			if (!sub.thinCounts.empty() && foliageStep < kThinSteps) drawnIndices = sub.thinCounts[size_t(foliageStep)];
			bgfx::setTransform(transformCache, transformCount);
			bgfx::setVertexBuffer(0, m_vertexBuffer);
			bgfx::setIndexBuffer(m_indexBuffer, sub.indexStart, drawnIndices);
			bind_material(sub, faded, material);
			bgfx::setState(state);
			bgfx::submit(viewId, variant_for(program, sub), sortDepth);
			s_passStats[transparentPass ? 2 : 1].triangles += drawnIndices / 3;
		}
		++s_passStats[transparentPass ? 2 : 1].models;
	}

	void MeshComponent3D_Bgfx::render_alone(bgfx::ViewId viewId, bgfx::ProgramHandle program)
	{
		// what the scene's frame set, put back after
		const bool visible = m_visible;
		const CullFrustum cull = s_cullFrusta[0];
		const bool sortValid = s_sortValid;
		float shadowParams[4], giOrigin[4], clouds[4], lightmap[3];
		std::copy(s_shadowParams, s_shadowParams + 4, shadowParams);
		std::copy(s_giOrigin, s_giOrigin + 4, giOrigin);
		std::copy(s_clouds, s_clouds + 4, clouds);
		std::copy(m_lightmapRect, m_lightmapRect + 3, lightmap);
		m_visible = true;
		s_cullFrusta[0].valid = false;
		s_sortValid = false;
		std::fill(s_shadowParams, s_shadowParams + 4, 0.0f);
		s_giOrigin[3] = 0.0f;
		std::fill(s_clouds, s_clouds + 4, 0.0f);
		m_lightmapRect[0] = 0.0f;
		if (m_skinned) update(0.0f, true);   // its pose (a model never drawn has none yet)
		render(viewId, program, false);
		render(viewId, program, true);
		m_visible = visible;
		s_cullFrusta[0] = cull;
		s_sortValid = sortValid;
		std::copy(shadowParams, shadowParams + 4, s_shadowParams);
		std::copy(giOrigin, giOrigin + 4, s_giOrigin);
		std::copy(clouds, clouds + 4, s_clouds);
		std::copy(lightmap, lightmap + 3, m_lightmapRect);
	}

	bool MeshComponent3D_Bgfx::spin_node(const std::string& name, const float axis[3], float radians)
	{
		if (m_skinned || !m_nodeParts) return false;
		const auto found = m_nodeParts->byName.find(name);
		if (found == m_nodeParts->byName.end()) return false;
		const NodePart& part = m_nodeParts->parts[found->second];
		auto spin = std::find_if(m_spins.begin(), m_spins.end(), [&](const Spin& s) { return s.part == found->second; });
		if (spin == m_spins.end())
		{
			// a node inside or around one already turned: their runs overlap (which turn would its meshes take?)
			for (const Spin& other : m_spins)
			{
				const NodePart& turned = m_nodeParts->parts[other.part];
				if (part.first < turned.end && turned.first < part.end) return false;
			}
		}
		// the axis in the model's frame: the node's axes (the file's rotations above it) times the one given
		float a[3];
		for (int r = 0; r < 3; ++r) a[r] = part.basis[r] * axis[0] + part.basis[3 + r] * axis[1] + part.basis[6 + r] * axis[2];
		const float length = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
		if (!(length > 1e-6f)) return false;
		if (radians == 0.0f)
		{
			if (spin != m_spins.end()) m_spins.erase(spin);
			return true;
		}
		if (spin == m_spins.end())
		{
			m_spins.push_back(Spin{ found->second, {} });
			spin = m_spins.end() - 1;
		}
		for (float& v : a) v /= length;
		// a turn about 'a' through the centre: m = T(c) R T(-c), column-major (m[column * 4 + row])
		const float c = std::cos(radians), s = std::sin(radians), t = 1.0f - c;
		const float R[3][3] = {   // R[row][column]
			{ t * a[0] * a[0] + c, t * a[0] * a[1] - s * a[2], t * a[0] * a[2] + s * a[1] },
			{ t * a[0] * a[1] + s * a[2], t * a[1] * a[1] + c, t * a[1] * a[2] - s * a[0] },
			{ t * a[0] * a[2] - s * a[1], t * a[1] * a[2] + s * a[0], t * a[2] * a[2] + c } };
		float* m = spin->matrix;
		for (int col = 0; col < 3; ++col)
		{
			for (int row = 0; row < 3; ++row) m[col * 4 + row] = R[row][col];
			m[col * 4 + 3] = 0.0f;
		}
		for (int row = 0; row < 3; ++row)
		{
			m[12 + row] = part.center[row] - (R[row][0] * part.center[0] + R[row][1] * part.center[1] + R[row][2] * part.center[2]);
		}
		m[15] = 1.0f;
		return true;
	}

	bool MeshComponent3D_Bgfx::node_spin_matrix(const std::string& name, float out16[16]) const
	{
		if (m_skinned || !m_nodeParts) return false;
		const auto found = m_nodeParts->byName.find(name);
		if (found == m_nodeParts->byName.end()) return false;
		for (const Spin& spin : m_spins)
		{
			if (spin.part == found->second)
			{
				std::copy(spin.matrix, spin.matrix + 16, out16);
				return true;
			}
		}
		bx::mtxIdentity(out16);
		return true;
	}

	void MeshComponent3D_Bgfx::runs_of(size_t subIndex, std::vector<IndexRun>& out) const
	{
		out.clear();
		if (m_spins.empty() || !m_nodeParts || subIndex >= m_subMeshes.size()) return;
		for (size_t k = 0; k < m_spins.size(); ++k)
		{
			const NodePart& part = m_nodeParts->parts[m_spins[k].part];
			for (uint32_t r = part.first; r < part.end; ++r)
			{
				const NodeRange& range = m_nodeParts->ranges[r];
				if (range.count > 0 && range.sub == subIndex) out.push_back({ range.start, range.count, int(k) });
			}
		}
		if (out.empty()) return;
		std::sort(out.begin(), out.end(), [](const IndexRun& x, const IndexRun& y) { return x.start < y.start; });
		// the model's own runs in the gaps (neighbouring meshes of one node merged into one draw)
		const SubMesh& sub = m_subMeshes[subIndex];
		std::vector<IndexRun> all;
		uint32_t at = sub.indexStart;
		for (const IndexRun& run : out)
		{
			if (run.start > at) all.push_back({ at, run.start - at, -1 });
			if (!all.empty() && all.back().spin == run.spin && all.back().start + all.back().count == run.start) all.back().count += run.count;
			else all.push_back(run);
			at = run.start + run.count;
		}
		if (sub.indexStart + sub.indexCount > at) all.push_back({ at, sub.indexStart + sub.indexCount - at, -1 });
		out.swap(all);
	}

	void MeshComponent3D_Bgfx::set_keep_pick_geometry(bool keep)
	{
		s_keepPick = keep;
	}

	bool MeshComponent3D_Bgfx::ray_hit(const float origin[3], const float direction[3], float& distance, float normal[3])
	{
		if (!m_pick || m_pick->indices.size() < 3) return false;
		set_transform();
		float inverse[16];
		bx::mtxInverse(inverse, m_transform);
		// the ray in the model's units (its direction not made unit: the parameter along it is the same in both spaces)
		float o[3], d[3];
		for (int i = 0; i < 3; ++i)
		{
			o[i] = inverse[i] * origin[0] + inverse[4 + i] * origin[1] + inverse[8 + i] * origin[2] + inverse[12 + i];
			d[i] = inverse[i] * direction[0] + inverse[4 + i] * direction[1] + inverse[8 + i] * direction[2];
		}
		// its box first: most rays miss most models
		float enter = -1e30f, leave = 1e30f;
		for (int i = 0; i < 3; ++i)
		{
			if (std::fabs(d[i]) < 1e-12f)
			{
				if (o[i] < m_boundsMin[i] || o[i] > m_boundsMax[i]) return false;
				continue;
			}
			float t0 = (m_boundsMin[i] - o[i]) / d[i], t1 = (m_boundsMax[i] - o[i]) / d[i];
			if (t0 > t1) std::swap(t0, t1);
			enter = std::max(enter, t0);
			leave = std::min(leave, t1);
			if (enter > leave || leave < 0.0f) return false;
		}
		// the nearest triangle (Moller-Trumbore, both sides)
		const std::vector<float>& p = m_pick->positions;
		const std::vector<uint32_t>& index = m_pick->indices;
		float best = 1e30f;
		size_t hit = SIZE_MAX;
		for (size_t t = 0; t + 2 < index.size(); t += 3)
		{
			const float* a = &p[size_t(index[t]) * 3];
			const float* b = &p[size_t(index[t + 1]) * 3];
			const float* c = &p[size_t(index[t + 2]) * 3];
			const float e1[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, e2[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
			const float q[3] = { d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0] };
			const float det = e1[0] * q[0] + e1[1] * q[1] + e1[2] * q[2];
			if (std::fabs(det) < 1e-12f) continue;
			const float inv = 1.0f / det;
			const float s[3] = { o[0] - a[0], o[1] - a[1], o[2] - a[2] };
			const float u = (s[0] * q[0] + s[1] * q[1] + s[2] * q[2]) * inv;
			if (u < 0.0f || u > 1.0f) continue;
			const float r[3] = { s[1] * e1[2] - s[2] * e1[1], s[2] * e1[0] - s[0] * e1[2], s[0] * e1[1] - s[1] * e1[0] };
			const float v = (d[0] * r[0] + d[1] * r[1] + d[2] * r[2]) * inv;
			if (v < 0.0f || u + v > 1.0f) continue;
			const float along = (e2[0] * r[0] + e2[1] * r[1] + e2[2] * r[2]) * inv;
			if (along > 1e-5f && along < best)
			{
				best = along;
				hit = t;
			}
		}
		if (hit == SIZE_MAX) return false;
		// the point and the triangle in render space
		auto world = [&](const float* v, float out[3])
		{
			for (int i = 0; i < 3; ++i) out[i] = m_transform[i] * v[0] + m_transform[4 + i] * v[1] + m_transform[8 + i] * v[2] + m_transform[12 + i];
		};
		const float at[3] = { o[0] + d[0] * best, o[1] + d[1] * best, o[2] + d[2] * best };
		float point[3], a[3], b[3], c[3];
		world(at, point);
		world(&p[size_t(index[hit]) * 3], a);
		world(&p[size_t(index[hit + 1]) * 3], b);
		world(&p[size_t(index[hit + 2]) * 3], c);
		const float e1[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, e2[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
		float n[3] = { e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0] };
		const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
		if (length < 1e-12f) return false;
		const float facing = (n[0] * direction[0] + n[1] * direction[1] + n[2] * direction[2]) > 0.0f ? -1.0f : 1.0f;
		for (int i = 0; i < 3; ++i) normal[i] = n[i] / length * facing;
		distance = std::sqrt((point[0] - origin[0]) * (point[0] - origin[0]) + (point[1] - origin[1]) * (point[1] - origin[1])
			+ (point[2] - origin[2]) * (point[2] - origin[2]));
		return true;
	}
}
