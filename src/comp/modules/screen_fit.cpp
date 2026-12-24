#include "std_include.hpp"

#include "screen_fit.hpp"
#include "shared/common/config.hpp"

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
		std::vector<uint8_t> s_vertices;

		bool s_world_this_frame = false;
		IDirect3DSurface9* s_target = nullptr;      // identity only, never dereferenced
		IDirect3DSurface9* s_cleared[2]{};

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
	}

	void on_device_reset()
	{
		s_measured = false;
		s_scissor_is_whole_image = false;
		s_scissor = {};
		s_target_w = s_target_h = s_back_w = s_back_h = 0;
		s_target = s_cleared[0] = s_cleared[1] = nullptr;
	}

	void on_present()
	{
		s_world_this_frame = false;
		s_cleared[0] = s_cleared[1] = nullptr;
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

	const void* remap_draw(IDirect3DDevice9* dev, const D3DPRIMITIVETYPE type, const UINT count,
	                       const void* vertices, const UINT stride)
	{
		const UINT n = vertex_count(type, count);
		if (!enabled() || !s_measured || s_submitting || !vertices || !n || s_position_offset < 0
			|| stride < s_position_offset + 2 * sizeof(float)
			|| !refresh_sizes(dev) || !is_screen_sized(s_target_w, s_target_h)) {
			return vertices;
		}

		clear_sides(dev);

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
