#include "std_include.hpp"

#include "ignition_inject.hpp"
#include "comp/game/frame_times.hpp"
#include "../game/aerial.hpp"
#include "../game/effects.hpp"
#include "../game/headlights.hpp"
#include "../game/remix_hash.hpp"
#include "../game/props.hpp"
#include "../game/weather.hpp"
#include "../game/wheels.hpp"
#include "basic_sky.hpp"
#include "lights.hpp"
#include "weather.hpp"
#include "weather_select.hpp"
#include "water.hpp"
#include "rain.hpp"
#include "overlay.hpp"
#include "screen_fit.hpp"
#include "smooth_motion.hpp"
#include "comp/game/outline.hpp"
#include "comp/game/silhouette.hpp"
#include "comp/game/menu_race.hpp"
#include "comp/settings.hpp"

#include <filesystem>
#include <fstream>
#include <tuple>

namespace comp
{
	namespace
	{
		using namespace game;

		// Parts of the strength they have in the game. What adds its colour shines by itself in Remix, and the picture is far more
		// sensitive at night.
		constexpr uint8_t CONE_LAMP_DAY = 130, CONE_LAMP_NIGHT = 66;
		constexpr uint8_t BOLT_DAY = 65, BOLT_NIGHT = 28;

		game::TransformAllObjects_t o_transform_all_objects = nullptr;
		game::UploadTexture_t o_upload_texture = nullptr;
		game::RunDisplayList_t o_run_display_list = nullptr;
		game::CreateObjectGrid_t o_create_object_grid = nullptr;

		int __cdecl hk_create_object_grid(const int32_t max_x, const int32_t max_z, const int32_t objects)
		{
			++ignition_inject::s_level;
			ignition_inject::s_is_race = reinterpret_cast<uint32_t>(_ReturnAddress()) == game::rebase(game::RET_LevelObjectGrid);
			if (ignition_inject::s_is_race) {
				comp::weather::level_loading();
			}
			return o_create_object_grid(max_x, max_z, objects);
		}

		// Drops the world display list before it becomes Glide calls, leaving 2D overlays
		// untouched. Identified by return address because one function serves every list.
		void __cdecl hk_run_display_list(void* ctx)
		{
			const auto ret = reinterpret_cast<uint32_t>(_ReturnAddress());

			const bool is_world = (ret == game::rebase(game::RET_WorldDisplayList_A)
				|| ret == game::rebase(game::RET_WorldDisplayList_B)
				|| ret == game::rebase(game::RET_WorldDisplayList_C));

			if (is_world) {
				++ignition_inject::s_world_lists_seen;
			}
			else {
				++ignition_inject::s_other_lists_seen;
				// Which site draws the menu is the open question -- the menu region was never
				// analysed, so the call inventory cannot be trusted. Record the callers.
				++ignition_inject::s_list_callers[ret - shared::globals::exe_module_addr
					+ game::PREFERRED_BASE];
			}

			if (is_world && ignition_inject::suppress_world_raster()) {
				++ignition_inject::s_world_lists_dropped;
				return;
			}

			if (ret == game::rebase(game::RET_MenuRecording) && ignition_inject::suppress_world_raster()) {
				if (const auto self = ignition_inject::get(); self && self->show_menu_scene()) {
					++ignition_inject::s_world_lists_dropped;
					return;
				}
			}

			o_run_display_list(ctx);
		}

		// The game hands Glide a mipmap id; the same id is what g_texTable stores and what our
		// per-face lookup resolves to, so capturing the pair here is all the correlation needed.
		int __cdecl hk_upload_texture(void* src)
		{
			const int tex_id = o_upload_texture(src);

			if (const auto self = ignition_inject::get(); self && src && tex_id != game::TEX_ID_INVALID) {
				self->on_texture_uploaded(tex_id, static_cast<const uint8_t*>(src));
			}

			return tex_id;
		}

		// Capture at TransformAllObjects rather than at RenderScene, because RenderScene builds
		// the object list *inside* itself:
		//
		//     0x0044A969  call FUN_0044BE30          <- streams the object list around the camera
		//     0x0044A97A  call TransformAllObjects   <- we hook here
		//     0x0044A98C  call EmitAllFaces
		//     0x0044A99E  call FlushDepthBuckets
		//
		// Capturing at RenderScene entry read the list left over from the *previous* pass. The
		// game runs several passes per frame, each with a different visibility filter in
		// DAT_00622E84 (set at 0x00436FFC and 0x00437288 immediately before each call), so the
		// stale list belonged to some other car's streamed neighbourhood -- the world appeared
		// to follow the AI cars instead of the player.
		void __cdecl hk_transform_all_objects()
		{
			if (const auto self = ignition_inject::get()) {
				const game::frame_times::scope timed(game::frame_times::capture);
				self->capture_scene();
			}

			o_transform_all_objects();
		}

		// FNV-1a over the mesh data extract_geometry reads: the vertex array, and the records of
		// the face opcodes we turn into triangles. Everything Ignition stores is 32 bit, so the
		// hash consumes words rather than bytes.
		uint64_t mesh_signature(const game::ign_mesh* mesh)
		{
			uint64_t h = 1469598103934665603ull;

			const auto mix = [&h](const int32_t* words, const size_t count) {
				for (size_t i = 0; i < count; ++i) {
					h = (h ^ static_cast<uint32_t>(words[i])) * 1099511628211ull;
				}
			};

			mix(reinterpret_cast<const int32_t*>(game::mesh_vertices(mesh)),
				static_cast<size_t>(mesh->vertex_count) * 3);

			const auto* cur = static_cast<const uint8_t*>(game::mesh_faces(mesh));
			for (int32_t i = 0; i < mesh->face_count; ++i)
			{
				const uint32_t op = static_cast<uint32_t>(*reinterpret_cast<const int32_t*>(cur)) & 0xFFu;
				if (op >= std::size(game::FACE_STRIDE)) {
					break;
				}

				const uint8_t stride = game::FACE_STRIDE[op];
				if (stride == 0) {
					break;
				}

				if (game::face_is_textured_tri(op)) {
					mix(reinterpret_cast<const int32_t*>(cur), stride / sizeof(int32_t));
				}

				cur += stride;
			}

			return h;
		}

		constexpr D3DVERTEXELEMENT9 INJECT_DECL[] = {
			{ 0,  0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
			{ 0, 12, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_NORMAL,   0 },
			{ 0, 24, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
			D3DDECL_END()
		};

		// The camera rotation Ignition builds in TransformAllObjects, without the focal/depth
		// scales it folds into rows 0/1/2 (reproduced from 0x0044D640).
		//
		// 0x0045FAB4 is COS and 0x0045FA04 is SIN, not the other way round -- both are thunks
		// through 0x004624A5 so the disassembly does not say which, but the live matrix does.
		// Measured against the game's own matrix at pitch/yaw = 71.59/146.89 degrees:
		//     row2 = (-cp*sy, sp, cp*cy) = ( 0.1727, -0.9487, -0.2648)
		//     game                         = ( 0.1725, -0.9488, -0.2645)
		// The giveaway is row1.y: with the opposite assignment it evaluates to sp*sr, which is
		// identically zero whenever roll is zero, yet the game reports -0.3158.
		//
		// Angles arrive in 1/10 degree units -- the game's constant at 0x0046DC50 is pi/1800,
		// not pi/180.
		void camera_rotation(const double pitch, const double yaw, const double roll, float r[3][3])
		{
			const double n = game::CAM_ANGLE_TO_RAD_NEG;
			const double sp = sin(pitch * n);
			const double cp = cos(pitch * n);
			const double sy = sin(yaw * n);
			const double cy = cos(yaw * n);
			const double sr = sin(roll * n);
			const double cr = cos(roll * n);

			r[0][0] = static_cast<float>(cy * cr - sr * sp * sy);
			r[0][1] = static_cast<float>(-(cp * sr));
			r[0][2] = static_cast<float>(sy * cr + sr * sp * cy);

			r[1][0] = static_cast<float>(cy * sr + cr * sp * sy);
			r[1][1] = static_cast<float>(cp * cr);
			r[1][2] = static_cast<float>(sy * sr - cr * sp * cy);

			r[2][0] = static_cast<float>(-(cp * sy));
			r[2][1] = static_cast<float>(sp);
			r[2][2] = static_cast<float>(cp * cy);
		}

		// The per-object rotation, which does NOT follow the camera's convention above.
		//
		// TransformObjectRotated (0x0044E160) never calls sin or cos: it reads the shared trig
		// table allocated at 0x0044AB0E and indexes it at 5400 - rot_x, 5400 - rot_y but
		// 1800 + rot_z. That table is filled from a counter starting at -1800 (0x0044AE11) with
		// angle = counter/10 degrees, so entry i holds sin((i - 1800)/10 deg); the cosine table
		// at 0x00621EA8 is the same array offset by 900 entries, i.e. by +90 degrees. Reading it
		// at 5400 - rot is therefore an evaluation at MINUS the stored angle, and only Z keeps
		// the angle's sign -- which is the whole difference from the camera, where all three are
		// negated alike.
		//
		// The nine products the function then forms (0x0044E2B2 - 0x0044E4FE) compose to
		//     Ry(-rot_y) * Rx(+rot_x) * Rz(-rot_z) * diag(1, -1, 1)
		// -- an improper matrix, because the rotated path multiplies the raw vertex Y while the
		// unrotated fast path subtracts it (0x0044DAF4, `sub esi, eax`). Our buffers carry that
		// negation already (extract_geometry), so the trailing flip cancels and what an object
		// needs is the proper rotation alone.
		//
		// Getting this wrong is invisible until an object pitches: the composition agrees with
		// the camera's for yaw alone and for roll alone, which covers every piece of track
		// scenery and any car on the flat. A car on a slope is the first thing that disagrees.
		void object_rotation(const double rot_x, const double rot_y, const double rot_z,
		                     float r[3][3])
		{
			const double k = game::OBJ_ANGLE_TO_RAD;
			const double sx = sin(rot_x * k), cx = cos(rot_x * k);
			const double sy = sin(rot_y * k), cy = cos(rot_y * k);
			const double sz = sin(rot_z * k), cz = cos(rot_z * k);

			r[0][0] = static_cast<float>(sx * sy * sz + cy * cz);
			r[0][1] = static_cast<float>(cy * sz - sx * sy * cz);
			r[0][2] = static_cast<float>(-(cx * sy));

			r[1][0] = static_cast<float>(-(cx * sz));
			r[1][1] = static_cast<float>(cx * cz);
			r[1][2] = static_cast<float>(-sx);

			r[2][0] = static_cast<float>(sy * cz - sx * cy * sz);
			r[2][1] = static_cast<float>(sx * cy * cz + sy * sz);
			r[2][2] = static_cast<float>(cx * cy);
		}
	}

	namespace
	{
		bool s_smooth_normals = true;
		float s_smooth_cos_threshold = 0.5f;   // 60 degrees

		// Whether they are new. Remix keeps the normals it was first given, so they only change between levels.
		bool load_smoothing_settings()
		{
			const bool smooth = settings::on(settings::smooth_normals);
			const float limit = cosf(settings::value(settings::smooth_angle) * 3.14159265f / 180.0f) - 1e-4f;   // the limit itself is still smooth
			return std::exchange(s_smooth_normals, smooth) != smooth || std::exchange(s_smooth_cos_threshold, limit) != limit;
		}
	}

	// Redirects the two render-gate comparisons at their instruction operands, so the game
	// draws more than once per 36 Hz logic tick. See ADDR_RenderGateCmp_* for why this is the
	// safe lever and the tick period is not.
	void ignition_inject::set_render_rate()
	{
		const float mult = settings::value(settings::render_rate);
		static bool tried = false;
		smooth_motion::set_shortest_frame(1.0 / static_cast<double>(mult));
		if (std::exchange(tried, true)) {
			return;
		}

		for (const uint32_t site : { game::ADDR_RenderGateCmp_Delta, game::ADDR_RenderGateCmp_Tick })
		{
			auto* code = reinterpret_cast<uint8_t*>(game::rebase(site));
			if (code[0] != game::FCOMP_M64_OPCODE[0] || code[1] != game::FCOMP_M64_OPCODE[1]) {
				shared::common::log("IgnRate", std::format(
					"render gate at 0x{:08X} is not the expected fcomp ({:02X} {:02X}) - not patching",
					site, code[0], code[1]), shared::common::LOG_TYPE::LOG_TYPE_ERROR, true);
				return;
			}
		}

		for (const uint32_t site : { game::ADDR_RenderGateCmp_Delta, game::ADDR_RenderGateCmp_Tick })
		{
			auto* operand = reinterpret_cast<uint32_t*>(game::rebase(site) + 2);
			DWORD prot = 0;
			if (VirtualProtect(operand, sizeof(uint32_t), PAGE_EXECUTE_READWRITE, &prot)) {
				*operand = reinterpret_cast<uint32_t>(smooth_motion::gate());
				VirtualProtect(operand, sizeof(uint32_t), prot, &prot);
			}
		}

		shared::common::log("IgnRate", std::format(
			"render gate lowered to {:.3f} ticks -- up to {:.0f} fps, logic still 36 Hz",
			1.0 / mult, 36.0 * mult), shared::common::LOG_TYPE::LOG_TYPE_GREEN, true);
	}

	bool ignition_inject::suppress_game_raster()
	{
		return settings::on(settings::suppress_game_raster);
	}

	bool ignition_inject::suppress_world_raster()
	{
		return settings::on(settings::suppress_world_raster);
	}

	bool ignition_inject::should_drop_game_draw()
	{
		if (!suppress_game_raster()) {
			return false;
		}

		// The world is depth tested; Ignition's 2D display-list output is not. That split is
		// carried by the render state, which survives nGlide's buffering, unlike anything we
		// could flag during the game's own display-list walk.
		return settings::on(settings::keep_game_ui) ? s_game_z_enabled : true;
	}

	bool ignition_inject::suppress_game_blit()
	{
		return settings::on(settings::suppress_game_blit);
	}

	ignition_inject::ignition_inject()
	{
		p_this = this;
		m_queue.reserve(256);
		load_smoothing_settings();
		set_render_rate();
		smooth_motion::install();

		// 0x0044D020 tail-calls 0x0044D640 for the focal range the game actually uses, so
		// hooking the former covers both transform paths.
		if (shared::utils::hook::detour(game::rebase(game::ADDR_TransformAllObjects),
			hk_transform_all_objects, reinterpret_cast<void**>(&o_transform_all_objects)))
		{
			shared::common::log("Ignition", "Hooked TransformAllObjects - object-space injection armed.",
				shared::common::LOG_TYPE::LOG_TYPE_GREEN, true);
		}
		else
		{
			shared::common::log("Ignition", std::format("failed to hook TransformAllObjects @ 0x{:08X}",
				game::ADDR_TransformAllObjects), shared::common::LOG_TYPE::LOG_TYPE_ERROR, true);
		}

		if (!shared::utils::hook::detour(game::rebase(game::ADDR_UploadTexture), hk_upload_texture,
			reinterpret_cast<void**>(&o_upload_texture)))
		{
			shared::common::log("Ignition", std::format("failed to hook UploadTexture @ 0x{:08X}",
				game::ADDR_UploadTexture), shared::common::LOG_TYPE::LOG_TYPE_ERROR, true);
		}

		if (!shared::utils::hook::detour(game::rebase(game::ADDR_CreateObjectGrid), hk_create_object_grid,
			reinterpret_cast<void**>(&o_create_object_grid)))
		{
			shared::common::log("Ignition", std::format("failed to hook CreateObjectGrid @ 0x{:08X}",
				game::rebase(game::ADDR_CreateObjectGrid)), shared::common::LOG_TYPE::LOG_TYPE_ERROR, true);
		}

		if (!shared::utils::hook::detour(game::rebase(game::ADDR_RunDisplayList), hk_run_display_list,
			reinterpret_cast<void**>(&o_run_display_list)))
		{
			shared::common::log("Ignition", std::format("failed to hook RunDisplayList @ 0x{:08X}",
				game::ADDR_RunDisplayList), shared::common::LOG_TYPE::LOG_TYPE_ERROR, true);
		}

		screen_fit::install();
	}

	// Keeps the raw page. A device may not exist yet -- textures are uploaded during level load,
	// well before the first frame -- so conversion is deferred to first use.
	void ignition_inject::on_texture_uploaded(const int32_t tex_id, const uint8_t* src)
	{
		auto& page = m_texture_pages[tex_id];
		page.pixels.assign(src, src + game::TEXTURE_PIXELS);
		snapshot_palette(page.palette);

		dump_texture_debug(tex_id, src);

		// A re-upload to the same id means new content; drop the stale conversions -- the whole
		// page and every frame cut out of it.
		for (auto it = m_textures.begin(); it != m_textures.end(); )
		{
			if (static_cast<int32_t>(it->first >> 8) == tex_id) {
				if (it->second) it->second->Release();
				it = m_textures.erase(it);
			}
			else {
				++it;
			}
		}
	}

	// One-shot dump of the raw inputs to the texture conversion, so the encoding can be
	// determined from real data instead of inferred from the disassembly. Writes the source
	// page exactly as the game passed it, plus the remap table and the format flag that picks
	// between the RGB332 and P_8 branches.
	void ignition_inject::dump_texture_debug(const int32_t tex_id, const uint8_t* src)
	{
		if (m_debug_dumps >= 4 || !settings::on(settings::dump_textures)) {
			return;
		}

		const auto dir = std::filesystem::path("rtx_comp") / "texdump";
		std::error_code ec;
		std::filesystem::create_directories(dir, ec);

		if (m_debug_dumps == 0)
		{
			const auto lut = reinterpret_cast<const uint8_t*>(game::rebase(game::ADDR_g_texRemapLut));
			std::ofstream(dir / "lut.bin", std::ios::binary).write(
				reinterpret_cast<const char*>(lut), 256);

			const int32_t flag = *reinterpret_cast<const int32_t*>(game::rebase(game::ADDR_g_texFormatFlag));
			uint32_t distinct = 0;
			bool seen[256]{};
			for (int i = 0; i < 256; ++i) { if (!seen[lut[i]]) { seen[lut[i]] = true; ++distinct; } }

			shared::common::log("IgnTex", std::format(
				"formatFlag={} -> {} | LUT distinct={} identity={}",
				flag, flag == 0 ? "remap to RGB332 (fmt 0)" : "raw P_8 (fmt 5)",
				distinct, [&] { for (int i = 0; i < 256; ++i) if (lut[i] != i) return "no"; return "yes"; }()),
				shared::common::LOG_TYPE::LOG_TYPE_GREEN, true);
		}

		std::ofstream(dir / std::format("page_{:04d}.bin", tex_id), std::ios::binary).write(
			reinterpret_cast<const char*>(src), game::TEXTURE_PIXELS);

		++m_debug_dumps;
	}

	// The uploaded pages are GR_TEXFMT_P_8 palette indices -- the format flag at 0x00621E60
	// reads 1 at runtime, so the remap-to-RGB332 branch never runs.
	//
	// The palette is the game's live colour table, snapshotted per upload because it is per
	// level: a single global palette matches the first track and miscolours every later one.
	void ignition_inject::snapshot_palette(uint32_t (&out)[256])
	{
		const uint32_t* table = game::get_color_table();

		bool any = false;
		for (uint32_t i = 0; i < game::COLOR_TABLE_ENTRIES; ++i) {
			if (table[i] != 0) { any = true; break; }
		}

		if (!any) {
			ensure_fallback_palette();
			memcpy(out, m_fallback_palette, sizeof(out));
			return;
		}

		for (uint32_t i = 0; i < game::COLOR_TABLE_ENTRIES; ++i)
		{
			// GrColor_t is ARGB; index 0 is the chroma key and becomes fully transparent.
			const uint32_t c = table[i];
			out[i] = (i == 0) ? (c & 0x00FFFFFFu) : (0xFF000000u | (c & 0x00FFFFFFu));
		}
	}

	// Only reached if the live table has not been populated yet.
	void ignition_inject::ensure_fallback_palette()
	{
		if (m_palette_loaded) {
			return;
		}
		m_palette_loaded = true;

		for (int i = 0; i < 256; ++i) {
			m_fallback_palette[i] = 0xFFFF00FFu;   // magenta, so a missing palette is obvious
		}

		std::ifstream file("SYS.COL", std::ios::binary);
		if (!file) {
			shared::common::log("IgnTex", "no live colour table and SYS.COL missing",
				shared::common::LOG_TYPE::LOG_TYPE_ERROR, true);
			return;
		}

		uint8_t header[8]{};
		uint8_t rgb[256 * 3]{};
		file.read(reinterpret_cast<char*>(header), sizeof(header));
		file.read(reinterpret_cast<char*>(rgb), sizeof(rgb));
		if (!file) {
			return;
		}

		for (int i = 0; i < 256; ++i) {
			const uint32_t c = (rgb[i * 3] << 16) | (rgb[i * 3 + 1] << 8) | rgb[i * 3 + 2];
			m_fallback_palette[i] = (i == 0) ? c : (0xFF000000u | c);
		}
	}

	IDirect3DTexture9* ignition_inject::texture_for(IDirect3DDevice9* dev, const int32_t tex_id,
	                                               const int32_t tile)
	{
		if (tex_id == game::TEX_ID_INVALID) {
			return m_white_texture;
		}

		const int64_t key = texture_key(tex_id, tile);
		if (const auto it = m_textures.find(key); it != m_textures.end()) {
			return it->second ? it->second : m_white_texture;
		}

		const auto page = m_texture_pages.find(tex_id);
		if (page == m_texture_pages.end()) {
			++m_texture_misses;
			if (m_missing_ids.size() < 32) m_missing_ids.insert(tex_id);
			return m_white_texture;
		}

		const bool whole_page = (tile == NO_TILE);
		const int32_t size = whole_page ? game::TEXTURE_SIZE : TILE_SIZE;
		const int32_t src_x = whole_page ? 0 : (tile % TILE_GRID) * TILE_SIZE;
		const int32_t src_y = whole_page ? 0 : (tile / TILE_GRID) * TILE_SIZE;

		IDirect3DTexture9* tex = nullptr;
		if (FAILED(dev->CreateTexture(size, size, 1, 0,
			D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr)) || !tex)
		{
			++m_tex_create_failed;
			m_textures[key] = nullptr;
			return m_white_texture;
		}

		D3DLOCKED_RECT rect{};
		if (SUCCEEDED(tex->LockRect(0, &rect, nullptr, 0)))
		{
			const auto& bytes = page->second.pixels;
			const auto& pal = page->second.palette;
			for (int32_t y = 0; y < size; ++y)
			{
				auto* dst = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(rect.pBits) + y * rect.Pitch);
				const uint8_t* row = &bytes[(src_y + y) * game::TEXTURE_SIZE + src_x];
				for (int32_t x = 0; x < size; ++x) {
					dst[x] = pal[row[x]];
				}
			}
			tex->UnlockRect(0);
		}

		++m_textures_built;
		if (!whole_page) {
			++m_tiles_built;
		}
		m_textures[key] = tex;
		return tex;
	}

