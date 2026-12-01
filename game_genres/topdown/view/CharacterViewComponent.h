///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: CharacterViewComponent.h
// Purpose: The animated model of a character: clips after its state and speed, what it holds in its
//          hands, the hurt flash and the boost glow. It reads the other components (and a
//          CharacterViewSource, the brain of an enemy) when the frame is drawn.
///////////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once
#include "topdown/TopDownComponents.h"
#include "CharacterRecipe.h"

#include <nlohmann/json_fwd.hpp>

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "math/Vec2.h"

namespace Pakal
{
	class MeshComponent3D_Bgfx;
}

namespace Pakal::TopDown
{
	// The animated model of a character (a player or an enemy). Pose and color are worked out from the
	// other components when the frame is drawn.
	class CharacterViewComponent : public Component
	{
	public:
		struct Clips
		{
			std::vector<std::string> idle, move, attack, death;
			std::vector<std::string> fast; // moving quickly (an enraged enemy runs, the player sprints)
			std::vector<std::string> hit;  // played once when hurt
			// Knocked back: thrown down, then up again within the stun (a short stun plays the hit clip instead)
			std::vector<std::string> knockDown, getUp;
			std::vector<std::string> melee; // one swing of a melee weapon (the player, while a consumable lends one)
			// The player's gun: the upper body plays these over the legs (Look::overlayRoot)
			std::vector<std::string> fire;     // one fire cycle, looped while firing
			std::vector<std::string> reload;   // stretched over the reload time
			std::vector<std::string> walkFire; // the legs while walking and firing (slower than running)
			// The legs while aiming and walking off the aim (TopDownEngine's blend by the move against the aim): sideways
			// (Look::strafeCos) to the left and to the right (one alone: the other side plays it backwards), and backwards
			// (Look::backpedalCos; none: walkFire played backwards)
			std::vector<std::string> strafeLeft, strafeRight, walkFireBack;
			// With a melee weapon in hand: standing, moving, and a swing while moving
			std::vector<std::string> meleeIdle, meleeMove, meleeMoving;
			// With a melee weapon in hand, past fastAbove: its run (none: meleeMove at every speed, as before). With it,
			// meleeMove plays at walkRef and this at runRef
			std::vector<std::string> meleeFast;
			// Standing with a two-handed gun: a rest that holds it (the plain idle lets it hang from one hand, out of the
			// other's reach)
			std::vector<std::string> gunIdle;
			// The gun held aimed over the legs of a strafe or a backpedal between shots; none: gunIdle. A gun carried across
			// the body when it does not fire (its gunIdle a hold) names its aimed rest here
			std::vector<std::string> aimIdle;
			// Crouched (set_crouched): standing, moving low and dying there; none: the plain ones
			std::vector<std::string> crouchIdle, crouchMove, crouchDeath;
			// In the water (set_water): swimming (still, moving, dying) and wading deep (moving); none: the plain ones
			std::vector<std::string> swimIdle, swimMove, swimDeath, wadeMove;
			// The steps of a special attack by name (CharacterAction, from the brain): "attack", "prepare", "explode",
			// "backOff", "release", "spawn", "run", "pounce", "inAir", "windmill"
			std::map<std::string, std::vector<std::string>> actions;
			// The stretch of a clip that is played (seconds from its start: from, to), by the clip's name: a clip written as
			// { "clip": name, "from": s, "to": s } in any list. A step of an action fits that stretch into its seconds and holds
			// its last frame; hit, knocked down, getting up and death play it at their own pace (death
			// holding its last frame). A name alone plays the whole clip.
			std::map<std::string, std::array<float, 2>> ranges;
		};

		// A model held in a hand: the bone it follows and where it sits there (meters, degrees)
		struct Held
		{
			std::string mesh;
			std::string bone;
			float offset[3] = { 0.0f, 0.0f, 0.0f };
			float euler[3] = { 0.0f, 0.0f, 0.0f };
			float scale = 1.0f;
			// Where the other hand takes it (in the weapon's model): a long gun is held with both hands always, a pistol while
			// firing (the look's 'reach' arm, by two-bone IK)
			bool hasGrip = false;
			float grip[3] = { 0.0f, 0.0f, 0.0f };
			bool twoHanded = false;
			// Its own clips (a rifle's hold, a launcher on the shoulder...): those it names replace the look's while it is in
			// hand; the rest are the look's
			bool hasClips = false;
			Clips clips;
			// Where its shots leave it (its barrel's mouth, in the weapon's model); none: the look's muzzle bone and reach
			bool hasMuzzle = false;
			float muzzle[3] = { 0.0f, 0.0f, 0.0f };
			// Its twin in the other hand (a pair of pistols): at most one, drawn with it; the shots leave each in turn
			std::vector<Held> pair;

