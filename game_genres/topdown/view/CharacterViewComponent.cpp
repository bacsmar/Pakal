///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: CharacterViewComponent.cpp
// Purpose: The animated model of a character - implementation
///////////////////////////////////////////////////////////////////////////////////////////////////////

#include "topdown/view/CharacterViewComponent.h"
#include "topdown/ActorOrientation.h"
#include "topdown/Height.h"

#include "bgfx/MeshComponent3D_Bgfx.h"
#include "LogMgr.h"
#include "ResourceManager.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include "math/Vec2.h"

namespace Pakal::TopDown
{
	namespace
	{
		// Plays the first clip of the list the model has, unless it is already playing; a looping one from 'phase' (a share
		// of its length)
		void play_clip(Pakal::MeshComponent3D_Bgfx& mesh, const std::vector<std::string>& names, bool loop, float phase = 0.0f)
		{
			for (const auto& name : names)
			{
				const int index = mesh.find_animation(name);
				if (index >= 0)
				{
					if (mesh.get_current_animation() != index)
					{
						mesh.play_animation(index, loop, loop ? phase * mesh.get_clip_length_seconds(index) : 0.0);
					}
					return;
				}
			}
		}
	}

	namespace
	{

		float angle_difference(float target, float current)
		{
			float d = std::fmod(target - current + 3.14159265f, 6.2831853f);
			if (d < 0.0f) d += 6.2831853f;
			return d - 3.14159265f;
		}

		// Column-major 4x4 matrices (bgfx layout)
		using Mat4 = std::array<float, 16>;

		Mat4 multiply(const Mat4& a, const Mat4& b)
		{
			Mat4 out{};
			for (int c = 0; c < 4; ++c)
				for (int r = 0; r < 4; ++r)
				{
					float sum = 0.0f;
					for (int k = 0; k < 4; ++k) sum += a[k * 4 + r] * b[c * 4 + k];
					out[c * 4 + r] = sum;
				}
			return out;
		}

		// translate * Rz * Ry * Rx * scale, rotations in degrees
		Mat4 local_matrix(const float offset[3], const float euler[3], float scale)
		{
			const float k = 3.14159265f / 180.0f;
			const float cx = std::cos(euler[0] * k), sx = std::sin(euler[0] * k);
			const float cy = std::cos(euler[1] * k), sy = std::sin(euler[1] * k);
			const float cz = std::cos(euler[2] * k), sz = std::sin(euler[2] * k);
			const Mat4 rx{ 1, 0, 0, 0, 0, cx, sx, 0, 0, -sx, cx, 0, 0, 0, 0, 1 };
			const Mat4 ry{ cy, 0, -sy, 0, 0, 1, 0, 0, sy, 0, cy, 0, 0, 0, 0, 1 };
			const Mat4 rz{ cz, sz, 0, 0, -sz, cz, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
			Mat4 m = multiply(rz, multiply(ry, rx));
			for (int c = 0; c < 3; ++c)
				for (int r = 0; r < 3; ++r) m[c * 4 + r] *= scale;
			m[12] = offset[0];
			m[13] = offset[1];
			m[14] = offset[2];
			return m;
		}
	}

	namespace
	{
		std::vector<std::string> string_list(const nlohmann::json& value, const std::vector<std::string>& fallback)
		{
			if (!value.is_array()) return fallback;
			std::vector<std::string> out;
			for (const auto& item : value) if (item.is_string()) out.push_back(item.get<std::string>());
			return out.empty() ? fallback : out;
		}

		// A list of clips: names, or { "clip": name, "from": seconds, "to": seconds } (its stretch goes to 'ranges')
		std::vector<std::string> clip_list(const nlohmann::json& value, const std::vector<std::string>& fallback,
			std::map<std::string, std::array<float, 2>>& ranges)
		{
			if (!value.is_array()) return fallback;
			std::vector<std::string> out;
			for (const auto& item : value)
			{
				if (item.is_string()) out.push_back(item.get<std::string>());
				else if (item.is_object() && item.contains("clip") && item["clip"].is_string())
				{
					const std::string name = item["clip"].get<std::string>();
					out.push_back(name);
					ranges[name] = { item.value("from", 0.0f), item.value("to", -1.0f) };
				}
			}
			return out.empty() ? fallback : out;
		}

		// The stretch of a clip a look plays: [from, to] seconds, the whole clip when it names none
		std::pair<double, double> clip_span(const CharacterViewComponent::Clips& clips, const std::string& name, double length)
		{
			const auto found = clips.ranges.find(name);
			if (found == clips.ranges.end() || length <= 0.0) return { 0.0, length };
			const double from = std::clamp(static_cast<double>(found->second[0]), 0.0, length);
			const double to = found->second[1] > found->second[0] ? std::min(static_cast<double>(found->second[1]), length) : length;
			return { from, std::max(from, to) };
		}

		// Returns whether the value had them all
		bool read_floats(const nlohmann::json& value, float* out, size_t count)
		{
			if (!value.is_array()) return false;
			for (size_t i = 0; i < count && i < value.size(); ++i) out[i] = value[i].get<float>();
			return value.size() >= count;
		}

