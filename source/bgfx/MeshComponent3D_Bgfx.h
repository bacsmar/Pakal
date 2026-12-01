///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: MeshComponent3D_Bgfx.h
//
// Purpose: 3D mesh rendering component using bgfx. Loads a model file through Assimp and draws it
//          with the directional-light mesh program owned by BgfxGraphicsSystem.
//          Models with bones are skinned on the GPU and can play their animation clips.
//
///////////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once
#include "AnimationMarks.h"
#include "Config.h"
#include "graphics/ModelShape.h"
#include <bgfx/bgfx.h>
#include <assimp/matrix4x4.h>
#include <assimp/quaternion.h>
#include <assimp/vector3.h>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

struct aiScene;
struct aiNode;
struct aiAnimation;
struct aiNodeAnim;
namespace Assimp { class Importer; }

namespace Pakal
{
	class BgfxGraphicsSystem;

	// How a material is drawn. Opaque and AlphaTest go in the opaque pass; the others are blended in
	// the transparent pass, after every opaque mesh, without writing depth.
	enum class MaterialBlend
	{
		Opaque,
		AlphaTest, // texels below half alpha are discarded (foliage, fences)
		Alpha,     // blended by the texture alpha (glass, decals)
		Additive,  // added to the frame, unlit (glows, beams)
		Multiply   // darkens what is behind (fake shadows)
	};

	class _PAKALExport MeshComponent3D_Bgfx
	{
	public:
		explicit MeshComponent3D_Bgfx(BgfxGraphicsSystem* graphicsSystem = nullptr);
		virtual ~MeshComponent3D_Bgfx();

		// Loads every mesh of the file into one vertex buffer, with one submesh per material.
		// Static models get their node transforms baked into the vertices. Skinned models keep
		// bind-pose vertices and move them with the bone palette. Returns false if the file cannot be read.
		bool load_model(const std::string& path);
		// A character made of parts (CharacterRecipe, docs/MODULAR_CHARACTERS.md): its parts assembled into one skinned model
		// (CharacterAssembly), loaded as a file is. False (logged) when the parts cannot be assembled.
		bool load_character(const struct CharacterRecipe& recipe);
		bool is_loaded() const { return m_loaded; }

		// The same in two halves, for loading in the background (AssetCache): decode() reads and builds the model on any
		// thread without the graphics system (nullptr when the file cannot be read); upload() makes its GPU resources on the
		// graphics thread. The result is not drawn by itself: it is a prototype that instances share_from().
		static std::unique_ptr<MeshComponent3D_Bgfx> decode(const std::string& path);
		// load_character's half for any thread: the parts assembled and the model built (nullptr, logged, when they cannot
		// be), upload() then on the graphics thread. A level with many recipes assembles them side by side
		static std::unique_ptr<MeshComponent3D_Bgfx> decode_character(const struct CharacterRecipe& recipe);
		bool upload();
		bool is_skinned() const { return m_skinned; }

		// Bounds of the model as loaded (bind pose for skinned models), before position, rotation and scale.
		void get_bounds(float min[3], float max[3]) const;

		// The model's shape for the genres (graphics/ModelShape.h: its box, a split crown's base, its columns), filled at
		// load and shared by its copies; get_bounds and get_columns read it too
		const ModelShape& shape() const { return m_shape; }
		using Columns = ModelShape::Columns;
		// Its columns (static models 2 units tall or more), or null
		const Columns* get_columns() const { return m_shape.columns.get(); }

		void set_position(float x, float y, float z);
		void set_rotation(float pitch, float yaw, float roll); // radians, applied in X, Y, Z order
		void set_scale(float uniform);

		// Shares the GPU resources of a loaded model. The instance does not own them, so the source must outlive every
		// instance. A skinned instance also reads the source's skeleton and clips, and keeps its own pose and animation.
		void share_from(const MeshComponent3D_Bgfx& source);
		// What loading models cost since the last call (models, import, textures, shadow casters), for the log
		static std::string take_load_stats();

		// Full object transform, column-major (bgfx layout). Replaces position, rotation and scale.
		void set_matrix(const float* matrix16);
		void clear_matrix() { m_hasMatrix = false; mark_moved(); }
		// Its world matrix as drawn (column-major): the one set, or its position, rotation and scale
		void get_world_matrix(float out16[16]);

		// A ground layer's text (materials.xml mix or mix2) as its texture's path and the shader's values (u_groundMix0/1:
		// 1 / meters a repeat, the noise threshold its coverage needs, 1 / patch size, edge softness); false when it names none
		static bool parse_mix_layer(const std::string& modelPath, const char* text, std::string& texture, float values[4]);
		// Its materials as drawn, one per submesh: the file's material (index, name), the color multiplier (a glTF base
		// color factor, with materials.xml's tint in its place), how it blends and whether both sides show
		struct MaterialInfo
		{
			unsigned material = 0;
			std::string name, blend;
			float tint[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
			bool doubleSided = false;
		};
		std::vector<MaterialInfo> get_materials() const;
		// The model's <model>.materials.xml as read: each material's attributes (name, blend, tint, mix...), in file order
		static std::vector<std::vector<std::pair<std::string, std::string>>> read_material_overrides(const std::string& modelPath);

		// Animation (skinned models only). Clips come from the animations stored in the file.
		int get_animation_count() const { return static_cast<int>(m_animations.size()); }
		const std::string& get_animation_name(int index) const;
		int find_animation(const std::string& name) const; // -1 if the model has no clip with that name
		int get_current_animation() const { return m_currentAnimation; }
		// 'startSeconds': where in the clip it starts (wrapped into a looping clip, clamped into one that plays once)
		void play_animation(int index, bool loop = true, double startSeconds = 0.0);
		// Playback speed of the clips (1: as authored)
		void set_animation_speed(float speed) { m_animationSpeed = speed; }
		float get_animation_speed() const { return m_animationSpeed; }
		// Seconds the playing clip has run, and its length (0 when none is playing)
		double get_animation_length_seconds() const;
		void stop_animation() { m_currentAnimation = -1; }

