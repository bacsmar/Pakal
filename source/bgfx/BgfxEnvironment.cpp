///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: BgfxEnvironment.cpp
// Purpose: The environment cube the reflections read (see BgfxEnvironment.h)
///////////////////////////////////////////////////////////////////////////////////////////////////////

#include "BgfxEnvironment.h"

#include "LogMgr.h"

#include <bx/math.h>

namespace Pakal
{
	namespace
	{
		bool cube_target(bgfx::TextureFormat::Enum format)
		{
			const uint32_t wanted = BGFX_CAPS_FORMAT_TEXTURE_CUBE | BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER;
			return (bgfx::getCaps()->formats[format] & wanted) == wanted;
		}
	}

	bool BgfxEnvironment::create(uint16_t size, const ProgramLoader& load, bgfx::VertexBufferHandle vb, bgfx::IndexBufferHandle ib,
		bgfx::ViewId firstView)
	{
		destroy();
		m_firstView = firstView;
		// half floats keep the sun brighter than white (its highlight on chrome); 8 bits where a cube of them cannot be drawn to
		m_format = cube_target(bgfx::TextureFormat::RGBA16F) ? bgfx::TextureFormat::RGBA16F : bgfx::TextureFormat::RGBA8;
		if (!cube_target(m_format))
		{
			LOG_WARNING("[BgfxEnvironment] this GPU cannot draw into a cube: no reflections");
			return false;
		}
		m_size = size;
		m_mips = environment_mips(size);
		m_vb = vb;
		m_ib = ib;
		m_uGround = bgfx::createUniform("u_envGround", bgfx::UniformType::Vec4);
		m_uFilter = bgfx::createUniform("u_envFilter", bgfx::UniformType::Vec4);
		m_sSource = bgfx::createUniform("s_envSource", bgfx::UniformType::Sampler);
		m_skyProgram = load("vs_sky", "fs_env_sky");
		m_filterProgram = load("vs_sky", "fs_env_filter");
		const uint64_t flags = BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_W_CLAMP;
		m_source = bgfx::createTextureCube(size, true, 1, m_format, flags);
		m_filtered = bgfx::createTextureCube(size, true, 1, m_format, flags);
		if (!bgfx::isValid(m_skyProgram) || !bgfx::isValid(m_filterProgram) || !bgfx::isValid(m_source) || !bgfx::isValid(m_filtered))
		{
			LOG_WARNING("[BgfxEnvironment] its programs or cubes could not be made: no reflections");
			destroy();
			return false;
		}
		// the raw sky: bgfx makes its mips after each face is drawn (each blurred sample reads the level its share of the
		// sphere covers); the blurred cube: each mip drawn by itself, nothing made over it
		const bool autoMips = (bgfx::getCaps()->formats[m_format] & BGFX_CAPS_FORMAT_TEXTURE_MIP_AUTOGEN) != 0;
		for (uint16_t face = 0; face < 6; ++face)
		{
			bgfx::Attachment attachment;
			attachment.init(m_source, bgfx::Access::Write, face, 1, 0, autoMips ? BGFX_ATTACHMENT_AUTO_GEN_MIPS : 0);
			m_sourceFaces[face] = bgfx::createFrameBuffer(1, &attachment, false);
		}
		m_filteredFaces.assign(size_t(m_mips) * 6, BGFX_INVALID_HANDLE);
		for (int mip = 0; mip < m_mips; ++mip)
		{
			for (uint16_t face = 0; face < 6; ++face)
			{
				bgfx::Attachment attachment;
				attachment.init(m_filtered, bgfx::Access::Write, face, 1, uint16_t(mip), 0);
				m_filteredFaces[size_t(mip) * 6 + face] = bgfx::createFrameBuffer(1, &attachment, false);
			}
		}
		// the full chain bgfx made down to 1 texel
		int sourceMips = 1;
		for (uint16_t s = size; s > 1; s /= 2) ++sourceMips;
		m_sourceLastMip = autoMips ? float(sourceMips - 1) : 0.0f;
		m_created = true;
		m_ready = false;
		m_step = -1;
		LOG_INFO("[BgfxEnvironment] a %u px cube, %d mips, %s", unsigned(size), m_mips,
			m_format == bgfx::TextureFormat::RGBA16F ? "half floats" : "8 bits");
		return true;
	}