	ignition_inject::~ignition_inject()
	{
		release_all();
		p_this = nullptr;
	}

	void ignition_inject::release_all()
	{
		for (auto& [mesh, geo] : m_geometry) {
			if (geo.vertex_buffer) geo.vertex_buffer->Release();
		}
		m_geometry.clear();
		for (auto& [asset, geo] : m_stand_ins) {
			if (geo.vertex_buffer) geo.vertex_buffer->Release();
		}
		m_stand_ins.clear();
		water::release();
		rain::release();
		forget_batches();

		for (auto& [id, tex] : m_textures) {
			if (tex) tex->Release();
		}
		m_textures.clear();
		m_texture_pages.clear();

		if (m_rain_texture) { m_rain_texture->Release(); m_rain_texture = nullptr; }
		if (m_sprite_buffer) { m_sprite_buffer->Release(); m_sprite_buffer = nullptr; }
		m_sprite_buffer_verts = 0;

		if (m_white_texture) { m_white_texture->Release(); m_white_texture = nullptr; }
		if (m_glow_texture) { m_glow_texture->Release(); m_glow_texture = nullptr; }
		if (m_cone_lamp_texture) { m_cone_lamp_texture->Release(); m_cone_lamp_texture = nullptr; }
		if (m_beam_texture) { m_beam_texture->Release(); m_beam_texture = nullptr; }
		if (m_vertex_decl) { m_vertex_decl->Release(); m_vertex_decl = nullptr; }
	}

	// The vertex of a point next to a triangle: its texture carries on across the edge as far as the
	// triangle's own piece of it goes, and the shading is that of the nearest place on the triangle.
	ignition_inject::ffp_vertex ignition_inject::continue_triangle(const ffp_vertex (&t)[3], const float x, const float y, const float z)
	{
		using game::normals::vec3, game::normals::dot;
		const vec3 e1{ t[1].x - t[0].x, t[1].y - t[0].y, t[1].z - t[0].z };
		const vec3 e2{ t[2].x - t[0].x, t[2].y - t[0].y, t[2].z - t[0].z };
		const vec3 p{ x - t[0].x, y - t[0].y, z - t[0].z };
		const float a = dot(e1, e1), b = dot(e1, e2), c = dot(e2, e2), d = dot(p, e1), e = dot(p, e2);
		const float det = a * c - b * b;
		float w[3]{ 1.0f, 0.0f, 0.0f };
		if (det > 1e-3f) {
			w[1] = (c * d - b * e) / det;
			w[2] = (a * e - b * d) / det;
			w[0] = 1.0f - w[1] - w[2];
		}

		const auto across = [&](const float ffp_vertex::* m) {
			const auto [low, high] = std::minmax({ t[0].*m, t[1].*m, t[2].*m });
			return std::clamp(w[0] * (t[0].*m) + w[1] * (t[1].*m) + w[2] * (t[2].*m), low, high);
		};
		ffp_vertex out = t[0];
		out.x = x; out.y = y; out.z = z;
		out.u = across(&ffp_vertex::u);
		out.v = across(&ffp_vertex::v);

		float sum = 0.0f;
		for (auto& f : w) { f = std::max(f, 0.0f); sum += f; }
		vec3 n{};
		for (int k = 0; k < 3; ++k) {
			const float f = w[k] / sum;
			n = { n.x + t[k].nx * f, n.y + t[k].ny * f, n.z + t[k].nz * f };
		}
		if (game::normals::normalize(n)) {
			out.nx = n.x; out.ny = n.y; out.nz = n.z;
		}
		return out;
	}

	// Whether two triangles wind the same way as seen from the first one's front.
	// Cosine of the angle between the sides that two triangles face.
	float ignition_inject::facing(const ffp_vertex (&a)[3], const ffp_vertex (&b)[3])
	{
		using game::normals::vec3, game::normals::cross, game::normals::dot;
		const auto normal = [](const ffp_vertex (&t)[3]) {
			vec3 n = cross(vec3{ t[1].x - t[0].x, t[1].y - t[0].y, t[1].z - t[0].z }, vec3{ t[2].x - t[0].x, t[2].y - t[0].y, t[2].z - t[0].z });
			game::normals::normalize(n);
			return n;
		};
		return dot(normal(a), normal(b));
	}

	// Expands one mesh into flat-shaded, per-face-split triangles.
	//
	// The face stream is variable stride and can end early on a terminator, so it is walked
	// sequentially and never indexed. Object-space Y is negated to match the transform, which
	// computes world Y as (object.y - vertex.y).
	bool ignition_inject::extract_geometry(const game::ign_mesh* mesh, std::vector<ffp_vertex>& out,
	                                       std::vector<mesh_part>& parts,
	                                       const game::normals::field::entry* shared,
	                                       const std::vector<uint16_t>* leave_out,
	                                       const std::vector<game::props::strip>* strips)
	{
		const auto verts = game::mesh_vertices(mesh);
		const auto face_base = static_cast<const uint8_t*>(game::mesh_faces(mesh));
		const int32_t n_verts = mesh->vertex_count;

		out.clear();
		parts.clear();

		if (game::aerial::is(mesh))
		{
			const auto solid = game::face_material_for(0x0F);
			const uint32_t rod = game::aerial::build(mesh, out);
			parts.push_back({ 0, game::aerial::ROD_COLOUR, false, solid, NO_TILE, 0, rod });
			parts.push_back({ 0, game::aerial::BALL_COLOUR, false, solid, NO_TILE, rod, static_cast<uint32_t>(out.size() / 3) - rod });
			return true;
		}

		if (game::weather::is_drops(mesh))
		{
			// Rain is drawn by submit_rain and snow is sprites.
			return false;
		}

		// Gathered first, then sorted by selector so that each texture becomes one draw.
		struct pending_tri
		{
			int32_t tex_sel;
			uint32_t colour;
			bool textured;
			game::face_material material;
			int32_t src_index[3];             // mesh vertex indices, for sharing normals
			ffp_vertex v[3];
			int32_t tile;                     // NO_TILE unless the UVs sit inside one frame
			// Part of something that is replaced or never seen. Dropped at the end: the normals and the covers of slits
			// count all of them. A cover is a copy of the triangle it is beside, so it goes with it.
			bool left_out;
		};

		// The 64x64 frame a triangle's UVs sit inside, or NO_TILE when they span more than one.
		//
		// Ignition insets a frame's UVs by about two texels, so a frame that occupies tile column
		// 0 spans roughly 0.007 to 0.242 rather than a clean 0 to 0.25. Testing the bounds
		// against the tile they start in absorbs that without a tolerance to tune.
		const auto tile_of = [](const ffp_vertex (&v)[3]) -> int32_t
		{
			float u_min = v[0].u, u_max = v[0].u, v_min = v[0].v, v_max = v[0].v;
			for (int k = 1; k < 3; ++k) {
				u_min = std::min(u_min, v[k].u); u_max = std::max(u_max, v[k].u);
				v_min = std::min(v_min, v[k].v); v_max = std::max(v_max, v[k].v);
			}

			if (u_min < 0.0f || v_min < 0.0f || u_max > 1.0f || v_max > 1.0f) {
				return NO_TILE;
			}

			const int32_t col = static_cast<int32_t>(u_min / TILE_UV);
			const int32_t row = static_cast<int32_t>(v_min / TILE_UV);
			if (col >= TILE_GRID || row >= TILE_GRID) {
				return NO_TILE;
			}

			// A face exactly filling a tile lands on the boundary, so the far edge is compared
			// against the tile it closes rather than the one it touches.
			if (u_max > (col + 1) * TILE_UV || v_max > (row + 1) * TILE_UV) {
				return NO_TILE;
			}

			return row * TILE_GRID + col;
		};
		std::vector<pending_tri> tris;

		const uint8_t* cur = face_base;
		for (int32_t i = 0; i < mesh->face_count; ++i)
		{
			const int32_t raw = *reinterpret_cast<const int32_t*>(cur);
			const uint32_t op = static_cast<uint32_t>(raw) & 0xFFu;

			if (op >= std::size(game::FACE_STRIDE)) {
				break;
			}

			const uint8_t stride = game::FACE_STRIDE[op];
			if (stride == 0) {
				break;    // terminator -- this model's face stream ends here
			}

			// Shared by both triangle kinds: flat faces are the textured ones with the UVs
			// collapsed onto the white texture and a colour carried alongside instead.
			const auto add_triangle = [&](const int32_t (&idx)[3], const int32_t (&uv)[3][2],
			                              const int32_t tex_sel, const uint32_t colour,
			                              const bool textured)
			{
				for (const int32_t v : idx) {
					if (v < 0 || v >= n_verts) return;
				}

				ffp_vertex tri[3]{};
				for (int k = 0; k < 3; ++k)
				{
					const auto& s = verts[idx[k]];
					tri[k].x = static_cast<float>(s.x);
					tri[k].y = static_cast<float>(-s.y);
					tri[k].z = static_cast<float>(s.z);
					// Observed U/V span 491..65024, so 1/65536 lands them in 0..1.
					tri[k].u = static_cast<float>(uv[k][0]) / 65536.0f;
					tri[k].v = static_cast<float>(uv[k][1]) / 65536.0f;
				}

				const float ax = tri[1].x - tri[0].x, ay = tri[1].y - tri[0].y, az = tri[1].z - tri[0].z;
				const float bx = tri[2].x - tri[0].x, by = tri[2].y - tri[0].y, bz = tri[2].z - tri[0].z;
				float nx = ay * bz - az * by;
				float ny = az * bx - ax * bz;
				float nz = ax * by - ay * bx;
				const float len = sqrtf(nx * nx + ny * ny + nz * nz);

				pending_tri pt{};
				if (len > 1e-6f) { nx /= len; ny /= len; nz /= len; }
				else { nx = 0.0f; ny = 1.0f; nz = 0.0f; }

				for (auto& t : tri) { t.nx = nx; t.ny = ny; t.nz = nz; }

				pt.left_out = leave_out && std::ranges::binary_search(*leave_out, i);
				pt.tex_sel = tex_sel;
				pt.colour = colour;
				pt.textured = textured;
				pt.material = game::face_material_for(op);
				pt.src_index[0] = idx[0]; pt.src_index[1] = idx[1]; pt.src_index[2] = idx[2];
				pt.v[0] = tri[0]; pt.v[1] = tri[1]; pt.v[2] = tri[2];

				// Only textured faces have a page to cut a frame out of; flat ones carry a colour
				// over the white texture.
				pt.tile = textured ? tile_of(pt.v) : NO_TILE;
				if (pt.tile != NO_TILE)
				{
					// Rewrite onto the frame's own unit square. The animation then moves the
					// TEXTURE rather than these coordinates, which is the whole point: Remix only
					// re-uploads vertex data when positions move.
					const float u0 = (pt.tile % TILE_GRID) * TILE_UV;
					const float v0 = (pt.tile / TILE_GRID) * TILE_UV;
					for (auto& t : pt.v) {
						t.u = (t.u - u0) * TILE_GRID;
						t.v = (t.v - v0) * TILE_GRID;
					}
				}

				tris.push_back(pt);
			};

			if (game::face_is_textured_tri(op))
			{
				const auto f = reinterpret_cast<const game::ign_face_tri*>(cur);
				const int32_t idx[3] = { f->i0, f->i1, f->i2 };
				const int32_t uv[3][2] = { { f->u0, f->v0 }, { f->u1, f->v1 }, { f->u2, f->v2 } };
				add_triangle(idx, uv, f->tex_sel, 0x00FFFFFFu, true);
			}
			else if (game::face_is_coloured_tri(op))
			{
				const auto f = reinterpret_cast<const game::ign_face_flat*>(cur);
				const uint32_t entry = static_cast<uint32_t>(f->colour) & 0xFFu;

				// The display-list case drops index 0 outright (0x0045105A: test cl,cl / je).
				if (entry != 0)
				{
					const int32_t idx[3] = { f->i0, f->i1, f->i2 };
					const int32_t uv[3][2]{};
					add_triangle(idx, uv, 0, game::get_color_table()[entry] & 0x00FFFFFFu, false);
				}
			}

			cur += stride;
		}

		if (tris.empty()) {
			return false;
		}

		// Lightning is a light, and Remix takes additive surfaces for that.
		if (game::weather::is_bolt(mesh)) {
			for (auto& t : tris) {
				t.material = { game::face_blend::additive, 0xFF, false };
			}
		}

		// Ignition stores no normals, and flat shading shows every triangle of the terrain. A mesh that
		// is part of the scenery takes the normals it shares with its neighbours; anything else is
		// smoothed on its own.
		if (s_smooth_normals)
		{
			std::vector<game::normals::vec3> own;
			const auto* normals = shared ? &shared->corners : nullptr;
			if (!normals || normals->size() != tris.size() * 3)
			{
				shared = nullptr;
				std::vector<game::normals::point> corners;
				corners.reserve(tris.size() * 3);
				for (const auto& t : tris) {
					for (const int32_t i : t.src_index) {
						corners.push_back({ verts[i].x, -verts[i].y, verts[i].z });
					}
				}
				game::normals::weld(corners, s_smooth_cos_threshold, own);
				normals = &own;
			}
			const auto* n = normals->data();
			for (auto& t : tris) {
				for (auto& v : t.v) {
					v.nx = n->x; v.ny = n->y; v.nz = n->z;
					++n;
				}
			}

			// Whatever covers a slit beside a triangle looks like the rim of that triangle.
			const size_t own_count = tris.size();
			for (size_t i = 0; shared && i < shared->patches.size(); ++i)
			{
				const auto& p = shared->patches[i];
				if (p.beside >= own_count) {
					continue;
				}
				pending_tri t = tris[p.beside];
				const auto (&b)[3] = tris[p.beside].v;
				for (int k = 0; k < 3; ++k) {
					t.v[k] = continue_triangle(b, p.at[k].x, p.at[k].y, p.at[k].z);
				}
				const float cosine = facing(b, t.v);
				if (cosine < 0.0f) {
					std::swap(t.v[1], t.v[2]);
				}
				tris.push_back(t);

				// Where one piece lies higher than the other the strip stands upright, and may be seen from
				// either side. Back faces are culled, so it gets both.
				if (fabsf(cosine) < 0.9f) {
					std::swap(t.v[1], t.v[2]);
					tris.push_back(t);
				}
			}
		}

		// Openings that a replacement leaves in the track, seen from either side.
		for (size_t i = 0, own = static_cast<size_t>(mesh->face_count); strips && tris.size() >= own && i < strips->size(); ++i)
		{
			const auto& s = (*strips)[i];
			if (s.beside >= own) {
				continue;
			}
			const float from[3] = { static_cast<float>(verts[0].x), static_cast<float>(-verts[0].y), static_cast<float>(verts[0].z) };
			pending_tri t = tris[s.beside];
			const auto (&b)[3] = tris[s.beside].v;
			for (int k = 0; k < 3; ++k)
			{
				const auto& c = s.corners[k];
				t.v[k] = continue_triangle(b, from[0] + c.like[0], from[1] + c.like[1], from[2] + c.like[2]);
				t.v[k].x = from[0] + c.at[0];
				t.v[k].y = from[1] + c.at[1];
				t.v[k].z = from[2] + c.at[2];
			}
			t.left_out = false;
			tris.push_back(t);
			std::swap(t.v[1], t.v[2]);
			tris.push_back(t);
		}

		// Opaque runs first, so a mesh that mixes solid and translucent faces still composites in
		// the right order when the geometry is rasterized rather than path traced.
		const auto part_key = [](const pending_tri& t) {
			return std::tuple{ t.material.blend, t.material.chroma_keyed, t.material.opacity,
			                   t.textured, t.tex_sel, t.tile, t.colour };
		};

		std::erase_if(tris, [](const pending_tri& t) { return t.left_out; });
		if (tris.empty()) {
			return false;
		}

		std::stable_sort(tris.begin(), tris.end(), [&](const pending_tri& a, const pending_tri& b) {
			return part_key(a) < part_key(b);
		});

		out.reserve(tris.size() * 3);
		for (size_t i = 0; i < tris.size(); ++i)
		{
			if (parts.empty() || part_key(tris[i - 1]) != part_key(tris[i])) {
				parts.push_back({ tris[i].tex_sel, tris[i].colour, tris[i].textured,
				                  tris[i].material, tris[i].tile, static_cast<uint32_t>(i), 0 });
			}
			++parts.back().triangle_count;
			out.insert(out.end(), tris[i].v, tris[i].v + 3);
		}

		return true;
	}