		// A second clip on top of the main one for the branch of the skeleton under 'fromNode' (the upper body shooting
		// while the legs run). It blends in and out over a moment; a clip that does not loop fades out when it ends.
		// 'startSeconds': where in the clip it starts (a reaction moved from the whole body to the upper body goes on).
		void play_overlay(int index, const std::string& fromNode, bool loop, float speed = 1.0f, double startSeconds = 0.0);
		// Whether the model has a node (a bone) of that name
		bool has_node(const std::string& name) const { return m_nodesByName.count(name) != 0; }
		void stop_overlay();
		bool overlay_playing() const { return m_overlay >= 0 && !m_overlayEnding; }
		int get_overlay() const { return m_overlay; }
		// How many files the model's clips are borrowed from and kept alive by it (a .clips.json's, an assembled
		// character's skeleton): each one's channels are what the model's clips play
		size_t get_borrowed_clip_files() const { return m_borrowed.size(); }
		// Length of a clip in seconds (any clip, not only the playing one)
		double get_clip_length_seconds(int index) const;
		// A named moment of a clip, in seconds from its start (AnimationMarks.h): as the main clip's playback passes it,
		// onClipMark is called with the clip's index and the mark's name (during update(), on the graphics thread)
		void add_clip_mark(int index, double seconds, const std::string& name);
		std::function<void(int clip, const std::string& mark)> onClipMark;
		// Posed off the graphics thread (BgfxGraphicsSystem's posing on its workers): the marks it passes are held, then
		// flush_marks reports them on the graphics thread, as ever
		void defer_marks(bool on) { m_marks.defer(on); }
		void flush_marks() { m_marks.flush(onClipMark); }
		// Attached to another model's bone (its place follows that model's pose: posed after it)
		bool attached() const { return m_attachParent != nullptr; }

		// Keeps the skeleton's root over its bind position: the clips' horizontal travel is dropped
		// and only the vertical motion stays. For characters whose movement comes from gameplay code.
		void set_in_place(bool inPlace) { m_inPlace = inPlace; }

		// Follows a bone: from now on its world transform (render space, column-major) is kept up to date as the clip
		// plays, for attaching things to it (a weapon in a hand). Read it with get_node_world, from any thread.
		void watch_node(const std::string& name);
		bool get_node_world(const std::string& name, float out[16]) const;

		// Graphics thread: a node of a static model turned (a wheel that rolls, a fan, a propeller): its meshes and its
		// children's, 'radians' about 'axis' (in the node's own frame, as the file places it) through the centre of their
		// own box, so the file needs no pivot at the hub. Each call sets the angle from how the file has it (0: as modelled).
		// The model is then drawn by itself (not instanced with its copies); its shadow keeps the node as modelled (a wheel
		// casts the same shadow turned). False for a skinned model (its clips move its nodes), for a name with no meshes under
		// it, and for a node inside (or around) another one already turned.
		bool spin_node(const std::string& name, const float axis[3], float radians);
		// The matrix (model space, column-major) a node of this model is drawn with now: identity while not turned. False
		// when spin_node could not turn it
		bool node_spin_matrix(const std::string& name, float out16[16]) const;
		// How a submesh is drawn now: its indices in runs, in order, each with the model's matrix (spin -1) or a turned node's
		// (render; empty when nothing of it is turned)
		struct IndexRun { uint32_t start, count; int spin; };
		void runs_of(size_t subIndex, std::vector<IndexRun>& out) const;

		// Two-bone IK (an arm reaching for a point): after the clip's pose, the chain upper -> lower -> end is bent so 'end'
		// reaches 'offset' (in the 'anchor' node's frame, model units), turning about the shoulder and the elbow in the plane
		// the clip's elbow gives. A hand on the gun the other hand holds. 'weight' 0..1 blends from the clip's pose; 0 turns it
		// off. Names that are not in the skeleton leave it off.
		void set_reach(const std::string& upper, const std::string& lower, const std::string& end, const std::string& anchor,
			const float offset[3], float weight);

		// Makes this model follow a bone of another one (a weapon in a hand): when drawn, its transform is the bone's
		// world transform times 'local' (column-major). The parent must outlive it and be drawn first.
		void attach_to(MeshComponent3D_Bgfx* parent, const std::string& node, const float local[16]);