		// A set of clips from JSON over the defaults already in 'out' (a name not given keeps its default)
		void read_clips(const nlohmann::json& clips, CharacterViewComponent::Clips& out)
		{
			out.idle = clip_list(clips.value("idle", nlohmann::json()), out.idle, out.ranges);
			out.move = clip_list(clips.value("move", nlohmann::json()), out.move, out.ranges);
			out.attack = clip_list(clips.value("attack", nlohmann::json()), out.attack, out.ranges);
			out.death = clip_list(clips.value("death", nlohmann::json()), out.death, out.ranges);
			out.fast = clip_list(clips.value("fast", nlohmann::json()), out.fast, out.ranges);
			out.hit = clip_list(clips.value("hit", nlohmann::json()), out.hit, out.ranges);
			out.knockDown = clip_list(clips.value("knockDown", nlohmann::json()), out.knockDown, out.ranges);
			out.getUp = clip_list(clips.value("getUp", nlohmann::json()), out.getUp, out.ranges);
			out.melee = clip_list(clips.value("melee", nlohmann::json()), out.melee, out.ranges);
			out.fire = clip_list(clips.value("fire", nlohmann::json()), out.fire, out.ranges);
			out.reload = clip_list(clips.value("reload", nlohmann::json()), out.reload, out.ranges);
			out.walkFire = clip_list(clips.value("walkFire", nlohmann::json()), out.walkFire, out.ranges);
			out.strafeLeft = clip_list(clips.value("strafeLeft", nlohmann::json()), out.strafeLeft, out.ranges);
			out.strafeRight = clip_list(clips.value("strafeRight", nlohmann::json()), out.strafeRight, out.ranges);
			out.walkFireBack = clip_list(clips.value("walkFireBack", nlohmann::json()), out.walkFireBack, out.ranges);
			out.crouchIdle = clip_list(clips.value("crouchIdle", nlohmann::json()), out.crouchIdle, out.ranges);
			out.crouchMove = clip_list(clips.value("crouchMove", nlohmann::json()), out.crouchMove, out.ranges);
			out.crouchDeath = clip_list(clips.value("crouchDeath", nlohmann::json()), out.crouchDeath, out.ranges);
			out.swimIdle = clip_list(clips.value("swimIdle", nlohmann::json()), out.swimIdle, out.ranges);
			out.swimMove = clip_list(clips.value("swimMove", nlohmann::json()), out.swimMove, out.ranges);
			out.swimDeath = clip_list(clips.value("swimDeath", nlohmann::json()), out.swimDeath, out.ranges);
			out.wadeMove = clip_list(clips.value("wadeMove", nlohmann::json()), out.wadeMove, out.ranges);
			out.meleeIdle = clip_list(clips.value("meleeIdle", nlohmann::json()), out.meleeIdle, out.ranges);
			out.gunIdle = clip_list(clips.value("gunIdle", nlohmann::json()), out.gunIdle, out.ranges);
			out.aimIdle = clip_list(clips.value("aimIdle", nlohmann::json()), out.aimIdle, out.ranges);
			out.meleeMove = clip_list(clips.value("meleeMove", nlohmann::json()), out.meleeMove, out.ranges);
			out.meleeMoving = clip_list(clips.value("meleeMoving", nlohmann::json()), out.meleeMoving, out.ranges);
			out.meleeFast = clip_list(clips.value("meleeFast", nlohmann::json()), out.meleeFast, out.ranges);
			if (clips.contains("actions") && clips["actions"].is_object())
			{
				for (auto it = clips["actions"].begin(); it != clips["actions"].end(); ++it)
				{
					out.actions[it.key()] = clip_list(it.value(), {}, out.ranges);
				}
			}
		}
	}

	// A model held in a hand from JSON: its bone and place, the other hand's grip, its muzzle, its own clips (over the look's
	// 'clips') and its twin in the other hand ('pair': a pair of pistols)
	CharacterViewComponent::Held CharacterViewComponent::read_held(const nlohmann::json& json, const Clips& clips)
	{
		Held held;
		held.mesh = json.value("mesh", std::string());
		held.bone = json.value("bone", std::string("hand_r"));
		held.scale = json.value("scale", 1.0f);
		read_floats(json.value("offset", nlohmann::json()), held.offset, 3);
		read_floats(json.value("euler", nlohmann::json()), held.euler, 3);
		held.hasGrip = read_floats(json.value("grip", nlohmann::json()), held.grip, 3);
		held.twoHanded = json.value("twoHanded", false);
		held.hasMuzzle = read_floats(json.value("muzzle", nlohmann::json()), held.muzzle, 3);
		if (json.contains("clips") && json["clips"].is_object())
		{
			held.hasClips = true;
			held.clips = clips;
			read_clips(json["clips"], held.clips);
		}
		if (json.contains("pair") && json["pair"].is_object()) held.pair.push_back(read_held(json["pair"], clips));
		return held;
	}

	namespace
	{
		// A look's recipe: inline (an object) or a recipe file's path (its parts' relative files from the file's folder)
		bool read_recipe(const nlohmann::json& entry, Pakal::CharacterRecipe& recipe, std::string& error)
		{
			if (entry.is_object()) return recipe.from_json(entry.dump(), std::string(), error);
			if (!entry.is_string())
			{
				error = "a recipe is an object or a file's path";
				return false;
			}
			const std::string path = entry.get<std::string>();
			bool found = false;
			const std::string text = ResourceMgr.read_text(path, &found);
			if (!found)
			{
				error = "no file " + path;
				return false;
			}
			const size_t slash = path.find_last_of("/\\");
			return recipe.from_json(text, slash == std::string::npos ? std::string() : path.substr(0, slash + 1), error);
		}
	}

	CharacterViewComponent::Look CharacterViewComponent::Look::from_json(const nlohmann::json& json, const Look& defaults)
	{
		Look look = defaults;
		if (!json.is_object()) return look;
		const nlohmann::json clips = json.value("clips", nlohmann::json::object());
		read_clips(clips, look.clips);
		look.overlayRoot = json.value("overlayRoot", look.overlayRoot);
		look.muzzleBone = json.value("muzzleBone", look.muzzleBone);
		look.muzzleAhead = json.value("muzzleAhead", look.muzzleAhead);
		look.height = json.value("height", look.height);
		look.pool = json.value("pool", 0);
		look.model = json.value("model", look.model);
		look.variants = string_list(json.value("variants", nlohmann::json()), look.variants);
		if (json.contains("recipe") || json.contains("recipes"))
		{
			look.recipes.clear();
			nlohmann::json entries = nlohmann::json::array();
			if (json.contains("recipe")) entries.push_back(json["recipe"]);
			if (json.contains("recipes") && json["recipes"].is_array())
				for (const auto& entry : json["recipes"]) entries.push_back(entry);
			for (const auto& entry : entries)
			{
				Pakal::CharacterRecipe recipe;
				std::string error;
				if (read_recipe(entry, recipe, error)) look.recipes.push_back(std::move(recipe));
				else LOG_WARNING("[CharacterView] a look's recipe left out: %s", error.c_str());
			}
		}
		look.walkRef = json.value("walkRef", look.walkRef);
		look.runRef = json.value("runRef", look.runRef);
		look.walkFireRef = json.value("walkFireRef", look.walkFireRef);
		look.crouchRef = json.value("crouchRef", look.crouchRef);
		look.swimRef = json.value("swimRef", look.swimRef);
		look.wadeRef = json.value("wadeRef", look.wadeRef);
		look.strafeRef = json.value("strafeRef", look.strafeRef);
		look.walkFireBackRef = json.value("walkFireBackRef", look.walkFireBackRef);
		look.clipSpeedMax = json.value("clipSpeedMax", look.clipSpeedMax);
		look.clipSpeed = std::max(0.05f, json.value("clipSpeed", look.clipSpeed));
		look.fastAbove = json.value("fastAbove", look.fastAbove);
		look.turnSpeed = json.value("turnSpeed", look.turnSpeed);
		look.minFacingSpeed = json.value("minFacingSpeed", look.minFacingSpeed);
		look.hitCooldown = json.value("hitCooldown", look.hitCooldown);
		look.hitSpeed = std::max(0.05f, json.value("hitSpeed", look.hitSpeed));
		look.backpedalCos = json.value("backpedalCos", look.backpedalCos);
		look.strafeCos = json.value("strafeCos", look.strafeCos);
		look.aimAlign = json.value("aimAlign", look.aimAlign);
		look.aimLinger = json.value("aimLinger", look.aimLinger);
		look.knockDownAbove = json.value("knockDownAbove", look.knockDownAbove);
		read_floats(json.value("tint", nlohmann::json()), look.tint, 3);
		if (json.contains("weapons") && json["weapons"].is_object())
		{
			for (auto it = json["weapons"].begin(); it != json["weapons"].end(); ++it)
			{
				look.weapons.push_back({ std::atoi(it.key().c_str()), read_held(it.value(), look.clips) });
			}
		}
		if (json.contains("held") && json["held"].is_object())
		{
			look.hasHeld = true;
			look.held = read_held(json["held"], look.clips);
		}
		const nlohmann::json reach = json.value("reach", nlohmann::json());
		if (reach.is_array() && reach.size() == 3)
		{
			for (size_t i = 0; i < 3; ++i) look.reach[i] = reach[i].get<std::string>();
		}
		return look;
	}

