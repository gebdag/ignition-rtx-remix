#pragma once

#include "menu_scene.hpp"
#include "overlay.hpp"
#include "comp/game/normals.hpp"
#include "comp/game/props.hpp"
#include "comp/game/wheels.hpp"

#include <map>
#include <tuple>
#include <unordered_set>

namespace comp
{
	/*
	 * Forwards Ignition's geometry to RTX Remix in object space.
	 *
	 * Ignition transforms and projects on the CPU in fixed-point integers, so everything that
	 * reaches nGlide is already screen-space -- Remix rejects those draws and never finds a
	 * camera. This module taps RenderScene (0x0044A910), where the scene and object list are
	 * fully populated but nothing has been projected yet, and replays the geometry onto the
	 * D3D9 device nGlide created, with WORLD / VIEW / PROJECTION supplied via SetTransform.
	 *
	 * Unlike Carmageddon 2 there is no HUD to filter out: Ignition's 2D and text go through a
	 * separate display-list path (0x0043E050 / 0x0043F9B0 / 0x00437EC0) and never reach
	 * RenderScene. Both of its call sites -- the menu and the race -- are genuine 3D, so both
	 * are forwarded.
	 *
	 * The race behind the menu is the exception: a recording of projected triangles that no
	 * RenderScene ever saw. menu_scene rebuilds it in 3D and it is submitted in its place.
	 */
	class ignition_inject final : public shared::common::loader::component_module
	{
	public:
		ignition_inject();
		~ignition_inject();

		static inline ignition_inject* p_this = nullptr;
		static ignition_inject* get() { return p_this; }

		// True only while submit() is replaying our own geometry, so the proxy can tell our
		// draws apart from nGlide's when SuppressGameRaster is on.
		static inline bool s_injecting = false;

		// Diagnostic: drop nGlide's own draws so only injected geometry reaches the screen.
		// A black screen then means our geometry is not being traced; visible white geometry
		// means it was being traced all along and merely hidden behind the game's blit.
		static bool suppress_game_raster();

		// Depth state as last set by the game, shadowed from SetRenderState.
		static inline bool s_game_z_enabled = true;

		// Whether an nGlide draw should be dropped. With KeepGameUI on, only depth-tested
		// draws are dropped -- those are the 3D world, which we replace. Depth-less draws are
		// the HUD and are let through so Remix sees them as ordinary pre-transformed geometry
		// it can categorise and tag.
		static bool should_drop_game_draw();

		// Drops the world display list at the source, before nGlide ever sees it, so the HUD
		// and menu lists still render normally and reach Remix as taggable UI draws.
		static bool suppress_world_raster();
		static inline uint32_t s_world_lists_dropped = 0;

		// world lists seen vs captures answers a specific question: a world display list can
		// only exist if RenderScene ran, and RenderScene always calls TransformAllObjects. So
		// world > 0 with captures == 0 means our transform hook is not firing, whereas both
		// being 0 just means no 3D scene was on screen.
		static inline uint32_t s_world_lists_seen = 0;
		static inline uint32_t s_other_lists_seen = 0;

		// Return address -> count, for the lists we do not classify as world.
		static inline std::map<uint32_t, uint32_t> s_list_callers;

		// nGlide composites its whole frame offscreen and blits it to the back buffer with a
		// single StretchRect. That blit lands on top of whatever Remix produced, so while it
		// runs the path traced image can never be seen. Suppressing just the blit is far more
		// surgical than dropping every draw: nGlide still renders normally into its own
		// surface, which keeps its state machine happy.
		static bool suppress_game_blit();

		// Per-frame census of what nGlide actually calls. Suppressing draws reveals the path
		// traced image, yet hiding textures in Remix's picker changes nothing -- so how the
		// final image reaches the back buffer is the open question, and guessing at it has
		// already cost several rounds. These counters answer it directly.
		struct api_census
		{
			uint32_t draw_prim, draw_indexed, draw_prim_up, draw_indexed_up;
			uint32_t stretch_rect, update_surface, color_fill, set_render_target;
			uint32_t set_rt_nonzero;   // render target set to something other than index 0
			uint32_t begin_scene;
		};
		static inline api_census s_census{};

		// nGlide draws seen since the last Present. Remix demotes every draw that follows its
		// UI-triggered RTX injection to plain rasterization (d3d9_rtx.cpp:573), and nGlide's
		// pre-transformed orthographic blit is exactly such a trigger. If this is non-zero when
		// we submit, we are already too late and nothing we send can be raytraced.
		static inline uint32_t s_game_draws_this_frame = 0;