		// 1: solid. Below that every material of this instance is drawn see-through (a building between the camera and the
		// player). Textures with a transparent alpha channel show it through.
		void set_opacity(float opacity) { m_opacity = opacity; }
		float get_opacity() const { return m_opacity; }
		// Faded by dithering: below full opacity the model stays solid (opaque pass, depth written) and leaves out a share of
		// its pixels in a fixed pattern. Much cheaper than blending a model with many layers (a tree's leaves).
		void set_fade_dither(bool dither) { m_fadeDither = dither; }
		// Faded by cutting it away: below full opacity the model stays solid and leaves out what is above a height that goes
		// down from its top to 'keep' meters over its base as the opacity falls to 'floor'; the 'rim' meters under the cut
		// are drawn flat in 'rimColor' (0..1), so the cut's edge reads. Like a model kit with its upper floors lifted off.
		void set_fade_cut(float keep, float rim, const float rimColor[3], float floor);
		// It needs the blended pass (blended materials, or faded by blending)
		bool needs_transparent_pass() const { return m_hasTransparent || (m_opacity < 0.995f && !m_fadeDither && !m_fadeCut); }
		// Instancing: a static copy drawn as its model is (whole, no lightmap, color or clay of its own) can go with the
		// other copies of its model in one draw (render_instances); the copies of one model share their vertex buffer
		bool instanceable() const
		{
			return m_loaded && !m_skinned && !m_attachParent && !hidden() && m_opacity >= 0.995f && m_lightmapRect[0] <= 0.0f
				&& m_clay <= 0.0f && m_color[0] == 1.0f && m_color[1] == 1.0f && m_color[2] == 1.0f && !painted()
				&& m_scatter.empty() && !m_shadowOnly   // (a shadow proxy casts through the cut-out program, drawn alone)
				&& m_spins.empty();                     // (a turned node draws with a matrix of its own: spin_node)
		}
		uint16_t instance_key() const { return m_vertexBuffer.idx; }
		// The frame an instanced draw took it (the frame's loop then leaves it out)
		void mark_instanced(uint32_t frame) { m_instancedFrame = frame; }
		// In one of the frame's instance groups (losing it makes them be built again)
		void set_grouped(bool grouped) { m_grouped = grouped; }
		bool grouped() const { return m_grouped; }
		bool instanced_in(uint32_t frame) const { return m_instancedFrame == frame; }
		// Whether the sun's view draws it this frame (render_depth's tests)
		bool drawn_in_depth_view();
		// The copies of one model (all instanceable, the same instance_key) in one draw per material, each with its own
		// transform: their solid materials in the main view ('depth' false: the blended ones stay for the transparent pass),
		// or their depth in the sun's ('depth' true). False when bgfx has no room for them this frame (draw them one by one)
		static bool render_instances(bgfx::ViewId viewId, bgfx::ProgramHandle program, const std::vector<MeshComponent3D_Bgfx*>& copies,
			bool depth, bool alphaToCoverage = false);
		// A hidden model is not drawn (a held weapon that is not in use). Scale 0 hides it too (pooled models): neither is
		// drawn in any pass nor animated.
		void set_visible(bool visible) { m_visible = visible; }
		bool hidden() const { return !m_visible || (!m_hasMatrix && !m_attachParent && m_scale <= 0.0f); }
		// Whether the main view draws it this frame (seen, loaded, in the camera's frustum): the frame skips the rest
		bool drawn_in_main_view() { return !hidden() && m_loaded && !m_shadowOnly && (m_scatter.empty() ? !outside_frustum(0) : scatter_seen()); }
		// Scattered: one model drawn at many places in one instanced draw per material (a patch of grass, its plants and
		// stones): 'matrices' are the copies' world transforms, 16 floats each (column-major), and the component's own
		// transform is left out. A copy farther than 'reach' meters from the focus (set_scatter_focus) is not drawn, and it grows out of the
		// ground over the last 'grow' meters of that (no plant pops in). A scattered model casts no shadow (ground cover)
		// and is drawn by render_scatter only
		void set_scatter(std::vector<float> matrices, float reach, float grow);
		bool scattered() const { return !m_scatter.empty(); }
		// The copies of a scattered model the camera sees, near enough, in one draw per material (its solid ones), once
		// drawn_in_main_view said it is seen; false when bgfx has no room for them this frame
		bool render_scatter(bgfx::ViewId viewId, bgfx::ProgramHandle program, bool alphaToCoverage);
		// Every scattered model's reach times 'scale' (a quality level's: a cheap phone draws its grass nearer)
		static void set_scatter_scale(float scale);
		// The share of every scattered model's copies drawn, 0..1 (a cheap phone draws fewer): always the same ones, picked
		// by their place in the list, so none blinks
		static void set_scatter_density(float density);
		// Foliage thinned with distance from the cover's focus: an alpha-tested model's leaf cards (each submesh's pieces kept in
		// a random order) all drawn out to 'nearMeters', then fewer, down to 'farShare' of them from 'farMeters' on. Thousands of
		// overlapping cards still read as a full crown with a share of them, and the pixels shaded fall with it. farShare 1: off
		// (the default). Any thread. The one-by-one draws only (instanced groups draw every card).
		// 'nearShare': the share kept out to 'nearMeters' (from a top-down camera every crown in view is near the focus, and
		// thousands of overlapping cards read full at half). The sun's shadow map takes the same share (at High, where the
		// cards cast whole).
		static void set_foliage_lod(float nearMeters, float farMeters, float farShare, float nearShare = 1.0f);
		// Where the scattered models' reach is measured from: what the camera looks at (a top-down camera's eye is tens of
		// meters up and back, and its narrow view sees a patch of ground round the player). Until it is set, the eye
		static void set_scatter_focus(float x, float y, float z);
		// Bumped by each set_scatter: the graphics system's list of scattered models is made again
		static uint32_t scatter_version();
		// What other drawers of the frame share with the models (BgfxGrass): the main view's frustum planes (false before a
		// camera set it), where the reach of the cover is measured from, and the wind (bend, speed)
		static bool main_frustum(float planes[6][4]);
		static void scatter_origin(float out[3]);
		static void wind(float out[2]);
		static void camera_eye(float out[3]);   // the main camera's position (from its view matrix)
		// The sun's shadow as set_shadow_state left it: false when there is none this frame (strength 0 or no map)
		static bool sun_shadow(bgfx::TextureHandle& map, float matrix[16], float params[4]);
		static bgfx::TextureHandle white_texture();   // one white texel (a sampler that must be bound to something)