	void BgfxEnvironment::destroy()
	{
		if (m_created)
		{
			for (uint16_t i = 0; i < 6; ++i) bgfx::setViewFrameBuffer(bgfx::ViewId(m_firstView + i), BGFX_INVALID_HANDLE);
		}
		auto drop = [](auto& handle)
		{
			if (bgfx::isValid(handle)) bgfx::destroy(handle);
			handle.idx = bgfx::kInvalidHandle;
		};
		for (auto& face : m_sourceFaces) drop(face);
		for (auto& face : m_filteredFaces) drop(face);
		m_filteredFaces.clear();
		drop(m_source);
		drop(m_filtered);
		drop(m_skyProgram);
		drop(m_filterProgram);
		drop(m_uGround);
		drop(m_uFilter);
		drop(m_sSource);
		m_created = m_ready = false;
		m_step = -1;
	}

	void BgfxEnvironment::draw_faces(bgfx::FrameBufferHandle const* faces, bgfx::ProgramHandle program, uint16_t size, bool readsSource)
	{
		// a 90 degree look along each face; a renderer whose pictures start at the bottom (GL) draws them upside down, so the
		// rows land where the cube's lookup reads them
		const bgfx::Caps* caps = bgfx::getCaps();
		float proj[16];
		bx::mtxProj(proj, 90.0f, 1.0f, 0.05f, 10.0f, caps->homogeneousDepth);
		if (caps->originBottomLeft) proj[5] = -proj[5];
		for (int face = 0; face < 6; ++face)
		{
			float forward[3], up[3];
			environment_face(face, forward, up);
			float view[16];
			bx::mtxLookAt(view, bx::Vec3(0.0f, 0.0f, 0.0f), bx::Vec3(forward[0], forward[1], forward[2]), bx::Vec3(up[0], up[1], up[2]));
			const bgfx::ViewId id = bgfx::ViewId(m_firstView + face);
			bgfx::setViewName(id, "Environment");
			bgfx::setViewFrameBuffer(id, faces[face]);
			bgfx::setViewRect(id, 0, 0, size, size);
			bgfx::setViewClear(id, BGFX_CLEAR_NONE);
			bgfx::setViewTransform(id, view, proj);
			bgfx::setVertexBuffer(0, m_vb);
			bgfx::setIndexBuffer(m_ib);
			if (readsSource) bgfx::setTexture(0, m_sSource, m_source);
			bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
			bgfx::submit(id, program);
		}
	}

	void BgfxEnvironment::update(const EnvironmentInputs& inputs)
	{
		if (!m_created) return;
		if (m_step < 0)
		{
			if (m_ready && !environment_changed(inputs, m_captured)) return;
			m_capturing = inputs;
			m_step = 0;
		}
		if (m_step == 0)
		{
			const float ground[4] = { m_capturing.ground[0], m_capturing.ground[1], m_capturing.ground[2], 0.0f };
			bgfx::setUniform(m_uGround, ground);
			draw_faces(m_sourceFaces, m_skyProgram, m_size, false);
		}
		else
		{
			const int mip = m_step - 1;
			const uint16_t size = uint16_t(std::max(1, m_size >> mip));
			const float filter[4] = { environment_roughness(mip, m_mips), float(m_size), m_sourceLastMip, 0.0f };
			bgfx::setUniform(m_uFilter, filter);
			draw_faces(&m_filteredFaces[size_t(mip) * 6], m_filterProgram, size, true);
		}
		if (++m_step > m_mips)
		{
			m_step = -1;
			m_captured = m_capturing;
			m_ready = true;
		}
	}
}