	// Rebuilds one cache entry from the mesh as it stands right now.
	bool ignition_inject::fill_geometry(const game::ign_mesh* mesh, const bool mover, mesh_geometry& geo)
	{
		std::vector<ffp_vertex> vertices;
		std::vector<mesh_part> parts;
		const auto* shared = m_level_normals.find(mesh);
		if (!shared) {
			shared = m_menu_normals.find(mesh);
		}
		geo.two_sided = game::aerial::is(mesh) || game::weather::is_bolt(mesh);
		geo.props = track_props().find(mesh);
		std::vector<uint16_t> plate;
		if (geo.props)
		{
			const auto& from = *game::mesh_vertices(mesh);
			geo.props_from[0] = static_cast<float>(from.x);
			geo.props_from[1] = static_cast<float>(-from.y);
			geo.props_from[2] = static_cast<float>(from.z);
		}
		else if (mover) {
			plate = game::plate_under(mesh);
		}
		if (!extract_geometry(mesh, vertices, parts, shared, geo.props ? &geo.props->faces : plate.empty() ? nullptr : &plate,
			geo.props ? &geo.props->strips : nullptr))
		{
			if (!geo.props) {
				return false;
			}
			// Nothing but things that are replaced, as every traffic cone is.
			vertices.clear();
			parts.clear();
		}

		geo.shape = game::outline_key(game::mesh_vertices(mesh), static_cast<size_t>(mesh->vertex_count));
		geo.stale = true;
		geo.vertex_count = static_cast<uint32_t>(vertices.size());
		geo.triangle_count = geo.vertex_count / 3;
		geo.parts = std::move(parts);

		geo.positions.resize(vertices.size() * 3);
		geo.bbox_min[0] = geo.bbox_min[1] = geo.bbox_min[2] = FLT_MAX;
		geo.bbox_max[0] = geo.bbox_max[1] = geo.bbox_max[2] = -FLT_MAX;
		for (size_t i = 0; i < vertices.size(); ++i)
		{
			const float p[3] = { vertices[i].x, vertices[i].y, vertices[i].z };
			for (int a = 0; a < 3; ++a) {
				geo.positions[i * 3 + a] = p[a];
				geo.bbox_min[a] = std::min(geo.bbox_min[a], p[a]);
				geo.bbox_max[a] = std::max(geo.bbox_max[a], p[a]);
			}
		}

		// Only the front of a face is drawn. NVIDIA's version of Remix shows a face black when its normals point to the back.
		for (size_t i = 0; i + 2 < vertices.size(); i += 3)
		{
			auto* v = &vertices[i];
			const float a[3] = { v[1].x - v[0].x, v[1].y - v[0].y, v[1].z - v[0].z }, b[3] = { v[2].x - v[0].x, v[2].y - v[0].y, v[2].z - v[0].z };
			float front[3] = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
			const float size = sqrtf(front[0] * front[0] + front[1] * front[1] + front[2] * front[2]);
			if (size < 1e-3f) {
				continue;
			}
			float towards[3];
			for (int k = 0; k < 3; ++k) {
				towards[k] = (v[k].nx * front[0] + v[k].ny * front[1] + v[k].nz * front[2]) / size;
			}
			if (towards[0] < 0.0f && towards[1] < 0.0f && towards[2] < 0.0f) {
				for (int k = 0; k < 3; ++k) {
					v[k].nx = -v[k].nx; v[k].ny = -v[k].ny; v[k].nz = -v[k].nz;
				}
				continue;
			}
			for (int k = 0; k < 3; ++k)
			{
				constexpr float LEAST = 0.05f;
				if (towards[k] >= 0.0f) {
					continue;
				}
				const float add = (LEAST - towards[k]) / size;
				const float n[3] = { v[k].nx + front[0] * add, v[k].ny + front[1] * add, v[k].nz + front[2] * add };
				const float length = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
				v[k].nx = n[0] / length; v[k].ny = n[1] / length; v[k].nz = n[2] / length;
			}
		}
		geo.vertices = std::move(vertices);
		return true;
	}

	// Brings the vertex buffer up to date, reusing it whenever it is still the right size.
	bool ignition_inject::upload(IDirect3DDevice9* dev, mesh_geometry& geo)
	{
		if (!geo.stale) {
			return geo.vertex_buffer != nullptr;
		}
		const auto bytes = static_cast<UINT>(geo.vertices.size() * sizeof(ffp_vertex));
		D3DVERTEXBUFFER_DESC had{};
		if (geo.vertex_buffer && (FAILED(geo.vertex_buffer->GetDesc(&had)) || had.Size != bytes)) {
			geo.vertex_buffer->Release();
			geo.vertex_buffer = nullptr;
		}
		if (!bytes) {
			return false;
		}
		if (!geo.vertex_buffer
			&& FAILED(dev->CreateVertexBuffer(bytes, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &geo.vertex_buffer, nullptr)))
		{
			++m_vb_create_failed;
			geo.vertex_buffer = nullptr;
			return false;
		}
		void* dst = nullptr;
		if (FAILED(geo.vertex_buffer->Lock(0, bytes, &dst, 0))) {
			return false;
		}
		memcpy(dst, geo.vertices.data(), bytes);
		geo.vertex_buffer->Unlock();
		geo.stale = false;
		return true;
	}

	// Height of the triangle's plane at (x, z), or false when (x, z) is outside it.
	// `p` is nine floats: three vertices, xyz each.
	static bool triangle_height(const float* p, const float x, const float z, float& out_y)
	{
		const float x0 = p[0], y0 = p[1], z0 = p[2];
		const float x1 = p[3], y1 = p[4], z1 = p[5];
		const float x2 = p[6], y2 = p[7], z2 = p[8];

		const float det = (z1 - z2) * (x0 - x2) + (x2 - x1) * (z0 - z2);
		if (fabsf(det) < 1e-6f) {
			return false;    // degenerate in plan view -- a wall, which is never a surface
		}

		const float a = ((z1 - z2) * (x - x2) + (x2 - x1) * (z - z2)) / det;
		const float b = ((z2 - z0) * (x - x2) + (x0 - x2) * (z - z2)) / det;
		const float c = 1.0f - a - b;
		if (a < 0.0f || b < 0.0f || c < 0.0f) {
			return false;
		}

		out_y = a * y0 + b * y1 + c * y2;
		return true;
	}

	bool ignition_inject::surface_at(const float x, const float z, const float ceiling,
	                                 float& out_y) const
	{
		bool found = false;
		float best = -FLT_MAX;

		for (const auto& inst : m_queue)
		{
			if (inst.dynamic || inst.loose || !inst.geometry) {
				continue;    // a car cannot be the road another car rests on
			}

			// Unrotated instances carry a pure translation, so the mesh bounds move with it and
			// this rejects almost everything before a single triangle is touched.
			const auto& geo = *inst.geometry;
			if (geo.positions.empty()
				|| x < geo.bbox_min[0] + inst.world._41 || x > geo.bbox_max[0] + inst.world._41
				|| z < geo.bbox_min[2] + inst.world._43 || z > geo.bbox_max[2] + inst.world._43) {
				continue;
			}

			const float lx = x - inst.world._41;
			const float lz = z - inst.world._43;
			for (uint32_t t = 0; t < geo.triangle_count; ++t)
			{
				float y = 0.0f;
				if (!triangle_height(&geo.positions[t * 9], lx, lz, y)) {
					continue;
				}
				y += inst.world._42;
				if (y <= ceiling && y > best) {
					best = y;
					found = true;
				}
			}
		}

		out_y = best;
		return found;
	}

	void ignition_inject::limit_body_lean()
	{
		const float limit = settings::value(settings::body_lean_limit) * 3.14159265f / 180.0f;
		if (limit <= 0.0f) {
			return;
		}

		const auto same_place = [](const D3DMATRIX& a, const D3DMATRIX& b) {
			return a._41 == b._41 && a._42 == b._42 && a._43 == b._43;
		};
		const auto same_rotation = [](const D3DMATRIX& a, const D3DMATRIX& b) {
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 3; ++c) {
					if (a.m[r][c] != b.m[r][c]) {
						return false;
					}
				}
			}
			return true;
		};

		// The game writes the same integers into a car's body and all four wheels, so the parts
		// of one car are at exactly the same position, and the wheels' rotations are identical.
		std::vector<uint32_t> movers;
		for (uint32_t i = 0; i < m_queue.size(); ++i) {
			if (m_queue[i].dynamic && !m_queue[i].loose) {
				movers.push_back(i);
			}
		}

		std::vector<bool> done(movers.size(), false);
		std::vector<uint32_t> car;
		for (size_t a = 0; a < movers.size(); ++a)
		{
			if (done[a]) {
				continue;
			}

			car.clear();
			for (size_t b = a; b < movers.size(); ++b) {
				if (!done[b] && same_place(m_queue[movers[a]].world, m_queue[movers[b]].world)) {
					done[b] = true;
					car.push_back(movers[b]);
				}
			}

			const D3DMATRIX* wheels = nullptr;
			for (const uint32_t i : car) {
				const auto& w = m_queue[i].world;
				if (std::count_if(car.begin(), car.end(), [&](const uint32_t j) { return same_rotation(w, m_queue[j].world); }) >= 4) {
					wheels = &w;
					break;
				}
			}
			if (!wheels) {
				continue;
			}

			const D3DMATRIX base = *wheels;
			for (const uint32_t i : car)
			{
				auto& w = m_queue[i].world;
				if (same_rotation(w, base)) {
					continue;
				}

				// The lean alone, in the car's own frame: vertex * lean * base == vertex * w.
				float lean[3][3];
				for (int r = 0; r < 3; ++r) {
					for (int c = 0; c < 3; ++c) {
						lean[r][c] = w.m[r][0] * base.m[c][0] + w.m[r][1] * base.m[c][1] + w.m[r][2] * base.m[c][2];
					}
				}

				// As an axis and an angle. The length of the axis below is twice the sine.
				float axis[3] = { lean[1][2] - lean[2][1], lean[2][0] - lean[0][2], lean[0][1] - lean[1][0] };
				const float twice_sine = sqrtf(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
				const float angle = atan2f(twice_sine, lean[0][0] + lean[1][1] + lean[2][2] - 1.0f);

				// Small leans pass almost unchanged, large ones ease towards the limit. With no
				// usable axis the body is level with the wheels or upside down to them: level it.
				const float eased = twice_sine > 1e-6f ? limit * tanhf(angle / limit) : 0.0f;
				const float s = sinf(eased), c1 = 1.0f - cosf(eased);
				for (float& v : axis) {
					v = twice_sine > 1e-6f ? v / twice_sine : 0.0f;
				}
				const auto [x, y, z] = axis;
				const float turned[3][3] = {
					{ 1.0f - c1 * (y * y + z * z), c1 * x * y + s * z, c1 * x * z - s * y },
					{ c1 * x * y - s * z, 1.0f - c1 * (x * x + z * z), c1 * y * z + s * x },
					{ c1 * x * z + s * y, c1 * y * z - s * x, 1.0f - c1 * (x * x + y * y) },
				};
				for (int r = 0; r < 3; ++r) {
					for (int c = 0; c < 3; ++c) {
						w.m[r][c] = turned[r][0] * base.m[0][c] + turned[r][1] * base.m[1][c] + turned[r][2] * base.m[2][c];
					}
				}
			}
		}
	}

	void ignition_inject::apply_ground_lift()
	{
		if (!settings::on(settings::ground_lift)) {
			return;
		}

		std::vector<uint32_t> movers;
		for (uint32_t i = 0; i < m_queue.size(); ++i) {
			if (m_queue[i].dynamic) {
				movers.push_back(i);
			}
		}
		if (movers.empty()) {
			return;
		}

		std::vector<bool> grouped(movers.size(), false);
		std::vector<uint32_t> group;
		for (size_t a = 0; a < movers.size(); ++a)
		{
			if (grouped[a]) {
				continue;
			}

			group.clear();
			group.push_back(movers[a]);
			grouped[a] = true;

			const auto& anchor = m_queue[movers[a]].world;
			for (size_t b = a + 1; b < movers.size(); ++b)
			{
				if (grouped[b]) {
					continue;
				}
				const auto& w = m_queue[movers[b]].world;
				const float dx = w._41 - anchor._41;
				const float dy = w._42 - anchor._42;
				const float dz = w._43 - anchor._43;
				if (dx * dx + dy * dy + dz * dz <= CAR_PART_RADIUS * CAR_PART_RADIUS) {
					grouped[b] = true;
					group.push_back(movers[b]);
				}
			}

			lift_group(group);
		}
	}

	void ignition_inject::lift_group(const std::vector<uint32_t>& group)
	{
		float lift = 0.0f;

		for (const uint32_t index : group)
		{
			const auto& inst = m_queue[index];
			if (!inst.geometry || inst.geometry->positions.empty()) {
				continue;
			}

			const auto& geo = *inst.geometry;
			const auto& w = inst.world;

			m_contact_points.clear();
			m_contact_points.reserve(geo.vertex_count * 3);
			for (uint32_t v = 0; v < geo.vertex_count; ++v)
			{
				const float* p = &geo.positions[v * 3];
				m_contact_points.push_back(p[0] * w._11 + p[1] * w._21 + p[2] * w._31 + w._41);
				m_contact_points.push_back(p[0] * w._12 + p[1] * w._22 + p[2] * w._32 + w._42);
				m_contact_points.push_back(p[0] * w._13 + p[1] * w._23 + p[2] * w._33 + w._43);
			}

			// The lowest few vertices of this part are its contact points. Selecting by index
			// order would sample whatever the face stream happened to list first.
			const uint32_t count = geo.vertex_count;
			const uint32_t samples = std::min(CONTACT_SAMPLES, count);
			std::vector<uint32_t> order(count);
			for (uint32_t v = 0; v < count; ++v) {
				order[v] = v;
			}
			std::partial_sort(order.begin(), order.begin() + samples, order.end(),
				[this](const uint32_t l, const uint32_t r) {
					return m_contact_points[l * 3 + 1] < m_contact_points[r * 3 + 1];
				});

			for (uint32_t s = 0; s < samples; ++s)
			{
				const float* p = &m_contact_points[order[s] * 3];
				float surface = 0.0f;
				if (surface_at(p[0], p[2], w._42 + LIFT_LIMIT, surface)) {
					lift = std::max(lift, surface - p[1]);
				}
			}
		}

		if (lift <= 0.0f) {
			return;    // already clear of the road: leave the game's transform alone
		}

		lift = std::min(lift, LIFT_LIMIT);
		for (const uint32_t index : group) {
			m_queue[index].world._42 += lift;
		}

		++m_lifted_groups;
		m_last_lift = lift;
	}

