///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: UiPanelDropTests.cpp
// Purpose: Drag and drop through UiPanel (IUIManager::add_drop_listener): what the interface reports dropped
//          reaches the game in order, once, apart from the clicks; a panel unloaded lets its listener go. The
//          interface here is a stand-in that raises the drops itself (RmlUi's own DragDrop is the backend's).
///////////////////////////////////////////////////////////////////////////////////////////////////////
#include "IUIManager.h"
#include "ui/UiPanel.h"

#include <cstdio>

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

		unsigned add_click_listener(unsigned, ClickCallback callback) override { click = std::move(callback); return 1; }
		void remove_click_listener(unsigned) override { click = nullptr; }
		unsigned add_drop_listener(unsigned, DropCallback callback) override { drop = std::move(callback); return 2; }
		void remove_drop_listener(unsigned listener) override { if (listener == 2) drop = nullptr; }

		ClickCallback click;
		DropCallback drop;
	};
}

int main()
{
	StandIn ui;
	{
		Pakal::UiPanel panel(&ui, 7);
		check(panel.load("hand.rml", "hand") && ui.drop != nullptr, "a panel listens for drops as it loads");
		ui.drop("card_2", "own_1");
		ui.drop("own_0", "hero_3");
		ui.click("h_end");
		const auto drops = panel.drops();
		check(drops.size() == 2 && drops[0].dragged == "card_2" && drops[0].onto == "own_1" && drops[1].onto == "hero_3",
			"the drops reach the game in order: what was dragged and where");
		check(panel.drops().empty(), "each drop once");
		const auto clicks = panel.clicks();
		check(clicks.size() == 1 && clicks[0] == "h_end", "the clicks stay apart");
	}
	check(ui.drop == nullptr, "a panel gone lets its drop listener go");

	std::printf("%s\n", g_failed ? "UiPanelDropTests: FAILED" : "UiPanelDropTests: all passed");
	return g_failed ? 1 : 0;
}
