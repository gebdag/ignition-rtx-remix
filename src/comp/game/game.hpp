#pragma once
#include "structs.hpp"

namespace comp::game
{
	// Ign_3dfx.exe has no .reloc section and loads at its preferred base; this was confirmed
	// live by disassembling 0x0044D020 in the running process and matching it byte-for-byte
	// against the static listing. The rebase is kept so addresses stay meaningful regardless.
	constexpr uint32_t PREFERRED_BASE = 0x00400000u;

	inline uint32_t rebase(const uint32_t static_addr) {
		return shared::globals::exe_module_addr + (static_addr - PREFERRED_BASE);
	}

	// --------------
	// game functions

	// RenderScene -- one full pass of the 3D world:
	//     0x0044A969  call 0x0044BE30  BuildObjectList  (streams objects around the camera)
	//     0x0044A97A  call 0x0044D020  TransformAllObjects
	//     0x0044A98C  call 0x0044E8D0  EmitAllFaces
	//     0x0044A99E  call 0x0044B770  FlushDepthBuckets
	//
	// The game runs this several times per frame, setting the visibility filter DAT_00622E84
	// immediately before each call (0x00436FFC, 0x00437288). Every pass draws into the same
	// viewport, so together they form one image.
	constexpr uint32_t ADDR_RenderScene = 0x0044A910u;

	// BuildObjectList -- clears scene->object_count and refills g_objectList from a grid
	// neighbourhood around scene->cam/yaw, filtered by DAT_00622E84 (0 = everything, otherwise
	// only objects whose tag at +0x24 is 0 or matches).
	constexpr uint32_t ADDR_BuildObjectList = 0x0044BE30u;

	// TransformAllObjects -- the capture point. By here BuildObjectList has run for THIS pass,
	// so the object list is current, and nothing has been projected yet. Capturing any earlier
	// (at RenderScene entry) reads the previous pass's list.
	//
	// 0x44D020 tests focal_x <= 0xFA and otherwise tail-calls 0x44D640, so hooking it covers
	// both transform paths. Live focal_x is 253 (menu) / 425 (race).
	constexpr uint32_t ADDR_TransformAllObjects = 0x0044D020u;
	typedef void(__cdecl* TransformAllObjects_t)();

	// Render pacing. The game refuses to draw unless a full 36 Hz tick has elapsed:
	//
	//   FUN_0041D450  local = now/27.7778 - last;  if (1.0 <= local) { last = now/27.7778; ... }
	//                 returns local, so < 1.0 while inside a tick
	//   FUN_004116A0  dVar1 = FUN_0041D450(); if (dVar1 < 1.0) { idle } else { update + render }
	//
	// Both compare against the *shared* 1.0 at 0x0046D458, which 21 other instructions also
	// use -- so the value cannot be changed. Instead these two instructions
	// (fcomp qword ptr [0x46D458], encoded DC 1D + disp32) get their operand redirected to a
	// private constant.
	//
	// Lowering the gate is safe for game speed because FUN_0041D450 stores the true current
	// time and returns the real elapsed fraction: crossing at 0.5 yields dVar1 = 0.5, so half
	// a tick of movement for half a tick of real time. Changing the 27.7778 period instead
	// would double dVar1 for the same elapsed time and run the game fast.
	constexpr uint32_t ADDR_RenderGateCmp_Delta = 0x0041D47Du;
	constexpr uint32_t ADDR_RenderGateCmp_Tick = 0x00411820u;
	constexpr uint8_t FCOMP_M64_OPCODE[2] = { 0xDC, 0x1D };