			// Where it sits in the bone's frame (column-major): its offset, then its rotations (Z, Y, X, degrees), then its scale
			std::array<float, 16> placement() const;
			// Where the other hand takes it, in the bone's frame (false: it has no grip)
			bool grip_in_bone(float out[3]) const;
		};

		// How a character looks and moves: its clips, size, color and what it holds
		struct Look
		{
			Clips clips;
			float height = 1.8f;
			std::string model;      // model file of this type of enemy, relative to the level ("" for the level's enemy model)
			std::vector<std::string> variants; // more models for the same type: each one gets one of them at random
			// A character made of parts instead of a model file (docs/MODULAR_CHARACTERS.md): the look's "recipe" (a
			// CharacterRecipe, inline or a recipe file's path) and "recipes" (more of them, a variant each, as "variants"). Its
			// clips come from the recipe's skeleton. When there are any, they stand for 'model' and 'variants'
			// (LevelRuntime::character_model). A recipe that does not read is logged and left out.
			std::vector<Pakal::CharacterRecipe> recipes;
			int pool = 0;           // copies of its model made at load (0: the level's enemyPool)
			float tint[3] = { 1.0f, 1.0f, 1.0f };
			float walkRef = 1.5f;   // meters per second one cycle of the move clip covers
			float runRef = 4.5f;    // ... of the fast clip
			float walkFireRef = 0.0f;   // ... of the walkFire clip (0: walkRef)
			float strafeRef = 0.0f;     // ... of the strafe clips (0: walkFireRef)
			float walkFireBackRef = 0.0f;   // ... of the walkFireBack clip (0: walkFireRef)
			float crouchRef = 0.0f;     // ... of the crouchMove clip (0: walkRef)
			float swimRef = 0.0f;       // ... of the swimMove clip (0: walkRef)
			float wadeRef = 0.0f;       // ... of the wadeMove clip (0: walkRef)
			float fastAbove = 3.2f; // speed (m/s) from which the fast clip is used
			float clipSpeedMax = 2.0f; // the legs never play faster than this (a fast mover past it slides a little)
			// The clips that play at their own pace (hit, death, knocked down and getting up, a melee swing, standing) this much
			// faster; the ones fitted to a time (actions, attacks, climbing out) and the legs (walkRef, runRef) keep theirs
			float clipSpeed = 1.0f;
			float turnSpeed = 6.2831853f;   // radians per second the body turns toward where it goes or aims
			float minFacingSpeed = 0.4f;    // slower than this (m/s) the body keeps its facing
			float hitCooldown = 0.6f;       // seconds between two hit reactions of the same body
			// The hit clip this much faster again, on top of clipSpeed: a quick, sharp reaction reads as a blow, a slow one
			// as mush (its start is snapped, never blended; its run-up is skipped with { "clip": ..., "from": seconds })
			float hitSpeed = 1.0f;
			float backpedalCos = 0.35f;     // walking farther than this from the aim (the cosine; ~110 degrees) walks backwards
			float strafeCos = 0.5f;         // aiming and walking within this of square to it (the cosine; 60..120 degrees): a strafe clip
			// When the body turns so the gun's barrel points where the shots go: "always" (clips that hold it off the body's
			// facing), "firing" (clips that carry it down or across while not firing, and aim it along the facing when they
			// fire), "off"
			std::string aimAlign = "always";
			float aimLinger = 0.0f;         // seconds the legs keep their firing clip (walkFire) after the last shot
			float knockDownAbove = 1.0f;    // a knockback stun this long or longer throws the body down
			std::string overlayRoot = "Abdomen"; // the bone from which up the fire and reload clips play
			// Where shots leave: this bone (the gun hand), 'muzzleAhead' meters further along the shot. Empty: the
			// simulation's muzzle at the effects' gun height
			std::string muzzleBone;
			float muzzleAhead = 0.25f;
			bool hasHeld = false;
			Held held;
			std::vector<std::pair<int, Held>> weapons; // melee weapons by consumable id: what the hand holds while one is lent
			// The other arm (shoulder, elbow and the bone at the hand) that reaches for a weapon's grip; empty: none
			std::string reach[3];

