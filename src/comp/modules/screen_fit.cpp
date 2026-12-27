#include "std_include.hpp"

#include "screen_fit.hpp"
#include "ignition_inject.hpp"
#include "overlay.hpp"
#include "shared/common/config.hpp"

#include <array>
#include <bit>
#include <utility>
#include <vector>

namespace comp::screen_fit
{
	namespace
	{
		using clip_window_t = void(__stdcall*)(uint32_t, uint32_t, uint32_t, uint32_t);
		clip_window_t o_clip_window = nullptr;

		namespace screen = game::screen;

		bool s_measured = false;
		screen::map s_nglide{};         // game pixels -> where nGlide puts them

		// Set only while nGlide is inside grClipWindow, so the scissor it answers with can be
		// paired with the request and nobody else's scissor is touched.
		bool s_in_clip = false;
		float s_clip[4]{};

		bool s_scissor_is_whole_image = false;
		RECT s_scissor{};               // as last set on the device

		UINT s_target_w = 0, s_target_h = 0;
		UINT s_back_w = 0, s_back_h = 0;

		int s_position_offset = -1;     // of the pre-transformed position, -1 when there is none
		std::vector<UINT> s_texcoord_offsets;   // of its two-component texture coordinates
		std::vector<uint8_t> s_vertices;

		namespace hud = game::hud;

		using draw_hud_t = int(__cdecl*)(int, uint32_t);
		using draw_messages_t = void(__cdecl*)();
		using draw_sprite_t = int(__cdecl*)(void*, const int32_t*, const float*);
		draw_hud_t o_draw_hud = nullptr;
		draw_messages_t o_draw_messages = nullptr;
		draw_sprite_t o_draw_sprite = nullptr;

		using race_iris_t = void(__cdecl*)(int);
		using menu_iris_t = void(__cdecl*)(double);
		race_iris_t o_race_iris = nullptr;
		menu_iris_t o_menu_iris = nullptr;

		bool s_in_hud = false;
		bool s_hud_drawn = false;
		hud::layout s_hud;              // of the frame being drawn
		std::vector<hud::piece> s_pieces;

		bool s_world_this_frame = false;
		IDirect3DSurface9* s_target = nullptr;      // identity only, never dereferenced
		IDirect3DSurface9* s_cleared[2]{};
		IDirect3DSurface9* s_drawn = nullptr;       // nGlide's surface of this frame

		bool surface_size(IDirect3DSurface9* surface, UINT& w, UINT& h)
		{
			D3DSURFACE_DESC desc{};
			if (!surface || FAILED(surface->GetDesc(&desc))) {
				return false;
			}
			w = desc.Width;
			h = desc.Height;
			return true;
		}

