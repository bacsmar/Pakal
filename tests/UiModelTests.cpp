///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: UiModelTests.cpp
// Purpose: A screen's view model (ui/UiModel.h) over a stand-in interface: the model made with its variables, a
//          variable sent only when it changed, an unknown one refused, the view's commands queued in order with their
//          arguments, and the model let go with the UiModel.
///////////////////////////////////////////////////////////////////////////////////////////////////////
#include "IUIManager.h"
#include "ui/UiModel.h"

#include <cstdio>
#include <map>

namespace
{
	int g_failed = 0;
	void check(bool ok, const char* what)
	{
		std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
		if (!ok) ++g_failed;
	}

	class StandIn final : public Pakal::IUIManager
	{
	public:
		Pakal::TaskPtr<bool> load_document_async(unsigned, const Pakal::Path&) override { return nullptr; }
		Pakal::TaskPtr<bool> unload_document_async(unsigned) override { return nullptr; }
		bool load_document(unsigned, const Pakal::Path&) override { return true; }
		bool unload_document(unsigned) override { return true; }
		void show_document(unsigned, bool) override {}
		void hide_document(unsigned) override {}
		bool load_font(const Pakal::Path&) override { return true; }
		void set_theme(const Pakal::Path&) override {}
		void draw_ui() override {}
		void initialize() override {}
		void terminate() override {}
		void register_component_factories(std::vector<Pakal::IComponentFactory*>&) override {}

		bool create_data_model(const std::string& model, const std::string& json) override { models[model] = json; return true; }
		void remove_data_model(const std::string& model) override { models.erase(model); }
		void set_data(const std::string&, const std::string& variable, const std::string& json) override { sent.push_back(variable + "=" + json); }
		void add_data_event(const std::string&, const std::string& name, DataEventCallback callback) override { events[name] = std::move(callback); }

		std::map<std::string, std::string> models;
		std::vector<std::string> sent;
		std::map<std::string, DataEventCallback> events;
	};
}

int main()
{
	StandIn ui;
	{
		Pakal::UiModel model(&ui, "hand", { { "life", 20 }, { "cards", nlohmann::json::array() } }, { "play", "drop" });
		check(model.valid() && ui.models.count("hand") && ui.events.count("play") && ui.events.count("drop"), "the model is made with its variables and commands");
		check(model.set("life", 17) && ui.sent.size() == 1 && ui.sent[0] == "life=17", "a changed variable is sent");
		model.set("life", 17);
		check(ui.sent.size() == 1, "the same value again is not");
		check(model.set("cards", { { { "name", "Pug" } } }) && ui.sent.size() == 2 && model.get("cards")[0]["name"] == "Pug", "a list is sent whole and kept");
		check(!model.set("mana", 3) && ui.sent.size() == 2, "a variable the model was not made with is refused");

		ui.events["play"]({ "2" });
		ui.events["drop"]({ "slot", "1", "0" });
		const auto commands = model.commands();
		check(commands.size() == 2 && commands[0].name == "play" && commands[0].argument(0) == 2 && commands[1].text(0) == "slot"
			&& commands[1].argument(1) == 1 && commands[1].argument(2) == 0, "the view's commands come in order, with their arguments");
		check(model.commands().empty(), "each command once");
		check(commands[0].argument(5, -7) == -7 && commands[1].argument(0, -1) == -1, "a missing or non-number argument gives the default");
	}
	check(ui.models.empty(), "the model goes with its UiModel");

	std::printf("%s\n", g_failed ? "UiModelTests: FAILED" : "UiModelTests: all passed");
	return g_failed ? 1 : 0;
}