			// A look from JSON (a level's "visuals" entry, a game's data) over 'defaults': what it leaves out keeps the default
			static Look from_json(const nlohmann::json& json, const Look& defaults);
		};
	private:
		static inline std::function<float(const Pakal::Vec2&)> s_floor;
	public:

		CharacterViewComponent(std::unique_ptr<Pakal::MeshComponent3D_Bgfx> mesh, const Look& look);
		~CharacterViewComponent() override;

		// The model of what the character holds (made by the level); follows the Look's bone
		void set_held(std::unique_ptr<Pakal::MeshComponent3D_Bgfx> held);
		// The model of a melee weapon, shown instead of the gun while that consumable is active
		void add_weapon(int consumableId, std::unique_ptr<Pakal::MeshComponent3D_Bgfx> mesh, const Held& held);
		// The twin of a weapon in the other hand (0: of the gun the player starts with): its Held's 'pair'
		void add_pair(int consumableId, std::unique_ptr<Pakal::MeshComponent3D_Bgfx> mesh);
		// The gun shown in the hand when nothing is lent: one of the added weapons (the player's equipped gun), 0 for the held one
		void set_base_weapon(int consumableId) { m_baseWeapon = consumableId; }

		// The height of the floor as the level draws it (level meters; the game's floor is flat at 0): characters are drawn
		// on it, their soles on it. None set: 0. Shared by every character view.
		static void set_floor(std::function<float(const Pakal::Vec2&)> floor) { s_floor = std::move(floor); }
		// Places the model and picks its clip (called once per drawn frame). 'alpha' is how far the frame is between the
		// last simulation step and the next (Actor::drawn_position).
		void sync(float dt, float alpha = 1.0f);
		// Debug: plays this clip whatever the actor does ("" to go back to normal)
		void force_clip(const std::string& name) { m_forced = name; if (name.empty()) m_handsFree = false; }
		// Crouched: the look's crouchIdle, crouchMove and crouchDeath clips stand for the idle, the move and the death ones,
		// the gun's rest included (a two-handed gun's gunIdle: crouched, the body kneels); a melee weapon's own clips still win
		void set_crouched(bool crouched) { m_crouched = crouched; }
		// Where the character stands in water, as the game measures its depth: out of it (or shallow), wading deep, or
		// swimming. Wading deep, the look's wadeMove is its move; swimming, swimIdle, swimMove and swimDeath stand for the
		// idle, the move and the death, over a melee weapon's own and the crouch's. Its legs never strafe in the water.
		enum class Water { None, Wade, Swim };
		void set_water(Water water) { m_water = water; }
		Water water() const { return m_water; }
		// The clip list the water gives for a role (0 idle, 1 move, 2 death), or null when the plain choice stands (out of
		// the water, or the look has no clip of its own for it)
		enum class Role { Idle, Move, Death };
		static const std::vector<std::string>* water_clips(const Clips& clips, Water water, Role role);
		// ... and the speed (m/s) one cycle of it covers (the look's swimRef or wadeRef, else walkRef)
		static float water_ref(const Look& look, Water water);
		// The pace the hit clip plays at (clipSpeed times hitSpeed)
		static float hit_pace(const Look& look);
		// What the hands hold hidden while a forced clip plays (a celebration with both arms up); cleared with the clip
		void set_hands_free(bool free) { m_handsFree = free; }
		std::unique_ptr<Pakal::MeshComponent3D_Bgfx> release_mesh();
		std::unique_ptr<Pakal::MeshComponent3D_Bgfx> release_held();
		// Which pool the model came from (characters of different types use different models)
		void set_model_key(const std::string& key) { m_modelKey = key; }
		const std::string& model_key() const { return m_modelKey; }
		// Where its looping clips (walk, run, idle) start, as a share of their cycle (0..1): whoever owns it may stagger a
		// crowd so it does not step in time
		void set_loop_phase(float share) { m_loopPhase = share; }
		// The color of the type of character that uses this model next (pooled models change role)
		void set_tint(float r, float g, float b) { m_look.tint[0] = r; m_look.tint[1] = g; m_look.tint[2] = b; }
		float height() const { return m_look.height; }
		// Frozen (the player is down): the clip stops where it is
		void freeze(bool on) { m_frozen = on; }
		// Drawn this many meters under its floor (a mutant waiting submerged, rising out of the water: 0 again)
		void set_sink(float meters) { m_sink = meters; }
		float sink() const { return m_sink; }
		// Drawn this far off where the body is (level plane, meters): only the model moves; the body, its hit boxes and its
		// shadow's footprint stay. A game shakes the body hit during its hit-stop with it (frozen, it trembles)
		void set_draw_offset(const Pakal::Vec2& meters) { m_drawOffset = meters; }
		const Pakal::Vec2& draw_offset() const { return m_drawOffset; }
		// Where a shot toward 'direction' (level plane) leaves the gun, in render space: the look's muzzle bone as the
		// clip has it now. False when the look names none.
		bool muzzle_point(const Pakal::Vec2& direction, float out[3]) const;