		// Color multiplied over every material of this instance (1, 1, 1: as authored)
		void set_color(float r, float g, float b) { m_color[0] = r; m_color[1] = g; m_color[2] = b; }
		void get_color(float out[3]) const { out[0] = m_color[0]; out[1] = m_color[1]; out[2] = m_color[2]; }
		// This instance's walls and roof painted (a building in colors of its own, its model shared): 'mask' is an image laid
		// over the atlas named 'atlas' (its file name without extension) whose red marks the wall texels and green the
		// roof texels; there the shader takes the color, shaded as the texture was. Colors rgb 0..1. Graphics thread, after
		// it loaded. False when the mask does not load or no material uses that atlas.
		bool set_paint(const std::string& atlas, const std::string& mask, const float wall[3], const float roof[3]);
		bool painted() const { return bgfx::isValid(m_paintMask); }

		// Where this instance is in the level's lightmap atlas: uv = (u0, v0) + its model's second UV set * scale. Instances of
		// one model share its mesh and each has its own place. Scale 0: no lightmap (the light probes light it).
		void set_lightmap_rect(float scale, float u0, float v0) { m_lightmapRect[0] = scale; m_lightmapRect[1] = u0; m_lightmapRect[2] = v0; }
		bool has_lightmap() const { return m_lightmapRect[0] > 0.0f; }
		// Its shadow on the floor is baked in the lightmap: the quality levels that keep only moving things in the sun's
		// shadow map leave it out
		void set_shadow_baked(bool baked) { m_shadowBaked = baked; }
		// Shadow proxies: a model that casts no shadow (a tree whose crown of thousands of cards a few quads cast for), and one
		// drawn only into the sun's shadow map, never on screen (those quads)
		void set_casts_shadow(bool casts) { m_castsShadow = casts; }
		bool casts_shadow() const { return m_castsShadow; }
		void set_shadow_only(bool only) { m_shadowOnly = only; }
		bool shadow_only() const { return m_shadowOnly; }
		bool shadow_baked() const { return m_shadowBaked; }

		// Advances the animation and updates the bone palette. Call once per frame.
		// 'pose' false: the clips' clocks and marks go on, the pose stays as it was (a crowd posed every other frame)
		void update(float dt_seconds, bool pose = true);
		// Something hangs from its bones (a weapon in hand): posed every frame
		bool carries() const { std::lock_guard<std::mutex> lock(m_watchedMutex); return !m_watched.empty(); }