	// Ignition animates by editing meshes in place -- measured live in a Canada race, 57 of the
	// 4619 textured faces on screen move their UVs in whole 64x64 tile steps (0x4000) and flip
	// texSel between texture pages, while g_texTable and the colour table stay byte-identical.
	// Car meshes deform the same way through their vertex array. So a cache keyed only on the
	// mesh pointer freezes every animated surface on whatever frame it was first seen.
	//
	// The signature covers exactly what extract_geometry consumes, and is taken once per mesh per
	// scene: walking the streams is a few hundred kilobytes of reads, far cheaper than re-running
	// extraction, so only the handful of meshes that actually changed pay for a rebuild.
	void ignition_inject::log_animation_state(const game::ign_mesh* mesh) const
	{
		// One line per distinct selector rather than one for the whole mesh. A mesh spans several
		// texture pages, and the first textured face is usually a static one -- logging only that
		// reported a single frozen state for water that was in fact cycling seven tiles across
		// two pages. The animations that cross a page boundary are exactly the interesting ones.
		int32_t seen[8]{};
		uint32_t seen_count = 0;

		const auto* cur = static_cast<const uint8_t*>(game::mesh_faces(mesh));
		for (int32_t i = 0; i < mesh->face_count; ++i)
		{
			const uint32_t op = static_cast<uint32_t>(*reinterpret_cast<const int32_t*>(cur)) & 0xFFu;
			if (op >= std::size(game::FACE_STRIDE)) {
				break;
			}
			const uint8_t stride = game::FACE_STRIDE[op];
			if (stride == 0) {
				break;
			}

			if (game::face_is_textured_tri(op))
			{
				const auto* f = reinterpret_cast<const game::ign_face_tri*>(cur);

				bool known = false;
				for (uint32_t s = 0; s < seen_count; ++s) {
					known = known || seen[s] == f->tex_sel;
				}

				if (!known && seen_count < std::size(seen))
				{
					seen[seen_count++] = f->tex_sel;

					// The page a selector resolves against belongs to the object, not the mesh,
					// and one mesh is instanced by objects on different pages, so the table
					// lookup stays at submit time and this reports the selector as authored.
					shared::common::log("IgnAnim", std::format(
						"scene={} mesh=0x{:08X} op=0x{:02X} texSel=0x{:08X} page={} uv0=({},{}) "
						"tile=r{}c{}", m_scenes_submitted, reinterpret_cast<uintptr_t>(mesh), op,
						static_cast<uint32_t>(f->tex_sel), f->tex_sel >> 16, f->u0, f->v0,
						f->v0 / 0x4000, f->u0 / 0x4000),
						shared::common::LOG_TYPE::LOG_TYPE_DEFAULT, true);
				}
			}

			cur += stride;
		}
	}

	ignition_inject::mesh_geometry* ignition_inject::geometry_for(game::ign_mesh* mesh, const bool mover)
	{
		if (const auto it = m_geometry.find(mesh); it != m_geometry.end())
		{
			auto& geo = it->second;
			geo.last_used_scene = m_scenes_submitted;

			if (geo.last_checked_scene != m_scenes_submitted)
			{
				geo.last_checked_scene = m_scenes_submitted;
				if (const uint64_t sig = mesh_signature(mesh); sig != geo.signature)
				{
					++m_geometry_rebuilds;
					mesh_geometry before{};
					before.signature = geo.signature;
					before.shape = geo.shape;
					before.parts = geo.parts;
					before.vertices = geo.vertices;
					if (!fill_geometry(mesh, mover, geo)) {
						return nullptr;
					}
					learn_motion(mesh, geo, before);
					if (settings::on(settings::log_animation)) {
						log_animation_state(mesh);
					}
					// Only once the rebuild succeeded, so a failed one is retried rather than
					// leaving the entry marked current with stale contents.
					geo.signature = sig;
				}
			}

			return &geo;
		}

		mesh_geometry geo{};
		geo.signature = mesh_signature(mesh);
		geo.last_used_scene = m_scenes_submitted;
		geo.last_checked_scene = m_scenes_submitted;
		if (!fill_geometry(mesh, mover, geo)) {
			return nullptr;
		}

		return &(m_geometry[mesh] = std::move(geo));
	}

	// Sprites are gathered per object per frame rather than cached with the mesh: their records
	// animate, and the quad they become is camera-facing, so nothing about them survives a frame.
	void ignition_inject::collect_sprites(const game::ign_object* obj, const D3DMATRIX& world)
	{
		const auto mesh = obj->mesh;
		if (game::aerial::is(mesh)) {
			return;    // its ball is part of the geometry
		}
		const auto verts = game::mesh_vertices(mesh);
		const int32_t n_verts = mesh->vertex_count;

		// The emitter takes the texture from the first page of the object's group and never from
		// a per-face selector (0x004509AA), which a zero selector reproduces exactly.
		game::tex_resolve why{};
		const int32_t tex_id = game::resolve_texture_id(0, obj->tex_page, why);

		const int32_t cone_lamp = game::effects::cone_lamp(mesh);

		const auto* cur = static_cast<const uint8_t*>(game::mesh_faces(mesh));
		for (int32_t i = 0; i < mesh->face_count; ++i)
		{
			const uint32_t op = static_cast<uint32_t>(*reinterpret_cast<const int32_t*>(cur)) & 0xFFu;
			if (op >= std::size(game::FACE_STRIDE)) {
				break;
			}

			const uint8_t stride = game::FACE_STRIDE[op];
			if (stride == 0) {
				break;
			}

			if (game::face_is_sprite(op))
			{
				const auto f = reinterpret_cast<const game::ign_face_sprite*>(cur);
				if (f->vertex >= 0 && f->vertex < n_verts
					&& (f->scale_x > 0 || f->scale_y > 0))
				{
					const auto& s = verts[f->vertex];
					const float ox = static_cast<float>(s.x);
					const float oy = static_cast<float>(-s.y);
					const float oz = static_cast<float>(s.z);

					sprite_instance sp{};
					sp.x = ox * world._11 + oy * world._21 + oz * world._31 + world._41;
					sp.y = ox * world._12 + oy * world._22 + oz * world._32 + world._42;
					sp.z = ox * world._13 + oy * world._23 + oz * world._33 + world._43;
					sp.scale_x = f->scale_x;
					sp.scale_y = f->scale_y;
					sp.u0 = static_cast<float>(f->u0) / 65536.0f;
					sp.v0 = static_cast<float>(f->v0) / 65536.0f;
					sp.u1 = static_cast<float>(f->u1) / 65536.0f;
					sp.v1 = static_cast<float>(f->v1) / 65536.0f;
					sp.tex_id = tex_id;
					sp.material = game::sprite_material_for(op, static_cast<uint8_t>(f->opacity & 0xFF));
					if (cone_lamp >= 0)
					{
						// The three pictures of the blinking lamp are discs of three sizes on one sheet: medium and large side by
						// side, small below.
						constexpr float SMALL = 0.45f, MEDIUM = 0.77f, LARGE = 0.97f;
						sp.cone_lamp = cone_lamp;
						sp.glow = std::min(sp.v0, sp.v1) > 0.2f ? SMALL : std::min(sp.u0, sp.u1) > 0.2f ? LARGE : MEDIUM;
						sp.tex_id = CONE_LAMP_TEXTURE;
						sp.material = { game::face_blend::additive,
							comp::weather::chosen_time() == comp::weather::daytime::night ? CONE_LAMP_NIGHT : CONE_LAMP_DAY, false };
					}
					m_sprites.push_back(sp);
				}
			}

			cur += stride;
		}
	}

	D3DMATRIX ignition_inject::build_world(const game::ign_object* obj)
	{
		D3DMATRIX m{};

		float r[3][3];
		smooth_motion::pose at{ { static_cast<double>(obj->pos_x), static_cast<double>(obj->pos_y), static_cast<double>(obj->pos_z) },
			{ static_cast<double>(obj->rot_x), static_cast<double>(obj->rot_y), static_cast<double>(obj->rot_z) } };
		smooth_motion::pose_of(obj, at);
		object_rotation(at.rotation[0], at.rotation[1], at.rotation[2], r);

		// Row-vector convention: world = vertex * M.
		m._11 = r[0][0]; m._12 = r[1][0]; m._13 = r[2][0]; m._14 = 0.0f;
		m._21 = r[0][1]; m._22 = r[1][1]; m._23 = r[2][1]; m._24 = 0.0f;
		m._31 = r[0][2]; m._32 = r[1][2]; m._33 = r[2][2]; m._34 = 0.0f;
		m._41 = static_cast<float>(at.position[0]);
		m._42 = static_cast<float>(at.position[1]);
		m._43 = static_cast<float>(at.position[2]);
		m._44 = 1.0f;

		return m;
	}

	void ignition_inject::build_view(const game::ign_scene& scene, D3DMATRIX& out)
	{
		float r[3][3];
		camera_rotation(scene.pitch_deg, scene.yaw_deg, scene.roll_deg, r);

		// The game scales rows 0 and 1 by NEGATIVE focal lengths (0x0044D640: `(float)-focalX`
		// and `(float)-focalY`), and its screen Y grows downward. Folding both facts in:
		//     sx_px = center_x - focal_x*zoom * (v.R0)/(v.R2)   -> R0 points LEFT
		//     sy_px = center_y - focal_y      * (v.R1)/(v.R2)   -> R1 points UP
		// so the game's basis is (left, up, forward) while D3D view space is
		// (right, up, forward). Negating row 0 converts between them; without it the world is
		// mirrored, which is also why Remix decomposed the camera as left-handed.
		r[0][0] = -r[0][0];
		r[0][1] = -r[0][1];
		r[0][2] = -r[0][2];

		// The eye sits near_clamp BEHIND the camera position the scene reports.
		//
		// The game's perspective divisor is not the view depth. 0x0044D640 scales row 2 by 2^18
		// and then takes `w = (v.row2 >> 16) + g_nearClamp` with `g_nearClamp = near_clamp << 2`,
		// so w = 4 * (view_z + near_clamp) -- an unconditional depth bias, separate from the
		// clamp on the next line that only guards against a division by zero.
		//
		// Adding a constant to the divisor is exactly what moving the eye back along its own
		// forward axis does: view_z gains near_clamp while view_x and view_y are untouched,
		// because the basis is orthonormal. Folding it in here keeps the projection an ordinary
		// pinhole perspective, which is what Remix expects to decompose, and puts the eye where
		// the game's own screen mapping implies it is.
		//
		// Measured against the game's transformed-vertex pool for a car on a slope: 7.4 pixels
		// of error without this, 0.13 with it. The error is a scale about the screen centre of
		// (view_z + near_clamp)/view_z, so it grows the closer an object is -- which is why the
		// car showed it and distant scenery did not.
		const float eye_back = static_cast<float>(scene.near_clamp > 0 ? scene.near_clamp : 0);
		const float cam[3] = {
			static_cast<float>(scene.cam_x) - eye_back * r[2][0],
			static_cast<float>(scene.cam_y) - eye_back * r[2][1],
			static_cast<float>(scene.cam_z) - eye_back * r[2][2],
		};

		// viewPos = R * (worldPos - cam); in row-vector form that is the transpose of R.
		out._11 = r[0][0]; out._12 = r[1][0]; out._13 = r[2][0]; out._14 = 0.0f;
		out._21 = r[0][1]; out._22 = r[1][1]; out._23 = r[2][1]; out._24 = 0.0f;
		out._31 = r[0][2]; out._32 = r[1][2]; out._33 = r[2][2]; out._34 = 0.0f;
		out._41 = -(cam[0] * r[0][0] + cam[1] * r[0][1] + cam[2] * r[0][2]);
		out._42 = -(cam[0] * r[1][0] + cam[1] * r[1][1] + cam[2] * r[1][2]);
		out._43 = -(cam[0] * r[2][0] + cam[1] * r[2][1] + cam[2] * r[2][2]);
		out._44 = 1.0f;
	}

	bool ignition_inject::build_projection(IDirect3DDevice9* dev, D3DMATRIX& out) const
	{
		if (m_scene.focal_x <= 0 || m_scene.focal_y <= 0 || m_scene.center_x <= 0) {
			return false;
		}

		// Ignition's screen mapping, worked through from 0x0044D640:
		//   row0/row1 are scaled by focal * 16384/64 == focal * 256, then row0 by zoom
		//   row2 is scaled by 262144, and w = (v.row2 >> 16) + near, so w ~= 4 * view_z
		//   sx_fixed = center_x*256 + ((v.row0 - ofsX) / w) * 4
		// The 4 in the output cancels the 4 in w, and the 256 cancels the 24.8 shift:
		//   sx_px = center_x + (view_x / view_z) * focal_x * zoom
		// so the pixel focal length is focal_x * zoom, with no factor of 4.
		//
		// Note 0x0044D020 folds that 4 into rows 0/1 instead and divides without it, so both
		// paths agree; taking the scale from the wrong one makes the frustum 4x too narrow.
		const float scale = settings::value(settings::fov_scale);
		const double zoom = (m_scene.zoom != 0.0) ? fabs(m_scene.zoom) : 1.0;
		const float fx = static_cast<float>(m_scene.focal_x * zoom) * scale;
		const float fy = static_cast<float>(m_scene.focal_y) * scale;

		if (fx <= 0.0f || fy <= 0.0f) {
			return false;
		}

		float target_w = 0.0f, target_h = 0.0f;
		if (!screen_fit::target_size(dev, target_w, target_h)) {
			return false;
		}

		// Same mapping as the 2D, so the HUD and the world agree on where a game pixel is. The
		// game never culls sideways -- its left/right test at 0x0044C43C rejects an object only
		// when it is off both edges at once -- so a wider view has scenery in it.
		namespace screen = game::screen;
		const auto map = screen_fit::enabled() ? screen::fit(target_w, target_h)
			: screen::map{ target_w / screen::WIDTH, target_h / screen::HEIGHT, 0.0f, 0.0f };
		const auto terms = screen::project(map, target_w, target_h, fx, fy,
			static_cast<float>(m_scene.center_x + m_list_offset[0]),
			static_cast<float>(m_scene.center_y + m_list_offset[1]));

		// near_clamp is the game's own near limit in view-z units; using it instead of 1.0
		// keeps the depth range tight enough to be useful.
		const float near_z = static_cast<float>(m_scene.near_clamp > 0 ? m_scene.near_clamp : 1);
		const float far_z = 200000.0f;

		memset(&out, 0, sizeof(out));
		out._11 = terms.m11;
		out._22 = terms.m22;
		out._31 = terms.m31;
		out._32 = terms.m32;
		out._33 = far_z / (far_z - near_z);
		out._34 = 1.0f;
		out._43 = -near_z * far_z / (far_z - near_z);

		return true;
	}

	// Smooths the whole track in one go, once when it is loaded: it takes some 30 ms. It has to happen before its first
	// piece is drawn: Remix takes the normals of a shape once, and looks again only when its positions change. What the
	// game adds during the race, smoke and dust for the most part, touches nothing and is smoothed on its own.
	void ignition_inject::smooth_level()
	{
		std::vector<game::normals::field::placed> pieces;
		size_t with_props = 0, props = 0;
		game::for_each_placed_object([&](const game::ign_object* o)
		{
			const auto* mesh = o->mesh;
			if (mesh && game::object_is_unrotated(o) && !game::aerial::is(mesh) && !game::weather::is_drops(mesh)
				&& mesh->vertex_count > 0 && mesh->vertex_count <= MAX_SANE_VERTICES
				&& mesh->face_count > 0 && mesh->face_count <= MAX_SANE_FACES) {
				pieces.push_back({ mesh, { o->pos_x, o->pos_y, o->pos_z }, game::object_is_ground(o) });
				if (const auto* p = track_props().find(mesh)) {
					++with_props;
					props += p->places.size();
				}
			}
		});

		m_level_normals.build(pieces, s_smooth_cos_threshold);
		shared::common::log("Ignition", std::format("smoothed normals of {} track meshes, filled gaps with {} triangles",
			pieces.size(), m_level_normals.patches()),
			shared::common::LOG_TYPE::LOG_TYPE_DEFAULT, true);
		shared::common::log("Ignition", std::format("{} track meshes have prop replacements, {} props in total", with_props, props),
			shared::common::LOG_TYPE::LOG_TYPE_DEFAULT, true);
	}

	// The mod's list of things on the tracks that it replaces.
	const game::props::file& ignition_inject::track_props()
	{
		static const auto list = [] {
			game::props::file f;
			std::error_code error;
			const auto mods = std::filesystem::path(shared::globals::root_path) / "rtx-remix" / "mods";
			for (std::filesystem::directory_iterator i(mods, error), end; !error && i != end; i.increment(error))
			{
				if (f.open(i->path() / "props.bin")) {
					shared::common::log("Ignition", std::format("loaded {} prop types for {} track meshes", f.assets(), f.size()),
						shared::common::LOG_TYPE::LOG_TYPE_GREEN, true);
					break;
				}
			}
			return f;
		}();
		static const game::props::file none;
		return settings::on(settings::replace_props) ? list : none;
	}

	// Whether a mod has a version of this asset with its lamps off.
	bool ignition_inject::has_unlit(const uint32_t asset)
	{
		static const auto found = [] {
			const uint32_t white = 0xFFFFFFFFu;
			const auto texture = game::remix_hash::texture(&white, sizeof(white));
			std::vector<bool> out;
			for (uint32_t i = 0; i < track_props().assets(); ++i) {
				const auto corners = game::props::stand_in(i + game::props::UNLIT);
				out.push_back(names_in_mods().contains(texture ^ game::remix_hash::geometry(corners.data(), corners.size(), sizeof(corners[0]))));
			}
			shared::common::log("Ignition", std::format("{} of {} prop types have lights that are off during the day", std::ranges::count(out, true), out.size()),
				shared::common::LOG_TYPE::LOG_TYPE_DEFAULT, true);
			return out;
		}();
		return asset < found.size() && found[asset];
	}

	void ignition_inject::queue_props(IDirect3DDevice9* dev, const mesh_geometry& piece, const D3DMATRIX& world, const bool night)
	{
		const auto* from = piece.props_from;
		for (const auto& p : piece.props->places)
		{
			const uint32_t asset = !night && has_unlit(p.asset) ? p.asset + game::props::UNLIT : p.asset;
			auto& geo = m_stand_ins[asset];
			if (!geo.vertex_buffer)
			{
				const auto corners = game::props::stand_in(asset);
				std::vector<ffp_vertex> v;
				for (const auto& c : corners) {
					v.push_back({ c[0], c[1], c[2], 0.0f, 1.0f, 0.0f, 0.0f, 0.0f });
				}
				const auto bytes = static_cast<UINT>(v.size() * sizeof(ffp_vertex));
				void* dst = nullptr;
				if (FAILED(dev->CreateVertexBuffer(bytes, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &geo.vertex_buffer, nullptr))
					|| FAILED(geo.vertex_buffer->Lock(0, bytes, &dst, 0)))
				{
					++m_vb_create_failed;
					if (geo.vertex_buffer) {
						geo.vertex_buffer->Release();
						geo.vertex_buffer = nullptr;
					}
					continue;
				}
				memcpy(dst, v.data(), bytes);
				geo.vertex_buffer->Unlock();
				geo.vertex_count = static_cast<uint32_t>(v.size());
				geo.triangle_count = geo.vertex_count / 3;
				geo.two_sided = true;
				geo.parts = { { 0, 0x00FFFFFFu, false, { game::face_blend::opaque, 0xFF, false }, NO_TILE, 0, geo.triangle_count } };
			}
			D3DMATRIX in = p.at, at{};
			for (int c = 0; c < 3; ++c) {
				in.m[3][c] += from[c];
			}
			for (int r = 0; r < 4; ++r) {
				for (int c = 0; c < 4; ++c) {
					at.m[r][c] = in.m[r][0] * world.m[0][c] + in.m[r][1] * world.m[1][c] + in.m[r][2] * world.m[2][c] + in.m[r][3] * world.m[3][c];
				}
			}
			if (water::is_bed(p.asset))
			{
				// it hangs on many pieces, whose corners do not all lie on whole numbers
				for (int c = 0; c < 3; ++c) {
					at.m[3][c] = roundf(at.m[3][c]);
				}
				if (!water::place(at)) {
					continue;
				}
			}
			else {
				water::float_on(p.asset, at);
			}
			m_queue.push_back({ &geo, at, 0, false, true });
		}
	}