		// Counts the levels, each of which has a grid of objects of its own. The menu's is not a track.
		static inline uint32_t s_level = 1;
		static inline bool s_is_race = false;

		// Called from the UploadTexture detour once the game has a mipmap id for the page.
		void on_texture_uploaded(int32_t tex_id, const uint8_t* src);

		// Called from the proxy's Present; logs and resets the census.
		void on_present();

		// Called from the TransformAllObjects detour, once the object list has been streamed
		// for this pass and before anything is projected.
		void capture_scene();
		static bool cars_replaced();
		static const game::props::file& track_props();
		void add_own_rain();
		static D3DCULL culling_for(const D3DMATRIX& view, const D3DMATRIX& projection);

		// Called from the proxy's BeginScene, immediately after the real BeginScene succeeds.
		//
		// Two constraints pin this down. The game's RenderScene runs during its own update,
		// outside any BeginScene/EndScene pair, where DrawPrimitive fails with
		// D3DERR_INVALIDCALL -- so the geometry cannot be submitted where it is captured.
		// And nGlide's fullscreen blit is a pre-transformed quad that Remix classifies as UI,
		// which calls triggerInjectRTX() and raytraces the frame on the spot
		// (d3d9_rtx.cpp:590). Anything submitted after that is too late to be traced or to
		// supply a camera. Submitting here puts our geometry in before nGlide draws.
		void on_begin_scene_submit();

		// Called in place of drawing the recording behind the menu. False when it has to be drawn
		// after all.
		bool show_menu_scene();
		// Whether this frame has a 3D view, which then fills the whole screen.
		bool scene_captured() const { return m_scene_valid; }

	private:
		// Position, flat face normal, UV. Ignition stores no normals and its UVs are per-face,
		// so vertices are split per triangle either way.
		struct ffp_vertex
		{
			float x, y, z;
			float nx, ny, nz;
			float u, v;
		};

		// A run of triangles inside one mesh that share a texture selector and compositing mode.
		// Faces are sorted on both when the buffer is built, so each distinct combination costs
		// exactly one draw.
		//
		// The selector is stored rather than a resolved texture because resolution needs the
		// object's texture page too, and one mesh is instanced by objects on different pages.
		struct mesh_part
		{
			int32_t tex_sel;
			uint32_t colour;        // 0x00RRGGBB modulated over the texture; white when textured
			bool textured;          // false for flat-shaded faces, which get the white texture
			game::face_material material;

			// Which 64x64 tile of the page this run samples, as row * 4 + column, or NO_TILE when
			// its UVs span more than one. A run pinned to a single tile is cut out into its own
			// texture and its UVs rewritten to the unit square -- see extract_geometry.
			int32_t tile;

			uint32_t first_triangle;
			uint32_t triangle_count;

			// See track_batches.cpp: drawn with others like it, and whether a mod names this very draw.
			bool merged = false;
			enum class naming : uint8_t { unknown, no, yes } named = naming::unknown;
		};

		// A 256x256 page carries a 4x4 grid of 64x64 frames, so one tile is a quarter of the
		// page in each axis.
		static constexpr int32_t NO_TILE = -1;
		static constexpr int32_t TILE_GRID = 4;
		static constexpr int32_t TILE_SIZE = game::TEXTURE_SIZE / TILE_GRID;
		static constexpr float TILE_UV = 1.0f / TILE_GRID;

		// A mesh uploaded once and reused for as long as the game leaves it alone, which is what
		// lets Remix keep the acceleration structure it builds. `signature` is what detects the
		// meshes Ignition edits in place -- animated texture UVs, deforming car bodies -- so those
		// are rebuilt while everything else stays static.
		struct mesh_geometry
		{
			IDirect3DVertexBuffer9* vertex_buffer;
			uint32_t vertex_count;
			uint32_t triangle_count;
			uint32_t last_used_scene;
			uint32_t last_checked_scene;
			uint64_t signature;
			std::vector<mesh_part> parts;

			// The things in it that are replaced, and so are not part of the buffer, and the corner their places count from.
			const game::props::piece* props;
			float props_from[3];

			// Made here rather than by the game, so its triangles need not face the camera as the game's do.
			bool two_sided;

			// What the vertex buffer is to hold, which is only made for what is really drawn, see upload().
			std::vector<ffp_vertex> vertices;
			bool stale;
			uint64_t shape;         // of the mesh's own vertices
			bool track;             // may be drawn together with others, see track_batches.cpp