		// Called by BgfxGraphicsSystem for every frame. Expects the camera and light uniforms to be set.
		// The opaque pass draws Opaque and AlphaTest materials; the transparent pass draws the rest.
		void render(bgfx::ViewId viewId, bgfx::ProgramHandle program, bool transparentPass = false, bool alphaToCoverage = false);
		// Draws only the depth of the solid materials (the sun's shadow map). Small flat models (ground, decals) are left out.
		void render_depth(bgfx::ViewId viewId, bgfx::ProgramHandle program);
		// The sun's shadow map and what the shaders need to read it; every draw after this sees it. Strength 0 turns it off.
		// filter: x the taps on each side (2 to 4), y their spacing in texels.
		static void set_shadow_state(bgfx::TextureHandle map, const float matrix[16], const float params[4], const float filter[4]);
		// The clouds' shadows drifting over the ground: x how much of the sun a cloud takes (0: none), y 1 / a cloud's size
		// (meters), zw how far the wind has carried them (meters, x and z)
		static void set_clouds(const float clouds[4]);
		// The wind in the foliage: every alpha-tested material (leaves, palms, grass) bends with gusts, 'bend' meters at 1 m
		// above its model's origin (more higher up), at 'speed'; 0 turns it off. Vertex work only (pakal_wind.sh).
		static void set_wind(float bend, float speed);
		// Opaque materials drawn from the front only, though their file says both sides (a converter's default, not the
		// art's: Blender's FBX import leaves every material double-sided). The shadow map keeps both. Off by default.
		static void set_cull_opaque(bool cull);
		// The baked ambient light (a 3D grid in world space); origin.w is how much of the ambient comes from it, 0 for none
		static void set_gi_state(bgfx::TextureHandle volume, const float origin[4], const float size[4]);
		// The environment cube the shiny surfaces reflect (BgfxEnvironment), the reflections' strength (0: off, the flat sky
		// sheen) and the cube's last mip; an invalid cube turns them off
		static void set_environment_state(bgfx::TextureHandle cube, float strength, float lastMip);
		// The level's lightmap atlas (RGB: the square root of half the ambient light, A: the sun's baked visibility) and how
		// much the baked shadow darkens (0: none). 'relative': the atlas is the light relative to the open floor (1 there), and
		// scales the probes' ambient instead of replacing it. An invalid texture turns lightmaps off.
		static void set_lightmap_state(bgfx::TextureHandle atlas, float shadowStrength, bool relative = false);
		// The plastic toy look of the models without their own material maps: the strength of a tight highlight of the sun
		// (0: none) and its shininess
		static void set_style(float gloss, float shininess);
		// This model looks like plasticine (fs_mesh): matte, soft, with the dents of clay shaped by hand instead of the
		// plastic highlight. 'amount' 0..1 (0: as the others), 'dentsPerMeter' how close its marks are.
		void set_clay(float amount, float dentsPerMeter = 9.0f) { m_clay = amount; m_clayDents = dentsPerMeter; }
		// Loads a texture file for the whole level (the packed .ktx copy when there is one); release_level_texture frees it
		static bgfx::TextureHandle load_level_texture(const std::string& path);
		static void release_level_texture(bgfx::TextureHandle texture);
		// A position-only program that writes depth (the shadow one). Faded models write their depth with it before their
		// color, so only their nearest surface is blended: one layer per pixel instead of every face of the building.
		static void set_depth_program(bgfx::ProgramHandle program);
		// The depth program with the texture's alpha cut out: a shadow-only model's (set_shadow_only) quads cast their silhouette
		static void set_shadow_cutout_program(bgfx::ProgramHandle program);
		// What the camera (slot 0) and the sun's shadow map (slot 1) see: static models outside it are not drawn.
		// viewProj is the product view * projection as bgfx takes them; clear_cull_frustum turns the test off.
		static void set_cull_frustum(int slot, const float viewProj[16], bool homogeneousDepth);
		static void clear_cull_frustum(int slot);
		// The camera's view matrix (as bgfx takes it): solid models are sent nearest first by their distance along its axis,
		// so the depth test throws away what is hidden before its pixels are shaded (the main view sorts by that depth)
		static void set_sort_view(const float view[16]);
		// The camera's draw distance by size: a model farther than its size (its box's largest side, meters) times
		// 'perMeter', and than 'minimum', is not drawn (a few pixels far off). 0: off (everything the frustum holds)
		static void set_draw_distance(float perMeter, float minimum);
		// How far a shadow reaches sideways per meter of height (the sun's horizontal over its vertical): a model casts into
		// the shadow map only when its shadow can fall in the camera's view (its box grown by its height times this)
		static void set_shadow_reach(float perMeter);
		// Whole shadow casters (High and Ultra): a character casts with all its triangles, and a big static model is only
		// simplified, never clustered (a tree's crown keeps its leaves). Else a character casts a simplified mesh and loose
		// cards a blob. Static models take it when they load
		static void set_full_shadows(bool full);
		// Hex-tiling on the detiled grounds (a quality level's hexTiling, QualityProfile.h): three reads that never line up
		// instead of the second, turned one. Static models and grounds take it at their next draw
		static void set_hex_tiling(bool on);
		// The programs with hex-tiling built in, each with the plain one it stands for: a hex-tiled ground draws with them, every
		// other draw keeps the plain program, which carries none of hex-tiling's code
		static void set_hex_programs(std::vector<std::pair<bgfx::ProgramHandle, bgfx::ProgramHandle>> programs);
		// The programs with the plasticine built in, each with the plain one it stands for: a model set_clay shapes draws with
		// them, every other with the plain program, which carries none of its code
		static void set_clay_programs(std::vector<std::pair<bgfx::ProgramHandle, bgfx::ProgramHandle>> programs);
		// u_ground for a material: x, y its detile="a b", z 1 + the hex tiles' turn (detile's third number) when hex-tiling
		// is on and the material is detiled (0: the plain detile)
		static void ground_uniform(const float detile[3], bool hexTiling, float out[4]);
		// One model made of many placed copies of a small static one (a floor's tiles, the props of a room): their vertices
		// moved where each copy stands, its textures shared. Drawn in one call per material instead of one per copy, and
		// culled as a whole. The copies must share one model (copies of one prototype) and keep its geometry (a static
		// model of at most kKeptGeometry vertices does); null otherwise. Graphics thread.
		static std::unique_ptr<MeshComponent3D_Bgfx> merge(BgfxGraphicsSystem* graphics, const std::vector<MeshComponent3D_Bgfx*>& copies);
		static constexpr size_t kKeptGeometry = 8192;
		bool has_transparent_materials() const { return m_hasTransparent; }
		// Its box in world space, as a center and half sizes along the axes (to draw blended models farthest first)
		void get_world_box(float center[3], float extent[3]);
		// The graphics system's grid of the models that stay put (squares the camera cannot see are not walked): how often
		// this one was moved, and whether it can go in it (loaded, not animated, not hanging from a bone). One in the grid
		// that moves asks for the grid to be made again (take_grid_moved).
		uint32_t moves() const { return m_moves; }
		bool grid_candidate() const { return m_loaded && !m_skinned && !m_attachParent; }
		void set_gridded(bool gridded, uint32_t moves) { m_gridded = gridded; m_gridMoves = moves; }
		uint32_t grid_moves() const { return m_gridMoves; }
		static bool take_grid_moved();
		// A box (center, half sizes) lies completely outside the frustum of the slot (false when the slot has none)
		static bool box_outside_frustum(int slot, const float center[3], const float extent[3]);
		static float shadow_reach();
		// Models and triangles drawn by the shadow, opaque and transparent passes since the last call (for performance logs)
		struct PassStats { uint32_t models = 0; uint32_t triangles = 0; };
		static void take_pass_stats(PassStats out[3]);
		// The model has normal maps and ORM textures: it is drawn with the metal-rough shader (static models only)
		bool uses_pbr() const { return m_pbr; }

		// Draws it by itself in a view of its own (a picture of the model: BgfxGraphicsSystem::request_model_picture):
		// shown even when hidden, without the scene's culling, shadows, light volume, lightmap or clouds; its solid
		// materials, then its blended ones. The light uniforms are the caller's. Graphics thread.
		void render_alone(bgfx::ViewId viewId, bgfx::ProgramHandle program);

		// Tools that aim at surfaces (an editor dropping a model on a roof, snapping to a vertex): static models keep their
		// triangles' positions, shared by their copies. Set before the models load; off by default (a game does not need them).
		static void set_keep_pick_geometry(bool keep);
		struct PickGeometry
		{
			std::vector<float> positions;   // x, y, z per vertex, model units
			std::vector<uint32_t> indices;  // three per triangle
		};
		// Its triangles (static models loaded while set_keep_pick_geometry was on), or null
		const PickGeometry* get_pick_geometry() const { return m_pick.get(); }
		// Where a ray (render space, a unit direction) first meets its triangles, either side, through its placement: the
		// distance along the ray and the surface's unit normal there (render space, turned toward the ray's origin). False
		// when it misses or keeps no triangles.
		bool ray_hit(const float origin[3], const float direction[3], float& distance, float normal[3]);

	private:
		friend class BgfxGraphicsSystem;
		// Hold one graphics-system reference so uniforms exist before OpenGL links its programs.
		static void acquire_graphics_resources();
		static void release_graphics_resources();
		struct Vertex
		{
			float x, y, z;
			float nx, ny, nz;
			float u, v;
			float tx, ty, tz; // tangent (along u), for normal maps
			float u1, v1;     // second UV set: the place in the lightmap (0 when the model has none)

