#pragma once

#include "Config.h"
#include "EventArgs.h"

#include <bgfx/bgfx.h>

#include <cstdlib>
#include <functional>
#include <mutex>
#include <vector>

namespace Pakal
{
	class IInputManager;

	// Dear ImGui over bgfx, for development tools: panels that games and the engine register (stats, switches, cheats,
	// the future level editor). It draws in its own view on top of everything. Hidden until shown: what shows it (a key, a
	// gesture: IInputManager::event_touch_count) is the game's to choose, the engine binds nothing; PAKAL_DEV_UI=1 shows it from
	// the start. Never in a players' copy (QA Q4-1): with PAKAL_RELEASE=1, or on Android without the engine's tools
	// (build_apk.py --tools), it is forbidden and never shows, whatever a game or the environment asks; a game forbids it too
	// where its own tools are not allowed (engine_tools_allowed: the store channel).
	class _PAKALExport BgfxDebugUI
	{
	public:
		using Panel = std::function<void()>;

		void initialize(bgfx::ViewId view, unsigned height);
		void terminate();

		// Listens to the mouse, keys and text of the input manager (the events may come from another thread)
		void attach_input(IInputManager* input);
		void detach_input();

		// Builds and draws one frame of the panels (call between the scene and bgfx::frame)
		void render(unsigned width, unsigned height, bgfx::FrameBufferHandle target);

		// A panel is a function that makes ImGui calls (windows, buttons, ...); it runs once per frame while visible, on the
		// graphics thread (on Android not the game's: a panel that reads the game's state must lock it)
		unsigned add_panel(Panel panel);
		void remove_panel(unsigned id);

		void set_visible(bool visible) { m_visible = visible && m_allowed; }
		bool is_visible() const { return m_visible; }
		void toggle() { set_visible(!m_visible); }

		// Whether this build may show the panels at all ('release': PAKAL_RELEASE's value): not with "1", and on Android only
		// in a build with the engine's tools (PAKAL_ENGINE_TOOLS)
		static bool allowed_in_build(const char* release);
		// Hides the panels for good (a players' copy): nothing shows them again in this run
		void forbid() { m_allowed = false; m_visible = false; }
		bool is_allowed() const { return m_allowed; }

		// While true, the game should ignore the mouse/keys (the pointer is over a window, a text field has focus)
		bool wants_mouse() const { return m_visible && m_wants_mouse; }
		bool wants_keyboard() const { return m_visible && m_wants_keyboard; }

		// Touch screens (the platform calls these): a press, a move and a release of the pointer, in pixels of the render
		void pointer(int x, int y, bool down);
		void pointer_move(int x, int y);
		// Whether a point (pixels of the render) is on one of the panels' windows, as they were drawn last
		bool is_over(int x, int y) const;

	private:
		struct InputEvent
		{
			enum class Type { Move, Button, Wheel, Key, Text } type;
			int x = 0, y = 0, button = 0;
			bool down = false;
			float wheel = 0.0f;
			Key key = Key::Unknown;
			unsigned text = 0;
		};
		void push(const InputEvent& event);
		void feed_events();

		bool m_initialized = false;
		bool m_visible = false;
		bool m_allowed = allowed_in_build(std::getenv("PAKAL_RELEASE"));
		bool m_wants_mouse = false;
		bool m_wants_keyboard = false;
		bgfx::ViewId m_view = 0;
		float m_wheel = 0.0f;
		int m_mouse_x = 0, m_mouse_y = 0;
		uint8_t m_buttons = 0;

		mutable std::mutex m_mutex;
		std::vector<InputEvent> m_events;
		struct Rect { float x0, y0, x1, y1; };
		std::vector<Rect> m_windows;

		struct Entry { unsigned id; Panel panel; };
		std::vector<Entry> m_panels;
		// Held while the panels run: once remove_panel returns (from any thread), that panel is not running and will not run
		std::recursive_mutex m_panels_mutex;
		unsigned m_next_id = 1;

		IInputManager* m_input = nullptr;
		unsigned m_ids[7] = {};
	};
}
