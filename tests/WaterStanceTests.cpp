// WaterStanceTests: a character in the water (CharacterViewComponent::set_water). A look reads its swimming and deep
// wading clips and their speeds; swimming, they stand for the idle, the move and the death; wading deep, only the move;
// out of the water, or with no clip of its own, the plain choice stands. No GPU: the choice is water_clips and
// water_ref, which sync() follows.

#include "topdown/view/CharacterViewComponent.h"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <string>
#include <vector>

using Pakal::TopDown::CharacterViewComponent;
using Water = CharacterViewComponent::Water;
using Role = CharacterViewComponent::Role;

namespace
{
	int g_failures = 0;

	void check(bool condition, const char* description)
	{
		std::printf("%s %s\n", condition ? "[ OK ]" : "[FAIL]", description);
		if (!condition) ++g_failures;
	}

	bool is(const std::vector<std::string>* list, const char* first)
	{
		return list && !list->empty() && list->front() == first;
	}
}

int main()
{
	const CharacterViewComponent::Look defaults;
	const auto look = CharacterViewComponent::Look::from_json(nlohmann::json::parse(R"({
		"walkRef": 1.3, "swimRef": 0.45, "wadeRef": 0.41,
		"clips": { "idle": ["idle"], "move": ["walk"], "death": ["death"],
			"swimIdle": ["tread_water"], "swimMove": ["swim_forward"], "swimDeath": ["death_surface"],
			"wadeMove": ["wade_forward"] } })"), defaults);

	check(look.clips.swimIdle == std::vector<std::string>{ "tread_water" }, "the look reads swimIdle");
	check(look.clips.swimMove == std::vector<std::string>{ "swim_forward" }, "the look reads swimMove");
	check(look.clips.swimDeath == std::vector<std::string>{ "death_surface" }, "the look reads swimDeath");
	check(look.clips.wadeMove == std::vector<std::string>{ "wade_forward" }, "the look reads wadeMove");

	// swimming: its own clips for the three roles
	check(is(CharacterViewComponent::water_clips(look.clips, Water::Swim, Role::Idle), "tread_water"), "swimming still: treads water");
	check(is(CharacterViewComponent::water_clips(look.clips, Water::Swim, Role::Move), "swim_forward"), "swimming: swims");
	check(is(CharacterViewComponent::water_clips(look.clips, Water::Swim, Role::Death), "death_surface"), "dying swimming: dies at the surface");
	// wading deep: only its move is its own; standing and dying are the plain ones
	check(is(CharacterViewComponent::water_clips(look.clips, Water::Wade, Role::Move), "wade_forward"), "wading deep: wades");
	check(!CharacterViewComponent::water_clips(look.clips, Water::Wade, Role::Idle), "wading deep, still: the plain idle");
	check(!CharacterViewComponent::water_clips(look.clips, Water::Wade, Role::Death), "wading deep, dying: the plain death");
	// out of the water: nothing of the water's
	check(!CharacterViewComponent::water_clips(look.clips, Water::None, Role::Move), "out of the water: the plain move");
	check(!CharacterViewComponent::water_clips(look.clips, Water::None, Role::Idle), "out of the water: the plain idle");

	// a look with no water clips (an enemy): the plain choice in the water too
	const auto dry = CharacterViewComponent::Look::from_json(nlohmann::json::parse(R"({ "clips": { "move": ["walk"] } })"), defaults);
	check(!CharacterViewComponent::water_clips(dry.clips, Water::Swim, Role::Move), "no swim clips: its walk in deep water");
	check(!CharacterViewComponent::water_clips(dry.clips, Water::Wade, Role::Move), "no wade clip: its walk wading");

	// the speed one cycle covers: the water's own, else the walk's
	check(CharacterViewComponent::water_ref(look, Water::Swim) == 0.45f, "swimRef paces the swim");
	check(CharacterViewComponent::water_ref(look, Water::Wade) == 0.41f, "wadeRef paces the deep wade");
	check(CharacterViewComponent::water_ref(dry, Water::Swim) == dry.walkRef, "no swimRef: walkRef");

	std::printf("%s\n", g_failures ? "SOME FAILED" : "all passed");
	return g_failures ? 1 : 0;
}