			// Object-space positions in vertex-buffer order, three per triangle, kept so the
			// ground probe can work on the CPU. Positions only -- normals and UVs are not needed
			// and would triple the memory.
			std::vector<float> positions;
			float bbox_min[3];
			float bbox_max[3];
		};

		struct queued_instance
		{
			mesh_geometry* geometry;
			D3DMATRIX world;
			int32_t tex_page;

			// Ignition rotates cars and nothing else -- track scenery is always axis aligned
			// with a fixed translation -- so this is also "can sink into the road".
			bool dynamic;

			// Neither a car nor something to stand on: loose objects, the train, the menu's cars.
			bool loose = false;

			// First id of the texture pages it uses, or 0 to look them up in the game's table.
			int32_t tex_base = 0;

			// 0x00RRGGBB in place of the parts' own, or -1.
			int32_t colour = -1;

			// Whose body this is, or -1.
			int32_t car = -1;

			// The game's bolt of lightning.
			bool bolt = false;

			// How far a front wheel is turned; `world` does not have it yet.
			game::wheels::steering steering;

			// Set for a piece of the track that may be drawn together with others.
			const game::ign_object* piece = nullptr;
		};

		// One sprite, anchored in world space. Sprites cannot live in the per-mesh cache: they are
		// camera-facing, so their corners depend on the view and have to be rebuilt every frame.
		//
		// The scales stay in the game's own units because turning them into world extents needs
		// the focal lengths, which belong to the scene rather than to the mesh.
		struct sprite_instance
		{
			float x, y, z;
			int32_t scale_x, scale_y;
			float u0, v0, u1, v1;
			int32_t tex_id;
			game::face_material material;

			// World extents, when they are known; the scales are then unused.
			float half_w = 0.0f, half_h = 0.0f;

			int32_t cone_lamp = -1;          // the number of its effect, if it is the lamp of a traffic cone
			float glow = 0.0f;               // the size of that lamp, as a part of the sprite
		};
		static constexpr int32_t CONE_LAMP_TEXTURE = -1000;

		// Keeps a car's body from leaning into its wheels.
		//
		// The four wheels share one transform, but the body gets its own: HandleCar (0x0043C900)
		// adds a lean of up to 35 degrees fore and aft and 20 sideways, and lets it trail the
		// wheels' slope by a quarter of the difference per tick (0x00434490). Both turn about the
		// same point, so past a few degrees the tyres stand inside the bodywork. The game paints
		// over that; Remix traces it.
		void limit_body_lean();

		// Raises cars that Ignition left inside the road, by the measured deficit and no more.
		//
		// The game sorts whole triangles into depth buckets and paints them far to near, so a
		// wheel two thirds inside a road triangle still draws in full -- ordering is per
		// triangle, never per pixel. Remix path traces real occlusion, so the buried part is
		// simply gone. Measured on a slope in Canada: four 27-unit wheels sitting 16 to 20 units
		// under the surface, with the car's origin exactly on it.
		//
		// A car already clear of the road keeps the transform the game gave it, untouched.
		void apply_ground_lift();

		// Shared lift for one car's instances. They must move together or the car comes apart,
		// so the group takes the largest deficit any of its parts has.
		void lift_group(const std::vector<uint32_t>& group);

		// Topmost static-geometry surface under (x, z), or false if nothing covers it. Surfaces
		// above `ceiling` are ignored so a bridge deck or a tunnel roof cannot be mistaken for
		// the road and launch the car onto it.
		bool surface_at(float x, float z, float ceiling, float& out_y) const;

		void submit(IDirect3DDevice9* dev);
		static void apply_material(IDirect3DDevice9* dev, const game::face_material& mat,
		                           uint32_t colour);

		// Gathers the object's sprite records into m_sprites, with the anchor already in world
		// space. Called per object per capture, since sprite records animate.
		void collect_sprites(const game::ign_object* obj, const D3DMATRIX& world);

		// Expands m_sprites into camera-facing quads and draws them. Separate from the mesh path
		// because the geometry is per-frame and the world transform is identity.
		void submit_sprites(IDirect3DDevice9* dev, const D3DMATRIX& view);

		// The lines of the original rain, gathered in world space and drawn as strips that face the camera.
		void collect_rain(const game::ign_mesh* mesh, const D3DMATRIX& world);
		void submit_rain(IDirect3DDevice9* dev, const D3DMATRIX& view);
		static void build_view(const game::ign_scene& scene, D3DMATRIX& out);
		bool build_projection(IDirect3DDevice9* dev, D3DMATRIX& out) const;
		static D3DMATRIX build_world(const game::ign_object* obj);

