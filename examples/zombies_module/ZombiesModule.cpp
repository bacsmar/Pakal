///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: ZombiesModule.cpp
// Purpose: Game module that runs a converted Zombies level inside PakalPlayer.
//          Level path: ZOMBIES_LEVEL (environment) or Assets/zombies/hollywood_s01t01/level.json
//          relative to the module's folder.
///////////////////////////////////////////////////////////////////////////////////////////////////////

#include "Engine.h"
#include "GameModuleAPI.h"
#include "GameStateManager.h"
#include "IUIManager.h"
#include "IPakalApplication.h"
#include "LevelDocument.h"
#include "LogMgr.h"
#include "ResourceManager.h"
#include "ZombiesLevelState.h"
#include "MenuState.h"
#include "CharacterViewer.h"
#if !defined(__ANDROID__)   // (the level editor is the desktop player's: android/CMakeLists.txt leaves it out)
#include "topdown/editor/LevelEditorState.h"
#endif

#include <cstdlib>
#include <string>

namespace
{

	class ZombiesApplication : public Pakal::IPakalApplication
	{
	public:
		const char* get_name() override
		{
			return "Zombies Module";
		}

		void start(Pakal::Engine& engine) override
		{
			// ZOMBIES_LEVEL (a debug switch) plays that level on its own; otherwise the game opens on its menu
			const char* override = std::getenv("ZOMBIES_LEVEL");

			// levels, their parts and their layers through the resource manager (a folder, a zip, the APK): the menu reads
			// the missions' levels before any is placed, and on Android they are in the APK, which the disk does not see
			Pakal::LevelDocument::set_file_reader([](const std::string& path, std::string& text)
			{
				bool found = false;
				text = ResourceMgr.read_text(path, &found);
				return found;
			});

			// The interface's fonts (Assets/ui/fonts): once for every document
			if (Pakal::IUIManager* ui = engine.get_ui_manager())
			{
				for (const char* font : { "Assets/ui/fonts/Roboto-Regular.ttf", "Assets/ui/fonts/Roboto-Bold.ttf", "Assets/ui/fonts/Bangers-Regular.ttf" })
				{
					ui->load_font(font);
				}
			}
			// ZOMBIES_VIEWER=heroes|enemies opens the character viewer or the zombie encyclopedia
			const char* viewer = std::getenv("ZOMBIES_VIEWER");
#if !defined(__ANDROID__)
			// PAKAL_EDIT=<level.json> (PakalPlayer ZombiesModule.dll --edit [level.json]) opens the level editor ("*": on its level
			// chooser); its Play runs the level
			const char* edit = std::getenv("PAKAL_EDIT");
			if (edit && *edit)
			{
				LOG_INFO("[ZombiesModule] editing level %s", edit);
				engine.game_state_manager()->push_state(new Pakal::TopDown::LevelEditorState(std::string(edit) == "*" ? std::string() : std::string(edit),
					[](const std::string& level) -> Pakal::BaseGameState*
					{
						// played from the editor, the level follows its file: a change made while it plays is seen at once
#if defined(_WIN32)
						_putenv_s("ZOMBIES_LIVE_RELOAD", "1");
#else
						setenv("ZOMBIES_LIVE_RELOAD", "1", 1);
#endif
						return new Zombies::ZombiesLevelState(level);
					}), true);
			}
			else
#endif
			if (viewer && *viewer)
			{
				const bool enemies = std::string(viewer) == "enemies";
				engine.game_state_manager()->push_state(new Zombies::CharacterViewerState(
					enemies ? Zombies::CharacterViewerState::Mode::Enemies : Zombies::CharacterViewerState::Mode::Heroes), true);
			}
			else if (override && *override)
			{
				LOG_INFO("[ZombiesModule] starting level %s", override);
				engine.game_state_manager()->push_state(new Zombies::ZombiesLevelState(override), true);
			}
			else
			{
				engine.game_state_manager()->push_state(new Zombies::MenuState(), true);
			}
		}

		void end(Pakal::Engine& engine) override
		{
			(void)engine;
			LOG_INFO("[ZombiesModule] level ended");
		}
	};

	const char* get_module_name()
	{
		return "ZombiesModule";
	}

	Pakal::IPakalApplication* create_application()
	{
		return new ZombiesApplication();
	}

	void destroy_application(Pakal::IPakalApplication* application)
	{
		delete application;
	}

	void register_game_factories(void* engine)
	{
		(void)engine;
	}

	const Pakal::GameModuleExports g_zombies_exports =
	{
		Pakal::PAKAL_GAME_MODULE_API_VERSION,
		&get_module_name,
		&create_application,
		&destroy_application,
		&register_game_factories
	};
}

PAKAL_GAME_MODULE_EXPORT const Pakal::GameModuleExports* pakal_get_game_module_exports()
{
	return &g_zombies_exports;
}
