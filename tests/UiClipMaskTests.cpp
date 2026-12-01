// UiClipMaskTests: the interface's clip mask (source/bgfx/UiClipMask.h), the stencil plan behind RmlUi's
// EnableClipMask / RenderToClipMask. The bgfx renderer had none, so an element with overflow or clip inside a
// transformed parent (a panel centred with translate(-50%,-50%), a scaled or rotated one) was not cut at all: its rows
// ran past its edge. Here the plan's draws run on a small stencil buffer kept by the test, with bgfx's rules (REPLACE puts
// the reference, INCR adds one, EQUAL draws only where the value is the reference), and the pixels that would then be
// drawn are compared with the mask RmlUi asked for. No GPU.
#include "bgfx/UiClipMask.h"

#include <cstdio>
#include <functional>
#include <vector>

using namespace Pakal;

static int failures = 0;

static void check(bool condition, const char* what)
{
	std::printf("%s %s\n", condition ? "ok  " : "FAIL", what);
	if (!condition) ++failures;
}

namespace
{
	constexpr int N = 8;
	using Shape = std::function<bool(int, int)>;

	struct Stencil
	{
		uint8_t value[N][N] = {};

		void run(const std::vector<UiClipMask::Draw>& draws, const Shape& geometry)
		{
			for (const auto& draw : draws)
				for (int y = 0; y < N; ++y)
					for (int x = 0; x < N; ++x)
					{
						if (!draw.fullscreen && !geometry(x, y)) continue;
						uint8_t& v = value[y][x];
						if (draw.testEqual && v != draw.ref) continue;
						v = draw.increment ? uint8_t(v < 255 ? v + 1 : 255) : draw.ref;
					}
		}

		// the pixels an element drawn now would cover: those equal to the mask's reference
		bool drawn(int x, int y, uint8_t ref) const { return value[y][x] == ref; }
	};

	bool same(const Stencil& stencil, uint8_t ref, const Shape& expected)
	{
		for (int y = 0; y < N; ++y)
			for (int x = 0; x < N; ++x)
				if (stencil.drawn(x, y, ref) != expected(x, y)) return false;
		return true;
	}

	// a panel, its scrolled list and a nested box, as RmlUi would send them (any shape: a rotated panel is not a rectangle)
	const Shape panel = [](int x, int y) { return x >= 1 && x <= 6 && y >= 1 && y <= 6; };
	const Shape list = [](int x, int y) { return x >= 3 && y >= 0 && y <= 4; };
	const Shape box = [](int x, int y) { return x + y <= 8; };
}

int main()
{
	{
		Stencil stencil;
		UiClipMask mask;
		stencil.run(mask.apply(UiClipMask::Op::Set), panel);
		check(same(stencil, mask.ref(), panel), "Set: only the panel is drawn");
	}
	{
		Stencil stencil;
		UiClipMask mask;
		stencil.run(mask.apply(UiClipMask::Op::SetInverse), panel);
		check(same(stencil, mask.ref(), [](int x, int y) { return !panel(x, y); }), "SetInverse: everything but the panel");
	}
	{
		Stencil stencil;
		UiClipMask mask;
		stencil.run(mask.apply(UiClipMask::Op::Set), panel);
		stencil.run(mask.apply(UiClipMask::Op::Intersect), list);
		check(same(stencil, mask.ref(), [](int x, int y) { return panel(x, y) && list(x, y); }),
			"Intersect: the list inside the panel, not the list's part outside it");
		stencil.run(mask.apply(UiClipMask::Op::Intersect), box);
		check(same(stencil, mask.ref(), [](int x, int y) { return panel(x, y) && list(x, y) && box(x, y); }),
			"a second Intersect: inside all three");
	}
	{
		// a new mask over what the last one left (higher values from its intersections): none of it shows through
		Stencil stencil;
		UiClipMask mask;
		stencil.run(mask.apply(UiClipMask::Op::Set), panel);
		stencil.run(mask.apply(UiClipMask::Op::Intersect), list);
		stencil.run(mask.apply(UiClipMask::Op::Intersect), box);
		stencil.run(mask.apply(UiClipMask::Op::Set), box);
		check(same(stencil, mask.ref(), box), "Set after nested masks: the new mask alone");
		stencil.run(mask.apply(UiClipMask::Op::SetInverse), list);
		stencil.run(mask.apply(UiClipMask::Op::Intersect), panel);
		check(same(stencil, mask.ref(), [](int x, int y) { return !list(x, y) && panel(x, y); }),
			"SetInverse then Intersect: the panel outside the list");
	}
	{
		// 8 bits: deeper than 254 the mask stays wider than asked, never empty and never wrapping to another region
		Stencil stencil;
		UiClipMask mask;
		stencil.run(mask.apply(UiClipMask::Op::Set), panel);
		for (int i = 0; i < 300; ++i) stencil.run(mask.apply(UiClipMask::Op::Intersect), panel);
		check(mask.ref() == 255 && same(stencil, mask.ref(), panel), "300 nested intersections of the panel: still the panel");
	}
	{
		UiClipMask mask;
		check(mask.apply(UiClipMask::Op::Intersect).empty(), "Intersect with no mask yet draws nothing");
	}
	std::printf(failures ? "%d failed\n" : "all passed\n", failures);
	return failures ? 1 : 0;
}
