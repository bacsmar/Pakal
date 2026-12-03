///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: FigureBook.h
// Purpose: The figures a game makes through GraphicsSystem::create_figure, by handle. A figure is built, kept and
//          removed only by blocks the graphics thread runs, in the order they were given: a create and a destroy given
//          in the same frame leave nothing behind, and a model that fails to load leaves no figure. Its clips are
//          read there and asked for from any thread (clips). No graphics: the backend gives the way to post a block
//          and the way to build a figure.
///////////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Pakal
{
	template <class Figure> class FigureBook
	{
	public:
		using Handle = uint32_t;
		using Clips = std::vector<std::pair<std::string, float>>;
		// puts a block on the graphics thread, after the ones given before it
		using Post = std::function<void(std::function<void()>)>;
		// graphics thread: builds the figure and names its clips; false when it cannot (nothing is kept)
		using Make = std::function<bool(Figure&, Clips&)>;

		explicit FigureBook(Post post) : m_post(std::move(post)) {}

		// Any thread: the new figure's handle at once; the figure itself once the graphics thread has built it
		Handle create(Make make)
		{
			const Handle handle = m_next++;
			m_post([this, handle, make]()
			{
				Figure figure;
				Clips clips;
				if (!make(figure, clips)) return;
				m_figures.emplace(handle, std::move(figure));
				std::lock_guard<std::mutex> lock(m_clipsLock);
				m_clips[handle] = std::move(clips);
			});
			return handle;
		}

		// Any thread: the figure goes after the blocks given before (its create among them)
		void destroy(Handle handle)
		{
			m_post([this, handle]()
			{
				m_figures.erase(handle);
				std::lock_guard<std::mutex> lock(m_clipsLock);
				m_clips.erase(handle);
			});
		}

		// Graphics thread: the figure, or null (not built yet, failed, or gone)
		Figure* find(Handle handle)
		{
			auto found = m_figures.find(handle);
			return found == m_figures.end() ? nullptr : &found->second;
		}

		// Any thread: its clips' names and lengths in seconds (empty until it is built, and once it is gone)
		Clips clips(Handle handle) const
		{
			std::lock_guard<std::mutex> lock(m_clipsLock);
			auto found = m_clips.find(handle);
			return found == m_clips.end() ? Clips() : found->second;
		}

		// Graphics thread: every figure goes (the system ends)
		void clear()
		{
			m_figures.clear();
			std::lock_guard<std::mutex> lock(m_clipsLock);
			m_clips.clear();
		}

	private:
		Post m_post;
		std::unordered_map<Handle, Figure> m_figures;
		std::atomic<Handle> m_next{ 1 };
		mutable std::mutex m_clipsLock;
		std::unordered_map<Handle, Clips> m_clips;
	};
}