	// Whether replacements for the cars are installed: their package brings outlines.bin.
	bool ignition_inject::cars_replaced()
	{
		static const bool found = [] {
			std::error_code error;
			const auto mods = std::filesystem::path(shared::globals::root_path) / "rtx-remix" / "mods";
			for (std::filesystem::directory_iterator i(mods, error), end; !error && i != end; i.increment(error)) {
				if (std::error_code none; std::filesystem::exists(i->path() / "outlines.bin", none)) {
					return true;
				}
			}
			return false;
		}();
		return found;
	}

	void ignition_inject::capture_scene()
	{
		++m_captures;

		// Only the first viewport of a frame is forwarded: split-screen and the mirror-style
		// sub-views would otherwise hand Remix a second camera for the same frame.
		//
		// This must return before touching the queue. Clearing first would let a later
		// viewport in the same frame discard the geometry the first one captured, and since
		// the queue is not refilled until the next frame that frame submits nothing at all --
		// which showed up as scenery blinking out whenever a second view was on screen.
		const auto scene = game::get_scene();
		const auto objects = game::get_object_list();
		if (!scene || !objects || scene->object_count <= 0) {
			++m_captures_no_scene;
			return;
		}

		const auto dev = shared::globals::d3d_device;
		if (!dev) {
			++m_captures_no_device;
			return;
		}

		if (m_menu_shown) {
			capture_menu_car(dev, *scene, objects);
			return;
		}

		const bool first_of_frame = (m_viewport_index++ == 0);

		if (first_of_frame)
		{
			m_scene = *scene;
			m_list_offset[0] = game::get_list_offset()[0];
			m_list_offset[1] = game::get_list_offset()[1];
			m_scene_valid = true;
			m_queue.clear();
			m_sprites.clear();
			m_beacon = {};
			m_rain.clear();
			m_rain_amount = 0.0f;
			m_queued_objects.clear();
		}
		else
		{
			// Ignition draws the world in more than one pass per frame, each carrying a
			// different slice of the object list -- counts swing between roughly 130 and 350
			// while the camera barely moves. Dropping the later passes made near and far
			// scenery alternate on and off, which is why the single-pass pause menu always
			// looked complete. Passes that share the camera are merged instead.
			//
			// A genuinely different camera means a separate view (split screen, mirrors), and
			// those must still be dropped: Remix takes one camera per frame.
			const double dx = scene->cam_x - m_scene.cam_x;
			const double dy = scene->cam_y - m_scene.cam_y;
			const double dz = scene->cam_z - m_scene.cam_z;

			const bool same_camera = !m_scene_valid ? false :
				(dx * dx + dy * dy + dz * dz) < 1.0
				&& scene->pitch_deg == m_scene.pitch_deg
				&& scene->yaw_deg == m_scene.yaw_deg
				&& scene->roll_deg == m_scene.roll_deg;

			if (!same_camera) {
				++m_captures_skipped_viewport;
				return;
			}

			++m_captures_merged_pass;
		}

		if (m_level != s_level) {
			begin_level();
		}
		static uint32_t changes = settings::changes();
		static bool props = settings::on(settings::replace_props);
		if (std::exchange(changes, settings::changes()) != settings::changes()
			&& std::exchange(props, settings::on(settings::replace_props)) != props) {
			for (auto& [mesh, geo] : m_geometry) {
				geo.signature = 0;           // fills it again
			}
		}

		if (s_smooth_normals && std::exchange(m_smoothed_level, m_level) != m_level) {
			smooth_level();
		}

		for (int32_t i = 0; i < scene->object_count; ++i) {
			take_object(dev, objects[i]);
		}

		// The game leaves out what its camera does not see, and what is far away. Mirrors, shadows and light need it as well.
		if (first_of_frame && s_is_race && settings::on(settings::whole_track))
		{
			game::for_each_placed_object([&](const game::ign_object* o) {
				if (game::object_is_active(o)) {
					take_object(dev, o);
				}
			});
		}
	}

	// A new track, or the menu's: nothing learned about the last one is true of it.
	void ignition_inject::begin_level()
	{
		m_level = s_level;
		m_level_normals.clear();
		forget_batches();
		if (load_smoothing_settings())
		{
			m_menu_normals.clear();
			for (auto& [mesh, geo] : m_geometry) {
				geo.signature = 0;
			}
		}
	}

	void ignition_inject::take_object(IDirect3DDevice9* dev, const game::ign_object* obj)
	{
		{
			if (!obj || !obj->mesh) {
				++m_obj_no_mesh;
				return;
			}

			// The passes overlap heavily: BuildObjectList (0x0044BE30) branches on
			// `DAT_00622E84 == 0` and takes everything in the streamed neighbourhood, so a
			// filtered pass is always a subset of the unfiltered one. Measured live while
			// driving, 275 of ~300 objects appear in both, and merging them naively queued each
			// one twice. Two coincident copies of a surface is pathological for a path tracer,
			// and doubles the compositing of the translucent opcodes (0x13 at 50%, 0x18 at 31%).
			if (!m_queued_objects.insert(obj).second) {
				++m_obj_duplicate_pass;
				return;
			}

			game::wheels::steering steering;
			const auto mesh = const_cast<game::ign_mesh*>(game::wheels::straight(obj->mesh, cars_replaced(), steering));
			if (mesh->vertex_count <= 0 || mesh->vertex_count > MAX_SANE_VERTICES
				|| mesh->face_count <= 0 || mesh->face_count > MAX_SANE_FACES) {
				++m_obj_insane_counts;
				return;
			}
			const bool drops = game::weather::is_drops(mesh);
			if (!drops && game::object_is_marker(obj)) {
				return;
			}

			D3DMATRIX world = build_world(obj);
			collect_sprites(obj, world);
			find_beacon(obj, world);
			if (drops)
			{
				if (game::weather::of_level() == game::weather::kind::rain)
				{
					// The game adds streaks one by one until it has all of them.
					m_rain_amount = std::max(m_rain_amount, static_cast<float>(mesh->face_count) / (game::weather::own_rain::STREAKS * 2));
					if (settings::on(settings::original_rain)) {
						collect_rain(mesh, world);
					}
				}
				return;
			}

			const auto geo = geometry_for(mesh, game::id_is_mover(obj->type));
			if (!geo || (!geo->triangle_count && !geo->props)) {
				++m_obj_extract_failed;
			}
			if (geo && geo->props) {
				queue_props(dev, *geo, world, comp::weather::chosen_time() == comp::weather::daytime::night);
			}

			if (geo && geo->triangle_count) {
				m_queue.push_back({ geo, world, obj->tex_page, !game::object_is_unrotated(obj) });
				m_queue.back().steering = steering;
				m_queue.back().car = game::headlights::car_of(obj);
				m_queue.back().bolt = game::weather::is_bolt(mesh);
				if (may_merge(obj)) {
					m_queue.back().piece = obj;
					geo->track = true;
				}
			}
		}
	}

	bool ignition_inject::show_menu_scene()
	{
		const auto dev = shared::globals::d3d_device;
		if (!dev || !menu_scene::available([this](const int32_t id, const uint8_t* pixels, const uint8_t* rgb)
			{
				auto& page = m_texture_pages[id];
				page.pixels.assign(pixels, pixels + game::TEXTURE_PIXELS);
				for (int i = 0; i < 256; ++i) {
					page.palette[i] = (i ? 0xFF000000u : 0u) | (rgb[i * 3] << 16) | (rgb[i * 3 + 1] << 8) | rgb[i * 3 + 2];
				}
			}))
		{
			return false;
		}

		m_queue.clear();
		m_sprites.clear();
		m_beacon = {};
		m_rain.clear();
		m_rain_amount = 0.0f;
		m_queued_objects.clear();
		menu_scene::build(m_menu);

		m_scene = {};
		m_scene.cam_x = m_menu.eye[0];
		m_scene.cam_y = m_menu.eye[1];
		m_scene.cam_z = m_menu.eye[2];
		m_scene.zoom = 1.0;
		m_scene.object_count = static_cast<int32_t>(m_menu.instances.size());
		m_scene.focal_x = game::menu_race::FOCAL_X;
		m_scene.focal_y = game::menu_race::FOCAL_Y;
		m_scene.center_x = game::menu_race::CENTER_X;
		m_scene.center_y = game::menu_race::CENTER_Y;
		m_scene.near_clamp = MENU_NEAR;
		m_list_offset[0] = m_list_offset[1] = 0;

		if (s_smooth_normals && !m_menu_normals.size())
		{
			std::vector<game::normals::field::placed> pieces;
			for (const auto& i : m_menu.instances) {
				if (i.type == menu_scene::kind::track) {
					pieces.push_back({ i.mesh, { lroundf(i.world._41), lroundf(i.world._42), lroundf(i.world._43) }, i.ground });
				}
			}
			m_menu_normals.build(pieces, s_smooth_cos_threshold);
		}

		for (const auto& i : m_menu.instances)
		{
			const auto geo = geometry_for(i.mesh, i.type == menu_scene::kind::loose);
			if (geo && geo->props) {
				queue_props(dev, *geo, i.world, false);       // it is always day there
			}
			if (geo && geo->triangle_count) {
				m_queue.push_back({ geo, i.world, 0, i.type == menu_scene::kind::car,
				                    i.type == menu_scene::kind::loose, i.tex_base });
			}
		}

		for (const auto& s : m_menu.sprites)
		{
			sprite_instance sp{};
			sp.x = s.pos[0]; sp.y = s.pos[1]; sp.z = s.pos[2];
			sp.u0 = s.u0; sp.v0 = s.v0; sp.u1 = s.u1; sp.v1 = s.v1;
			sp.tex_id = s.tex_id;
			sp.material = game::sprite_material_for(static_cast<uint32_t>(s.opcode), s.opacity);
			sp.half_w = s.half_w;
			sp.half_h = s.half_h;
			m_sprites.push_back(sp);
		}

		m_menu_shown = true;
		m_scene_valid = true;
		++m_menu_frames;
		return true;
	}

	// The car selection shows each car on a round button of the 2D layer. This finds the button around a
	// pixel: its face, which is shaded a little, and the black and white rim around that.
	bool ignition_inject::find_menu_button(const game::frame_buffer_lock& lock, const int32_t px, const int32_t py, menu_button& out)
	{
		constexpr int32_t W = static_cast<int32_t>(game::screen::WIDTH), H = static_cast<int32_t>(game::screen::HEIGHT);
		constexpr int32_t REACH = 48;            // the largest is 40 pixels from its middle to its edge
		constexpr uint32_t SMALLEST = 300;       // pixels; less is lettering
		constexpr int32_t WIDEST_RIM = 6;
		if (px < 0 || py < 0 || px >= W || py >= H) {
			return false;
		}

		const auto at = [&](const int32_t x, const int32_t y) { return lock.pixels[y * lock.pitch + x]; };
		const uint16_t seed = at(px, py);
		if (seed == game::FRAME_BUFFER_EMPTY) {
			return false;
		}
		const auto alike = [seed](const uint16_t c) {
			return c != game::FRAME_BUFFER_EMPTY && abs((c >> 11) - (seed >> 11)) <= 6
				&& abs(((c >> 5) & 63) - ((seed >> 5) & 63)) <= 12 && abs((c & 31) - (seed & 31)) <= 6;
		};

		static std::vector<std::pair<int16_t, int16_t>> face;
		static std::vector<uint8_t> seen;
		face.clear();
		seen.assign(static_cast<size_t>(W) * H, 0);
		face.push_back({ static_cast<int16_t>(px), static_cast<int16_t>(py) });
		seen[py * W + px] = 1;
		int32_t x0 = px, x1 = px, y0 = py, y1 = py;
		uint32_t red = 0, green = 0, blue = 0;
		for (size_t i = 0; i < face.size(); ++i)
		{
			const auto [x, y] = face[i];
			const uint16_t c = at(x, y);
			red += c >> 11; green += (c >> 5) & 63; blue += c & 31;
			x0 = std::min<int32_t>(x0, x); x1 = std::max<int32_t>(x1, x);
			y0 = std::min<int32_t>(y0, y); y1 = std::max<int32_t>(y1, y);
			for (const auto& [dx, dy] : { std::pair{ 1, 0 }, std::pair{ -1, 0 }, std::pair{ 0, 1 }, std::pair{ 0, -1 } })
			{
				const int32_t nx = x + dx, ny = y + dy;
				if (nx < 0 || ny < 0 || nx >= W || ny >= H || abs(nx - px) > REACH || abs(ny - py) > REACH
					|| seen[ny * W + nx] || !alike(at(nx, ny))) {
					continue;
				}
				seen[ny * W + nx] = 1;
				face.push_back({ static_cast<int16_t>(nx), static_cast<int16_t>(ny) });
			}
		}
		const auto count = static_cast<uint32_t>(face.size());
		if (count < SMALLEST) {
			return false;
		}
		out.colour = ((red * 255 / 31 / count) << 16) | ((green * 255 / 63 / count) << 8) | (blue * 255 / 31 / count);

		// How far the rim goes on past the face, where it is thinnest.
		const auto rim = [&](int32_t x, int32_t y, const int32_t dx, const int32_t dy)
		{
			int32_t n = 0;
			for (x += dx, y += dy; n < WIDEST_RIM && x >= 0 && y >= 0 && x < W && y < H
				&& at(x, y) != game::FRAME_BUFFER_EMPTY; x += dx, y += dy) {
				++n;
			}
			return n;
		};
		const int32_t mx = (x0 + x1) / 2, my = (y0 + y1) / 2;
		out.x = (x0 + x1 + 1) * 0.5f;
		out.y = (y0 + y1 + 1) * 0.5f;
		out.half_w = (x1 - x0 + 1) * 0.5f + std::min(rim(x0, my, -1, 0), rim(x1, my, 1, 0));
		out.half_h = (y1 - y0 + 1) * 0.5f + std::min(rim(mx, y0, 0, -1), rim(mx, y1, 0, 1));
		return true;
	}

	// The outside of what the scene shows for a mesh of the game's: the replacement's if there is one.
	const ignition_inject::car_outline& ignition_inject::outline_for(IDirect3DDevice9* dev, const game::ign_mesh* mesh)
	{
		static game::outline_file file;
		static bool opened = false;
		if (!std::exchange(opened, true))
		{
			std::error_code error;
			const auto mods = std::filesystem::path(shared::globals::root_path) / "rtx-remix" / "mods";
			for (std::filesystem::directory_iterator i(mods, error), end; !error && i != end; i.increment(error))
			{
				if (file.open(i->path() / "outlines.bin"))
				{
					shared::common::log("Ignition", std::format("loaded menu outlines for {} replacement cars", file.size()),
						shared::common::LOG_TYPE::LOG_TYPE_GREEN, true);
					break;
				}
			}
		}

		const uint64_t key = game::outline_key(game::mesh_vertices(mesh), static_cast<size_t>(mesh->vertex_count));
		const auto [it, is_new] = m_outlines.try_emplace(key);
		auto& out = it->second;
		game::outline data;
		if (!is_new || !file.load(key, data)) {
			return out;
		}

		const auto vertex_bytes = static_cast<UINT>(data.vertices.size() * sizeof(float));
		const auto index_bytes = static_cast<UINT>(data.indices.size() * sizeof(uint32_t));
		void* to = nullptr;
		if (SUCCEEDED(dev->CreateVertexBuffer(vertex_bytes, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &out.shape.vertices, nullptr))
			&& SUCCEEDED(dev->CreateIndexBuffer(index_bytes, D3DUSAGE_WRITEONLY, D3DFMT_INDEX32, D3DPOOL_MANAGED, &out.shape.indices, nullptr))
			&& SUCCEEDED(out.shape.vertices->Lock(0, 0, &to, 0)))
		{
			memcpy(to, data.vertices.data(), vertex_bytes);
			out.shape.vertices->Unlock();
			if (SUCCEEDED(out.shape.indices->Lock(0, 0, &to, 0)))
			{
				memcpy(to, data.indices.data(), index_bytes);
				out.shape.indices->Unlock();
				out.shape.stride = 3 * sizeof(float);
				out.shape.vertex_count = static_cast<UINT>(data.vertices.size() / 3);
				out.shape.triangle_count = static_cast<UINT>(data.indices.size() / 3);
				out.points = std::move(data.points);
			}
		}
		return out;
	}