	// RunDisplayList(ctx) -- walks a display list and turns it into Glide calls. Called for the
	// world right after each RenderScene, and separately for HUD and menu overlays:
	//
	// A world flush is recognisable by the call immediately following RenderScene with the
	// same viewport context (0x0048A020):
	//
	//   world : 0x00437014, 0x00437298  (race)   -> returns 0x00437019, 0x0043729D
	//           0x00409D1E              (menu)   -> returns 0x00409D23
	//   other : 0x00409DF7, 0x0043D957, 0x0043EA1E, 0x0043FE6E
	//
	// 0x00409DF7 sits in a function that never calls RenderScene: it plays the recording behind
	// the menu, which is drawn unless menu_scene has rebuilt it.
	//
	// Skipping the world calls stops those triangles being emitted at all, which is the only
	// reliable place to separate world from HUD: nGlide buffers Glide calls and flushes them at
	// swap, so nothing flagged during the game's own frame survives to the D3D draws. Filtering
	// on depth state does not work either -- the game depth-sorts into buckets and never uses a
	// depth buffer, so ZENABLE is off for the world as well as the HUD.
	constexpr uint32_t ADDR_RunDisplayList = 0x00450EC0u;
	typedef void(__cdecl* RunDisplayList_t)(void* ctx);

	constexpr uint32_t RET_WorldDisplayList_A = 0x00437019u;   // race viewport 1
	constexpr uint32_t RET_WorldDisplayList_B = 0x0043729Du;   // race viewport 2
	constexpr uint32_t RET_WorldDisplayList_C = 0x00409D23u;   // menu / attract scene

	// The race behind the menu: 0x00409D30 hands over one frame of a recording of projected
	// triangles. See menu_race.hpp.
	constexpr uint32_t RET_MenuRecording = 0x00409DFCu;

	// DrawHud(player, ?) -- the race HUD of one player: lap times, position, progress strip and
	// speedometer. Every part is a sprite placed from an edge of that player's viewport, except the
	// needle and the speed bar, which go through RunDisplayList.
	constexpr uint32_t ADDR_DrawHud = 0x0043E050u;

	// DrawMessages() -- the last thing DrawHud calls: announcements, centred letter by letter.
	constexpr uint32_t ADDR_DrawMessages = 0x004404A0u;

	// DrawSprite(sprite, pos, transform) -- copies one sprite into the locked 640x400 frame buffer.
	// All of the game's text goes through it too, a letter at a time.
	constexpr uint32_t ADDR_DrawSprite = 0x00455580u;

	// What DrawSprite last drew, in 24.8 pixels: the point of the sprite that `pos` names, relative
	// to its top left corner, and its rectangle in the texture page.
	struct drawn_sprite { int32_t anchor_x, anchor_y, u0, v0, u1, v1; };
	constexpr uint32_t ADDR_g_drawnSprite = 0x004F6618u;

	inline const drawn_sprite* get_drawn_sprite() {
		return reinterpret_cast<const drawn_sprite*>(rebase(ADDR_g_drawnSprite));
	}

	// The game's own lock of Glide's frame buffer: 640x400 pixels of RGB565, of which only what differs
	// from FRAME_BUFFER_EMPTY ends up on screen.
	// Moves what the keyboard reported since the last call into the tables below. Also called from a timer.
	constexpr uint32_t ADDR_ReadKeyboard = 0x00455130u;
	constexpr uint32_t ADDR_keyboard = 0x004F5B2Cu;             // IDirectInputDeviceA*
	constexpr uint32_t ADDR_keysDown = 0x004F5720u;             // 256 bytes, by scan code
	constexpr uint32_t ADDR_keysRepeated = 0x004F5828u;

	constexpr uint32_t ADDR_LockFrameBuffer = 0x00445B00u;
	constexpr uint32_t ADDR_UnlockFrameBuffer = 0x004067B0u;
	constexpr uint32_t ADDR_g_frameBuffer = 0x00496968u;
	constexpr uint32_t ADDR_g_frameBufferPitch = 0x00496A28u;    // in pixels
	constexpr uint16_t FRAME_BUFFER_EMPTY = 0x506Cu;

	struct frame_buffer_lock
	{
		uint16_t* pixels;
		int32_t pitch;