	std::array<float, 16> CharacterViewComponent::Held::placement() const
	{
		return local_matrix(offset, euler, scale);
	}

	bool CharacterViewComponent::Held::grip_in_bone(float out[3]) const
	{
		if (!hasGrip) return false;
		const Mat4 local = placement();
		out[0] = local[0] * grip[0] + local[4] * grip[1] + local[8] * grip[2] + local[12];
		out[1] = local[1] * grip[0] + local[5] * grip[1] + local[9] * grip[2] + local[13];
		out[2] = local[2] * grip[0] + local[6] * grip[1] + local[10] * grip[2] + local[14];
		return true;
	}

	CharacterViewComponent::CharacterViewComponent(std::unique_ptr<Pakal::MeshComponent3D_Bgfx> mesh, const Look& look) :
		m_mesh(std::move(mesh)),
		m_look(look)
	{
		if (m_mesh)
		{
			m_mesh->set_in_place(true); // movement comes from gameplay
			m_mesh->set_color(1.0f, 1.0f, 1.0f);
			if (!m_look.muzzleBone.empty()) m_mesh->watch_node(m_look.muzzleBone);
		}
	}

	bool CharacterViewComponent::muzzle_point(const Pakal::Vec2& direction, float out[3]) const
	{
		float bone[16];
		// the weapon in hand's own mouth: through its bone and its place there (a pair fires each in turn)
		const Held* firing = m_inHand;
		if (firing && !firing->pair.empty() && (m_shots++ % 2) == 1) firing = &firing->pair.front();
		if (m_mesh && firing && firing->hasMuzzle && m_mesh->get_node_world(firing->bone, bone))
		{
			const auto local = firing->placement();
			float p[3];
			for (int i = 0; i < 3; ++i) p[i] = local[i] * firing->muzzle[0] + local[4 + i] * firing->muzzle[1] + local[8 + i] * firing->muzzle[2] + local[12 + i];
			for (int i = 0; i < 3; ++i) out[i] = bone[i] * p[0] + bone[4 + i] * p[1] + bone[8 + i] * p[2] + bone[12 + i];
			return true;
		}
		if (!m_mesh || m_look.muzzleBone.empty() || !m_mesh->get_node_world(m_look.muzzleBone, bone)) return false;
		// the level plane's direction in render space: x stays, level y is render -z
		out[0] = bone[12] + m_look.muzzleAhead * direction.x;
		out[1] = bone[13];
		out[2] = bone[14] - m_look.muzzleAhead * direction.y;
		return true;
	}

	CharacterViewComponent::~CharacterViewComponent() = default;

	const std::vector<std::string>* CharacterViewComponent::water_clips(const Clips& clips, Water water, Role role)
	{
		const std::vector<std::string>* own = nullptr;
		if (water == Water::Swim)
			own = role == Role::Idle ? &clips.swimIdle : role == Role::Move ? &clips.swimMove : &clips.swimDeath;
		else if (water == Water::Wade && role == Role::Move)
			own = &clips.wadeMove;
		return own && !own->empty() ? own : nullptr;
	}

	float CharacterViewComponent::hit_pace(const Look& look)
	{
		return look.clipSpeed * look.hitSpeed;
	}

	float CharacterViewComponent::water_ref(const Look& look, Water water)
	{
		const float ref = water == Water::Swim ? look.swimRef : water == Water::Wade ? look.wadeRef : 0.0f;
		return ref > 0.0f ? ref : look.walkRef;
	}


	std::unique_ptr<Pakal::MeshComponent3D_Bgfx> CharacterViewComponent::release_mesh()
	{
		return std::move(m_mesh);
	}

	std::unique_ptr<Pakal::MeshComponent3D_Bgfx> CharacterViewComponent::release_held()
	{
		return std::move(m_held);
	}

	void CharacterViewComponent::set_held(std::unique_ptr<Pakal::MeshComponent3D_Bgfx> held)
	{
		m_held = std::move(held);
		if (m_held && m_mesh && m_look.hasHeld)
		{
			// The renderer places it on the hand bone as it draws, so it never lags behind the body
			m_held->attach_to(m_mesh.get(), m_look.held.bone, m_look.held.placement().data());
			m_held->set_color(1.0f, 1.0f, 1.0f);
		}
	}

	void CharacterViewComponent::add_weapon(int consumableId, std::unique_ptr<Pakal::MeshComponent3D_Bgfx> mesh, const Held& held)
	{
		if (!mesh || !m_mesh)
		{
			return;
		}
		mesh->attach_to(m_mesh.get(), held.bone, held.placement().data());
		mesh->set_color(1.0f, 1.0f, 1.0f);
		mesh->set_visible(false);
		m_weaponMeshes[consumableId] = std::move(mesh);
		m_weaponHeld[consumableId] = held;
	}