		bool refresh_sizes(IDirect3DDevice9* dev)
		{
			if (!s_back_w)
			{
				IDirect3DSurface9* back = nullptr;
				if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) && back) {
					surface_size(back, s_back_w, s_back_h);
					back->Release();
				}
			}
			if (!s_target_w)
			{
				IDirect3DSurface9* target = nullptr;
				if (SUCCEEDED(dev->GetRenderTarget(0, &target)) && target) {
					surface_size(target, s_target_w, s_target_h);
					s_target = target;
					target->Release();
				}
			}
			return s_back_w && s_target_w;
		}

		// nGlide also keeps surfaces at the game's own resolution, whose contents are not laid out
		// by its aspect option.
		bool is_screen_sized(const UINT w, const UINT h) {
			return w == s_back_w && h == s_back_h;
		}

		screen::map correction()
		{
			return screen::convert(s_nglide,
				screen::fit(static_cast<float>(s_back_w), static_cast<float>(s_back_h)));
		}

		RECT apply(const screen::map& m, const RECT& r)
		{
			const auto round = [](const float v) { return static_cast<LONG>(floorf(v + 0.5f)); };
			return {
				std::clamp<LONG>(round(m.x(static_cast<float>(r.left))), 0, static_cast<LONG>(s_back_w)),
				std::clamp<LONG>(round(m.y(static_cast<float>(r.top))), 0, static_cast<LONG>(s_back_h)),
				std::clamp<LONG>(round(m.x(static_cast<float>(r.right))), 0, static_cast<LONG>(s_back_w)),
				std::clamp<LONG>(round(m.y(static_cast<float>(r.bottom))), 0, static_cast<LONG>(s_back_h)),
			};
		}

		void __stdcall hk_clip_window(uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1)
		{
			const auto call = [](const uint32_t a, const uint32_t b, const uint32_t c, const uint32_t d)
			{
				s_clip[0] = (std::min)(static_cast<float>(a), screen::WIDTH);
				s_clip[1] = (std::min)(static_cast<float>(b), screen::HEIGHT);
				s_clip[2] = (std::min)(static_cast<float>(c), screen::WIDTH);
				s_clip[3] = (std::min)(static_cast<float>(d), screen::HEIGHT);
				s_in_clip = true;
				o_clip_window(a, b, c, d);
				s_in_clip = false;
			};

			// nGlide ignores a request that changes nothing, so ask for something else first. The
			// whole screen is what gets measured: nGlide turns rectangles upside down when the
			// game puts the origin at the bottom, and that one reads the same either way up.
			if (enabled() && !s_measured) {
				constexpr auto w = static_cast<uint32_t>(screen::WIDTH), h = static_cast<uint32_t>(screen::HEIGHT);
				call(0, 0, w, h - 1);
				call(0, 0, w, h);
			}
			call(x0, y0, x1, y1);
		}

		// With no 3D view behind it the 2D leaves the sides of a wide screen untouched, and nGlide
		// alternates between two surfaces that may still hold an old frame there.
		void clear_sides(IDirect3DDevice9* dev)
		{
			if (s_world_this_frame || s_target == s_cleared[0] || s_target == s_cleared[1]) {
				return;
			}
			s_cleared[s_cleared[0] ? 1 : 0] = s_target;

			const auto m = screen::fit(static_cast<float>(s_back_w), static_cast<float>(s_back_h));
			const LONG w = static_cast<LONG>(s_back_w), h = static_cast<LONG>(s_back_h);
			const LONG x0 = static_cast<LONG>(floorf(m.x(0.0f))), x1 = static_cast<LONG>(ceilf(m.x(screen::WIDTH)));
			const LONG y0 = static_cast<LONG>(floorf(m.y(0.0f))), y1 = static_cast<LONG>(ceilf(m.y(screen::HEIGHT)));

			D3DRECT bars[2]{};
			if (x0 > 0) {
				bars[0] = { 0, 0, x0, h };
				bars[1] = { x1, 0, w, h };
			}
			else if (y0 > 0) {
				bars[0] = { 0, 0, w, y0 };
				bars[1] = { 0, y1, w, h };
			}
			else {
				return;
			}

			const RECT whole{ 0, 0, w, h };
			dev->SetScissorRect(&whole);
			dev->Clear(2, bars, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
			dev->SetScissorRect(&s_scissor);
		}

		int __cdecl hk_draw_hud(const int player, const uint32_t arg)
		{
			s_in_hud = true;
			const int result = o_draw_hud(player, arg);
			s_in_hud = false;
			return result;
		}

		// Announcements are centred lines of single letters, which must stay together.
		void __cdecl hk_draw_messages()
		{
			const bool was = std::exchange(s_in_hud, false);
			o_draw_messages();
			s_in_hud = was;
		}

		int __cdecl hk_draw_sprite(void* sprite, const int32_t* pos, const float* transform)
		{
			const int result = o_draw_sprite(sprite, pos, transform);
			if (!pos) {
				return result;
			}

			const auto s = game::get_drawn_sprite();
			const int32_t x = (pos[0] - s->anchor_x) >> 8, y = (pos[1] - s->anchor_y) >> 8;
			const int32_t w = (s->u1 >> 8) - (s->u0 >> 8), h = (s->v1 >> 8) - (s->v0 >> 8);
			const hud::rect drawn{ static_cast<float>(x), static_cast<float>(y), static_cast<float>(x + w), static_cast<float>(y + h) };
			if (s_in_hud) {
				if (corner_hud()) {
					s_hud.add(drawn);
					s_hud_drawn = true;
				}
			}
			else if (const auto inject = ignition_inject::get(); inject && inject->scene_captured())
			{
				// Four small sprites round off the corners of the 4:3 picture, in a race and in the menu.
				// With a 3D view that fills the whole screen they belong in the corners of that.
				constexpr int32_t RIGHT = static_cast<int32_t>(game::screen::WIDTH), BOTTOM = static_cast<int32_t>(game::screen::HEIGHT);
				if (w == h && w < 32 && (x == 0 || x + w == RIGHT) && (y == 0 || y + h == BOTTOM)) {
					s_hud.add(drawn);
				}
			}
			return result;
		}

		// The game's irises blacken pixels of its 4:3 frame buffer, which leaves the sides open and is cut
		// up along with the HUD. Ours goes over everything at the end of the frame.
		bool replace_iris(const float game_rows)
		{
			if (!s_measured || !s_back_w) {
				return false;
			}
			overlay::set_iris(game_rows);

			// Remix traces up to the first 2D draw of a frame, so there has to be one for the iris to end
			// up on top of.
			const game::frame_buffer_lock lock;
			if (lock.pixels) {
				lock.pixels[0] = 0;
			}
			return true;
		}

		void __cdecl hk_race_iris(const int radius)
		{
			if (!replace_iris(static_cast<float>(radius) * 4.0f)) {
				o_race_iris(radius);
			}
		}

		void __cdecl hk_menu_iris(const double radius)
		{
			if (!replace_iris(static_cast<float>(radius) * 8.0f)) {
				o_menu_iris(radius);
			}
		}

		void finish(IDirect3DDevice9* dev, IDirect3DSurface9* picture)
		{
			if (picture && s_measured && s_back_w) {
				overlay::draw(dev, picture, screen::fit(static_cast<float>(s_back_w), static_cast<float>(s_back_h)));
			}
		}

		UINT vertex_count(const D3DPRIMITIVETYPE type, const UINT primitives)
		{
			switch (type) {
			case D3DPT_POINTLIST:     return primitives;
			case D3DPT_LINELIST:      return primitives * 2;
			case D3DPT_LINESTRIP:     return primitives + 1;
			case D3DPT_TRIANGLELIST:  return primitives * 3;
			case D3DPT_TRIANGLESTRIP:
			case D3DPT_TRIANGLEFAN:   return primitives + 2;
			default:                  return 0;
			}
		}

		float* position(uint8_t* vertex) {
			return reinterpret_cast<float*>(vertex + s_position_offset);
		}

		// The vertices of one triangle of a primitive.
		std::array<UINT, 3> triangle(const D3DPRIMITIVETYPE type, const UINT i)
		{
			switch (type) {
			case D3DPT_TRIANGLESTRIP: return i & 1 ? std::array<UINT, 3>{ i + 1, i, i + 2 }
			                                       : std::array<UINT, 3>{ i, i + 1, i + 2 };
			case D3DPT_TRIANGLEFAN:   return { 0, i + 1, i + 2 };
			default:                  return { i * 3, i * 3 + 1, i * 3 + 2 };
			}
		}

		// Two triangles that make an upright rectangle: which vertex is in which corner, as
		// top left, top right, bottom left, bottom right.
		bool upright_rectangle(const std::array<UINT, 3>& a, const std::array<UINT, 3>& b,
		                       uint8_t* vertices, const UINT stride, std::array<const uint8_t*, 4>& corners)
		{
			constexpr float same = 0.01f;
			float x0 = FLT_MAX, y0 = FLT_MAX, x1 = -FLT_MAX, y1 = -FLT_MAX;
			std::array<uint8_t*, 6> v{};
			for (size_t i = 0; i < 6; ++i)
			{
				v[i] = vertices + static_cast<size_t>(i < 3 ? a[i] : b[i - 3]) * stride;
				const float* p = position(v[i]);
				x0 = (std::min)(x0, p[0]); x1 = (std::max)(x1, p[0]);
				y0 = (std::min)(y0, p[1]); y1 = (std::max)(y1, p[1]);
			}

			int in_first = 0, in_second = 0;
			corners = {};
			for (size_t i = 0; i < 6; ++i)
			{
				const float* p = position(v[i]);
				const bool left = p[0] - x0 < same, right = x1 - p[0] < same;
				const bool top = p[1] - y0 < same, bottom = y1 - p[1] < same;
				if (left == right || top == bottom) {
					return false;
				}
				const int corner = (right ? 1 : 0) + (bottom ? 2 : 0);
				corners[corner] = v[i];
				(i < 3 ? in_first : in_second) |= 1 << corner;
			}
			return (in_first | in_second) == 0xF && std::popcount(static_cast<unsigned>(in_first)) == 3
				&& std::popcount(static_cast<unsigned>(in_second)) == 3;
		}

		// Rebuilds a draw as a triangle list with the HUD's parts moved out to the screen's edges.
		// `vertices` are already in our own mapping.
		void spread_hud(D3DPRIMITIVETYPE& type, UINT& count, const UINT stride)
		{
			const auto ours = screen::fit(static_cast<float>(s_back_w), static_cast<float>(s_back_h));
			const float margin = ours.origin_x;
			std::vector<uint8_t> source = std::move(s_vertices);
			s_vertices.clear();

			const auto game_x = [&](const float x) { return (x + 0.5f - ours.origin_x) / ours.scale_x; };
			const auto game_y = [&](const float y) { return (y + 0.5f - ours.origin_y) / ours.scale_y; };

			const auto emit = [&](const uint8_t* vertex) -> uint8_t* {
				s_vertices.insert(s_vertices.end(), vertex, vertex + stride);
				return s_vertices.data() + s_vertices.size() - stride;
			};

			for (UINT i = 0; i < count; ++i)
			{
				const auto a = triangle(type, i);

				std::array<const uint8_t*, 4> corner{};
				if (i + 1 < count && upright_rectangle(a, triangle(type, i + 1), source.data(), stride, corner))
				{
					const auto* tl = reinterpret_cast<const float*>(corner[0] + s_position_offset);
					const auto* br = reinterpret_cast<const float*>(corner[3] + s_position_offset);
					const hud::rect whole{ game_x(tl[0]), game_y(tl[1]), game_x(br[0]), game_y(br[1]) };

					// Anything this narrow is a shape of its own rather than the frame buffer.
					constexpr float narrow = 64.0f;
					if (whole.x1 - whole.x0 >= narrow)
					{
						s_hud.split(whole, s_pieces);
						for (const auto& piece : s_pieces)
						{
							const float s[2] = { (piece.area.x0 - whole.x0) / (whole.x1 - whole.x0),
							                     (piece.area.x1 - whole.x0) / (whole.x1 - whole.x0) };
							const float t[2] = { (piece.area.y0 - whole.y0) / (whole.y1 - whole.y0),
							                     (piece.area.y1 - whole.y0) / (whole.y1 - whole.y0) };

							for (const int c : { 0, 1, 2, 1, 3, 2 })
							{
								auto* v = emit(corner[0]);
								const float u = s[c & 1], w = t[c >> 1];
								const auto between = [&](const UINT offset)
								{
									const auto value = [&](const int k) { return reinterpret_cast<const float*>(corner[k] + offset); };
									auto* to = reinterpret_cast<float*>(v + offset);
									for (int k = 0; k < 2; ++k) {
										to[k] = value(0)[k] + (value(1)[k] - value(0)[k]) * u + (value(2)[k] - value(0)[k]) * w;
									}
								};
								between(static_cast<UINT>(s_position_offset));
								for (const UINT offset : s_texcoord_offsets) {
									between(offset);
								}
								position(v)[0] += static_cast<float>(piece.side) * margin;
							}
						}
						++i;
						continue;
					}
				}

				float centre = 0.0f;
				for (const UINT k : a) {
					centre += game_x(position(source.data() + static_cast<size_t>(k) * stride)[0]) / 3.0f;
				}
				// The needle and the speed bar, which go with the HUD.
				const float shift = s_hud_drawn ? static_cast<float>(hud::side_of(centre)) * margin : 0.0f;
				for (const UINT k : a) {
					position(emit(source.data() + static_cast<size_t>(k) * stride))[0] += shift;
				}
			}

			type = D3DPT_TRIANGLELIST;
			count = static_cast<UINT>(s_vertices.size() / stride / 3);
		}
	}

	bool corner_hud()
	{
		static const bool on = enabled()
			&& shared::common::config::get().get_bool("Ignition", "HudCorners", true);
		return on;
	}

	bool enabled()
	{
		static const bool on = shared::common::config::get().get_bool("Ignition", "CorrectAspect", true);
		return on;
	}

	void install()
	{
		if (!enabled()) {
			return;
		}

		const auto glide = GetModuleHandleA("glide2x.dll");
		const auto target = glide ? GetProcAddress(glide, "_grClipWindow@16") : nullptr;
		if (!target || !shared::utils::hook::detour(reinterpret_cast<DWORD>(target), hk_clip_window,
			reinterpret_cast<void**>(&o_clip_window)))
		{
			shared::common::log("IgnAspect", "failed to hook grClipWindow - 2D stays where the Glide wrapper puts it",
				shared::common::LOG_TYPE::LOG_TYPE_ERROR, true);
		}

		const auto detour = [](const uint32_t address, void* hook, void** original) {
			return shared::utils::hook::detour(game::rebase(address), hook, original);
		};
		const bool sprites = detour(game::ADDR_DrawSprite, hk_draw_sprite, reinterpret_cast<void**>(&o_draw_sprite));

		if (!detour(game::ADDR_RaceIris, hk_race_iris, reinterpret_cast<void**>(&o_race_iris))
			|| !detour(game::ADDR_MenuIris, hk_menu_iris, reinterpret_cast<void**>(&o_menu_iris)))
		{
			shared::common::log("IgnAspect", "failed to hook the irises - they cover the 4:3 image only",
				shared::common::LOG_TYPE::LOG_TYPE_ERROR, true);
		}

		if (corner_hud())
		{
			if (!sprites
				|| !detour(game::ADDR_DrawMessages, hk_draw_messages, reinterpret_cast<void**>(&o_draw_messages))
				|| !detour(game::ADDR_DrawHud, hk_draw_hud, reinterpret_cast<void**>(&o_draw_hud)))
			{
				shared::common::log("IgnAspect", "failed to hook the HUD - it stays inside the 4:3 image",
					shared::common::LOG_TYPE::LOG_TYPE_ERROR, true);
			}
		}
	}

	void on_device_reset()
	{
		s_measured = false;
		s_scissor_is_whole_image = false;
		s_scissor = {};
		s_target_w = s_target_h = s_back_w = s_back_h = 0;
		s_target = s_cleared[0] = s_cleared[1] = s_drawn = nullptr;
		overlay::on_device_reset();
	}

	void on_present()
	{
		s_world_this_frame = false;
		s_hud.clear();
		s_hud_drawn = false;
		s_cleared[0] = s_cleared[1] = s_drawn = nullptr;
		overlay::on_present();
	}

	void on_end_scene(IDirect3DDevice9* dev) {
		finish(dev, s_drawn);
	}

	void on_world_submitted() {
		s_world_this_frame = true;
	}

	void on_set_render_target([[maybe_unused]] IDirect3DDevice9* dev, IDirect3DSurface9* target)
	{
		s_target_w = s_target_h = 0;
		s_target = target;
		surface_size(target, s_target_w, s_target_h);
	}

	void on_set_vertex_declaration(IDirect3DVertexDeclaration9* decl)
	{
		if (s_submitting) {
			return;
		}

		s_position_offset = -1;
		s_texcoord_offsets.clear();
		D3DVERTEXELEMENT9 elements[MAXD3DDECLLENGTH + 1]{};
		UINT count = 0;
		if (!decl || FAILED(decl->GetDeclaration(nullptr, &count)) || count > std::size(elements)
			|| FAILED(decl->GetDeclaration(elements, &count))) {
			return;
		}
		for (UINT i = 0; i < count && elements[i].Stream != 0xFF; ++i)
		{
			if (elements[i].Stream == 0 && elements[i].Usage == D3DDECLUSAGE_POSITIONT) {
				s_position_offset = elements[i].Offset;
			}
			if (elements[i].Stream == 0 && elements[i].Usage == D3DDECLUSAGE_TEXCOORD
				&& elements[i].Type >= D3DDECLTYPE_FLOAT2 && elements[i].Type <= D3DDECLTYPE_FLOAT4) {
				s_texcoord_offsets.push_back(elements[i].Offset);
			}
		}
	}

	bool target_size(IDirect3DDevice9* dev, float& width, float& height)
	{
		if (!refresh_sizes(dev)) {
			return false;
		}
		width = static_cast<float>(s_target_w);
		height = static_cast<float>(s_target_h);
		return true;
	}

	const void* remap_draw(IDirect3DDevice9* dev, D3DPRIMITIVETYPE& type, UINT& count,
	                       const void* vertices, const UINT stride)
	{
		const UINT n = vertex_count(type, count);
		if (!enabled() || !s_measured || s_submitting || !vertices || !n || s_position_offset < 0
			|| stride < s_position_offset + 2 * sizeof(float)
			|| !refresh_sizes(dev) || !is_screen_sized(s_target_w, s_target_h)) {
			return vertices;
		}

		clear_sides(dev);
		s_drawn = s_target;

		const auto* bytes = static_cast<const uint8_t*>(vertices);
		s_vertices.assign(bytes, bytes + static_cast<size_t>(n) * stride);

		// nGlide shifts every vertex by half a pixel to land on Direct3D 9's pixel centres. That
		// shift belongs to the target, so it stays out of the scaling.
		const auto m = correction();
		for (UINT i = 0; i < n; ++i)
		{
			auto* xy = reinterpret_cast<float*>(s_vertices.data() + static_cast<size_t>(i) * stride + s_position_offset);
			xy[0] = m.x(xy[0] + 0.5f) - 0.5f;
			xy[1] = m.y(xy[1] + 0.5f) - 0.5f;
		}

		if (!s_hud.empty() && type >= D3DPT_TRIANGLELIST
			&& screen::fit(static_cast<float>(s_back_w), static_cast<float>(s_back_h)).origin_x >= 1.0f) {
			spread_hud(type, count, stride);
		}
		return s_vertices.data();
	}

	const RECT* remap_scissor(IDirect3DDevice9* dev, const RECT* rect, RECT& storage)
	{
		if (!rect || s_submitting) {
			return rect;
		}
		s_scissor = *rect;
		if (!s_in_clip) {
			return rect;
		}

		const bool whole_image = s_clip[0] <= 0.0f && s_clip[1] <= 0.0f
			&& s_clip[2] >= screen::WIDTH && s_clip[3] >= screen::HEIGHT;

		screen::map measured{};
		if (whole_image && screen::measure(s_clip[0], s_clip[1], s_clip[2], s_clip[3],
			static_cast<float>(rect->left), static_cast<float>(rect->top),
			static_cast<float>(rect->right), static_cast<float>(rect->bottom), measured)
			&& refresh_sizes(dev))
		{
			s_nglide = measured;
			s_measured = true;
		}
		if (!s_measured) {
			return rect;
		}

		static bool logged = false;
		if (whole_image && !logged)
		{
			logged = true;
			const auto ours = screen::fit(static_cast<float>(s_back_w), static_cast<float>(s_back_h));
			shared::common::log("IgnAspect", std::format(
				"screen {}x{}: Glide wrapper scale=({:.3f},{:.3f}) origin=({:.1f},{:.1f}) -> "
				"ours scale=({:.3f},{:.3f}) origin=({:.1f},{:.1f})", s_back_w, s_back_h,
				s_nglide.scale_x, s_nglide.scale_y, s_nglide.origin_x, s_nglide.origin_y,
				ours.scale_x, ours.scale_y, ours.origin_x, ours.origin_y),
				shared::common::LOG_TYPE::LOG_TYPE_GREEN, true);
		}

		s_scissor_is_whole_image = whole_image;
		storage = apply(correction(), *rect);
		if (s_clip[0] <= 0.0f && s_clip[2] >= screen::WIDTH - 1.0f)
		{
			// The HUD's pieces and the rounded corners end up beside the 4:3 image.
			storage.left = 0;
			storage.right = static_cast<LONG>(s_back_w);
		}
		s_scissor = storage;
		return &storage;
	}

	void remap_copy(IDirect3DDevice9* dev, IDirect3DSurface9* src, const RECT*& src_rect, RECT& src_storage,
	                IDirect3DSurface9* dst, const RECT*& dst_rect, RECT& dst_storage)
	{
		UINT sw = 0, sh = 0, dw = 0, dh = 0;
		if (!enabled() || !s_measured || s_submitting || !refresh_sizes(dev)
			|| !surface_size(src, sw, sh) || !surface_size(dst, dw, dh)) {
			return;
		}

		const bool src_screen = is_screen_sized(sw, sh), dst_screen = is_screen_sized(dw, dh);

		IDirect3DSurface9* back = nullptr;
		if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) && back) {
			back->Release();
		}
		if (dst == back && src_screen)
		{
			// The once-a-frame copy. Our image already fills the surface.
			finish(dev, src);
			src_rect = nullptr;
			dst_rect = nullptr;
			return;
		}

		// The game reading the screen at its own resolution, or writing it back.
		if (src_screen && src_rect)
		{
			src_storage = apply(correction(), *src_rect);
			src_rect = &src_storage;
		}
		if (dst_screen && dst_rect)
		{
			dst_storage = apply(correction(), *dst_rect);
			dst_rect = &dst_storage;
		}
	}

	HRESULT clear(IDirect3DDevice9* dev, const DWORD count, const D3DRECT* rects, const DWORD flags,
	              const D3DCOLOR color, const float z, const DWORD stencil)
	{
		const bool widen = count == 0 && enabled() && s_measured && s_scissor_is_whole_image && !s_submitting
			&& refresh_sizes(dev) && is_screen_sized(s_target_w, s_target_h);
		if (!widen) {
			return dev->Clear(count, rects, flags, color, z, stencil);
		}

		const RECT whole{ 0, 0, static_cast<LONG>(s_target_w), static_cast<LONG>(s_target_h) };
		dev->SetScissorRect(&whole);
		const HRESULT hr = dev->Clear(count, rects, flags, color, z, stencil);
		dev->SetScissorRect(&s_scissor);
		return hr;
	}
}