		frame_buffer_lock()
		{
			reinterpret_cast<void(__cdecl*)()>(rebase(ADDR_LockFrameBuffer))();
			pixels = *reinterpret_cast<uint16_t**>(rebase(ADDR_g_frameBuffer));
			pitch = *reinterpret_cast<int32_t*>(rebase(ADDR_g_frameBufferPitch));
		}
		~frame_buffer_lock() { reinterpret_cast<void(__cdecl*)()>(rebase(ADDR_UnlockFrameBuffer))(); }
		frame_buffer_lock(const frame_buffer_lock&) = delete;
		frame_buffer_lock& operator=(const frame_buffer_lock&) = delete;
	};

	// The black iris that opens and closes on the race and on the menu. Both blacken every pixel of the
	// frame buffer outside a circle, so neither reaches past the 4:3 image. The argument is the radius
	// in units of 4 and 8 of the game's rows; the menu passes a double.
	constexpr uint32_t ADDR_RaceIris = 0x00437600u;
	constexpr uint32_t ADDR_MenuIris = 0x00406620u;

	// Sound. Effects are mixed in software into a looping DirectSound buffer, in blocks of 10 ms that
	// have to stay ahead of what is being played. See sound.hpp.
	constexpr uint32_t ADDR_SoundOpen = 0x00455BB0u;             // (settings)
	constexpr uint32_t ADDR_SoundClose = 0x00455CE0u;
	constexpr uint32_t ADDR_SoundPump = 0x00455CA0u;             // mixes the blocks that are due
	constexpr uint32_t ADDR_SoundSilence = 0x00455D20u;          // stops the buffer and empties it
	constexpr uint32_t ADDR_SoundPlay = 0x00455DD0u;             // (voice)
	constexpr uint32_t ADDR_SoundUnloadSample = 0x00456FA0u;     // (bank, set, sample)
	constexpr uint32_t ADDR_SoundLoadSet = 0x00457010u;          // (path, bank, set)
	constexpr uint32_t ADDR_SoundLoadBank = 0x004573D0u;         // (path, bank)
	constexpr uint32_t ADDR_CdIsPlaying = 0x00455F30u;
	constexpr uint32_t ADDR_g_soundState = 0x0048FC40u;          // -1 while closed
	constexpr uint32_t ADDR_g_soundReady = 0x00507200u;          // 1 while there is a buffer
	constexpr uint32_t ADDR_g_soundLead = 0x005071C8u;           // bytes kept ahead of the play position
	constexpr uint32_t ADDR_g_soundBufferSize = 0x005071F8u;     // bytes
	constexpr uint32_t ADDR_g_soundFrameSize = 0x005071F4u;      // bytes
	constexpr uint32_t ADDR_g_soundBlockFrames = 0x006236ECu;    // frames in one block

	// The per-pass visibility filter. Objects carry a tag at +0x24; a pass includes an object
	// when the tag is 0 or equals this value.
	constexpr uint32_t ADDR_g_visibilityFilter = 0x00622E84u;

	// Walks each object's variable-stride face stream, dispatching through g_faceDispatch.
	// Only needed if we ever want the game's own per-face material resolution.
	constexpr uint32_t ADDR_EmitAllFaces = 0x0044E8D0u;

	// UploadTexture(src) -- the game's only texture upload path, called from 0x00409E10 and
	// 0x00415E50. Always 256x256 at 8 bits per pixel. It remaps the source bytes through
	// g_texRemapLut into GR_TEXFMT_RGB_332 and returns the GrMipMapId_t that g_texTable stores,
	// which is what per-face texSel ultimately resolves to.
	constexpr uint32_t ADDR_UploadTexture = 0x00450E10u;
	typedef int(__cdecl* UploadTexture_t)(void* src);

	constexpr int TEXTURE_SIZE = 256;
	constexpr int TEXTURE_PIXELS = TEXTURE_SIZE * TEXTURE_SIZE;

	// Selects the upload format: 0 takes the remap-to-RGB332 path, anything else uploads raw
	// GR_TEXFMT_P_8 indices. grTexDownloadTable is never called anywhere in the executable, so
	// no Glide palette is ever supplied and the P_8 path cannot be the one in use.
	constexpr uint32_t ADDR_g_texFormatFlag = 0x00621E60u;

