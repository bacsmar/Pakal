///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: UiClipMask.h
// Purpose: The interface's clip mask on the stencil buffer (RmlUi's EnableClipMask / RenderToClipMask): what a
//          transformed element with overflow or clip is cut to, where a scissor rectangle cannot follow it. The plan
//          of draws for each operation, apart from bgfx so it is checked without a GPU (tests/UiClipMaskTests).
///////////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once
#include <cstdint>
#include <vector>

namespace Pakal
{
	// The stencil is cleared by a draw over the whole screen, not by a clear: the interface's view draws in order over
	// the frame, and bgfx clears a view only before its first draw. As RmlUi's own backends do, a mask is 1 where it
	// holds after Set or SetInverse, and each Intersect raises the pixels inside both by one, so the value drawing tests
	// for is never left anywhere outside the mask.
	class UiClipMask
	{
	public:
		enum class Op { Set, SetInverse, Intersect };

		struct Draw
		{
			bool fullscreen = false;   // the whole screen; else the mask's geometry
			bool testEqual = false;    // drawn only where the stencil equals ref; else everywhere
			bool increment = false;    // adds one where drawn; else puts ref
			uint8_t ref = 0;
		};

		// The draws that make the mask, in order (no colour written)
		std::vector<Draw> apply(Op op)
		{
			std::vector<Draw> draws;
			switch (op)
			{
			case Op::Set:
				draws.push_back({ true, false, false, 0 });
				draws.push_back({ false, false, false, 1 });
				m_ref = 1;
				break;
			case Op::SetInverse:
				draws.push_back({ true, false, false, 1 });
				draws.push_back({ false, false, false, 0 });
				m_ref = 1;
				break;
			case Op::Intersect:
				// 8 bits of stencil: past 254 nested clips the mask stays as it is (wider than asked, never empty)
				if (m_ref == 255 || m_ref == 0) break;
				draws.push_back({ false, true, true, m_ref });
				++m_ref;
				break;
			}
			return draws;
		}

		// The value drawing tests for while the mask is on
		uint8_t ref() const { return m_ref; }

	private:
		uint8_t m_ref = 0;
	};
}