			static void init();
			static bgfx::VertexLayout ms_layout;
		};

		// A small static model's vertices and indices, kept after the upload for merge()
		struct StaticGeometry
		{
			std::vector<Vertex> vertices;
			std::vector<uint32_t> indices;
		};

		struct SkinnedVertex
		{
			float x, y, z;
			float nx, ny, nz;
			float u, v;
			float tx, ty, tz;   // the tangent, for a metal-rough material's normal map (vs_skin_pbr; vs_skin leaves it)
			float boneIndex[4]; // palette indices stored as floats: matches vec4 BLENDINDICES in the shader
			float boneWeight[4];

			static void init();
			static bgfx::VertexLayout ms_layout;
		};

		struct SubMesh
		{
			uint32_t indexStart;
			uint32_t indexCount;
			bgfx::TextureHandle texture;
			bool ownsTexture;
			MaterialBlend blend = MaterialBlend::Opaque;
			bool doubleSided = false;
			float tint[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
			float scroll[2] = { 0.0f, 0.0f };   // its texture slides this much a second (texture widths): water
			float detile[3] = { 0.0f, 0.0f, 0.0f };   // ground: a second, turned read against its tiling, macro variation, and
			                                          // with hex-tiling how far each tile turns (detile="a b [turn]")
			// ground: up to two other surfaces mixed in patches (mix="<texture> <repeat m> <coverage> <patch m> <softness>",
			// mix2="..."): their textures and { repeats a meter, coverage, 1 / patch size, softness }
			bgfx::TextureHandle mixTexture[2] = { BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE };
			float mix[2][4] = { { 0.0f, 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f, 0.0f } };
			bool ownsMix = false;
			bool lightmap = true; // false (materials.xml lightmap="off"): lit by the probes, not the lightmap (decals too thin to bake)
			float water = 0.0f;   // its ripples wobble and it reflects the sky (materials.xml water="strength", 0: not water)
			// water's colors where it is deep, between and shallow (materials.xml waterDeep, waterMid, waterShallow="r g b";
			// the defaults: a turquoise sea's)
			float waterColors[3][4] = { { 0.03f, 0.20f, 0.36f, 1.0f }, { 0.07f, 0.46f, 0.58f, 1.0f }, { 0.24f, 0.74f, 0.68f, 0.0f } };
			// glTF metal-rough materials: the normal map and the ORM texture (occlusion, roughness, metalness)
			bgfx::TextureHandle normalTexture = BGFX_INVALID_HANDLE;
			bgfx::TextureHandle ormTexture = BGFX_INVALID_HANDLE;
			// u_pbr: x 1 = the ORM texture's red is the occlusion, y the metalness factor, z the roughness factor (glTF's,
			// over the texture; without one, over white). The default keeps a model that says nothing matte and not metal.
			float pbr[4] = { 1.0f, 0.0f, 1.0f, 0.0f };
			bool ownsExtraTextures = false;
			std::string textureName;   // its color texture's file name without the extension (a paint mask names it)
			unsigned material = 0;     // the file's material it draws (its index and name)
			// An alpha-tested submesh of many small pieces (a tree's leaf cards): its pieces in a random order, so the first k of
			// them are an even share of the crown; thinCounts[s] is the index count of the first s/kThinSteps of them (set_foliage_lod)
			std::vector<uint32_t> thinCounts;
			// Its box in the model's own space (a static model's; boxed false when unknown): a model cut away (set_fade_cut) does
			// not draw a submesh wholly above the cut (a tree's crown)
			float boxMin[3] = { 0.0f, 0.0f, 0.0f }, boxMax[3] = { 0.0f, 0.0f, 0.0f };
			bool boxed = false;
			// A crown split off a submesh at load (its parent's index): it draws with the parent's textures, owning none
			int sharesFrom = -1;
			std::string materialName;
		};
		// the program a submesh draws with: its hex-tiled variant when it is a ground hex-tiled now (set_hex_programs)
		static bgfx::ProgramHandle with_hex(bgfx::ProgramHandle program, const SubMesh& sub);
		// ... and the one it draws with in the end: its plasticine's when set_clay shapes it, else with_hex's
		bgfx::ProgramHandle variant_for(bgfx::ProgramHandle program, const SubMesh& sub) const;

		// Optional <model>.materials.xml next to the model:
		//   <materials><material name="..." blend="opaque|alphatest|alpha|additive|multiply"
		//                        doubleSided="true|false" tint="r g b a" scroll="u v"/></materials>
		//   scroll: the texture slides u, v texture widths a second (water that flows)
		//   mix, mix2: another surface in patches over the ground: "<texture beside the model> <meters a repeat> <coverage 0..1>
		//   <patch size, meters> <edge softness>"
		void load_mix_layer(size_t subIndex, int layer, const std::string& modelPath, const char* text);
		void load_material_overrides(const std::string& modelPath, const std::vector<std::string>& materialNames);

		// One entry of the palette: a bone (with its offset matrix) or an unskinned mesh node.
		struct PaletteEntry
		{
			const aiNode* node;
			aiMatrix4x4 offset;
		};

		// A named range of the animation timeline (from the <animation_clip> entries of the file)
		struct AnimationClip
		{
			std::string name;
			double startTicks;
			double endTicks;
		};

		struct PendingUpload;   // what decode() keeps for upload()
		struct Detached {};
		MeshComponent3D_Bgfx(Detached);
		bool load_model(const std::string& path, bool deferGpu);
		// A texture for a submesh ('slot' 0 color, 1 normal, 2 ORM): from a file (cached by path) or from bytes (embedded).
		// Without deferring it is made now; deferring, the image is decoded and kept for upload(). 'ok' says whether there
		// is one.
		bgfx::TextureHandle request_texture(size_t sub, int slot, const std::string& path, const uint8_t* bytes, size_t size, bool& ok);