	// 256 bytes: source palette index -> RGB332. Only used by the format-0 branch, which the
	// game does not take.
	constexpr uint32_t ADDR_g_texRemapLut = 0x00621360u;

	// The live 256 entry colour table, written by the level loader at 0x00404D20 and read by
	// the display-list interpreter and every chroma-keying rasterizer -- grChromakeyValue is
	// passed g_colorTable[0]. Entries are Glide GrColor_t in ARGB order; the game sets and
	// clears the top byte directly (`+ -0x80000000`, `| 0x7F000000`), confirming alpha is high.
	//
	// This is per level. SYS.COL happens to match the first track, which is why using it looked
	// correct until later stages came out miscoloured.
	constexpr uint32_t ADDR_g_colorTable = 0x00621A60u;
	constexpr uint32_t COLOR_TABLE_ENTRIES = 256u;

	inline const uint32_t* get_color_table() {
		return reinterpret_cast<const uint32_t*>(rebase(ADDR_g_colorTable));
	}

	// --------------
	// game variables

	// ign_scene** -- swapped between the menu view and each race viewport.
	constexpr uint32_t ADDR_g_scene = 0x006236A8u;

	// ign_object*** -- array of object pointers, scene->object_count entries.
	constexpr uint32_t ADDR_g_objectList = 0x00622E78u;

	// texSel >> 16, plus object->tex_page * 0x20, indexes this table. 512 entries, reset to
	// 0xFFFFFFFF (invalid mipmap id) by the renderer init at 0x0044A9E0.
	constexpr uint32_t ADDR_g_texTable = 0x00622EA0u;
	constexpr uint32_t TEX_TABLE_ENTRIES = 512u;
	constexpr int32_t TEX_ID_INVALID = -1;

	// Why a face failed to resolve to a texture, so "it went white" can be diagnosed instead
	// of guessed at.
	enum class tex_resolve : uint8_t { ok, index_out_of_range, table_entry_unset };

	inline int32_t resolve_texture_id(const int32_t tex_sel, const int32_t tex_page,
	                                  tex_resolve& why) {
		const uint32_t index = static_cast<uint32_t>(tex_sel >> 16) + tex_page * 0x20u;
		if (index >= TEX_TABLE_ENTRIES) {
			why = tex_resolve::index_out_of_range;
			return TEX_ID_INVALID;
		}

		const int32_t id = reinterpret_cast<const int32_t*>(rebase(ADDR_g_texTable))[index];
		why = (id == TEX_ID_INVALID) ? tex_resolve::table_entry_unset : tex_resolve::ok;
		return id;
	}

	// The fused projection*view 3x3 the game itself uses, fixed point 16.16. We do NOT feed
	// this to Remix -- rows 0/1 have the focal lengths baked in and row 2 is scaled by 2^18.
	// It is read only for diagnostics, to check our reconstruction against the game's own.
	constexpr uint32_t ADDR_g_viewMatrix = 0x004A55F0u;

	// Pixel offset the display-list context adds to every vertex after projection. Zero in a race;
	// the menu uses it to place each car, so the projection has to include it.
	constexpr uint32_t ADDR_g_listOffset = 0x0048A024u;

	inline const int32_t* get_list_offset() {
		return reinterpret_cast<const int32_t*>(rebase(ADDR_g_listOffset));
	}

	inline ign_scene* get_scene() {
		return *reinterpret_cast<ign_scene**>(rebase(ADDR_g_scene));
	}

	inline ign_object** get_object_list() {
		return *reinterpret_cast<ign_object***>(rebase(ADDR_g_objectList));
	}

