#include "WindowCreatorSFML.h"
#include "IInputManager.h"
#include "LogMgr.h"
#include "sfml/WindowFocus_SFML.h"

#include <cstdlib>

#if defined(PAKAL_LINUX_PLATFORM)
	#include <X11/Xlib.h>
#endif

using namespace Pakal;

MouseButton map_sfml_to_pakal(sf::Mouse::Button btn)
{
	switch (btn)
	{
	case sf::Mouse::Left: return MouseButton::Left;
	case sf::Mouse::Right: return MouseButton::Right;
	case sf::Mouse::Middle: return MouseButton::Middle;
	case sf::Mouse::XButton1: return MouseButton::XButton1;
	case sf::Mouse::XButton2: return MouseButton::XButton2;
	default: break;
	}

	return static_cast<MouseButton>(-1);
}

WindowArgs WindowCreatorSFML::setup_window(unsigned windowId, const tmath::vector2di& dimensions, bool fullscreen, unsigned bitsPerPixel)
{
	ASSERT(m_window_created == false);

	auto windowScreenStyle = fullscreen ? sf::Style::Fullscreen : sf::Style::Default;
	auto videoMode = sf::VideoMode(dimensions.x, dimensions.y, bitsPerPixel);
	auto contextSettings = sf::ContextSettings(8,8);	// z buffer, stencil buffer
	
#if defined(PAKAL_LINUX_PLATFORM)
    // SFML owns the window and events; bgfx alone owns the graphics context.
    if (m_manage_context)
    {
        auto* window = new sf::Window();
        window->create(videoMode, "Pakal", windowScreenStyle, contextSettings);
        m_window = window;
    }
    else
    {
        m_window = new sf::WindowBase();
        m_window->create(videoMode, "Pakal", windowScreenStyle);
    }
#else
	m_window = new sf::Window();
	m_window->create(videoMode, "", windowScreenStyle, contextSettings);
#endif
	m_window->setSize({ static_cast<unsigned>(dimensions.x), static_cast<unsigned>(dimensions.y) });	

	m_window_created = true;
	m_window_handle = reinterpret_cast<void*>(m_window->getSystemHandle());
	// the keys and pads are read from the system's state, whatever window has the focus: a window that opens behind
	// another (a game launched by a tool, a click elsewhere while it loads) must not act on what is typed there, so its
	// focus is what the system says now, not assumed (QA M-KBM-3: an R typed in another window restarted a level)
	// (a foreground launch may not have it yet: its GainedFocus event follows at once and sets it)
	const bool focused = m_window->hasFocus();   // (asked once: the three below agree)
	WindowFocus_SFML::set_focused(focused);
	m_os_manager->set_window_focused(focused);
	LOG_INFO("[Window] made %s the focus", focused ? "with" : "without");
	
	WindowArgs args;
	args.windowId = static_cast<unsigned>(reinterpret_cast<uintptr_t>(m_window_handle));
	args.size_x = dimensions.x;
	args.size_y = dimensions.y;
	
	#if defined(PAKAL_LINUX_PLATFORM)
		// Get X11 display for bgfx
		m_x11_display = XOpenDisplay(NULL);
		args.native_display = m_x11_display;
		if (!m_x11_display)
		{
			const char* display_env = std::getenv("DISPLAY");
			LOG_WARNING("[WindowCreatorSFML] XOpenDisplay failed. DISPLAY=%s", display_env ? display_env : "<null>");
		}
		else
		{
			LOG_INFO("[WindowCreatorSFML] X11 display acquired: %p", m_x11_display);
		}
	#endif
	
	return args;
}

void WindowCreatorSFML::close_window()
{
	m_window->close();
	SAFE_DEL(m_window);
	
	// Note: Not closing X11 Display to avoid segfault during bgfx cleanup
	// X11 will clean it up when process exits
	#if defined(PAKAL_LINUX_PLATFORM)
		// XCloseDisplay(static_cast<Display*>(m_x11_display)); // Causes segfault
		m_x11_display = nullptr;
	#endif
	
	m_window_created = false;
}

