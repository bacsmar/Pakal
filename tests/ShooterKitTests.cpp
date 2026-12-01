///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: ShooterKitTests.cpp
// Purpose: The shooter kit on a bare TopDown game: a gun's bloom (each shot widens the aim, up to its
//          most, narrowing back over time; the bloom stat scales it) and the reload stat (it divides
//          the reload time), and a melee weapon carried in the gun's place (a machete to start with):
//          it swings and spends no rounds, a lent firearm takes over while it lasts, and the gun comes back.
///////////////////////////////////////////////////////////////////////////////////////////////////////

#include "topdown/kits/shooter/WeaponComponent.h"
#include "topdown/TopDownGame.h"

#include "box2D/PhysicsWorld2D.h"
#include "gameplay/NavGrid2D.h"

#include <cmath>
#include <cstdio>
#include "math/Vec2.h"

using namespace Pakal::TopDown;

namespace
{
	const float kDt = 1.0f / 60.0f;

	// The least a TopDown game is: health takes the hits
	class TestGame : public TopDownGame
	{
	public:
		TestGame() : m_world(Pakal::Vec2(0.0f, 0.0f)), m_nav(0.5f), m_random(7)
		{
			factions.set(heroes, monsters, Relation::Hostile);
		}
		~TestGame() override { remove_all(); }

		const int heroes = factions.add("heroes");
		const int monsters = factions.add("monsters");

		Pakal::PhysicsWorld2D& world() override { return m_world; }
		Pakal::NavGrid2D& nav() override { return m_nav; }
		const TopDownRules& rules() const override { return m_rules; }
		bool is_alive(const Actor& actor) const override { return !actor.removed && actor.get<HealthComponent>() && !actor.get<HealthComponent>()->is_dead(); }
		float hit_radius(const Actor&) const override { return 0.4f; }
		float random01() override { return m_random["sim"].uniform(); }
		Pakal::RandomStream& random(const std::string& stream) override { return m_random[stream]; }

		Actor& character(int faction, const Pakal::Vec2& at, float health = 100.0f)
		{
			Actor& actor = add_actor(ActorKind::Character, "c", faction);
			actor.position = at;
			actor.add<StatsComponent>();
			actor.add<HealthComponent>(health, 0.0f);
			return actor;
		}
		void step(float dt)
		{
			join_added();
			remember_positions();
			update_entities(dt);
			m_world.step(dt);
			join_added();
			remove_removed();
			events.deliver();
		}

	protected:
		DamageResult apply_damage(Actor& target, const DamageInfo& hit) override
		{
			DamageResult result;
			if (HealthComponent* health = target.get<HealthComponent>())
			{
				result.taken = health->damage(hit.amount);
				result.hit = result.taken > 0.0f;
				result.killed = result.hit && health->is_dead();
			}
			return result;
		}

	private:
		Pakal::PhysicsWorld2D m_world;
		Pakal::NavGrid2D m_nav;
		TopDownRules m_rules;
		Pakal::RandomStreams m_random;
	};


	GunRules bloomy()
	{
		GunRules gun;
		gun.fireRateMs = 100.0f;
		gun.triggers = { 0.0f };
		gun.magazine = 1000;
		gun.rounds = 1000;
		gun.bloomDegrees = 3.0f;
		gun.bloomMost = 6.0f;
		gun.bloomRecover = 0.0f;
		return gun;
	}
}