	// Every object of a level hangs in a grid of cells 256 units wide: the cell points to its first
	// object, and each object to the next. The renderer picks what to draw from the cells ahead.
	constexpr uint32_t ADDR_CreateObjectGrid = 0x0044AEF0u;      // (max x, max z, number of objects)
	constexpr uint32_t RET_LevelObjectGrid = 0x00416075u;        // after its call for a race; the other is the menu's
	constexpr uint32_t ADDR_g_objectGrid = 0x00621E9Cu;
	constexpr uint32_t ADDR_g_objectGridWidth = 0x00622E68u;     // in cells
	constexpr uint32_t ADDR_g_objectGridMaxZ = 0x006236C0u;      // in units
	constexpr uint32_t OBJECT_NEXT = 0x26u;
	using CreateObjectGrid_t = int(__cdecl*)(int32_t, int32_t, int32_t);

	template <typename Function>
	void for_each_placed_object(Function&& f)
	{
		const auto* cells = *reinterpret_cast<ign_object***>(rebase(ADDR_g_objectGrid));
		const int32_t count = *reinterpret_cast<const int32_t*>(rebase(ADDR_g_objectGridWidth))
			* ((*reinterpret_cast<const int32_t*>(rebase(ADDR_g_objectGridMaxZ)) + 255) / 256);
		for (int32_t i = 0; cells && i < count; ++i) {
			for (const auto* o = cells[i]; o; ) {
				f(o);
				memcpy(&o, reinterpret_cast<const uint8_t*>(o) + OBJECT_NEXT, sizeof(o));   // not aligned
			}
		}
	}

	// Part of the track or the land around it, as opposed to props and to what the game adds while it runs:
	// those have either another page of textures or a shape that is built into the executable.
	inline bool object_is_ground(const ign_object* o)
	{
		static const auto image = [] {
			const auto base = reinterpret_cast<const uint8_t*>(rebase(0x00400000u));
			const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
			return std::pair{ base, base + nt->OptionalHeader.SizeOfImage };
		}();
		const auto* mesh = reinterpret_cast<const uint8_t*>(o->mesh);
		return o->tex_page == 0 && id_is_ground(o->type) && object_is_unrotated(o) && (mesh < image.first || mesh >= image.second);
	}

	// The places of sounds and effects are marked with a triangle in the air. It faces down or hangs above
	// every camera, so the game's backface culling hides it, but a path tracer shows both sides and lets
	// it throw a shadow.
	inline bool is_marker(const int32_t id, const ign_mesh* mesh)
	{
		if (id_is_track(id) || mesh->face_count > 2) {
			return false;
		}
		if (mesh->face_count == 1) {
			return true;
		}
		const auto* v = mesh_vertices(mesh);
		const auto* cur = static_cast<const uint8_t*>(mesh_faces(mesh));
		for (int32_t i = 0; i < mesh->face_count; ++i)
		{
			const auto* f = reinterpret_cast<const ign_face_tri*>(cur);
			const uint32_t op = static_cast<uint32_t>(f->opcode) & 0xFFu;
			if (!face_is_textured_tri(op) || f->i0 < 0 || f->i1 < 0 || f->i2 < 0
				|| f->i0 >= mesh->vertex_count || f->i1 >= mesh->vertex_count || f->i2 >= mesh->vertex_count) {
				return false;
			}
			const auto &a = v[f->i0], &b = v[f->i1], &c = v[f->i2];
			const bool flat = a.y == b.y && a.y == c.y;
			if (!flat || int64_t{ b.z - a.z } * (c.x - a.x) - int64_t{ b.x - a.x } * (c.z - a.z) >= 0) {
				return false;
			}
			cur += FACE_STRIDE[op];
		}
		return true;
	}

	// Things that move about: the train, trucks, tractors, balloons.
	inline bool id_is_mover(const int32_t id) { return (id & 0xFFF) >= 300 && (id & 0xFFF) < 350; }

	// The places of effects and sounds. Those on a vehicle, such as the smoke of the tractor and the train, turn with it.
	inline bool id_is_effect(const int32_t id) { return (id & 0xFFF) >= 350 && (id & 0xFFF) < 500; }

