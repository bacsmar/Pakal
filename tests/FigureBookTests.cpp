// FigureBookTests: the figures of GraphicsSystem::create_figure (source/bgfx/FigureBook.h) built and removed in the order
// their blocks reach the graphics thread. A destroy given before the create's block ran used to erase the clips on the
// caller's thread at once; the create then wrote them back, so figure_clips answered for a figure that no longer
// existed. A model that failed to load left an empty figure behind. No graphics: the blocks wait in a queue the test runs.
#include "bgfx/FigureBook.h"

#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace Pakal;

namespace
{
	int g_failures = 0;

	void check(bool condition, const char* what)
	{
		std::printf("[%s] %s\n", condition ? "PASS" : "FAIL", what);
		std::fflush(stdout);
		if (!condition) ++g_failures;
	}

	struct Figure { std::unique_ptr<int> mesh; };

	// the graphics thread: the blocks given, run when the test says
	struct Queue
	{
		std::vector<std::function<void()>> blocks;
		void run()
		{
			std::vector<std::function<void()>> now;
			now.swap(blocks);
			for (auto& block : now) block();
		}
	};

	FigureBook<Figure>::Make loads(bool ok)
	{
		return [ok](Figure& figure, FigureBook<Figure>::Clips& clips)
		{
			if (!ok) return false;
			figure.mesh = std::make_unique<int>(7);
			clips = { { "idle", 1.5f }, { "walk", 0.8f } };
			return true;
		};
	}
}

int main()
{
	// made, then gone
	{
		Queue queue;
		FigureBook<Figure> book([&](std::function<void()> block) { queue.blocks.push_back(std::move(block)); });
		const auto handle = book.create(loads(true));
		check(book.clips(handle).empty() && !book.find(handle), "before its block runs, the figure is not there yet");
		queue.run();
		check(book.find(handle) && book.find(handle)->mesh && *book.find(handle)->mesh == 7, "built on the graphics thread");
		check(book.clips(handle).size() == 2 && book.clips(handle)[0].first == "idle", "its clips, asked from any thread");
		book.destroy(handle);
		queue.run();
		check(!book.find(handle) && book.clips(handle).empty(), "destroyed: neither the figure nor its clips remain");
	}

	// made and destroyed in the same frame (before the create's block ran)
	{
		Queue queue;
		FigureBook<Figure> book([&](std::function<void()> block) { queue.blocks.push_back(std::move(block)); });
		const auto handle = book.create(loads(true));
		book.destroy(handle);
		queue.run();
		check(!book.find(handle), "a create and a destroy in one frame: no figure");
		check(book.clips(handle).empty(), "a create and a destroy in one frame: no clips left for it");
	}

	// a model that does not load
	{
		Queue queue;
		FigureBook<Figure> book([&](std::function<void()> block) { queue.blocks.push_back(std::move(block)); });
		const auto handle = book.create(loads(false));
		queue.run();
		check(!book.find(handle), "a model that failed to load leaves no figure");
		check(book.clips(handle).empty(), "... and no clips");
	}

	// handles are not reused; clear takes every figure
	{
		Queue queue;
		FigureBook<Figure> book([&](std::function<void()> block) { queue.blocks.push_back(std::move(block)); });
		const auto a = book.create(loads(true));
		const auto b = book.create(loads(true));
		queue.run();
		check(a != b && book.find(a) && book.find(b), "each figure its own handle");
		book.clear();
		check(!book.find(a) && !book.find(b) && book.clips(a).empty(), "clear: every figure and its clips go");
	}

	std::printf(g_failures ? "%d failed\n" : "all passed\n", g_failures);
	return g_failures ? 1 : 0;
}