	// Opens the 2D layer, which reaches the screen after everything traced, where a car goes over it.
	//
	// The opening is a little larger than the car, in the game's coarse pixels. What was there is handed
	// over to be drawn again around the car's exact outline once the frame is traced.
	void ignition_inject::open_layer(IDirect3DDevice9* dev, const game::frame_buffer_lock& lock, const mesh_geometry& geo,
	                                 const car_outline& outline, const D3DMATRIX& to_view, const float focal_x, const float focal_y,
	                                 const float center_x, const float center_y)
	{
		constexpr int32_t W = static_cast<int32_t>(game::screen::WIDTH), H = static_cast<int32_t>(game::screen::HEIGHT);
		constexpr int32_t N = game::silhouette::SIZE;
		static_assert(N == overlay::button::SIZE);
		constexpr int32_t AROUND = 2;

		struct pixel { float x, y; bool in_front; };
		const auto project = [&](const float* position)
		{
			const D3DXVECTOR3 p(position);
			D3DXVECTOR3 v;
			D3DXVec3TransformCoord(&v, &p, reinterpret_cast<const D3DXMATRIX*>(&to_view));
			return pixel{ center_x + v.x / v.z * focal_x, center_y - v.y / v.z * focal_y, v.z > 1.0f };
		};
		constexpr float ORIGIN[3]{};
		const auto middle = project(ORIGIN);
		if (!middle.in_front) {
			return;
		}

		static game::silhouette area;
		area.begin(static_cast<int32_t>(middle.x) - N / 2, static_cast<int32_t>(middle.y) - N / 2);
		for (uint32_t t = 0; t < geo.triangle_count; ++t)
		{
			const auto a = project(&geo.positions[t * 9]), b = project(&geo.positions[t * 9 + 3]), c = project(&geo.positions[t * 9 + 6]);
			if (a.in_front && b.in_front && c.in_front) {
				area.add({ a.x, b.x, c.x }, { a.y, b.y, c.y });
			}
		}
		for (size_t i = 0; i + 2 < outline.points.size(); i += 3) {
			if (const auto p = project(&outline.points[i]); p.in_front) {
				area.add(p.x, p.y);
			}
		}
		static std::vector<uint8_t> open;
		area.finish(AROUND, open);

		const bool drawn = overlay::can_draw_button(dev);
		overlay::button out{ area.left(), area.top(), {}, outline.shape, {} };
		out.face.assign(static_cast<size_t>(N) * N, 0);
		const auto is_open = [&](const int32_t col, const int32_t row) {
			return col >= 0 && row >= 0 && col < N && row < N && open[static_cast<size_t>(row) * N + col];
		};
		for (int32_t row = 0; row < N; ++row) {
			for (int32_t col = 0; col < N; ++col)
			{
				const int32_t x = area.left() + col, y = area.top() + row;
				if (x < 0 || y < 0 || x >= W || y >= H) {
					continue;
				}
				auto& at = lock.pixels[static_cast<ptrdiff_t>(y) * lock.pitch + x];
				const uint32_t c = at, r = c >> 11, g = (c >> 5) & 63, b = c & 31;
				if (c == game::FRAME_BUFFER_EMPTY) {
					continue;
				}

				// The pixels next to the opening are drawn again too, in case the layer is filtered on its way.
				bool ours = false;
				for (int32_t dy = -1; dy <= 1; ++dy) {
					for (int32_t dx = -1; dx <= 1; ++dx) {
						ours = ours || is_open(col + dx, row + dy);
					}
				}
				if (ours) {
					out.face[static_cast<size_t>(row) * N + col] = 0xFF000000u | (((r << 3) | (r >> 2)) << 16)
						| (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
				}
				if (is_open(col, row)) {
					at = game::FRAME_BUFFER_EMPTY;
				}
			}
		}
		if (!drawn) {
			return;
		}

		if (!out.car.triangle_count) {
			out.car = { geo.vertex_buffer, nullptr, sizeof(ffp_vertex), geo.triangle_count * 3, geo.triangle_count };
		}
		D3DXMATRIX window(D3DMATRIX{});         // its own constructor leaves it unset
		window._11 = 2.0f * focal_x / N;
		window._22 = 2.0f * focal_y / N;
		window._31 = 2.0f * (center_x - static_cast<float>(area.left())) / N - 1.0f;
		window._32 = 1.0f - 2.0f * (center_y - static_cast<float>(area.top())) / N;
		window._33 = 0.5f;
		window._34 = 1.0f;
		out.to_window = *reinterpret_cast<const D3DXMATRIX*>(&to_view) * window;
		overlay::add_button(std::move(out));
	}

	// A flat disc in the game's own mesh format, facing the viewer.
	game::ign_mesh* ignition_inject::menu_disc()
	{
		static std::vector<int32_t> words;
		if (words.empty())
		{
			constexpr int32_t N = 64;
			words = { N + 1, N, 0, 0, 0 };
			for (int32_t i = 0; i < N; ++i) {
				const double a = 6.283185307179586 * i / N;
				words.insert(words.end(), { static_cast<int32_t>(lround(DISC_RADIUS * cos(a))),
				                            static_cast<int32_t>(lround(DISC_RADIUS * sin(a))), 0 });
			}
			for (int32_t i = 0; i < N; ++i) {
				words.insert(words.end(), { 0x0F, 0, 1 + i, 1 + (i + 1) % N, 1 });
			}
			words.push_back(0);
		}
		return reinterpret_cast<game::ign_mesh*>(words.data());
	}

	void ignition_inject::capture_menu_car(IDirect3DDevice9* dev, const game::ign_scene& scene,
	                                       game::ign_object** objects)
	{
		D3DMATRIX from{};
		build_view(scene, from);

		const auto offset = game::get_list_offset();
		const double zoom = (scene.zoom != 0.0) ? fabs(scene.zoom) : 1.0;
		const float focal_x = static_cast<float>(scene.focal_x * zoom);
		const float focal_y = static_cast<float>(scene.focal_y);
		if (focal_x <= 0.0f || focal_y <= 0.0f) {
			return;
		}

		D3DMATRIX back{};    // the scene camera's view, inverted
		if (!D3DXMatrixInverse(reinterpret_cast<D3DXMATRIX*>(&back), nullptr, reinterpret_cast<const D3DXMATRIX*>(&m_menu.view))) {
			return;
		}

		for (int32_t i = 0; i < scene.object_count; ++i)
		{
			const auto obj = objects[i];
			if (!obj || !obj->mesh || obj->mesh->vertex_count <= 0 || obj->mesh->vertex_count > MAX_SANE_VERTICES
				|| obj->mesh->face_count <= 0 || obj->mesh->face_count > MAX_SANE_FACES) {
				continue;
			}
			const auto geo = geometry_for(obj->mesh);
			if (!geo || !geo->triangle_count || !upload(dev, *geo)) {
				continue;
			}

			// Where the car's own camera has it, and the direction in which the scene's camera looks at
			// that same pixel.
			const D3DMATRIX world = build_world(obj);
			const D3DXVECTOR3 at(world._41, world._42, world._43);
			D3DXVECTOR3 seen;
			D3DXVec3TransformCoord(&seen, &at, reinterpret_cast<const D3DXMATRIX*>(&from));
			if (seen.z <= 1.0f) {
				continue;
			}
			const float px = scene.center_x + offset[0] + seen.x / seen.z * focal_x;
			const float py = scene.center_y + offset[1] - seen.y / seen.z * focal_y;
			D3DXVECTOR3 dir((px - game::menu_race::CENTER_X) / game::menu_race::FOCAL_X,
				-(py - game::menu_race::CENTER_Y) / game::menu_race::FOCAL_Y, 1.0f);

			// Turned along with the line of sight, so the same side of it faces the viewer.
			D3DXVECTOR3 a, b, axis;
			D3DXVec3Normalize(&a, &seen);
			D3DXVec3Normalize(&b, &dir);
			D3DXVec3Cross(&axis, &a, &b);
			D3DXMATRIX turn, move, scaled;
			const float sine = D3DXVec3Length(&axis);
			if (sine > 1e-5f) D3DXMatrixRotationAxis(&turn, &axis, atan2f(sine, D3DXVec3Dot(&a, &b)));
			else D3DXMatrixIdentity(&turn);

			// The game shows these cars against nothing, so nothing of the scene may come between: they
			// are shrunk into the space right in front of the camera.
			const float scale = MENU_CAR_DEPTH * focal_x / (seen.z * game::menu_race::FOCAL_X);
			const D3DXVECTOR3 to = dir * MENU_CAR_DEPTH;
			D3DXMatrixTranslation(&move, -seen.x, -seen.y, -seen.z);
			D3DXMatrixScaling(&scaled, scale, scale, scale);

			D3DXMATRIX m = *reinterpret_cast<const D3DXMATRIX*>(&world) * *reinterpret_cast<const D3DXMATRIX*>(&from)
				* move * turn * scaled;
			m._41 += to.x; m._42 += to.y; m._43 += to.z;
			m = m * *reinterpret_cast<const D3DXMATRIX*>(&back);

			m_queue.push_back({ geo, m, obj->tex_page, false, true });

			// The button the car stands on stays 2D. Behind the car, a disc in its colour is what shows
			// through the windows; nothing else of it is seen.
			const game::frame_buffer_lock lock;
			if (!lock.pixels) {
				continue;
			}
			menu_button button{};
			if (find_menu_button(lock, static_cast<int32_t>(px), static_cast<int32_t>(py), button))
			{
				const auto disc = geometry_for(menu_disc());
				const float depth = MENU_CAR_DEPTH + MENU_DISC_BEHIND;
				D3DXMATRIX d;
				D3DXMatrixScaling(&d, button.half_w / game::menu_race::FOCAL_X * depth / DISC_RADIUS,
					button.half_h / game::menu_race::FOCAL_Y * depth / DISC_RADIUS, 1.0f);
				d._41 = (button.x - game::menu_race::CENTER_X) / game::menu_race::FOCAL_X * depth;
				d._42 = -(button.y - game::menu_race::CENTER_Y) / game::menu_race::FOCAL_Y * depth;
				d._43 = depth;
				d = d * *reinterpret_cast<const D3DXMATRIX*>(&back);
				if (disc) {
					m_queue.push_back({ disc, d, 0, false, true, 0, static_cast<int32_t>(button.colour) });
				}
			}

			open_layer(dev, lock, *geo, outline_for(dev, obj->mesh), m * *reinterpret_cast<const D3DXMATRIX*>(&m_menu.view),
				game::menu_race::FOCAL_X, game::menu_race::FOCAL_Y, game::menu_race::CENTER_X, game::menu_race::CENTER_Y);
		}
	}

	// Submit where Carmageddon 2 does: at the end of the game's own scene walk.
	//
	// This is the point before nGlide has begun its frame, so the back buffer is still the
	// bound render target and no offscreen surface is in the way. nGlide only opens its single
	// BeginScene/EndScene pair later, when it flushes buffered Glide triangles -- which is why
	// submitting inside that window meant drawing into its private surface, where Remix never
	// looks. The one thing missing here is an open scene, so we open our own.
	void ignition_inject::on_present()
	{
		++m_presents;
		weather_select::update();

		// Without a scene its lights have to go as well.
		static uint64_t submits = 0;
		if (std::exchange(submits, static_cast<uint64_t>(m_submits)) == m_submits) {
			lights::finish();
		}

		// The game's logic runs at a fixed 36 Hz (0x004116A0 divides elapsed milliseconds by
		// 27.7778), but rendering is called once per main-loop iteration and nothing gates it.
		// Measuring presents against captures tells us whether the observed 36 fps is the game
		// or something outside it.
		{
			const auto now = GetTickCount64();
			if (m_rate_window_start == 0) {
				m_rate_window_start = now;
			}
			else if (now - m_rate_window_start >= 2000)
			{
				if (const auto report = game::frame_times::take_report(); !report.empty()) {
					shared::common::log("IgnRate", report, shared::common::LOG_TYPE::LOG_TYPE_DEFAULT, true);
				}
				m_rate_window_start = now;
			}
		}

		set_render_rate();

		// Present is the real frame boundary, so viewport counting restarts here.
		m_viewport_index = 0;
		s_game_draws_this_frame = 0;

		if ((m_presents % 300) == 0)
		{
			const auto& c = s_census;
			shared::common::log("IgnAPI", std::format(
				"per-{}-frames: DrawPrim={} DrawIdx={} DrawPrimUP={} DrawIdxUP={} | "
				"StretchRect={} UpdateSurface={} ColorFill={} SetRT={} (nonzeroIdx={}) | "
				"BeginScene={} submits={} queued={}",
				300, c.draw_prim, c.draw_indexed, c.draw_prim_up, c.draw_indexed_up,
				c.stretch_rect, c.update_surface, c.color_fill, c.set_render_target,
				c.set_rt_nonzero, c.begin_scene, m_submits, m_queue.size()),
				shared::common::LOG_TYPE::LOG_TYPE_DEFAULT, true);

			s_census = api_census{};
		}
	}

	void ignition_inject::on_begin_scene_submit()
	{
		++m_end_scenes;
		++s_census.begin_scene;

		if ((m_end_scenes % 300) == 0)
		{
			if (!s_list_callers.empty())
			{
				std::string callers;
				for (const auto& [ret, count] : s_list_callers) {
					callers += std::format("{}0x{:08X}x{}", callers.empty() ? "" : " ", ret, count);
				}
				shared::common::log("IgnLists", std::format("non-world RunDisplayList callers: {}", callers),
					shared::common::LOG_TYPE::LOG_TYPE_DEFAULT, true);
			}

			shared::common::log("Ignition", std::format(
				"captures={} (noScene={} noDevice={} skippedViewport={}) endScenes={} submits={} "
				"lastDraws={} lastVerts={} lastSprites={} meshes={} tex(built={} tiles={} pages={} miss={} oob={} unset={} missIds={}) "
				"rebuilds={} fail(vb={} tex={} noMesh={} insane={} extract={}) merged={} dupObjs={} "
				"lifted={} lastLift={:.1f} lists(world={} dropped={} other={}) lastDrawErr=0x{:08X}",
				m_captures, m_captures_no_scene, m_captures_no_device, m_captures_skipped_viewport,
				m_end_scenes, m_submits, m_last_draws, m_last_vertices, m_last_sprites, m_geometry.size(),
				m_textures_built, m_tiles_built, m_texture_pages.size(), m_texture_misses,
				m_tex_index_oob, m_tex_entry_unset, m_missing_ids.size(), m_geometry_rebuilds,
				m_vb_create_failed, m_tex_create_failed, m_obj_no_mesh, m_obj_insane_counts,
				m_obj_extract_failed, m_captures_merged_pass, m_obj_duplicate_pass,
				m_lifted_groups, m_last_lift,
				s_world_lists_seen, s_world_lists_dropped, s_other_lists_seen,
				static_cast<uint32_t>(m_last_draw_error)),
				shared::common::LOG_TYPE::LOG_TYPE_DEFAULT, true);
		}

		if (m_scene_valid && (!m_queue.empty() || !m_sprites.empty()))
		{
			if (const auto dev = shared::globals::d3d_device; dev) {
				submit(dev);
			}
		}

		m_scene_valid = false;
		m_menu_shown = false;
		m_queue.clear();
		m_sprites.clear();
		m_beacon = {};
		m_rain.clear();
		m_rain_amount = 0.0f;

		// Viewport counting is NOT reset here. Present is the frame boundary; resetting
		// mid-frame lets a second RenderScene in the same frame pass as viewport 0 and replace
		// the captured scene with a different camera, so the submitted view alternates between
		// frames and motion vectors never settle.
	}

	void ignition_inject::ensure_white_texture(IDirect3DDevice9* dev)
	{
		if (m_white_texture) {
			return;
		}

		if (FAILED(dev->CreateTexture(1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED,
			&m_white_texture, nullptr))) {
			return;
		}

		D3DLOCKED_RECT rect{};
		if (SUCCEEDED(m_white_texture->LockRect(0, &rect, nullptr, 0))) {
			*static_cast<uint32_t*>(rect.pBits) = 0xFFFFFFFFu;
			m_white_texture->UnlockRect(0);
		}
	}

	void ignition_inject::evict_stale_geometry()
	{
		for (auto it = m_geometry.begin(); it != m_geometry.end(); )
		{
			if (m_scenes_submitted - it->second.last_used_scene > GEOMETRY_EVICT_AFTER_SCENES)
			{
				if (it->second.vertex_buffer) it->second.vertex_buffer->Release();
				it = m_geometry.erase(it);
			}
			else {
				++it;
			}
		}
	}

	// Reproduces the Glide state the face's rasterizer would have set.
	//
	// Remix derives its own translucency from exactly these render states
	// (rtx_instance_manager.cpp: SRC_ALPHA/ONE_MINUS_SRC_ALPHA becomes BlendType::kAlpha,
	// SRC_ALPHA/ONE becomes kAlphaEmissive), and replays the texture-stage alpha ops and
	// D3DRS_TEXTUREFACTOR in its own shader, so the opacity reaches the path tracer intact.
	void ignition_inject::apply_material(IDirect3DDevice9* dev, const game::face_material& mat,
	                                     const uint32_t colour)
	{
		// Palette index 0 is written with alpha 0. Chroma-keyed faces discard it; the rest keep
		// drawing it black, exactly as the game does.
		dev->SetRenderState(D3DRS_ALPHATESTENABLE, mat.chroma_keyed ? TRUE : FALSE);
		dev->SetRenderState(D3DRS_TEXTUREFACTOR,
			(static_cast<DWORD>(mat.opacity) << 24) | (colour & 0x00FFFFFFu));

		const bool blended = mat.blend != game::face_blend::opaque;
		dev->SetRenderState(D3DRS_ALPHABLENDENABLE, blended ? TRUE : FALSE);
		dev->SetRenderState(D3DRS_SRCBLEND, blended ? D3DBLEND_SRCALPHA : D3DBLEND_ONE);
		dev->SetRenderState(D3DRS_DESTBLEND,
			mat.blend == game::face_blend::additive ? D3DBLEND_ONE :
			mat.blend == game::face_blend::alpha    ? D3DBLEND_INVSRCALPHA : D3DBLEND_ZERO);

		// Ignition sorts back-to-front and owns no depth buffer, so translucent faces never wrote
		// depth. Keeping that is what stops a cloud from occluding what is behind it.
		dev->SetRenderState(D3DRS_ZWRITEENABLE, blended ? FALSE : TRUE);
	}

	// Expands the gathered sprites into camera-facing quads.
	//
	// The game sizes a sprite in screen space, across two steps. Emitter 0x00450860 scales the
	// record's value by the depth (`scale * 4.0 / w`), and rasterizer 0x00452DF0 then multiplies
	// that by half the UV span, shifting both down by 8 first:
	//
	//     half_fixed = (halfUV >> 8) * ((scale * 4 / w) >> 8)
	//
	// Undoing it against the projection we hand Remix -- half_px = W * focal / view_z, screen
	// units being 24.8 fixed, and w = 4 * view_z -- leaves
	//
	//     W = halfUV_fraction * scale / (256 * focal)
	//
	// with the depth term cancelling as it must for a world-space size. Dropping the UV term is
	// what made the first version eight times too large for a 64x64 frame on a 256x256 page.
	void ignition_inject::submit_sprites(IDirect3DDevice9* dev, const D3DMATRIX& view)
	{
		const double zoom = (m_scene.zoom != 0.0) ? fabs(m_scene.zoom) : 1.0;
		const float focal_x = static_cast<float>(m_scene.focal_x * zoom);
		const float focal_y = static_cast<float>(m_scene.focal_y);
		if (focal_x <= 0.0f || focal_y <= 0.0f) {
			return;
		}

		// Columns of the view rotation are the world-space axes of the camera basis.
		const float right[3] = { view._11, view._21, view._31 };
		const float up[3]    = { view._12, view._22, view._32 };
		const float fwd[3]   = { view._13, view._23, view._33 };

		std::stable_sort(m_sprites.begin(), m_sprites.end(),
			[](const sprite_instance& a, const sprite_instance& b) {
				return std::tuple{ a.material.blend, a.material.opacity, a.tex_id }
				     < std::tuple{ b.material.blend, b.material.opacity, b.tex_id };
			});

		m_sprite_vertices.clear();
		m_sprite_vertices.reserve(m_sprites.size() * 6);

		struct sprite_run { uint32_t first_vertex, vertex_count; int32_t tex_id; game::face_material material; };
		std::vector<sprite_run> runs;

		for (const auto& sp : m_sprites)
		{
			// The emitter drops the sprite when the anchor's w is at or below 200, and w is four
			// times the view depth.
			const float view_z = sp.x * fwd[0] + sp.y * fwd[1] + sp.z * fwd[2] + view._43;
			if (view_z <= 50.0f) {
				continue;
			}

			const float half_u = fabsf(sp.u1 - sp.u0) * 0.5f;
			const float half_v = fabsf(sp.v1 - sp.v0) * 0.5f;
			float hw = sp.half_w > 0.0f ? sp.half_w : half_u * static_cast<float>(sp.scale_x) / (256.0f * focal_x);
			float hh = sp.half_h > 0.0f ? sp.half_h : half_v * static_cast<float>(sp.scale_y) / (256.0f * focal_y);

			const bool lamp = sp.cone_lamp >= 0;
			if (lamp)
			{
				constexpr float HALO = 1.5f;         // the glow goes on beyond the disc
				hw *= sp.glow * HALO;
				hh *= sp.glow * HALO;
			}

			ffp_vertex corner[4]{};
			const float sx[4] = { -hw,  hw,  hw, -hw };
			const float sy[4] = {  hh,  hh, -hh, -hh };
			const float cu[4] = { lamp ? 0.0f : sp.u0, lamp ? 1.0f : sp.u1, lamp ? 1.0f : sp.u1, lamp ? 0.0f : sp.u0 };
			const float cv[4] = { lamp ? 0.0f : sp.v0, lamp ? 0.0f : sp.v0, lamp ? 1.0f : sp.v1, lamp ? 1.0f : sp.v1 };

			for (int k = 0; k < 4; ++k)
			{
				corner[k].x = sp.x + right[0] * sx[k] + up[0] * sy[k];
				corner[k].y = sp.y + right[1] * sx[k] + up[1] * sy[k];
				corner[k].z = sp.z + right[2] * sx[k] + up[2] * sy[k];
				corner[k].nx = -fwd[0];
				corner[k].ny = -fwd[1];
				corner[k].nz = -fwd[2];
				corner[k].u = cu[k];
				corner[k].v = cv[k];
			}

			if (runs.empty() || runs.back().tex_id != sp.tex_id
				|| runs.back().material.blend != sp.material.blend
				|| runs.back().material.opacity != sp.material.opacity)
			{
				runs.push_back({ static_cast<uint32_t>(m_sprite_vertices.size()), 0,
				                 sp.tex_id, sp.material });
			}

			for (const int k : { 0, 1, 2, 0, 2, 3 }) {
				m_sprite_vertices.push_back(corner[k]);
			}
			runs.back().vertex_count += 6;
		}

		if (m_sprite_vertices.empty()) {
			return;
		}

		const auto bytes = static_cast<UINT>(m_sprite_vertices.size() * sizeof(ffp_vertex));

		if (m_sprite_buffer && m_sprite_buffer_verts < m_sprite_vertices.size()) {
			m_sprite_buffer->Release();
			m_sprite_buffer = nullptr;
		}

		if (!m_sprite_buffer)
		{
			m_sprite_buffer_verts = static_cast<uint32_t>(m_sprite_vertices.size()) * 2;
			if (FAILED(dev->CreateVertexBuffer(m_sprite_buffer_verts * sizeof(ffp_vertex),
				D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &m_sprite_buffer, nullptr)))
			{
				++m_vb_create_failed;
				m_sprite_buffer = nullptr;
				return;
			}
		}

		void* dst = nullptr;
		if (FAILED(m_sprite_buffer->Lock(0, bytes, &dst, 0))) {
			return;
		}
		memcpy(dst, m_sprite_vertices.data(), bytes);
		m_sprite_buffer->Unlock();

		D3DMATRIX identity{};
		identity._11 = identity._22 = identity._33 = identity._44 = 1.0f;
		dev->SetTransform(D3DTS_WORLD, &identity);
		dev->SetStreamSource(0, m_sprite_buffer, 0, sizeof(ffp_vertex));

		for (const auto& run : runs)
		{
			// Sprites keep the whole page: their UV rect is per record rather than per tile, and
			// their corners are rebuilt every frame anyway, so Remix always re-uploads them.
			dev->SetTexture(0, run.tex_id == CONE_LAMP_TEXTURE ? cone_lamp_texture(dev) : texture_for(dev, run.tex_id, NO_TILE));
			apply_material(dev, run.material, 0x00FFFFFFu);
			dev->DrawPrimitive(D3DPT_TRIANGLELIST, run.first_vertex, run.vertex_count / 3);
		}

		m_last_sprites = static_cast<uint32_t>(m_sprite_vertices.size() / 6);

		// The size derivation is the one part of the sprite path that cannot be checked against
		// the disassembly alone, so report it once with the numbers that went into it.
		if (!m_logged_first_sprites)
		{
			m_logged_first_sprites = true;
			const auto& sp = m_sprites.front();
			shared::common::log("IgnSprite", std::format(
				"first sprite submit: quads={} runs={} focal=({:.0f},{:.0f}) "
				"scale=({},{}) halfUV=({:.4f},{:.4f}) -> world half=({:.2f},{:.2f}) "
				"uv=({:.3f},{:.3f})-({:.3f},{:.3f}) tex={} opacity={} blend={}",
				m_last_sprites, runs.size(), focal_x, focal_y,
				sp.scale_x, sp.scale_y,
				fabsf(sp.u1 - sp.u0) * 0.5f, fabsf(sp.v1 - sp.v0) * 0.5f,
				fabsf(sp.u1 - sp.u0) * 0.5f * static_cast<float>(sp.scale_x) / (256.0f * focal_x),
				fabsf(sp.v1 - sp.v0) * 0.5f * static_cast<float>(sp.scale_y) / (256.0f * focal_y),
				sp.u0, sp.v0, sp.u1, sp.v1, sp.tex_id, sp.material.opacity,
				static_cast<int>(sp.material.blend)),
				shared::common::LOG_TYPE::LOG_TYPE_GREEN, true);
		}
	}

	void ignition_inject::add_own_rain()
	{
		namespace rain = game::weather::own_rain;
		const float amount = comp::weather::own_rain();
		m_rain_amount = std::max(m_rain_amount, amount);
		if (!settings::on(settings::original_rain)) {
			return;
		}
		const auto* mesh = rain::fill(amount);
		if (mesh->face_count <= 0) {
			return;
		}
		const double fallen = std::fmod(static_cast<double>(GetTickCount64()) / 1000.0 * rain::FALL, rain::HEIGHT);
		for (int i = 0; i < 9; ++i)
		{
			D3DMATRIX world{};
			world._11 = world._22 = world._33 = world._44 = 1.0f;
			world._41 = static_cast<float>((std::floor(m_scene.cam_x / rain::SQUARE) + i % 3 - 1) * rain::SQUARE);
			world._42 = static_cast<float>(m_scene.cam_y - rain::HEIGHT / 2 - fallen);
			world._43 = static_cast<float>((std::floor(m_scene.cam_z / rain::SQUARE) + i / 3 - 1) * rain::SQUARE);
			collect_rain(mesh, world);
		}
	}

	// The rain of the original game, for settings::original_rain.
	void ignition_inject::collect_rain(const game::ign_mesh* mesh, const D3DMATRIX& world)
	{
		game::weather::for_each_streak(mesh, [&](const auto& upper, const auto& lower) {
			m_rain.push_back({ { upper[0] + world._41, upper[1] + world._42, upper[2] + world._43 },
				{ lower[0] + world._41, lower[1] + world._42, lower[2] + world._43 } });
		});
	}

	void ignition_inject::submit_rain(IDirect3DDevice9* dev, const D3DMATRIX& view)
	{
		constexpr float WIDTH = 4.5f / 640.0f;                   // of the picture, as the game's lines come out
		constexpr float NEAREST = 30.0f, FARTHEST = 2500.0f;
		constexpr int TEXELS = 32;
		const double zoom = m_scene.zoom != 0.0 ? fabs(m_scene.zoom) : 1.0;
		const auto focal = static_cast<float>(m_scene.focal_x * zoom);
		if (m_rain.empty() || focal <= 0.0f) {
			return;
		}
		if (!m_rain_texture)
		{
			D3DLOCKED_RECT rect{};
			if (FAILED(dev->CreateTexture(4, TEXELS, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &m_rain_texture, nullptr))
				|| FAILED(m_rain_texture->LockRect(0, &rect, nullptr, 0))) {
				return;
			}
			for (int y = 0; y < TEXELS; ++y)
			{
				auto* row = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(rect.pBits) + y * rect.Pitch);
				const auto share = static_cast<uint32_t>(y * 255 / (TEXELS - 1));
				std::fill_n(row, 4, 0xFF0000FFu | (share << 16) | (share << 8));
			}
			m_rain_texture->UnlockRect(0);
		}

		const float half = WIDTH * 0.5f * 640.0f / focal;        // for each unit of distance
		m_rain_vertices.clear();
		for (const auto& s : m_rain)
		{
			// both ends as the camera sees them
			float seen[2][3];
			const float* ends[2] = { s.upper, s.lower };
			for (int e = 0; e < 2; ++e) {
				for (int k = 0; k < 3; ++k) {
					seen[e][k] = ends[e][0] * view.m[0][k] + ends[e][1] * view.m[1][k] + ends[e][2] * view.m[2][k] + view.m[3][k];
				}
			}
			if (seen[0][2] < NEAREST || seen[1][2] < NEAREST || seen[0][2] > FARTHEST) {
				continue;
			}
			float ax = seen[1][0] / seen[1][2] - seen[0][0] / seen[0][2], ay = seen[1][1] / seen[1][2] - seen[0][1] / seen[0][2];
			const float length = sqrtf(ax * ax + ay * ay);
			if (length < 1e-5f) {
				continue;
			}
			ax /= length; ay /= length;

			ffp_vertex corner[4]{};
			for (int c = 0; c < 4; ++c)
			{
				const int e = c / 2;
				const float side = (c == 1 || c == 2 ? 1.0f : -1.0f) * half * seen[e][2], x = -ay * side, y = ax * side;
				corner[c].x = ends[e][0] + view._11 * x + view._12 * y;
				corner[c].y = ends[e][1] + view._21 * x + view._22 * y;
				corner[c].z = ends[e][2] + view._31 * x + view._32 * y;
				corner[c].nx = -view._13; corner[c].ny = -view._23; corner[c].nz = -view._33;
				corner[c].u = side > 0.0f ? 1.0f : 0.0f;
				corner[c].v = e ? 1.0f - 0.5f / TEXELS : 0.5f / TEXELS;
			}
			for (const int c : { 0, 1, 2, 0, 2, 3 }) {
				m_rain_vertices.push_back(corner[c]);
			}
		}
		if (m_rain_vertices.empty()) {
			return;
		}
		D3DMATRIX world{};
		world._11 = world._22 = world._33 = world._44 = 1.0f;
		dev->SetTransform(D3DTS_WORLD, &world);
		dev->SetTexture(0, m_rain_texture);
		// It shines by itself in Remix, so in the dark it needs less.
		const uint8_t strength = comp::weather::chosen_time() == comp::weather::daytime::night ? 0x20 : 0x48;
		apply_material(dev, { game::face_blend::additive, strength, false }, 0x00FFFFFFu);
		dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(m_rain_vertices.size() / 3), m_rain_vertices.data(), sizeof(ffp_vertex));
	}

	// Two spot lights in front of every car.
	void ignition_inject::light_cars()
	{
		constexpr float RADIUS = 0.87f, REACH = 1300.0f, OUTER = 1.25f, INNER = 0.35f, DOWN = 0.06f;
		m_lamp_quads.clear();
		if (m_menu_shown || !comp::weather::dark() || !settings::on(settings::headlights)) {
			return;
		}

		for (const auto& inst : m_queue)
		{
			const auto* car = game::headlights::type_of(inst.car);
			if (!car) {
				continue;
			}
			const auto& w = inst.world;
			for (const float side : { -1.0f, 1.0f })
			{
				for (const auto* lamp : { &car->front, &car->rear })
				{
					const float x = lamp->x, y = lamp->y + (cars_replaced() ? car->up : 0.0f), z = lamp->z * side + car->middle;
					const D3DVECTOR centre{ x * w._11 + y * w._21 + z * w._31 + w._41, x * w._12 + y * w._22 + z * w._32 + w._42,
						x * w._13 + y * w._23 + z * w._33 + w._43 };
					const bool front = lamp == &car->front;
					m_lamp_quads.push_back({ centre, { w._11, w._12, w._13 }, { w._21, w._22, w._23 }, { w._31, w._32, w._33 },
						lamp->half_width, lamp->half_height, front });
					if (!front) {
						continue;
					}
					const lights::cone shape{ { w._11 - w._21 * DOWN, w._12 - w._22 * DOWN, w._13 - w._23 * DOWN }, OUTER, INNER };
					lights::add(lights::headlights + static_cast<uint32_t>(inst.car) * 2 + (side > 0.0f ? 1 : 0),
						{ centre.x + w._11 * 1.5f, centre.y + w._12 * 1.5f, centre.z + w._13 * 1.5f }, RADIUS, REACH, { 1.0f, 0.93f, 0.78f }, &shape);
				}
			}
		}
	}

	// A little light around the blinking lamps of the traffic cones.
	void ignition_inject::light_cone_lamps()
	{
		constexpr float RADIUS = 4.0f, REACH = 420.0f, ABOVE = 10.0f;
		if (m_menu_shown || !comp::weather::dark()) {
			return;
		}
		for (const auto& sp : m_sprites)
		{
			if (sp.cone_lamp >= 0) {
				lights::add(lights::cone_lamps + static_cast<uint32_t>(sp.cone_lamp), { sp.x, sp.y + ABOVE, sp.z }, RADIUS, REACH * sp.glow,
					{ 1.0f, 0.68f, 0.16f });
			}
		}
	}

	// The glow of a traffic cone's lamp: a bright middle, a soft edge and four points, as on the game's small picture of it.
	IDirect3DTexture9* ignition_inject::cone_lamp_texture(IDirect3DDevice9* dev)
	{
		if (m_cone_lamp_texture) {
			return m_cone_lamp_texture;
		}
		constexpr int SIZE = 256;
		D3DLOCKED_RECT rect{};
		if (FAILED(dev->CreateTexture(SIZE, SIZE, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &m_cone_lamp_texture, nullptr))
			|| FAILED(m_cone_lamp_texture->LockRect(0, &rect, nullptr, 0))) {
			return m_cone_lamp_texture;
		}
		for (int y = 0; y < SIZE; ++y)
		{
			auto* row = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(rect.pBits) + y * rect.Pitch);
			for (int x = 0; x < SIZE; ++x)
			{
				const float dx = fabsf((static_cast<float>(x) + 0.5f) / SIZE * 2.0f - 1.0f), dy = fabsf((static_cast<float>(y) + 0.5f) / SIZE * 2.0f - 1.0f);
				const float out = std::min(1.0f, sqrtf(dx * dx + dy * dy)), edge = 1.0f - out;
				const float t = std::clamp((0.46f - out) / 0.46f, 0.0f, 1.0f), middle = t * t * (3.0f - 2.0f * t);
				const float points = (expf(-dy * 34.0f) + expf(-dx * 34.0f)) * edge * edge * 0.6f;
				const float all = std::clamp(middle * 0.65f + edge * edge * 0.45f + points, 0.0f, 1.0f);
				const float pale = std::clamp(middle * 0.8f + points * 0.5f, 0.0f, 1.0f), level = sqrtf(all) * 255.0f;
				const auto part = [&](const float from, const float to) { return static_cast<uint32_t>(level * (from + (to - from) * pale)); };
				row[x] = D3DCOLOR_ARGB(static_cast<uint32_t>(level), part(1.0f, 1.0f), part(0.66f, 0.90f), part(0.10f, 0.55f));
			}
		}
		m_cone_lamp_texture->UnlockRect(0);
		return m_cone_lamp_texture;
	}

	// The lamps themselves: quads that add their colour, which Remix takes for something that glows.
	void ignition_inject::draw_lamps(IDirect3DDevice9* dev)
	{
		if (m_lamp_quads.empty()) {
			return;
		}
		if (!m_glow_texture)
		{
			constexpr int SIZE = 32;
			D3DLOCKED_RECT rect{};
			if (FAILED(dev->CreateTexture(SIZE, SIZE, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &m_glow_texture, nullptr))
				|| FAILED(m_glow_texture->LockRect(0, &rect, nullptr, 0))) {
				return;
			}
			for (int y = 0; y < SIZE; ++y)
			{
				auto* row = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(rect.pBits) + y * rect.Pitch);
				for (int x = 0; x < SIZE; ++x)
				{
					const float dx = (static_cast<float>(x) + 0.5f) / SIZE * 2.0f - 1.0f, dy = (static_cast<float>(y) + 0.5f) / SIZE * 2.0f - 1.0f;
					const float share = std::clamp((1.0f - sqrtf(dx * dx + dy * dy)) * 2.5f, 0.0f, 1.0f);
					row[x] = static_cast<uint32_t>(share * 255.0f) * 0x01010101u;
				}
			}
			m_glow_texture->UnlockRect(0);
		}

		D3DMATRIX world{};
		world._11 = world._22 = world._33 = world._44 = 1.0f;
		dev->SetTransform(D3DTS_WORLD, &world);
		dev->SetTexture(0, m_glow_texture);
		for (const bool front : { true, false })
		{
			std::vector<ffp_vertex> v;
			for (const auto& q : m_lamp_quads)
			{
				if (q.front != front) {
					continue;
				}
				const float out = front ? 1.0f : -1.0f;
				const auto corner = [&](const float s, const float t) {
					const float a = s * q.half_width, b = t * q.half_height;
					return ffp_vertex{ q.centre.x + q.side.x * a + q.up.x * b, q.centre.y + q.side.y * a + q.up.y * b, q.centre.z + q.side.z * a + q.up.z * b,
						q.ahead.x * out, q.ahead.y * out, q.ahead.z * out, s * 0.5f + 0.5f, 0.5f - t * 0.5f };
				};
				for (const auto& c : { corner(-1, 1), corner(1, 1), corner(1, -1), corner(-1, 1), corner(1, -1), corner(-1, -1) }) {
					v.push_back(c);
				}
			}
			apply_material(dev, { game::face_blend::additive, static_cast<uint8_t>(front ? 0xD0 : 0xFF), false }, front ? 0x00FFF0D0u : 0x00FF1808u);
			dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(v.size() / 3), v.data(), sizeof(ffp_vertex));
		}
	}

	// The lamp of the lighthouse on the Caribbean track is an object of its own. At night its beams turn.
	void ignition_inject::find_beacon(const game::ign_object* obj, const D3DMATRIX& world)
	{
		constexpr int32_t CARIBBEAN = 2, X = 30111, Y = -926, Z = 25116, NEAR_BY = 40;
		constexpr uint64_t TURN_MS = 12000;
		if (obj->mesh->vertex_count != 8 || abs(obj->pos_x - X) > NEAR_BY || abs(obj->pos_y - Y) > NEAR_BY || abs(obj->pos_z - Z) > NEAR_BY
			|| m_menu_shown || game::weather::level() != CARIBBEAN || comp::weather::chosen_time() != comp::weather::daytime::night) {
			return;
		}
		const float angle = static_cast<float>(GetTickCount64() % TURN_MS) / TURN_MS * 6.2831853f;
		m_beacon = { true, { world._41, world._42, world._43 }, { cosf(angle), 0.0f, sinf(angle) } };
	}

	// Two beams, one to each side.
	void ignition_inject::light_beacon()
	{
		constexpr float RADIUS = 20.0f, REACH = 7000.0f, GLASS = 95.0f, DOWN = 0.20f;      // it starts outside the glass of the lantern room
		if (!m_beacon.lit) {
			return;
		}
		const auto& b = m_beacon;
		for (const float side : { -1.0f, 1.0f })
		{
			const lights::cone shape{ { b.ahead.x * side, -DOWN, b.ahead.z * side }, 1.30f, 0.05f };
			lights::add(lights::beacon + (side > 0.0f ? 1 : 0), { b.at.x + b.ahead.x * side * GLASS, b.at.y, b.at.z + b.ahead.z * side * GLASS },
				RADIUS, REACH, { 1.0f, 0.86f, 0.6f }, &shape);
		}
	}

	// What the haze shows of the beams: strips that turn their wide side to the eye, and a glare when one points at it.
	void ignition_inject::draw_beacon(IDirect3DDevice9* dev, const D3DVECTOR& eye)
	{
		if (!m_beacon.lit) {
			return;
		}
		// Left half of the sheet: a beam from the lamp at the top to its end. Right half: a round glare.
		if (!m_beam_texture)
		{
			constexpr int SIZE = 64;
			D3DLOCKED_RECT rect{};
			if (FAILED(dev->CreateTexture(SIZE * 2, SIZE, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &m_beam_texture, nullptr))
				|| FAILED(m_beam_texture->LockRect(0, &rect, nullptr, 0))) {
				return;
			}
			for (int y = 0; y < SIZE; ++y)
			{
				auto* row = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(rect.pBits) + y * rect.Pitch);
				const float down = (static_cast<float>(y) + 0.5f) / SIZE;
				for (int x = 0; x < SIZE; ++x)
				{
					const float off = (static_cast<float>(x) + 0.5f) / SIZE * 2.0f - 1.0f, across = 1.0f - off * off, along = 1.0f - down;
					const float out = std::max(0.0f, 1.0f - sqrtf(off * off + (down * 2.0f - 1.0f) * (down * 2.0f - 1.0f)));
					row[x] = static_cast<uint32_t>(across * across * along * along * 255.0f) * 0x01010101u;
					row[x + SIZE] = static_cast<uint32_t>(out * out * 255.0f) * 0x01010101u;
				}
			}
			m_beam_texture->UnlockRect(0);
		}

		constexpr float GLASS = 66.0f, LENGTH = 3000.0f, NARROW = 50.0f, WIDE = 900.0f, DOWN = 0.05f;
		constexpr int STEPS = 40;      // closer together near the lamp, where a coarse strip would bulge
		const auto& b = m_beacon;
		D3DVECTOR to_eye{ eye.x - b.at.x, eye.y - b.at.y, eye.z - b.at.z };
		const float away = std::max(1.0f, sqrtf(to_eye.x * to_eye.x + to_eye.y * to_eye.y + to_eye.z * to_eye.z));
		float facing = 0.0f;
		D3DMATRIX world{};
		world._11 = world._22 = world._33 = world._44 = 1.0f;
		dev->SetTransform(D3DTS_WORLD, &world);
		dev->SetTexture(0, m_beam_texture);
		for (const float side : { -1.0f, 1.0f })
		{
			const D3DVECTOR d{ b.ahead.x * side, -DOWN, b.ahead.z * side };
			facing = std::max(facing, (d.x * to_eye.x + d.y * to_eye.y + d.z * to_eye.z) / away);
			// across the beam and across the line of sight
			D3DVECTOR wide{ d.y * to_eye.z - d.z * to_eye.y, d.z * to_eye.x - d.x * to_eye.z, d.x * to_eye.y - d.y * to_eye.x };
			const float length = sqrtf(wide.x * wide.x + wide.y * wide.y + wide.z * wide.z);
			// A strip that points at the eye would lie across the whole picture and jump from one side to the other, so it fades out.
			const float turned = std::clamp((length / away - 0.08f) / 0.42f, 0.0f, 1.0f);
			const auto opacity = static_cast<uint8_t>(turned * turned * (3.0f - 2.0f * turned) * 42.0f);
			if (!opacity) {
				continue;
			}
			std::vector<ffp_vertex> beams;
			const auto at = [&](const int step, const float s) {
				const float part = static_cast<float>(step) / STEPS, t = part * part, l = GLASS + LENGTH * t, w = (NARROW + (WIDE - NARROW) * t) * s / length;
				return ffp_vertex{ b.at.x + d.x * l + wide.x * w, b.at.y + d.y * l + wide.y * w, b.at.z + d.z * l + wide.z * w,
					to_eye.x / away, to_eye.y / away, to_eye.z / away, s * 0.24f + 0.25f, t };
			};
			for (int i = 0; i < STEPS; ++i) {
				// two mirrored halves, which keeps the middle straight
				for (const float edge : { -1.0f, 1.0f }) {
					for (const auto& v : { at(i, 0), at(i, edge), at(i + 1, 0), at(i, edge), at(i + 1, edge), at(i + 1, 0) }) {
						beams.push_back(v);
					}
				}
			}
			apply_material(dev, { game::face_blend::additive, opacity, false }, 0x00FFE0A8u);
			dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(beams.size() / 3), beams.data(), sizeof(ffp_vertex));
		}

		const float glare = powf(facing, 24.0f);
		const auto strength = static_cast<uint8_t>(glare * 34.0f);
		if (strength)
		{
			const float size = 60.0f + 200.0f * glare;
			const D3DVECTOR n{ to_eye.x / away, to_eye.y / away, to_eye.z / away };
			const float flat = std::max(0.01f, sqrtf(n.x * n.x + n.z * n.z));
			const D3DVECTOR right{ n.z / flat, 0.0f, -n.x / flat }, up{ -n.y * n.x / flat, flat, -n.y * n.z / flat };
			const auto corner = [&](const float s, const float t) {
				return ffp_vertex{ b.at.x + n.x * GLASS * 1.4f + (right.x * s + up.x * t) * size, b.at.y + n.y * GLASS * 1.4f + up.y * t * size,
					b.at.z + n.z * GLASS * 1.4f + (right.z * s + up.z * t) * size, n.x, n.y, n.z, s * 0.24f + 0.75f, 0.5f - t * 0.49f };
			};
			const ffp_vertex quad[]{ corner(-1, 1), corner(1, 1), corner(1, -1), corner(-1, 1), corner(1, -1), corner(-1, -1) };
			apply_material(dev, { game::face_blend::additive, strength, false }, 0x00FFE0A8u);
			dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2, quad, sizeof(ffp_vertex));
		}
	}

	// Which triangles to drop so that those remain whose corners go clockwise about their normal in the game's left-handed
	// world, seen from outside. A view or projection that mirrors turns that round on screen.
	D3DCULL ignition_inject::culling_for(const D3DMATRIX& view, const D3DMATRIX& projection)
	{
		const float turn = view._11 * (view._22 * view._33 - view._23 * view._32) - view._12 * (view._21 * view._33 - view._23 * view._31)
			+ view._13 * (view._21 * view._32 - view._22 * view._31);
		return turn * projection._11 * projection._22 * projection._34 > 0.0f ? D3DCULL_CCW : D3DCULL_CW;
	}

	void ignition_inject::submit(IDirect3DDevice9* dev)
	{
		D3DMATRIX view{}, projection{};
		if (!build_projection(dev, projection)) {
			return;
		}
		if (m_menu_shown) view = m_menu.view;
		else build_view(m_scene, view);

		screen_fit::s_submitting = true;

		// Here rather than in capture_scene: the game runs several passes per frame and the
		// queue is only complete once the last one has been merged, so a car's road may still
		// be missing while the passes are arriving.
		// The lean first, since it changes how deep the body sits.
		{
			const game::frame_times::scope timed(game::frame_times::ground);
			limit_body_lean();
			apply_ground_lift();
		}
		// Last, since both know a car by its wheels all standing alike.
		for (auto& i : m_queue) {
			game::wheels::turn(i.world, i.steering);
			i.steering = {};
		}
		if (!m_menu_shown) {
			const game::frame_times::scope timed(game::frame_times::merge);
			add_own_rain();
			merge_track();
		}
		{
			const game::frame_times::scope timed(game::frame_times::weather);
			comp::weather::update(m_menu_shown);
		}
		const game::frame_times::scope timed_submit(game::frame_times::submit);

		// nGlide owns the device for the rest of the frame, so every state this replay
		// touches is captured and put back afterwards.
		// Create the state block once and re-record it each frame. CreateStateBlock(D3DSBT_ALL)
		// allocates and snapshots the entire device state; doing that per frame is expensive
		// enough to show up in frame time on its own.
		if (!m_state_block) {
			if (FAILED(dev->CreateStateBlock(D3DSBT_ALL, &m_state_block)) || !m_state_block) {
				screen_fit::s_submitting = false;
				return;
			}
		}
		else if (FAILED(m_state_block->Capture())) {
			screen_fit::s_submitting = false;
			return;
		}

		// nGlide renders into an offscreen target and blits it to the back buffer once per
		// frame (the census shows exactly one StretchRect and three SetRenderTarget calls per
		// frame, and zero non-UP draws). Remix only builds its scene from draws to the PRIMARY
		// render target, so geometry submitted while nGlide's offscreen target is bound is
		// merely rasterized into that surface and blitted -- never raytraced.
		dev->SetVertexShader(nullptr);
		dev->SetPixelShader(nullptr);

		if (!m_vertex_decl) {
			dev->CreateVertexDeclaration(INJECT_DECL, &m_vertex_decl);
		}
		dev->SetVertexDeclaration(m_vertex_decl);

		dev->SetTransform(D3DTS_VIEW, &view);
		dev->SetTransform(D3DTS_PROJECTION, &projection);

		dev->SetRenderState(D3DRS_LIGHTING, FALSE);
		dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
		dev->SetRenderState(D3DRS_ALPHAREF, 0);
		dev->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATER);
		dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
		// The game draws a triangle only from its front, whichever way round that comes out on screen, and
		// has models that rely on it: rooms open to the camera, land that is seen from above alone.
		const D3DCULL front_only = culling_for(view, projection);

		ensure_white_texture(dev);
		// Modulating by the texture factor rather than selecting the texture lets flat-shaded
		// faces share this setup: they bind the white texture and put their palette colour in the
		// factor, while textured faces leave the factor's RGB at white and are unaffected.
		dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
		dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
		dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_TFACTOR);

		// Glide takes the blend alpha purely from the constant colour
		// (guAlphaSource(GR_ALPHASOURCE_CC_ALPHA) in every translucent rasterizer), and cuts the
		// chroma key with a separate test. Modulating texture alpha by the texture factor
		// expresses both at once: the factor carries the opacity, while the zero alpha we give
		// palette index 0 survives for the alpha test to discard.
		dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
		dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
		dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_TFACTOR);
		dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);

		// Remix matches stage 0's TEXCOORDINDEX against the declaration's UsageIndex; leaving
		// whatever nGlide last set makes it reject TEXCOORD0 and report the mesh as having no
		// UVs. A stale texture transform would corrupt the coordinates just as badly.
		dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
		dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);

		dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
		dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);

		// Without these we inherit whatever nGlide last bound, which is point sampling -- the
		// software-renderer look. These are 256x256 pages stretched over large track polygons,
		// so the filter choice is very visible.
		dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
		dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
		dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);

		// Stale bindings from the Glide path would otherwise be captured as this geometry's
		// material by Remix.
		for (DWORD stage = 1; stage < 8; ++stage) {
			dev->SetTexture(stage, nullptr);
		}

		uint32_t draws = 0, vertices = 0;
		const uint32_t game_draws_before_us = s_game_draws_this_frame;

		light_cars();
		light_cone_lamps();
		light_beacon();
		const bool night = comp::weather::chosen_time() == comp::weather::daytime::night;

		s_injecting = true;
		// from the view: its last row takes the place of the camera to the origin
		const D3DVECTOR eye{
			-(view._41 * view._11 + view._42 * view._12 + view._43 * view._13),
			-(view._41 * view._21 + view._42 * view._22 + view._43 * view._23),
			-(view._41 * view._31 + view._42 * view._32 + view._43 * view._33) };
		basic_sky::draw(dev, eye);
		lights::finish();
		for (const auto& inst : m_queue)
		{
			if ((inst.piece && std::ranges::all_of(inst.geometry->parts, [](const mesh_part& p) { return p.merged; }))
				|| !upload(dev, *inst.geometry)) {
				continue;
			}
			dev->SetTransform(D3DTS_WORLD, &inst.world);
			dev->SetStreamSource(0, inst.geometry->vertex_buffer, 0, sizeof(ffp_vertex));
			dev->SetRenderState(D3DRS_CULLMODE, inst.geometry->two_sided ? D3DCULL_NONE : front_only);

			for (const auto& part : inst.geometry->parts)
			{
				if (inst.piece && part.merged) {
					continue;
				}
				if (part.textured)
				{
					game::tex_resolve why{};
					const int32_t tex_id = inst.tex_base ? inst.tex_base + (part.tex_sel >> 16)
						: game::resolve_texture_id(part.tex_sel, inst.tex_page, why);
					if (why == game::tex_resolve::index_out_of_range) ++m_tex_index_oob;
					else if (why == game::tex_resolve::table_entry_unset) ++m_tex_entry_unset;

					dev->SetTexture(0, texture_for(dev, tex_id, part.tile));
				}
				else {
					dev->SetTexture(0, m_white_texture);
				}

				auto material = part.material;
				if (inst.bolt) {
					material.opacity = night ? BOLT_NIGHT : BOLT_DAY;
				}
				apply_material(dev, material, inst.colour < 0 ? part.colour : static_cast<uint32_t>(inst.colour));

				const HRESULT hr = dev->DrawPrimitive(D3DPT_TRIANGLELIST,
					part.first_triangle * 3, part.triangle_count);
				if (SUCCEEDED(hr))
				{
					++draws;
					vertices += part.triangle_count * 3;
				}
				else {
					m_last_draw_error = hr;
				}
			}
		}
		water::draw(dev);

		// After the world, so translucent particles composite over it.
		m_last_sprites = 0;
		dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
		draw_lamps(dev);
		draw_beacon(dev, eye);
		if (!m_sprites.empty()) {
			submit_sprites(dev, view);
		}
		if (settings::on(settings::original_rain)) {
			submit_rain(dev, view);
		}
		else if (!m_menu_shown)
		{
			std::vector<rain::lamp> front;
			for (const auto& q : m_lamp_quads) {
				if (q.front) {
					front.push_back({ q.centre, q.ahead });
				}
			}
			const double zoom = m_scene.zoom != 0.0 ? fabs(m_scene.zoom) : 1.0;
			rain::draw(dev, view, eye, static_cast<float>(m_scene.focal_x * zoom), m_rain_amount, front);
		}
		s_injecting = false;

		m_state_block->Apply();
		screen_fit::s_submitting = false;
		screen_fit::on_world_submitted();

		if (!m_logged_first_submit)
		{
			m_logged_first_submit = true;
			shared::common::log("Ignition", std::format(
				"first submit: gameDrawsBeforeUs={} decl={} queued={} draws={} verts={} cam=({:.1f},{:.1f},{:.1f}) "
				"euler=({:.1f},{:.1f},{:.1f}) focal=({},{}) center=({},{}) drawErr=0x{:08X}",
				game_draws_before_us, m_vertex_decl ? "ok" : "NULL(!!)",
				m_queue.size(), draws, vertices,
				m_scene.cam_x, m_scene.cam_y, m_scene.cam_z,
				m_scene.pitch_deg, m_scene.yaw_deg, m_scene.roll_deg,
				m_scene.focal_x, m_scene.focal_y, m_scene.center_x, m_scene.center_y,
				static_cast<uint32_t>(m_last_draw_error)),
				shared::common::LOG_TYPE::LOG_TYPE_GREEN, true);
		}

		// Per-frame camera telemetry. "forward" is view row 2, which is what the orientation
		// should be judged on; logging it every few frames makes an oscillation obvious in the
		// log instead of only on screen.
		if ((m_submits % 30) == 0)
		{
			shared::common::log("IgnCam", std::format(
				"gameDrawsBeforeUs={} objs={} draws={} pos=({:.0f},{:.0f},{:.0f}) euler=({:.2f},{:.2f},{:.2f}) "
				"fwd=({:.3f},{:.3f},{:.3f}) up=({:.3f},{:.3f},{:.3f}) zoom={:.3f}",
				game_draws_before_us, m_scene.object_count, draws,
				m_scene.cam_x, m_scene.cam_y, m_scene.cam_z,
				m_scene.pitch_deg, m_scene.yaw_deg, m_scene.roll_deg,
				view._13, view._23, view._33,
				view._12, view._22, view._32,
				m_scene.zoom),
				shared::common::LOG_TYPE::LOG_TYPE_DEFAULT, true);
		}

		m_last_draws = draws;
		m_last_vertices = vertices;
		++m_submits;
		++m_scenes_submitted;

		if ((m_scenes_submitted % 600) == 0) {
			evict_stale_geometry();
		}
	}
}