	inline bool object_is_marker(const ign_object* o) {
		return o->tex_page == 0 && (object_is_unrotated(o) || id_is_mover(o->type) || id_is_effect(o->type)) && is_marker(o->type, o->mesh);
	}

	// Under each vehicle lies a plate that reaches out beyond it. It faces the ground, so the game never draws it, but here it
	// would be seen from the side, throw a shadow and show in reflections. The undersides of wings, floors and the like are flat
	// and face down as well but never reach further than the rest. Gives the numbers of the plate's triangles.
	inline std::vector<uint16_t> plate_under(const ign_mesh* mesh)
	{
		constexpr double FLAT = 0.999;
		constexpr int32_t BEYOND = 2;
		struct extent
		{
			int32_t lo[2] = { INT32_MAX, INT32_MAX }, hi[2] = { INT32_MIN, INT32_MIN };
			void add(const ign_vertex& v)
			{
				lo[0] = std::min(lo[0], v.x); hi[0] = std::max(hi[0], v.x);
				lo[1] = std::min(lo[1], v.z); hi[1] = std::max(hi[1], v.z);
			}
		} plate, rest;

		std::vector<uint16_t> found;
		const auto* v = mesh_vertices(mesh);
		const auto* cur = static_cast<const uint8_t*>(mesh_faces(mesh));
		for (int32_t i = 0; i < mesh->face_count; ++i)
		{
			const auto* f = reinterpret_cast<const ign_face_tri*>(cur);      // the flat ones begin alike
			const uint32_t op = static_cast<uint32_t>(f->opcode) & 0xFFu;
			if ((!face_is_textured_tri(op) && !face_is_coloured_tri(op)) || f->i0 < 0 || f->i1 < 0 || f->i2 < 0
				|| f->i0 >= mesh->vertex_count || f->i1 >= mesh->vertex_count || f->i2 >= mesh->vertex_count) {
				return {};
			}
			const auto &a = v[f->i0], &b = v[f->i1], &c = v[f->i2];
			const double p[3] = { double(b.x - a.x), double(b.y - a.y), double(b.z - a.z) }, q[3] = { double(c.x - a.x), double(c.y - a.y), double(c.z - a.z) };
			const double n[3] = { p[1] * q[2] - p[2] * q[1], p[2] * q[0] - p[0] * q[2], p[0] * q[1] - p[1] * q[0] };
			const bool down = n[1] < -FLAT * std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
			for (const auto* corner : { &a, &b, &c }) {
				(down ? plate : rest).add(*corner);
			}
			if (down) {
				found.push_back(static_cast<uint16_t>(i));
			}
			cur += FACE_STRIDE[op];
		}
		if (found.empty() || found.size() == static_cast<size_t>(mesh->face_count)) {
			return found;
		}
		for (int k = 0; k < 2; ++k) {
			if (plate.lo[k] < rest.lo[k] - BEYOND || plate.hi[k] > rest.hi[k] + BEYOND) {
				return found;
			}
		}
		return {};
	}

	// Camera angle -> radians, with the game's own sign convention. The constant at 0x0046DC50
	// is -pi/1800, NOT -pi/180: angles are in 1/10 degree units, so a full turn is 3600. The
	// negation is folded in here rather than applied ad hoc at each call site.
	constexpr double CAM_ANGLE_TO_RAD_NEG = -0.0017453292519943333;

	// Object Euler angles share the 1/10 degree scale -- 0x0044E160 normalises them against
	// 0xE10 (3600), a full turn -- but NOT the camera's signs. The camera evaluates sin/cos at
	// runtime on the negated angle; objects index the shared trig table at 0x00621EA4, and the
	// index the table is read at supplies the sign per axis. See object_rotation().
	constexpr double OBJ_ANGLE_TO_RAD = 0.0017453292519943333;

	// Face UVs are 24.8 fixed point in texels: the rasterizer computes (u >> 4) * 0.0625,
	// which is u / 256.
	constexpr float UV_FIXED_SCALE = 1.0f / 256.0f;

	// ---

	extern void init_game_addresses();
}