void WindowCreatorSFML::process_window_events() 
{		
	ASSERT(m_window_created);
	
	sf::Event e;
	// (pollEvent updates SFML's joysticks: under their lock, the events handled out of it)
	auto poll = [this, &e]() { std::lock_guard<std::mutex> joysticks(JoystickLock_SFML::mutex()); return m_window->pollEvent(e); };
	while (poll())
	{
		switch (e.type)
		{
			case sf::Event::Closed:	
				m_os_manager->on_window_destroyed(WindowArgs());
				m_os_manager->event_app_finished();
				break;
			case sf::Event::Resized:
			{
				WindowArgs args;
				args.size_x = e.size.width;
				args.size_y = e.size.height;
				m_os_manager->event_window_resized(args);
			}
				break;
			case sf::Event::LostFocus:	
				LOG_INFO("[Window] focus lost");   // (every change logged where it comes from: QA L3-1)
				m_os_manager->set_window_focused(false);	break;
			case sf::Event::GainedFocus: 
				LOG_INFO("[Window] focus gained");
				m_os_manager->set_window_focused(true); break;
			case sf::Event::TextEntered: 
			{
				TextArgs args;
				args.unicode = e.text.unicode;
				m_os_manager->get_input_manager()->event_text(args);
			}
				break;
			case sf::Event::KeyPressed: 
			{
				KeyArgs args;
				args.key = static_cast<Key>(e.key.code);
				args.key_modifier |= e.key.alt ? KeyArgs::KM_ALT : 0;
				args.key_modifier |= e.key.control ? KeyArgs::KM_CTRL : 0;
				args.key_modifier |= e.key.shift ? KeyArgs::KM_SHIFT : 0;
				m_os_manager->get_input_manager()->event_key_down(args);
			}
				break;
			case sf::Event::KeyReleased: 
			{
				KeyArgs args;
				args.key = static_cast<Key>(e.key.code);
				args.key_modifier |= e.key.alt ? KeyArgs::KM_ALT : 0;
				args.key_modifier |= e.key.control ? KeyArgs::KM_CTRL : 0;
				args.key_modifier |= e.key.shift ? KeyArgs::KM_SHIFT : 0;
				m_os_manager->get_input_manager()->event_key_up(args);
			}
				break;
			case sf::Event::MouseWheelMoved: break;
			case sf::Event::MouseWheelScrolled: 
			{
				MouseArgs args;
				args.delta = e.mouseWheelScroll.delta;
				args.x = e.mouseWheelScroll.x;
				args.y = e.mouseWheelScroll.y;
				m_os_manager->get_input_manager()->event_mouse_wheel(args);
			}
				break;
			case sf::Event::MouseButtonPressed: 
			{
				MouseArgs args;
				args.button_id = map_sfml_to_pakal(e.mouseButton.button);
				args.x = e.mouseButton.x;
				args.y = e.mouseButton.y;
				m_os_manager->get_input_manager()->event_mouse_pressed(args);
			}				
				break;
			case sf::Event::MouseButtonReleased: 
			{
				MouseArgs args;
				args.button_id = map_sfml_to_pakal(e.mouseButton.button);
				args.x = e.mouseButton.x;
				args.y = e.mouseButton.y;
				m_os_manager->get_input_manager()->event_mouse_released(args);
			}
				break;
			case sf::Event::MouseMoved: 
			{
				MouseArgs args;
				args.button_id = static_cast<MouseButton>(-1);
				args.x = e.mouseMove.x;
				args.y = e.mouseMove.y;
				m_os_manager->get_input_manager()->event_mouse_moved(args);
			}
				break;
			case sf::Event::MouseEntered: break;
			case sf::Event::MouseLeft: break;
			case sf::Event::JoystickButtonPressed: break;
			case sf::Event::JoystickButtonReleased: break;
			case sf::Event::JoystickMoved: break;
			case sf::Event::JoystickConnected: break;
			case sf::Event::JoystickDisconnected: break;
			case sf::Event::TouchBegan: {

				//TODO: change this method  to an specialized class this was only for debug purposes
				//TouchArgs args;
				//args.x = e.touch.x;
				//args.y = e.touch.y;
				//args.finger = e.touch.finger;
				//m_os_manager->get_input_manager()->event_touch_began(args);
				MouseArgs args;
				args.button_id = static_cast<MouseButton> (e.touch.finger);
				args.x = e.touch.x;
				args.y = e.touch.y;
				m_os_manager->get_input_manager()->event_mouse_pressed(args);
			} break;
			case sf::Event::TouchMoved: {
				//TODO: change this method  to an specialized class this was only for debug purposes
				//TouchArgs args;
				//args.x = e.touch.x;
				//args.y = e.touch.y;
				//args.finger = e.touch.finger;
				//m_os_manager->get_input_manager()->event_touch_moved(args);

				MouseArgs args;
				args.button_id = static_cast<MouseButton> (e.touch.finger);
				args.x = e.touch.x;
				args.y = e.touch.y;
				m_os_manager->get_input_manager()->event_mouse_moved(args);

			} break;
			case sf::Event::TouchEnded: 
			{
				//TODO: change this method  to an specialized class this was only for debug purposes
				//TouchArgs args;
				//args.x = e.touch.x;
				//args.y = e.touch.y;
				//args.finger = e.touch.finger;
				//m_os_manager->get_input_manager()->event_touch_ended(args);
				MouseArgs args;
				args.button_id =static_cast<MouseButton> (e.touch.finger);
				args.x = e.touch.x;
				args.y = e.touch.y;
				//m_os_manager->get_input_manager()->event_mouse_pressed(args);
				m_os_manager->get_input_manager()->event_mouse_released(args);
			} break;
			case sf::Event::SensorChanged: break;
			default: break;
		}
	}
}

void WindowCreatorSFML::set_title(const std::string& title)
{	
	m_window->setTitle(title);
}

void WindowCreatorSFML::flush()
{
	if(m_manage_context)
#if defined(PAKAL_LINUX_PLATFORM)
        static_cast<sf::Window*>(m_window)->display();
#else
		m_window->display();
#endif
}

tmath::vector2di WindowCreatorSFML::get_position()
{
	auto pos = m_window->getPosition();
	return{ pos.x,pos.y };
}

tmath::vector2di WindowCreatorSFML::get_size()
{
	auto pos = m_window->getSize();
	return{ (int)pos.x,(int)pos.y };
}