		// Logs the first textured face of a mesh the game has just edited, gated by
		// [Ignition] LogAnimation. Ignition animates a texture by rewriting that record in place,
		// so this is the injector's own view of an animation and lines up directly against
		// anim_sequence.py's recording of the game's. Two distinct states here against fourteen
		// there localises the fault to our side of the capture.
		void log_animation_state(const game::ign_mesh* mesh) const;

		mesh_geometry* geometry_for(game::ign_mesh* mesh, bool mover = false);
		bool upload(IDirect3DDevice9* dev, mesh_geometry& geo);
		void queue_props(IDirect3DDevice9* dev, const mesh_geometry& piece, const D3DMATRIX& world, bool night);
		static bool has_unlit(uint32_t asset);
		bool fill_geometry(const game::ign_mesh* mesh, bool mover, mesh_geometry& geo);
		static ffp_vertex continue_triangle(const ffp_vertex (&t)[3], float x, float y, float z);
		static float facing(const ffp_vertex (&a)[3], const ffp_vertex (&b)[3]);
		static bool extract_geometry(const game::ign_mesh* mesh, std::vector<ffp_vertex>& out,
		                            std::vector<mesh_part>& parts,
		                            const game::normals::field::entry* shared,
		                            const std::vector<uint16_t>* leave_out,
		                            const std::vector<game::props::strip>* strips);
		void smooth_level();
		void take_object(IDirect3DDevice9* dev, const game::ign_object* obj);
		void begin_level();

		// The whole track is a few thousand draws when each piece is drawn by itself, and a few hundred when what looks alike is
		// joined. track_batches.cpp does that for pieces that neither move nor change.
		using batch_key = std::tuple<game::face_blend, bool, uint8_t, bool, int32_t, int32_t, uint32_t>;
		static batch_key key_of(const mesh_part& part) {
			return { part.material.blend, part.material.chroma_keyed, part.material.opacity, part.textured, part.tex_sel, part.tile, part.colour };
		}
		static bool merging();
		bool may_merge(const game::ign_object* obj) const;
		void merge_track();
		void build_batches();
		void learn_motion(const game::ign_mesh* mesh, mesh_geometry& now, const mesh_geometry& before);
		bool still(const game::ign_mesh* mesh, const mesh_part& part) const;
		static const std::unordered_set<uint64_t>& names_in_mods();
		bool named_by_a_mod(const mesh_geometry& geo, const mesh_part& part);
		void forget_batches();

		struct merged_piece { const game::ign_mesh* mesh; int32_t at[3]; uint32_t seen; };
		std::map<batch_key, mesh_geometry> m_batches;
		std::unordered_map<const game::ign_object*, merged_piece> m_merged;
		std::unordered_set<const game::ign_object*> m_strays;           // have moved or gone, and may again
		std::unordered_set<const game::ign_mesh*> m_shifting;           // have changed their shape
		std::set<std::pair<int32_t, int32_t>> m_moving_tiles;           // frames of moving textures: page selector, tile
		std::set<std::tuple<const game::ign_mesh*, bool, int32_t>> m_moving_parts;     // those without a tile
		std::unordered_map<int64_t, uint64_t> m_texture_hashes;         // keyed by texture_key()
		bool m_batches_dirty = false;
		uint32_t m_batch_builds = 0;
		uint32_t m_level = 0;                                           // the last s_level seen
		uint32_t m_smoothed_level = 0;                                  // the one m_level_normals is for

		// Textures arrive before a device exists, so the raw 8bpp page is kept and converted on
		// first use. `tile` cuts one 64x64 frame out of the page instead of returning the whole
		// thing; NO_TILE gives the full page.
		//
		// Cutting frames out is what makes animation survive path tracing. Ignition animates by
		// walking the UVs across a page, and Remix only re-uploads a mesh's vertex data when the
		// POSITIONS change (rtx_scene_manager.cpp: a texcoord-only change is classified
		// kUpdateInstance, and cacheVertexDataOnGPU runs only for kBuildBVH / kUpdateBVH). Water
		// whose vertices never move therefore keeps the UVs it had when its BLAS was built, while
		// the bound texture still swaps every frame -- so a frozen UV rect gets sampled out of
		// whichever page is current, which is where the foreign artwork came from.
		//
		// One texture per frame moves the animation off the vertex data and onto the material,
		// which Remix does update every frame. It also lets a mod replace a single frame instead
		// of a whole shared page.
		IDirect3DTexture9* texture_for(IDirect3DDevice9* dev, int32_t tex_id, int32_t tile);