	private:
		std::unique_ptr<Pakal::MeshComponent3D_Bgfx> m_mesh;
		std::unique_ptr<Pakal::MeshComponent3D_Bgfx> m_held;
		int m_baseWeapon = 0;
		const Held* m_inHand = nullptr;
		bool m_handsFree = false;
		std::map<int, std::unique_ptr<Pakal::MeshComponent3D_Bgfx>> m_pairMeshes;   // the twins, by weapon (0: the start gun)
		mutable unsigned m_shots = 0;   // the shots so far (a pair fires each gun in turn)
		float m_aimLingerLeft = 0.0f;     // seconds left of the look's aimLinger since the last shot
		bool m_strafing = false;          // the legs play a strafe clip (the upper body holds the gun's rest)
		float m_aimTurn = 0.0f;          // radians the body is turned so its gun's barrel points along the aim   // what the hand shows (last drawn frame): its muzzle for the shots
		// The clips of what is in hand: its own when it has them, else the look's
		const Clips& clips_in_hand(int weaponId) const;
		static Held read_held(const nlohmann::json& json, const Clips& clips);
		std::map<int, std::unique_ptr<Pakal::MeshComponent3D_Bgfx>> m_weaponMeshes;
		std::map<int, Held> m_weaponHeld;   // how each of them sits in the hand (for the other hand's grip)
		float m_reachWeight = 0.0f;         // the other hand on the gun, blended in and out
		Look m_look;
		Pakal::Vec2 m_lastPosition = Pakal::Vec2(0.0f, 0.0f);
		bool m_moving = false;
		float m_speed = 0.0f;         // meters per second, smoothed
		float m_yawTarget = 0.0f;
		bool m_yawKnown = false;
		bool m_wasAttacking = false;
		bool m_wasHurt = false;
		int m_hurtClipsSeen = 0;      // an enemy's hurt clips already played
		bool m_frozen = false;
		float m_sink = 0.0f;
		Pakal::Vec2 m_drawOffset{ 0.0f, 0.0f };   // (a Vec2 has no initial value of its own)
		int m_knockStep = 0;          // 1 thrown down, 2 getting up
		bool m_emerging = false;      // its climb out of the floor started
		float m_knockClipLeft = 0.0f;
		bool m_wasKnocked = false;
		unsigned m_swingsSeen = 0;   // the weapon's swings already shown
		float m_attackClipSpeed = 1.0f;
		float m_hitTimer = 0.0f;      // seconds left of the hit clip
		float m_hitOverlayTimer = 0.0f;   // seconds left of a hit played on the upper body (a body walking on its own)
		int m_hitClip = -1;               // the hit clip last started
		float m_hitClipEnd = 0.0f;   // where in its clip the whole-body hit ends (seconds)
		float m_swingOverlayTimer = 0.0f; // ... of a melee swing played on the upper body (on the run)
		float m_hitCooldown = 0.0f;
		float m_boostClock = 0.0f;   // the glow of a boost pulses with it
		bool m_wasSwingClip = false;  // a melee swing clip is playing
		float m_swingClipSeconds = 0.0f;
		float m_swingClipLength = 0.0f;   // the last swing's clip (seconds)
		bool m_swingQueued = false;       // a swing that waits for the last to be half shown
		int m_actionSerial = 0;      // the special attack step being shown
		float m_actionSpeed = 1.0f;
		float m_spanLeft = -1.0f;   // seconds until a step's clip stretch reaches its end, then it holds (-1: none)
		std::string m_forced;
		bool m_crouched = false;
		Water m_water = Water::None;
		std::string m_modelKey;
		float m_loopPhase = 0.0f;
	};
}
