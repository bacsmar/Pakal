///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: BgfxEnvironment.h
// Purpose: The environment cube the reflections read (image-based lighting): the sky drawn into a cube, then blurred
//          down its mips as surfaces of growing roughness reflect it. Made again when the sky changes, a step a frame.
///////////////////////////////////////////////////////////////////////////////////////////////////////
#pragma once

#include "EnvironmentRules.h"

#include <bgfx/bgfx.h>

#include <functional>
#include <vector>

namespace Pakal
{
	class BgfxEnvironment
	{
	public:
		using ProgramLoader = std::function<bgfx::ProgramHandle(const char* vertex, const char* fragment)>;

		// 'size': texels a face side (64 on a phone, 128 on a computer). 'load' makes its programs (vs_sky with fs_env_sky:
		// the sky and the ground's light; with fs_env_filter: one mip's blur), after its uniforms (GL finds a program's
		// uniforms when it links). The sky's cube to draw them on; the six views [firstView, firstView + 6) it renders in,
		// which must run before the scene's.
		bool create(uint16_t size, const ProgramLoader& load, bgfx::VertexBufferHandle vb, bgfx::IndexBufferHandle ib,
			bgfx::ViewId firstView);
		void destroy();

		// A frame's step: with the sky's uniforms already set (u_skyTop, u_skyHorizon, u_skySun, u_skySunColor), draws the
		// raw sky's six faces, or one mip of the blurred cube; nothing once it is made and the sky has not moved since.
		// 'inputs': what the sky is now (a capture starts when it moved enough from the last one).
		void update(const EnvironmentInputs& inputs);

		// Made at least once (the reflections can read it)
		bool ready() const { return m_ready; }
		bgfx::TextureHandle texture() const { return m_filtered; }
		// The last mip the shaders read (the roughest)
		float last_mip() const { return float(m_mips - 1); }
		bool capturing() const { return m_step >= 0; }

	private:
		void draw_faces(bgfx::FrameBufferHandle const* faces, bgfx::ProgramHandle program, uint16_t size, bool readsSource);

		uint16_t m_size = 0;
		int m_mips = 0;
		float m_sourceLastMip = 0.0f;   // the raw sky's last mip (0 where bgfx cannot make its mips)
		bgfx::TextureFormat::Enum m_format = bgfx::TextureFormat::RGBA8;
		bgfx::TextureHandle m_source = BGFX_INVALID_HANDLE;     // the raw sky, its mips made by bgfx (each blur reads the level its sample covers)
		bgfx::TextureHandle m_filtered = BGFX_INVALID_HANDLE;   // what the materials read: mip k blurred for roughness k / last
		bgfx::FrameBufferHandle m_sourceFaces[6] = { BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE,
			BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE };
		std::vector<bgfx::FrameBufferHandle> m_filteredFaces;  // [mip * 6 + face]
		bgfx::ProgramHandle m_skyProgram = BGFX_INVALID_HANDLE, m_filterProgram = BGFX_INVALID_HANDLE;
		bgfx::VertexBufferHandle m_vb = BGFX_INVALID_HANDLE;
		bgfx::IndexBufferHandle m_ib = BGFX_INVALID_HANDLE;
		bgfx::UniformHandle m_uGround = BGFX_INVALID_HANDLE, m_uFilter = BGFX_INVALID_HANDLE, m_sSource = BGFX_INVALID_HANDLE;
		bgfx::ViewId m_firstView = 0;
		EnvironmentInputs m_captured;     // what the last capture was made from
		EnvironmentInputs m_capturing;    // what the one under way is made from
		int m_step = -1;                  // -1: idle; 0: the raw sky; 1..mips: mip step-1 blurred
		bool m_ready = false;
		bool m_created = false;
	};
}