		void release_resources();
		void build_shadow_mesh(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices, const std::string& path);
		void build_skinned_shadow(const std::vector<SkinnedVertex>& vertices, const std::vector<uint32_t>& indices, const std::string& path);
		void set_transform();
		// Its place changed (a setter): the transform is made again, and the grid hears of it if it is in it
		void mark_moved();
		uint32_t m_moves = 0;
		bool m_gridded = false;
		uint32_t m_gridMoves = ~0u;   // its moves when the grid was made last (graphics thread)
		// 'margin': meters the box grows by on every side first
		bool outside_frustum(int slot, float margin = 0.0f);
		void bind_material(const SubMesh& sub, bool faded, const float material[4]) const;
		// Whether it casts into the shadow map: the sun sees it, and its shadow can fall in the camera's view
		bool casts_into_view();
		void build_palette();
		static void tell_waited_release(double ms);   // (the destructor's waits for the graphics thread, told in the log)
		void compute_node_transforms(const aiNode* node, const aiMatrix4x4& parent, bool animated, double timeTicks, bool inOverlay = false);
		void compute_nodes(const aiNode* node, const aiMatrix4x4& parent, bool animated, double timeTicks, bool inOverlay, size_t& index);
		// What a pose looks up once (each frame it was found again for every node): each node's bind pose, decomposed,
		// and the channels a channel map has for it, by the nodes' order (depth first from the root)
		struct NodeBind { aiVector3D pos, scale; aiQuaternion rot; };
		struct NodeChannels { const aiNodeAnim* pos = nullptr; const aiNodeAnim* rot = nullptr; const aiNodeAnim* scale = nullptr; bool found = false; };
		std::vector<NodeBind> m_nodeBind;
		const aiScene* m_nodeBindScene = nullptr;
		std::unordered_map<const void*, std::vector<NodeChannels>> m_nodeChannels;
		std::tuple<const void*, size_t, size_t> m_nodeChannelsFor{ nullptr, 0, 0 };
		const std::vector<NodeChannels>& node_channels(const void* map);
		void load_clips(const std::string& path);
		// Clips another file holds (<model>.clips.json: {"from": "<glTF beside it>", "translate": {"<node>": scale}}), for a
		// model skinned to the same skeleton (bone names): its clips are added after the model's own. With "translate", only
		// the nodes named keep their position tracks (scaled: a taller body's hips), the others play rotations only (their
		// bone lengths stay the model's). The channels are copied once per file and spec and shared by every model using them.
		struct BorrowedClips;
		// (every file borrowed from: an assembled character borrows its first part's .clips.json and its skeleton's clips,
		// and the channel maps point into each of them)
		std::vector<std::shared_ptr<const BorrowedClips>> m_borrowed;
		void borrow_clips(const std::string& path);
		// The clips of 'from' added after the model's own, read once per file and spec and shared (a .clips.json's, and an
		// assembled character's skeleton: AssembledCharacter::clipsFrom); 'translate' empty and 'filter' false: every track
		void borrow_clips_from(const std::string& from, bool filter, const std::map<std::string, float>& translate, const std::string& who);

		BgfxGraphicsSystem* m_graphics_system;
		bgfx::VertexBufferHandle m_vertexBuffer;
		bgfx::IndexBufferHandle m_indexBuffer;
		// What the shadow map draws: for static models their own welded mesh (see build_shadow_mesh); for skinned ones only
		// the indices, simplified over the model's own vertices (build_skinned_shadow: no vertex buffer of its own)
		bgfx::VertexBufferHandle m_shadowVertexBuffer = BGFX_INVALID_HANDLE;
		bgfx::IndexBufferHandle m_shadowIndexBuffer = BGFX_INVALID_HANDLE;
		std::shared_ptr<const StaticGeometry> m_geometry;   // a small static model's, shared by its copies (merge)
		ModelShape m_shape;                                  // its box, crown base and columns (shape), shared by its copies
		void update_shape();                                 // m_shape's box and crown base from the bounds and submeshes
		std::shared_ptr<const PickGeometry> m_pick;         // its triangles (set_keep_pick_geometry), shared by its copies
		// A static model's nodes that hold meshes, for spin_node, shared by its copies. Each mesh the file places is a run
		// of one submesh's indices (count 0 when the foliage pass reordered that submesh); a node's runs are its own meshes'
		// and its children's, consecutive (the file's nodes are walked depth first)
		struct NodeRange { uint32_t sub, start, count; };
		struct NodePart
		{
			std::string name;
			uint32_t first = 0, end = 0;   // its runs: NodeParts::ranges[first, end)
			float center[3] = { 0.0f, 0.0f, 0.0f };   // the centre of its runs' box
			float basis[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };   // its frame's axes in the model (columns, normalized)
		};
		struct NodeParts
		{
			std::vector<NodeRange> ranges;
			std::vector<NodePart> parts;
			std::unordered_map<std::string, size_t> byName;
		};
		std::shared_ptr<const NodeParts> m_nodeParts;
		// This copy's turned nodes (spin_node): the part and the matrix it is drawn with
		struct Spin { size_t part; float matrix[16]; };
		std::vector<Spin> m_spins;
		static std::shared_ptr<const Columns> build_columns(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices);
		uint32_t m_shadowIndexCount = 0;
		// The shadow mesh's leaf cards (one alpha-tested submesh, kept whole at High after the simplified rest): where they
		// start in it and the index counts of their sixteenths (set_foliage_lod), empty when not thinned
		uint32_t m_shadowCardStart = 0;
		std::vector<uint32_t> m_shadowCardThin;
		int foliage_step();   // the sixteenths of its cards this model draws now (all of them: kThinSteps)
		std::vector<SubMesh> m_subMeshes;
		bool m_loaded;
		bool m_skinned;
		bool m_pbr = false;
		float m_boundsMin[3];
		float m_boundsMax[3];