		// (tex_id, tile) as one key, so a page and its frames share an eviction path.
		static int64_t texture_key(const int32_t tex_id, const int32_t tile) {
			return (static_cast<int64_t>(tex_id) << 8) | static_cast<uint8_t>(tile + 1);
		}

		// Debug aid gated by [Ignition] DumpTextures: writes the raw source page, the remap
		// table and the format flag so the encoding can be settled from data.
		void dump_texture_debug(int32_t tex_id, const uint8_t* src);

		// SYS.COL, used only if the live colour table is unreadable.
		void ensure_fallback_palette();

		// Snapshots the game's live colour table into a page record.
		void snapshot_palette(uint32_t (&out)[256]);

		// Lowers the game's once-per-36 Hz-tick render gate.
		static void set_render_rate();

		void ensure_white_texture(IDirect3DDevice9* dev);
		void evict_stale_geometry();
		void release_all();

		std::vector<queued_instance> m_queue;

		// Objects already queued this frame. The game's render passes overlap almost entirely,
		// so merging them without this submits most of the world twice.
		std::unordered_set<const game::ign_object*> m_queued_objects;

		std::unordered_map<game::ign_mesh*, mesh_geometry> m_geometry;
		std::unordered_map<uint32_t, mesh_geometry> m_stand_ins;        // by asset, see game/props.hpp
		game::normals::field m_level_normals, m_menu_normals;

		struct rain_streak { float upper[3], lower[3]; };
		std::vector<rain_streak> m_rain;
		float m_rain_amount = 0.0f;             // how hard it rains, 0 to 1
		std::vector<ffp_vertex> m_rain_vertices;
		IDirect3DTexture9* m_rain_texture = nullptr;

		std::vector<sprite_instance> m_sprites;
		std::vector<ffp_vertex> m_sprite_vertices;
		IDirect3DVertexBuffer9* m_sprite_buffer = nullptr;
		uint32_t m_sprite_buffer_verts = 0;
		uint32_t m_last_sprites = 0;

		// Queues one of the menu's cars in front of the rebuilt scene. The game draws each through a
		// camera of its own, and Remix takes one camera per frame, so the car is brought to where the
		// scene's camera sees it at the same place and size.
		void capture_menu_car(IDirect3DDevice9* dev, const game::ign_scene& scene, game::ign_object** objects);

		// In game pixels, the rim included.
		struct menu_button { float x, y, half_w, half_h; uint32_t colour; };
		static bool find_menu_button(const game::frame_buffer_lock& lock, int32_t px, int32_t py, menu_button& out);
		static game::ign_mesh* menu_disc();

		struct car_outline { overlay::shape shape; std::vector<float> points; };
		const car_outline& outline_for(IDirect3DDevice9* dev, const game::ign_mesh* mesh);
		static void open_layer(IDirect3DDevice9* dev, const game::frame_buffer_lock& lock, const mesh_geometry& geo,
		                       const car_outline& outline, const D3DMATRIX& to_view, float focal_x, float focal_y,
		                       float center_x, float center_y);
		std::unordered_map<uint64_t, car_outline> m_outlines;       // by game::outline_key; empty for unknown ones

		static constexpr int32_t MENU_NEAR = 4;
		static constexpr float MENU_CAR_DEPTH = 40.0f;
		static constexpr float MENU_DISC_BEHIND = 6.0f;
		static constexpr float DISC_RADIUS = 1000.0f;

		menu_scene::frame m_menu;
		bool m_menu_shown = false;       // this frame's camera is m_menu's
		uint32_t m_menu_frames = 0;

		// Snapshot of the scene taken at capture time; the game mutates it during the call.
		game::ign_scene m_scene{};
		int32_t m_list_offset[2]{};
		bool m_scene_valid = false;

		IDirect3DTexture9* m_white_texture = nullptr;
		IDirect3DTexture9* m_glow_texture = nullptr;

		// The lamps of the cars at night, in world space.
		struct lamp_quad { D3DVECTOR centre, ahead, up, side; float half_width, half_height; bool front; };
		std::vector<lamp_quad> m_lamp_quads;
		void light_cars();
		void draw_lamps(IDirect3DDevice9* dev);