	void CharacterViewComponent::add_pair(int consumableId, std::unique_ptr<Pakal::MeshComponent3D_Bgfx> mesh)
	{
		const Held* main = consumableId == 0 ? (m_look.hasHeld ? &m_look.held : nullptr)
			: (m_weaponHeld.count(consumableId) ? &m_weaponHeld[consumableId] : nullptr);
		if (!mesh || !m_mesh || !main || main->pair.empty()) return;
		const Held& twin = main->pair.front();
		m_mesh->watch_node(twin.bone);   // (its muzzle is read from that bone)
		mesh->attach_to(m_mesh.get(), twin.bone, twin.placement().data());
		mesh->set_color(1.0f, 1.0f, 1.0f);
		mesh->set_visible(false);
		m_pairMeshes[consumableId] = std::move(mesh);
	}

	const CharacterViewComponent::Clips& CharacterViewComponent::clips_in_hand(int weaponId) const
	{
		for (const auto& [id, held] : m_look.weapons)
		{
			if (id == weaponId && held.hasClips) return held.clips;
		}
		if (weaponId == 0 && m_look.hasHeld && m_look.held.hasClips) return m_look.held.clips;
		return m_look.clips;
	}

	void CharacterViewComponent::sync(float dt, float alpha)
	{
		if (!m_mesh)
		{
			return;
		}
		Actor& self = actor();
		const Pakal::Vec2 drawn = self.drawn_position(alpha);
		// off the floor (a jump): drawn that high
		const HeightComponent* body = self.get<HeightComponent>();
		const float raised = body ? body->drawn_height(alpha) : 0.0f;
		const Pakal::Vec2 step = drawn - m_lastPosition;
		m_lastPosition = drawn;
		// Speed from the distance walked, smoothed: physics nudges make single frames noisy
		if (dt > 0.0f)
		{
			const float blend = std::min(1.0f, dt * 10.0f);
			m_speed += (step.Length() / dt - m_speed) * blend;
		}
		m_moving = m_speed > m_look.minFacingSpeed;
		m_hitTimer = std::max(0.0f, m_hitTimer - dt);
		m_hitOverlayTimer = std::max(0.0f, m_hitOverlayTimer - dt);
		m_hitCooldown = std::max(0.0f, m_hitCooldown - dt);

		bool dead = false, attacking = false, attackStarted = false, hurt = false, player = false, swingStarted = false;
		bool firingGun = false; // the player's gun is in a fire cycle
		bool burst = false;     // nothing is left of it
		int hurtClips = -1;     // an enemy's count of hurt clips
		bool knocked = false;   // knocked back...
		float knockLeft = 0.0f; // ... for this long still
		float lift = 0.0f, tumble = 0.0f; // a body flung into the air
		const CharacterAction* action = nullptr; // the step of a special attack
		int meleeId = 0;   // a melee weapon lent (its model, its swings)
		int lentGunId = 0; // a gun lent (its model and clips, held and fired as the player's own gun)
		float attackSeconds = 0.0f;
		float sink = 0.0f;
		float emergeLeft = 0.0f, emergeSeconds = 0.0f; // climbing out of the floor
		float r = 1.0f, g = 1.0f, b = 1.0f; // the flash of a hurt body
		bool faceStep = true; // face the way the body goes
		if (const CharacterViewSource* source = self.get<CharacterViewSource>())
		{
			const CharacterViewState state = source->view_state();
			dead = state.dead;
			attacking = state.attacking;
			burst = state.burst;
			hurtClips = state.hurtClips;
			knocked = state.knocked;
			knockLeft = state.knockLeft;
			lift = state.lift;
			tumble = state.tumble;
			if (state.special)
			{
				// its steps have clips of their own (the look's actions); it faces the way its brain turns it
				action = state.action;
				if (attacking)
				{
					m_yawTarget = actor_yaw(state.facing.x, -state.facing.y);
					m_yawKnown = true;
					faceStep = false;
				}
				attacking = false;
			}
			attackStarted = attacking && !m_wasAttacking;
			// the kit's clip is stretched over the original's whole attack clip (it stands that long)
			attackSeconds = state.attackSeconds;
			hurt = state.hurt;
			if (attacking && !action)
			{
				m_yawTarget = actor_yaw(state.attackDirection.x, -state.attackDirection.y);
				m_yawKnown = true;
				faceStep = false;
			}
			sink = state.sink;
			emergeLeft = state.emergeLeft;
			emergeSeconds = state.emergeSeconds;
			if (emergeLeft > 0.0f)
			{
				m_yawTarget = actor_yaw(state.facing.x, -state.facing.y);
				if (!m_yawKnown) self.yaw = m_yawTarget;
				m_yawKnown = true;
				faceStep = false;
			}
			// The hurt flash is white, red while enraged
			if (hurt)
			{
				if (state.enraged) { r = 1.6f; g = 0.35f; b = 0.35f; }
				else { r = g = b = 1.6f; }
			}
			if (dead) faceStep = false;
		}
		else
		{
			const HealthComponent* health = self.get<HealthComponent>();
			const PlayerControlComponent* control = self.get<PlayerControlComponent>();
			player = control != nullptr;   // or a survivor walking with it (an ally): its clips follow its speed
			const WeaponPose* weapon = self.get<WeaponPose>();
			dead = health && health->is_dead();
			hurt = health && health->hurt_recently();
			attacking = weapon && (weapon->firing() || weapon->swinging());
			firingGun = weapon && weapon->firing() && !weapon->swinging();
			m_aimLingerLeft = firingGun ? m_look.aimLinger : std::max(0.0f, m_aimLingerLeft - dt);
			m_strafing = false;
			// a new swing by its count: with the attack held the next one starts before the last stops showing
			swingStarted = weapon && weapon->swings() != m_swingsSeen;
			m_swingsSeen = weapon ? weapon->swings() : 0;
			if (const ConsumableComponent* consumable = self.get<ConsumableComponent>())
			{
				// the model of the weapon lent: a melee one swings, a gun is held and fired as the player's own
				if (consumable->melee() && consumable->active()) meleeId = consumable->active()->id;
				else if (consumable->firearm() && consumable->active()) lentGunId = consumable->active()->id;
			}
			// a melee weapon carried in the gun's place swings as a lent one does, with the base weapon's model and clips
			if (meleeId == 0 && lentGunId == 0 && weapon && weapon->base_melee()) meleeId = m_baseWeapon;
			if (control) m_moving = control->moving();
			if (hurt) { r = 1.6f; g = 0.4f; b = 0.4f; } // the player flashes red (IsFlashRedHurt)
			else if (const ConsumableComponent* boost = self.get<ConsumableComponent>())
			{
				// A boost (speed, damage, defence) makes the body glow while it lasts: cyan, orange, blue
				const ConsumableRules* active = boost->active();
				if (active && !active->melee && !active->firearm)
				{
					m_boostClock += dt;
					const float pulse = 0.5f + 0.5f * std::sin(m_boostClock * 7.0f);
					if (active->speedFactor > 1.0f) { g += 0.35f * pulse; b += 0.45f * pulse; }
					if (active->damageFactor > 1.0f) { r += 0.6f * pulse; g += 0.15f * pulse; }
					if (active->defenceFactor > 1.0f) { b += 0.6f * pulse; r -= 0.1f * pulse; }
				}
			}
			faceStep = !player; // the player's facing is its aim (set by the control)
		}
		m_wasAttacking = attacking;
		const int gunId = lentGunId != 0 ? lentGunId : m_baseWeapon;
		const Clips& clips = clips_in_hand(meleeId != 0 ? meleeId : gunId);
		if (emergeLeft <= 0.0f) m_emerging = false;

		const bool knockStarted = knocked && !m_wasKnocked;
		m_wasKnocked = knocked;
		// A new hit starts the hit clip, but not on every bullet (the character's brain says when)
		bool newHit = hurt && !m_wasHurt;
		m_wasHurt = hurt;
		if (hurtClips >= 0)
		{
			newHit = hurtClips != m_hurtClipsSeen;
			m_hurtClipsSeen = hurtClips;
		}
		// A body that walks on its own (not pushed back) takes a hit on the upper body only: the legs keep walking or running
		// (a full-body clip while the body still moved slid it along the floor; the original and its Unity port kept the
		// legs). A body pushed back, or one standing, takes it whole. Needs the look's 'overlayRoot' in the model.
		const bool walking = m_moving && !knocked && !dead;
		const bool upperBody = m_mesh->has_node(m_look.overlayRoot);
		// A short push back (not a fall) staggers with the hit clip, the whole body: the legs do not walk while it is shoved
		const bool shoved = knockStarted && knockLeft < m_look.knockDownAbove && !dead;
		if ((newHit || shoved) && !dead && (m_hitCooldown <= 0.0f || shoved) && !clips.hit.empty())
		{
			for (const auto& name : clips.hit)
			{
				const int index = m_mesh->find_animation(name);
				if (index < 0) continue;
				m_hitClip = index;
				if (walking && upperBody && !shoved)
				{
					const float length = static_cast<float>(m_mesh->get_clip_length_seconds(index));
					m_mesh->play_overlay(index, m_look.overlayRoot, false, hit_pace(m_look));
					m_hitOverlayTimer = length / hit_pace(m_look);
					m_hitTimer = 0.0f;
					m_hitCooldown = m_look.hitCooldown + m_hitOverlayTimer;
				}
				else
				{
					const auto span = clip_span(clips, name, m_mesh->get_clip_length_seconds(index));
					m_mesh->play_animation(index, false, span.first);
					m_hitClipEnd = static_cast<float>(span.second);
					m_hitTimer = static_cast<float>(span.second - span.first) / hit_pace(m_look);
					m_hitCooldown = m_look.hitCooldown + m_hitTimer;
				}
				break;
			}
		}
		else if (m_hitTimer > 0.0f && walking && upperBody && m_hitClip >= 0)
		{
			// hit standing, it walks off before the clip ends: the rest of the reaction moves to the upper body
			// (where the whole-body clip is now: its span's end less what is left of it, at the clips' pace)
			m_mesh->play_overlay(m_hitClip, m_look.overlayRoot, false, hit_pace(m_look), std::max(0.0f, m_hitClipEnd - m_hitTimer * hit_pace(m_look)));
			m_hitOverlayTimer = m_hitTimer;
			m_hitTimer = 0.0f;
		}
		// an enemy's upper-body hit gives way to what takes the whole body (death, a fall, a special step, climbing out)
		if (!player && m_hitOverlayTimer > 0.0f && (dead || knocked || action || emergeLeft > 0.0f))
		{
			m_mesh->stop_overlay();
			m_hitOverlayTimer = 0.0f;
		}

		// A swing shows as it starts; one that starts while the last is less than half shown waits for that half (with the
		// attack held a weapon swings faster than its clip: restarted at every swing the clip never read as a strike)
		if (swingStarted) m_swingQueued = true;
		if (meleeId == 0) m_swingQueued = false;
		const float swingLeft = m_wasSwingClip ? m_swingClipSeconds : m_swingOverlayTimer;
		swingStarted = m_swingQueued && swingLeft <= 0.5f * m_swingClipLength;
		if (swingStarted) m_swingQueued = false;

		// A melee swing on the run with no running swing of its own ('meleeMoving' empty): the swing on the upper body, the legs
		// keep running (a full-body swing, or none at all, while the body moved)
		bool upperSwing = false;
		if (player && meleeId != 0 && swingStarted && m_moving && clips.meleeMoving.empty())
		{
			for (const auto& name : clips.melee)
			{
				const int index = m_mesh->find_animation(name);
				if (index < 0) continue;
				m_mesh->play_overlay(index, m_look.overlayRoot, false, 1.0f);
				m_swingOverlayTimer = static_cast<float>(m_mesh->get_clip_length_seconds(index));
				m_swingClipLength = m_swingOverlayTimer;
				m_wasSwingClip = false;
				upperSwing = true;
				break;
			}
		}
		m_swingOverlayTimer = std::max(0.0f, m_swingOverlayTimer - dt);

		// Turn toward the facing at the game's rotate speed
		if (faceStep && step.Length() > 1e-5f && m_speed > m_look.minFacingSpeed)
		{
			m_yawTarget = actor_yaw(step.x, -step.y);
			if (!m_yawKnown) { self.yaw = m_yawTarget; m_yawKnown = true; }
		}
		if (m_yawKnown && !player)
		{
			const float diff = angle_difference(m_yawTarget, self.yaw);
			const float most = m_look.turnSpeed * dt;
			self.yaw += (std::fabs(diff) <= most || dt <= 0.0f) ? diff : (diff > 0.0f ? most : -most);
		}

		// The body kicks back from each shot, against the way it aims
		Pakal::Vec2 shown = drawn + m_drawOffset;   // (a hit's tremble: only the model moves)
		if (player)
		{
			const WeaponPose* gun = self.get<WeaponPose>();
			const PlayerControlComponent* aim = self.get<PlayerControlComponent>();
			if (gun && aim)
			{
				shown -= (0.1f * gun->recoil()) * aim->facing();
			}
		}
		float lo[3], hi[3];
		m_mesh->get_bounds(lo, hi);
		const float height = hi[1] - lo[1];
		const float scale = height > 0.001f ? m_look.height / height : 1.0f;
		// the soles on the floor as it is drawn there (a model's lowest point may be under its origin, and the asphalt is
		// drawn under the sidewalks)
		const float floor = (s_floor ? s_floor(shown) : 0.0f) - lo[1] * scale - m_sink;
		m_mesh->set_position(shown.x, floor + raised + lift - sink * m_look.height * 0.5f, -shown.y);
		m_mesh->set_rotation(tumble, self.yaw + m_aimTurn, 0.0f);
		m_mesh->set_scale(burst ? 0.0f : scale);
		m_mesh->set_color(m_look.tint[0] * r, m_look.tint[1] * g, m_look.tint[2] * b);

		// The clip: the speed picks walk or run, and the playback follows it so the feet do not slide
		const bool fast = m_speed > m_look.fastAbove && !clips.fast.empty();
		float clipSpeed = m_look.clipSpeed;   // (a clip at its own pace; the fitted ones and the legs set theirs)
		auto actionClips = action && !action->name.empty() ? clips.actions.find(action->name) : clips.actions.end();
		if (!m_forced.empty())
		{
			play_clip(*m_mesh, { m_forced }, true);
		}
		else if (!dead && emergeLeft > 0.0f)
		{
			// Climbing out: the look's "emerge" action, or its getting up, from the start over the whole climb
			if (!m_emerging)
			{
				m_emerging = true;
				m_knockStep = 0;
				auto own = clips.actions.find("emerge");
				const std::vector<std::string>& names = own != clips.actions.end() ? own->second : clips.getUp;
				m_actionSpeed = 1.0f;
				for (const auto& name : names)
				{
					const int index = m_mesh->find_animation(name);
					if (index >= 0)
					{
						const auto span = clip_span(clips, name, m_mesh->get_clip_length_seconds(index));
						m_mesh->play_animation(index, false, span.first);
						const double length = span.second - span.first;
						if (length > 0.0 && emergeSeconds > 0.0f) m_actionSpeed = static_cast<float>(length / emergeSeconds);
						break;
					}
				}
			}
			clipSpeed = m_actionSpeed;
		}
		else if (!dead && actionClips != clips.actions.end())
		{
			// A step of a special attack: its clip from the start, over the step's time
			if (action->serial != m_actionSerial)
			{
				m_actionSerial = action->serial;
				m_actionSpeed = 1.0f;
				m_spanLeft = -1.0f;
				for (const auto& name : actionClips->second)
				{
					const int index = m_mesh->find_animation(name);
					if (index >= 0)
					{
						// its stretch (or the whole clip) fitted into the step's seconds; a stretch then holds its last frame
						const auto span = clip_span(clips, name, m_mesh->get_clip_length_seconds(index));
						m_mesh->play_animation(index, action->loop, span.first);
						const double length = span.second - span.first;
						if (length > 0.0 && action->seconds > 0.0f) m_actionSpeed = static_cast<float>(length / action->seconds);
						if (!action->loop && clips.ranges.count(name) && m_actionSpeed > 0.0f) m_spanLeft = static_cast<float>(length) / m_actionSpeed;
						break;
					}
				}
			}
			clipSpeed = m_actionSpeed;
			if (m_spanLeft >= 0.0f)
			{
				m_spanLeft -= dt;
				if (m_spanLeft <= 0.0f) clipSpeed = 0.0f;
			}
		}
		else if (dead)
		{
			// the death clip once (its stretch, when the look gives one: it then holds the stretch's last frame)
			m_knockStep = 0;
			const auto* wet = water_clips(clips, m_water, Role::Death);
			for (const auto& name : wet ? *wet : m_crouched && !clips.crouchDeath.empty() ? clips.crouchDeath : clips.death)
			{
				const int index = m_mesh->find_animation(name);
				if (index < 0) continue;
				if (m_mesh->get_current_animation() != index)
				{
					const auto span = clip_span(clips, name, m_mesh->get_clip_length_seconds(index));
					m_mesh->play_animation(index, false, span.first);
					m_spanLeft = clips.ranges.count(name) ? static_cast<float>(span.second - span.first) / m_look.clipSpeed : -1.0f;
				}
				else if (m_spanLeft >= 0.0f)
				{
					m_spanLeft -= dt;
					if (m_spanLeft <= 0.0f) clipSpeed = 0.0f;
				}
				break;
			}
		}
		else if ((knockStarted && knockLeft >= m_look.knockDownAbove && !clips.knockDown.empty()) || m_knockStep > 0)
		{
			// Knocked back: down, then up again, the getting up fitted into what is left of the stun
			auto play_once = [this, &clips](const std::vector<std::string>& names)
			{
				for (const auto& name : names)
				{
					const int index = m_mesh->find_animation(name);
					if (index >= 0)
					{
						const auto span = clip_span(clips, name, m_mesh->get_clip_length_seconds(index));
						m_mesh->play_animation(index, false, span.first);
						return static_cast<float>(span.second - span.first);
					}
				}
				return 0.0f;
			};
			if (m_knockStep == 0)
			{
				m_knockStep = 1;
				// the fall and the getting up together fitted into the stun (a quick knockdown plays them quicker: the body
				// is never still lying when the game has it up)
				float upLength = 0.0f;
				for (const auto& name : clips.getUp)
				{
					const int index = m_mesh->find_animation(name);
					if (index < 0) continue;
					const auto span = clip_span(clips, name, m_mesh->get_clip_length_seconds(index));
					upLength = static_cast<float>(span.second - span.first);
					break;
				}
				m_knockClipLeft = play_once(clips.knockDown);
				m_actionSpeed = std::max(m_look.clipSpeed, (m_knockClipLeft + upLength) / std::max(0.2f, knockLeft));
			}
			m_knockClipLeft -= dt * m_actionSpeed;
			if (m_knockClipLeft <= 0.0f)
			{
				const float length = m_knockStep == 1 ? play_once(clips.getUp) : 0.0f;
				m_knockStep = length > 0.0f ? 2 : 0;
				m_knockClipLeft = length;
				m_actionSpeed = length > 0.0f ? std::max(m_look.clipSpeed, length / std::max(0.2f, knockLeft)) : m_look.clipSpeed;
			}
			clipSpeed = m_actionSpeed;
		}
		else if (m_hitTimer > 0.0f)
		{
			// the hit clip plays out (it was started above), at its own pace
			clipSpeed = hit_pace(m_look);
		}
		else if (player && meleeId != 0 && !clips.melee.empty() && !upperSwing && (swingStarted || m_wasSwingClip))
		{
			// One swing of the melee weapon (on the run if it has a running swing), then back to moving or standing
			if (swingStarted)
			{
				const auto& swings = m_moving && !clips.meleeMoving.empty() ? clips.meleeMoving : clips.melee;
				for (const auto& name : swings)
				{
					const int index = m_mesh->find_animation(name);
					if (index >= 0)
					{
						m_mesh->play_animation(index, false);
						m_swingClipSeconds = static_cast<float>(m_mesh->get_animation_length_seconds()) / m_look.clipSpeed;
						m_swingClipLength = m_swingClipSeconds;
						break;
					}
				}
			}
			m_wasSwingClip = true;
			m_swingClipSeconds -= dt;
			if (m_swingClipSeconds <= 0.0f) m_wasSwingClip = false;
		}
		else if (attacking && !player)
		{
			// One swing per attack, timed so that it lands when the hit does
			if (attackStarted)
			{
				for (const auto& name : clips.attack)
				{
					const int index = m_mesh->find_animation(name);
					if (index >= 0)
					{
						m_mesh->play_animation(index, false);
						break;
					}
				}
				const double length = m_mesh->get_animation_length_seconds();
				m_attackClipSpeed = (length > 0.0 && attackSeconds > 0.0f) ? static_cast<float>(length / attackSeconds) : 1.0f;
			}
			clipSpeed = m_attackClipSpeed;
		}
		else if (m_moving)
		{
			// The player walks while firing (the legs of the walk clip) and runs otherwise; with a melee weapon it has
			// its own walk and run (meleeMove; meleeFast past fastAbove, when the look has one)
			// in the water its own legs win (swimming, wading deep): no strafe, no aimed walk
			const auto* wet = water_clips(clips, m_water, Role::Move);
			const bool low = !wet && m_crouched && !clips.crouchMove.empty();
			const bool aiming = player && (firingGun || m_aimLingerLeft > 0.0f) && !clips.walkFire.empty();
			// The step against the facing (where it aims): ahead, sideways (left or right) or backwards
			const PlayerControlComponent* control = player ? self.get<PlayerControlComponent>() : nullptr;
			const float length = step.Length();
			const Pakal::Vec2 facing = control ? control->facing() : Pakal::Vec2(0.0f, 0.0f);
			const float ahead = length > 1e-5f ? Pakal::dot(step, facing) / length : 1.0f;
			const bool right = Pakal::dot(step, Pakal::Vec2(facing.y, -facing.x)) > 0.0f;   // (the facing's right, x east y north)
			const bool gunLegs = !wet && aiming && meleeId == 0 && !low && control && length > 1e-5f;
			const bool hasStrafe = !clips.strafeLeft.empty() || !clips.strafeRight.empty();
			const bool sideways = gunLegs && hasStrafe && std::abs(ahead) < m_look.strafeCos;
			const bool backwards = !sideways && control && length > 1e-5f && ahead < -m_look.backpedalCos;
			const bool ownBack = backwards && gunLegs && !clips.walkFireBack.empty();
			m_strafing = sideways || ownBack;   // (the upper body holds the gun aimed)
			// the side's own clip, else the other side's played backwards
			const std::vector<std::string>& side = right ? (clips.strafeRight.empty() ? clips.strafeLeft : clips.strafeRight)
				: (clips.strafeLeft.empty() ? clips.strafeRight : clips.strafeLeft);
			const bool sideReversed = right ? clips.strafeRight.empty() : clips.strafeLeft.empty();
			const bool meleeLegs = !wet && player && meleeId != 0 && !clips.meleeMove.empty();
			const bool meleeSplit = meleeLegs && !clips.meleeFast.empty();   // (a walk and a run of its own: each its reference)
			const auto& legs = wet ? *wet
				: meleeSplit && fast ? clips.meleeFast
				: meleeLegs ? clips.meleeMove
				: (low ? clips.crouchMove
				: (sideways ? side
				: (ownBack ? clips.walkFireBack
				: (aiming ? clips.walkFire : (fast ? clips.fast : clips.move)))));
			play_clip(*m_mesh, legs, true, m_loopPhase);
			const float fireRef = m_look.walkFireRef > 0.0f ? m_look.walkFireRef : m_look.walkRef;
			const float reference = wet ? water_ref(m_look, m_water)
				: meleeSplit ? (&legs == &clips.meleeFast ? m_look.runRef : m_look.walkRef)
				: low ? (m_look.crouchRef > 0.0f ? m_look.crouchRef : m_look.walkRef)
				: sideways ? (m_look.strafeRef > 0.0f ? m_look.strafeRef : fireRef)
				: ownBack ? (m_look.walkFireBackRef > 0.0f ? m_look.walkFireBackRef : fireRef)
				: &legs == &clips.walkFire ? fireRef : (fast ? m_look.runRef : m_look.walkRef);
			clipSpeed = std::clamp(m_speed / reference, 0.6f, std::max(0.6f, m_look.clipSpeedMax));
			// a side borrowed from the other, or walking away from the aim (backpedalling) with no clip of its own: backwards
			if (!wet && ((sideways && sideReversed) || (backwards && !ownBack))) clipSpeed = -clipSpeed;
		}
		else
		{
			// standing: a melee weapon's rest, a two-handed gun's (held in both hands) or one with its own clips (its class's
			// rest: a fitted pistol is aimed), or the plain one
			const int restId = meleeId != 0 ? meleeId : gunId;
			auto lent = m_weaponHeld.find(restId);
			const Held* rest = restId != 0 && lent != m_weaponHeld.end() && m_weaponMeshes.count(restId) ? &lent->second
				: (m_look.hasHeld ? &m_look.held : nullptr);
			const bool twoHanded = player && rest && (rest->twoHanded || rest->hasClips) && !clips.gunIdle.empty();
			const auto* wet = water_clips(clips, m_water, Role::Idle);
			play_clip(*m_mesh, wet ? *wet
				: player && meleeId != 0 && !clips.meleeIdle.empty() ? clips.meleeIdle
				: (m_crouched && !clips.crouchIdle.empty() ? clips.crouchIdle : (twoHanded ? clips.gunIdle : clips.idle)), true, m_loopPhase);
		}
		m_mesh->set_animation_speed(m_frozen ? 0.0f : clipSpeed);

		// The player's upper body: the fire clip once per fire cycle while firing, the reload clip over the reload time
		if (player)
		{
			const WeaponPose* weapon = self.get<WeaponPose>();
			auto find = [this](const std::vector<std::string>& names)
			{
				for (const auto& name : names)
				{
					const int index = m_mesh->find_animation(name);
					if (index >= 0) return index;
				}
				return -1;
			};
			const int reloadClip = find(clips.reload);
			const int fireClip = find(clips.fire);
			if ((m_hitOverlayTimer > 0.0f || m_swingOverlayTimer > 0.0f) && !dead)
			{
				// (a hit or a swing on the run plays on the upper body: firing, reloading or the melee weapon's rest wait for it)
			}
			else if (dead || meleeId != 0 || !weapon)
			{
				m_mesh->stop_overlay();
			}
			else if (weapon->reloading() && reloadClip >= 0)
			{
				if (m_mesh->get_overlay() != reloadClip || !m_mesh->overlay_playing())
				{
					const float seconds = std::max(0.1f, weapon->reload_seconds());
					m_mesh->play_overlay(reloadClip, m_look.overlayRoot, false, static_cast<float>(m_mesh->get_clip_length_seconds(reloadClip) / seconds));
				}
			}
			else if (firingGun && fireClip >= 0)
			{
				const float cycle = std::max(0.05f, weapon->cycle_seconds());
				m_mesh->play_overlay(fireClip, m_look.overlayRoot, true, static_cast<float>(m_mesh->get_clip_length_seconds(fireClip) / cycle));
			}
			else if (m_strafing && find(clips.aimIdle.empty() ? clips.gunIdle : clips.aimIdle) >= 0)
			{
				// strafing between shots: the upper body holds the gun aimed (its aimed rest, else the gun's rest) over the
				// strafing legs
				const int rest = find(clips.aimIdle.empty() ? clips.gunIdle : clips.aimIdle);
				if (m_mesh->get_overlay() != rest || !m_mesh->overlay_playing()) m_mesh->play_overlay(rest, m_look.overlayRoot, true, 1.0f);
			}
			else
			{
				m_mesh->stop_overlay();
			}
		}

		// The hand holds the gun (the equipped one), or the weapon a consumable lends
		const int shownId = meleeId != 0 ? meleeId : gunId;
		const bool weaponShown = shownId != 0 && m_weaponMeshes.count(shownId) != 0;
		const bool hidden = dead || m_handsFree;
		if (m_held)
		{
			m_held->set_visible(!weaponShown && !hidden);
		}
		for (auto& entry : m_weaponMeshes)
		{
			entry.second->set_visible(entry.first == shownId && !hidden);
		}
		for (auto& entry : m_pairMeshes)
		{
			// a pair's twin with its weapon (0: the gun the player starts with, shown when no other is)
			entry.second->set_visible(!hidden && (entry.first == 0 ? !weaponShown && m_held != nullptr : entry.first == shownId));
		}
		m_inHand = nullptr;
		if (weaponShown) { auto found = m_weaponHeld.find(shownId); if (found != m_weaponHeld.end()) m_inHand = &found->second; }
		else if (m_look.hasHeld) m_inHand = &m_look.held;

		// The gun points where the shots go: a clip may hold it turned from the body (a rifle at the shoulder, the torso side
		// on), so the body turns by what its barrel is off the aim (measured on the last drawn pose, eased). Not with a melee
		// weapon, down, or with no gun model
		float aimTurnGoal = 0.0f;
		float hand[16];
		if (player && !dead && meleeId == 0 && m_inHand && m_inHand->hasMuzzle && m_mesh->get_node_world(m_inHand->bone, hand))
		{
			const auto local = m_inHand->placement();
			float axis[3];   // the barrel's axis (the weapon model's +z) in the world
			float inBone[3];
			for (int i = 0; i < 3; ++i) inBone[i] = local[8 + i];
			for (int i = 0; i < 3; ++i) axis[i] = hand[i] * inBone[0] + hand[4 + i] * inBone[1] + hand[8 + i] * inBone[2];
			if (axis[0] * axis[0] + axis[2] * axis[2] > 1e-6f)
			{
				const float barrelYaw = actor_yaw(axis[0], axis[2]);
				aimTurnGoal = std::clamp(m_aimTurn + angle_difference(self.yaw, barrelYaw), -1.2f, 1.2f);
			}
		}
		static const bool aimAlignOff = std::getenv("PAKAL_AIM_ALIGN") && std::string(std::getenv("PAKAL_AIM_ALIGN")) == "0";
		if (aimAlignOff || m_look.aimAlign == "off" || (m_look.aimAlign == "firing" && !firingGun && m_aimLingerLeft <= 0.0f)) aimTurnGoal = 0.0f;
		m_aimTurn += (aimTurnGoal - m_aimTurn) * std::min(1.0f, dt * 10.0f);

		// The other hand on the gun (two-bone IK of the look's 'reach' arm toward the weapon's grip): always on a long gun,
		// on a pistol while it fires; not while reloading, swinging or down. Blended in and out.
		if (player && !m_look.reach[0].empty())
		{
			const Held* held = nullptr;
			if (weaponShown) { auto found = m_weaponHeld.find(shownId); if (found != m_weaponHeld.end()) held = &found->second; }
			else if (m_look.hasHeld) held = &m_look.held;
			const WeaponPose* weapon = self.get<WeaponPose>();
			const bool busy = dead || (weapon && (weapon->reloading() || weapon->swinging()));
			static const bool reachOff = std::getenv("PAKAL_REACH") && std::string(std::getenv("PAKAL_REACH")) == "off";
			const bool wanted = held && held->hasGrip && !busy && !reachOff && (held->twoHanded || firingGun);
			const float step = std::min(1.0f, dt * 8.0f);
			m_reachWeight += ((wanted ? 1.0f : 0.0f) - m_reachWeight) * step;
			if (held && held->hasGrip && m_reachWeight > 0.01f)
			{
				// the grip in the bone's frame: the weapon's placement in the hand times the grip in the weapon
				Held fitted = *held;
				// Debug: PAKAL_REACH=x,y,z puts the grip there (in the weapon's model) to fit it; =off turns the reach off
				static const char* forced = std::getenv("PAKAL_REACH");
				static float forcedGrip[3] = { 0.0f, 0.0f, 0.0f };
				static const bool hasForced = forced && std::sscanf(forced, "%f,%f,%f", &forcedGrip[0], &forcedGrip[1], &forcedGrip[2]) == 3;
				if (hasForced) std::copy(forcedGrip, forcedGrip + 3, fitted.grip);
				float at[3];
				fitted.grip_in_bone(at);
				m_mesh->set_reach(m_look.reach[0], m_look.reach[1], m_look.reach[2], held->bone, at, m_reachWeight);
			}
			else
			{
				m_mesh->set_reach(std::string(), std::string(), std::string(), std::string(), nullptr, 0.0f);
			}
		}
	}
}