		// Scene data kept for skinning and animation
		std::unique_ptr<Assimp::Importer> m_importer;
		// An assembled character's scene (load_character): m_scene points at it instead of at the importer's
		std::unique_ptr<aiScene> m_ownedScene;
		std::unique_ptr<aiScene> m_assembleInput;   // handed from load_character to load_model
		bool m_assembleFlipV = false;
		std::string m_assembleClipsFrom;            // its skeleton's file, whose clips it borrows
		const aiScene* m_scene;
		std::vector<PaletteEntry> m_palette;
		std::unordered_map<std::string, const aiNode*> m_nodesByName;
		std::unordered_map<const aiNode*, aiMatrix4x4> m_nodeGlobal;
		// set_reach
		struct Reach
		{
			const aiNode* upper = nullptr;
			const aiNode* lower = nullptr;
			const aiNode* end = nullptr;
			const aiNode* anchor = nullptr;
			aiVector3D offset;
			float weight = 0.0f;
		} m_reach;
		void apply_reach();
		void transform_subtree(const aiNode* node, const aiMatrix4x4& delta);
		std::vector<float> m_paletteMatrices; // 16 floats per entry, column-major, object transform included

		// All channels of the file, by node name. A node can have its position, rotation and scale
		// in different channels, so each node keeps a list.
		using ChannelMap = std::unordered_map<std::string, std::vector<const aiNodeAnim*>>;
		ChannelMap m_channelsByNode;
		// glTF files keep each animation apart: one channel map per clip. nullptr means m_channelsByNode.
		std::vector<ChannelMap> m_clipChannels;
		const ChannelMap* m_activeChannels = nullptr;
		double m_ticksPerSecond;
		double m_timelineEndTicks;

		std::vector<AnimationClip> m_animations;
		int m_currentAnimation;
		// A clip played once that has reached its end and was posed there: its pose kept, not worked out again (a body
		// lying on the floor costs only its move)
		int m_settledClip = -1;
		std::map<int, std::vector<AnimationMark>> m_clipMarks;   // by clip, in ticks, in order
		bool m_animationLoop;
		double m_animationElapsedTicks;
		bool m_inPlace = false;
		float m_animationSpeed = 1.0f;
		// The overlay clip (play_overlay)
		int m_overlay = -1;
		bool m_overlayLoop = false;
		bool m_overlayEnding = false;
		double m_overlayElapsedTicks = 0.0;
		double m_overlayTimeTicks = 0.0;
		float m_overlaySpeed = 1.0f;
		float m_overlayWeight = 0.0f;   // 0..1, blends in and out
		const aiNode* m_overlayRoot = nullptr;
		float m_opacity = 1.0f;
		bool m_fadeDither = false;
		bool m_fadeCut = false;
		bool m_castsShadow = true;   // set_casts_shadow
		bool m_shadowOnly = false;   // set_shadow_only
		float m_cutKeep = 0.0f, m_cutRim = 0.0f, m_cutFloor = 0.3f;
		float m_cutColor[3] = { 1.0f, 1.0f, 1.0f };
		float m_cutUniform[4] = { 0.0f, 0.0f, 0.0f, 0.0f };   // u_cut as this frame's draw sets it (render)
		float m_lightmapRect[3] = { 0.0f, 0.0f, 0.0f };
		bool m_shadowBaked = false;
		bool m_visible = true;
		struct WatchedNode { std::string name; const aiNode* node; std::array<float, 16> world{}; bool known = false; };
		MeshComponent3D_Bgfx* m_attachParent = nullptr;
		MarkReports m_marks;   // the marks update() passes (held while posed on a worker: defer_marks, flush_marks)
		std::string m_attachNode;
		std::array<float, 16> m_attachLocal{};
		std::vector<WatchedNode> m_watched;
		mutable std::mutex m_watchedMutex;
		float m_color[3] = { 1.0f, 1.0f, 1.0f };
		// set_paint: the mask, the atlas it lies over, and the colors (w 1: painted)
		bgfx::TextureHandle m_paintMask = BGFX_INVALID_HANDLE;
		std::string m_paintAtlas;
		float m_paintWall[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		float m_paintRoof[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		const aiNode* m_motionRoot = nullptr; // top-most node whose position is animated

		float m_position[3];
		float m_rotation[3];
		float m_scale;
		float m_clay = 0.0f;         // set_clay
		float m_clayDents = 9.0f;
		float m_transform[16];
		bool m_ownsResources = true;
		bool m_attached = true;                      // a decoded model holds no GPU or shared handle until upload()
		std::unique_ptr<PendingUpload> m_pending;    // what decode() kept (deferring while it is set)
		bool m_hasTransparent = false;
		bool m_hasMatrix = false;
		bool m_transformDirty = true;
		uint32_t m_instancedFrame = 0;
		// set_scatter: the copies' world matrices, how far they are drawn, their box (made once the model is loaded)
		std::vector<float> m_scatter;
		float m_scatterReach = 0.0f, m_scatterGrow = 0.0f, m_scatterRadius = 0.0f;
		float m_scatterMin[3] = { 0.0f, 0.0f, 0.0f }, m_scatterMax[3] = { 0.0f, 0.0f, 0.0f };
		bool m_scatterBoxed = false;
		void scatter_box();
		bool scatter_seen();
		bool m_grouped = false;   // its place changed since m_transform was made (most models never move: made once)
		float m_matrix[16] = {};
	};
}