int main()
{
	// Unbuffered: the process ends without flushing stdout (a pipe under ctest), and its lines would be lost
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	int failures = 0;
	auto check = [&](bool ok, const char* message)
	{
		std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", message);
		if (!ok) ++failures;
	};

	{
		TestGame game;
		Actor& shooter = game.character(game.heroes, Pakal::Vec2(0.0f, 0.0f));
		WeaponComponent& weapon = shooter.add<WeaponComponent>(bloomy());
		game.step(kDt);
		check(weapon.bloom_degrees() == 0.0f, "a gun not fired has no bloom");
		weapon.set_trigger(true);
		for (int i = 0; i < 4; ++i) game.step(kDt);
		const float afterOne = weapon.bloom_degrees();
		for (int i = 0; i < 60; ++i) game.step(kDt);
		std::printf("  bloom after one shot %.2f, after a second of fire %.2f\n", afterOne, weapon.bloom_degrees());
		check(afterOne == 3.0f, "a shot widens the aim by bloomDegrees");
		check(weapon.bloom_degrees() == 6.0f, "the aim widens no further than bloomMost");
	}
	{
		TestGame game;
		Actor& shooter = game.character(game.heroes, Pakal::Vec2(0.0f, 0.0f));
		GunRules gun = bloomy();
		gun.bloomRecover = 6.0f;
		WeaponComponent& weapon = shooter.add<WeaponComponent>(gun);
		weapon.set_trigger(true);
		for (int i = 0; i < 60; ++i) game.step(kDt);
		weapon.set_trigger(false);
		const float let = weapon.bloom_degrees();
		for (int i = 0; i < 30; ++i) game.step(kDt);
		const float half = weapon.bloom_degrees();
		for (int i = 0; i < 60; ++i) game.step(kDt);
		std::printf("  bloom when the trigger is let go %.2f, half a second later %.2f\n", let, half);
		check(let > 3.0f && std::fabs((let - half) - 3.0f) < 0.15f, "the aim narrows back at bloomRecover degrees a second (3 in half a second at 6)");
		check(weapon.bloom_degrees() == 0.0f, "and comes back straight");
	}
	{
		TestGame game;
		Actor& steady = game.character(game.heroes, Pakal::Vec2(0.0f, 0.0f));
		steady.get<StatsComponent>()->stats.set_base(Stat::bloom, 0.0f);
		WeaponComponent& weapon = steady.add<WeaponComponent>(bloomy());
		weapon.set_trigger(true);
		for (int i = 0; i < 60; ++i) game.step(kDt);
		check(weapon.bloom_degrees() == 0.0f, "a bloom stat of 0 keeps every shot straight");
	}
	{
		TestGame game;
		GunRules gun = bloomy();
		gun.reloadMs = 1200.0f;
		Actor& plain = game.character(game.heroes, Pakal::Vec2(0.0f, 0.0f));
		const float own = plain.add<WeaponComponent>(gun).reload_seconds();
		Actor& quick = game.character(game.heroes, Pakal::Vec2(2.0f, 0.0f));
		quick.get<StatsComponent>()->stats.set_base(Stat::reload, 2.0f);
		const float halved = quick.add<WeaponComponent>(gun).reload_seconds();
		check(std::fabs(own - 1.2f) < 1e-4f && std::fabs(halved - 0.6f) < 1e-4f, "the reload stat divides the reload time (2: twice as fast)");
	}

	{
		TestGame game;
		Actor& hero = game.character(game.heroes, Pakal::Vec2(0.0f, 0.0f));
		hero.add<ConsumableComponent>();
		WeaponComponent& weapon = hero.add<WeaponComponent>(bloomy());
		Actor& foe = game.character(game.monsters, Pakal::Vec2(0.0f, 1.0f));   // in reach, ahead (the player faces +y)
		MeleeRules machete;
		machete.reach = 200.0f;
		machete.damage = 10.0f;
		machete.attackRateMs = 500.0f;
		machete.circle = true;
		weapon.equip_base_melee(&machete);
		check(weapon.base_melee() && weapon.melee() != nullptr, "a melee weapon carried in the gun's place is the one in hand");
		const int magazine = weapon.magazine();
		weapon.set_trigger(true);
		for (int i = 0; i < 6; ++i) game.step(kDt);
		const float health = foe.get<HealthComponent>()->current();
		std::printf("  the foe's health after a swing %.1f, rounds %d (before %d)\n", health, weapon.magazine(), magazine);
		check(health < 100.0f && weapon.swings() == 1, "the trigger swings it and the swing hurts the foe in reach");
		check(weapon.magazine() == magazine, "a swing spends no rounds");

		ConsumableRules lent;
		lent.id = 1;
		lent.firearm = true;
		lent.timerMs = 100.0f;
		lent.gun = bloomy();
		hero.get<ConsumableComponent>()->apply(game, lent);
		game.step(kDt);
		check(weapon.melee() == nullptr, "a firearm a consumable lends takes the machete's place while it lasts");
		for (int i = 0; i < 12; ++i) game.step(kDt);
		check(weapon.melee() != nullptr, "and the machete is back in hand when it ends");

		weapon.set_trigger(false);
		weapon.equip_base_melee(nullptr);
		game.step(kDt);
		weapon.set_trigger(true);
		for (int i = 0; i < 4; ++i) game.step(kDt);
		check(!weapon.base_melee() && weapon.melee() == nullptr && weapon.magazine() < magazine, "without it the gun is back and fires");
	}

	std::printf(failures == 0 ? "ShooterKitTests: all passed\n" : "ShooterKitTests: %d FAILED\n", failures);
	return failures == 0 ? 0 : 1;
}
