///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: UiModel.h
// Purpose: The view model of a game screen (MVVM): the data an RmlUi document binds to ({{life}}, data-for,
//          data-if, data-class-..., data-style-...) and the commands it sends back (data-event-click="play(i)",
//          data-event-dragdrop="drop('slot', s)"). The game sets the screen's state by variable, as JSON, and only a
//          variable that changed reaches the interface; the commands are queued on the interface's thread and taken
//          on the game's, in order. The documents build no markup in C++: what they show comes from here.
///////////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once
#include "Config.h"

#include <nlohmann/json.hpp>

#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace Pakal
{
	class IUIManager;

	class _PAKALExport UiModel
	{
	public:
		// A command the view sent: its name (the data event's) and its arguments, as text
		struct Command
		{
			std::string name;
			std::vector<std::string> arguments;
			int argument(size_t index, int otherwise = -1) const;
			std::string text(size_t index) const { return index < arguments.size() ? arguments[index] : std::string(); }
		};

		// The model 'name' (a document binds it with <body data-model="name">) with its variables: the members of
		// 'initial' (each keeps its kind: a list stays a list). Make it before loading the documents that use it, and let
		// it go after them (declare it before their UiPanel). 'commands': the data events the documents may send.
		UiModel(IUIManager* ui, const std::string& name, const nlohmann::json& initial, const std::vector<std::string>& commands);
		~UiModel();
		UiModel(const UiModel&) = delete;
		UiModel& operator=(const UiModel&) = delete;

		bool valid() const { return m_valid; }
		const std::string& name() const { return m_name; }

		// A variable's new value: sent to the interface only when it differs from the last one sent. False when the model
		// has no such variable (the variables are the ones it was made with)
		bool set(const std::string& variable, const nlohmann::json& value);
		const nlohmann::json& get(const std::string& variable) const;

		// The commands sent since the last call, in order (the game's thread)
		std::vector<Command> commands();

	private:
		IUIManager* m_ui;
		std::string m_name;
		bool m_valid = false;
		std::map<std::string, nlohmann::json> m_values;   // what was sent last, by variable
		std::mutex m_mutex;
		std::vector<Command> m_pending;
	};
}