		struct beacon { bool lit = false; D3DVECTOR at{}, ahead{}; };
		beacon m_beacon;                        // the lamp of the lighthouse, at night
		IDirect3DTexture9* m_beam_texture = nullptr;
		void find_beacon(const game::ign_object* obj, const D3DMATRIX& world);
		void light_beacon();
		void draw_beacon(IDirect3DDevice9* dev, const D3DVECTOR& eye);

		IDirect3DTexture9* m_cone_lamp_texture = nullptr;
		IDirect3DTexture9* cone_lamp_texture(IDirect3DDevice9* dev);
		void light_cone_lamps();
		IDirect3DVertexDeclaration9* m_vertex_decl = nullptr;

		// A page as the game uploaded it, together with the palette that was live at that
		// moment. The palette is per level, so snapshotting it at upload is what keeps later
		// stages correct -- a single global palette only matches the first track.
		struct texture_page
		{
			std::vector<uint8_t> pixels;
			uint32_t palette[256];
		};

		std::unordered_map<int32_t, texture_page> m_texture_pages;
		std::unordered_map<int64_t, IDirect3DTexture9*> m_textures;   // keyed by texture_key()
		uint32_t m_tiles_built = 0;
		uint32_t m_textures_built = 0;
		uint32_t m_texture_misses = 0;

		// Why faces fall back to white: an index past the 512-entry table, a table slot the game
		// never filled, or an id whose upload we never saw.
		uint32_t m_tex_index_oob = 0;
		uint32_t m_tex_entry_unset = 0;
		std::set<int32_t> m_missing_ids;
		uint32_t m_debug_dumps = 0;

		uint32_t m_fallback_palette[256]{};
		bool m_palette_loaded = false;

		// Silent failure paths that would otherwise look identical to "the geometry vanished".
		uint32_t m_vb_create_failed = 0;
		uint32_t m_tex_create_failed = 0;
		uint32_t m_obj_no_mesh = 0;
		uint32_t m_obj_insane_counts = 0;
		uint32_t m_obj_extract_failed = 0;
		uint32_t m_obj_duplicate_pass = 0;


		uint32_t m_viewport_index = 0;
		uint32_t m_scenes_submitted = 0;

		// Geometry untouched for this many scenes is released. Ignition swaps whole track
		// object sets between races, so stale meshes must not accumulate.
		static constexpr uint32_t GEOMETRY_EVICT_AFTER_SCENES = 900;

		// A mesh larger than this is almost certainly a bad pointer rather than real geometry.
		static constexpr int32_t MAX_SANE_VERTICES = 65536;
		static constexpr int32_t MAX_SANE_FACES = 65536;

		// One car arrives as several instances sharing the object position the game gives them:
		// body, wheels, shadow quad. Measured live, the parts sat within 10 units of each other
		// while the nearest other car was hundreds away.
		static constexpr float CAR_PART_RADIUS = 64.0f;

		// Contact points taken from each part's own lowest vertices. Per part, not per car: on a
		// slope the uphill wheels sit higher yet dig in deeper (measured -19 and -20 against -16
		// and -17 for the downhill pair), so the car's globally lowest vertices are the wrong
		// corner to measure.
		static constexpr uint32_t CONTACT_SAMPLES = 4;

		// Bounds both how far a car may be raised and how far above it a surface may be before
		// it stops counting as road.
		static constexpr float LIFT_LIMIT = 64.0f;

		uint32_t m_lifted_groups = 0;
		float m_last_lift = 0.0f;
		std::vector<float> m_contact_points;   // xyz triples, reused to keep this allocation-free

		uint32_t m_last_draws = 0;
		uint32_t m_last_vertices = 0;

		// Meshes re-extracted because the game edited them. Zero here while water is on screen
		// means the change detection is not firing.
		uint32_t m_geometry_rebuilds = 0;

		// Diagnostics: why a frame produced nothing is otherwise invisible.
		uint32_t m_captures = 0;
		uint32_t m_captures_no_device = 0;
		uint32_t m_captures_no_scene = 0;
		uint32_t m_captures_skipped_viewport = 0;
		uint32_t m_captures_merged_pass = 0;
		uint32_t m_end_scenes = 0;
		uint32_t m_submits = 0;
		uint32_t m_presents = 0;
		uint64_t m_rate_window_start = 0;

		// Recorded once and re-captured per frame rather than rebuilt.
		IDirect3DStateBlock9* m_state_block = nullptr;
		HRESULT m_last_draw_error = S_OK;
		bool m_logged_first_submit = false;
		bool m_logged_first_sprites = false;
	};
}
