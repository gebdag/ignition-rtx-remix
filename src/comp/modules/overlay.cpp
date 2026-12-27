#include "std_include.hpp"

#include "overlay.hpp"
#include "comp/game/iris.hpp"

#include <optional>

namespace comp::overlay
{
	namespace
	{
		#include "overlay.inc"

		std::optional<float> s_iris;
		std::vector<button> s_buttons;
		std::vector<game::iris::vertex> s_vertices;

		IDirect3DStateBlock9* s_state = nullptr;
		IDirect3DVertexShader9* s_mask_vs = nullptr;
		IDirect3DPixelShader9 *s_mask_ps = nullptr, *s_button_ps = nullptr;
		bool s_shaders_failed = false;

		// The part of the picture under a button, to be read while it is drawn over.
		IDirect3DTexture9* s_copy = nullptr;
		UINT s_copy_w = 0, s_copy_h = 0;
		D3DFORMAT s_copy_format = D3DFMT_UNKNOWN;

		// Where the car is in the window of a button, in about twice the screen's resolution.
		IDirect3DTexture9* s_mask = nullptr;
		UINT s_mask_size = 0;

		// One for each button of a frame, so that none is written while still in use.
		constexpr size_t MAX_BUTTONS = 4;
		IDirect3DTexture9* s_faces[MAX_BUTTONS]{};

		template <typename T> void release(T*& p)
		{
			if (p) {
				p->Release();
				p = nullptr;
			}
		}

		void report(const char* what)
		{
			static bool said = false;
			if (!std::exchange(said, true)) {
				shared::common::log("IgnOverlay", what, shared::common::LOG_TYPE::LOG_TYPE_ERROR, true);
			}
		}

		bool upload(IDirect3DDevice9* dev, IDirect3DTexture9*& texture, const std::vector<uint32_t>& pixels)
		{
			constexpr UINT N = button::SIZE;
			if (!texture && FAILED(dev->CreateTexture(N, N, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, nullptr))) {
				texture = nullptr;
				return false;
			}
			D3DLOCKED_RECT rect{};
			if (FAILED(texture->LockRect(0, &rect, nullptr, 0))) {
				return false;
			}
			for (UINT y = 0; y < N; ++y) {
				memcpy(static_cast<uint8_t*>(rect.pBits) + y * rect.Pitch, pixels.data() + static_cast<size_t>(y) * N, N * sizeof(uint32_t));
			}
			texture->UnlockRect(0);
			return true;
		}

		bool copy_picture(IDirect3DDevice9* dev, IDirect3DSurface9* target, const D3DFORMAT format, const RECT& area)
		{
			const UINT w = area.right - area.left, h = area.bottom - area.top;
			if (!s_copy || s_copy_w < w || s_copy_h < h || s_copy_format != format)
			{
				release(s_copy);
				s_copy_w = (std::max)(w, s_copy_w);
				s_copy_h = (std::max)(h, s_copy_h);
				s_copy_format = format;
				if (FAILED(dev->CreateTexture(s_copy_w, s_copy_h, 1, D3DUSAGE_RENDERTARGET, format, D3DPOOL_DEFAULT, &s_copy, nullptr))) {
					s_copy = nullptr;
					s_copy_w = s_copy_h = 0;
					return false;
				}
			}
			IDirect3DSurface9* surface = nullptr;
			if (FAILED(s_copy->GetSurfaceLevel(0, &surface)) || !surface) {
				return false;
			}
			const RECT to{ 0, 0, static_cast<LONG>(w), static_cast<LONG>(h) };
			const HRESULT hr = dev->StretchRect(target, &area, surface, &to, D3DTEXF_POINT);
			surface->Release();
			return SUCCEEDED(hr);
		}

		bool draw_mask(IDirect3DDevice9* dev, const UINT size, const button& b)
		{
			if (!s_mask || s_mask_size != size)
			{
				release(s_mask);
				s_mask_size = size;
				if (FAILED(dev->CreateTexture(size, size, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &s_mask, nullptr))) {
					s_mask = nullptr;
					return false;
				}
			}
			IDirect3DSurface9* surface = nullptr;
			if (FAILED(s_mask->GetSurfaceLevel(0, &surface)) || !surface) {
				return false;
			}
			dev->SetRenderTarget(0, surface);
			surface->Release();
			dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);

			// Direct3D 9 has its pixels half a pixel further up and left than its texels.
			D3DXMATRIX m = b.to_window;
			for (int i = 0; i < 4; ++i) {
				m(i, 0) -= m(i, 3) / static_cast<float>(size);
				m(i, 1) += m(i, 3) / static_cast<float>(size);
			}
			D3DXMATRIX columns;
			D3DXMatrixTranspose(&columns, &m);

			dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
			dev->SetFVF(D3DFVF_XYZ);
			dev->SetVertexShader(s_mask_vs);
			dev->SetPixelShader(s_mask_ps);
			dev->SetVertexShaderConstantF(0, columns, 4);
			dev->SetStreamSource(0, b.car.vertices, 0, b.car.stride);
			HRESULT hr;
			if (b.car.indices) {
				dev->SetIndices(b.car.indices);
				hr = dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, b.car.vertex_count, 0, b.car.triangle_count);
			}
			else {
				hr = dev->DrawPrimitive(D3DPT_TRIANGLELIST, 0, b.car.triangle_count);
			}
			dev->SetVertexShader(nullptr);
			dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
			return SUCCEEDED(hr);
		}

		void draw_button(IDirect3DDevice9* dev, IDirect3DSurface9* target, const D3DSURFACE_DESC& desc,
		                 const game::screen::map& image, const button& b, const size_t slot)
		{
			constexpr float N = button::SIZE;
			const float left = static_cast<float>(b.left), top = static_cast<float>(b.top);
			const RECT area{
				std::clamp<LONG>(static_cast<LONG>(floorf(image.x(left))), 0, desc.Width),
				std::clamp<LONG>(static_cast<LONG>(floorf(image.y(top))), 0, desc.Height),
				std::clamp<LONG>(static_cast<LONG>(ceilf(image.x(left + N))), 0, desc.Width),
				std::clamp<LONG>(static_cast<LONG>(ceilf(image.y(top + N))), 0, desc.Height),
			};
			if (area.right <= area.left || area.bottom <= area.top) {
				return;
			}
			const UINT mask_size = std::clamp<UINT>(static_cast<UINT>(ceilf(image.scale_y * 2.0f)), 1, 16) * button::SIZE;
			const bool ready = upload(dev, s_faces[slot], b.face) && copy_picture(dev, target, desc.Format, area)
				&& draw_mask(dev, mask_size, b);
			dev->SetRenderTarget(0, target);
			if (!ready) {
				report("failed to prepare a menu button");
				return;
			}

			struct vertex { float x, y, z, rhw, traced[2], face[2], mask[2]; } v[4]{};
			for (int i = 0; i < 4; ++i)
			{
				const LONG x = i & 1 ? area.right : area.left, y = i & 2 ? area.bottom : area.top;
				v[i].x = static_cast<float>(x) - 0.5f;
				v[i].y = static_cast<float>(y) - 0.5f;
				v[i].rhw = 1.0f;
				v[i].traced[0] = static_cast<float>(x - area.left) / static_cast<float>(s_copy_w);
				v[i].traced[1] = static_cast<float>(y - area.top) / static_cast<float>(s_copy_h);
				v[i].face[0] = v[i].mask[0] = ((static_cast<float>(x) - image.origin_x) / image.scale_x - left) / N;
				v[i].face[1] = v[i].mask[1] = ((static_cast<float>(y) - image.origin_y) / image.scale_y - top) / N;
			}

			dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX3);
			dev->SetPixelShader(s_button_ps);
			IDirect3DTexture9* const bound[3] = { s_copy, s_faces[slot], s_mask };
			for (DWORD i = 0; i < 3; ++i)
			{
				const DWORD filter = i == 2 ? D3DTEXF_LINEAR : D3DTEXF_POINT;
				dev->SetTexture(i, bound[i]);
				dev->SetSamplerState(i, D3DSAMP_MINFILTER, filter);
				dev->SetSamplerState(i, D3DSAMP_MAGFILTER, filter);
				dev->SetSamplerState(i, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
				dev->SetSamplerState(i, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
				dev->SetSamplerState(i, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
				dev->SetSamplerState(i, D3DSAMP_SRGBTEXTURE, FALSE);
				dev->SetTextureStageState(i, D3DTSS_TEXCOORDINDEX, i);
				dev->SetTextureStageState(i, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
			}
			dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(vertex));
			for (DWORD i = 0; i < 3; ++i) {
				dev->SetTexture(i, nullptr);
			}
		}

		void draw_iris(IDirect3DDevice9* dev, const D3DSURFACE_DESC& desc, const game::screen::map& image, const float game_rows)
		{
			const float w = static_cast<float>(desc.Width), h = static_cast<float>(desc.Height);
			game::iris::build(w, h, game::iris::radius(game_rows, image, w, h), s_vertices);

			dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
			dev->SetPixelShader(nullptr);
			for (DWORD i = 0; i < 3; ++i) {
				dev->SetTexture(i, nullptr);
			}
			dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
			dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
			dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
			dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
			dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
			dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
			dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(s_vertices.size() / 3), s_vertices.data(),
				sizeof(game::iris::vertex));
		}
	}

	void set_iris(const float game_rows) {
		s_iris = s_iris ? (std::min)(*s_iris, game_rows) : game_rows;
	}

	void add_button(button&& b)
	{
		if (s_buttons.size() < MAX_BUTTONS) {
			s_buttons.push_back(std::move(b));
		}
	}

	bool can_draw_button(IDirect3DDevice9* dev)
	{
		if (!s_button_ps && !s_shaders_failed)
		{
			const auto code = [](const BYTE* p) { return reinterpret_cast<const DWORD*>(p); };
			if (FAILED(dev->CreateVertexShader(code(MASK_VS), &s_mask_vs)) || FAILED(dev->CreatePixelShader(code(MASK_PS), &s_mask_ps))
				|| FAILED(dev->CreatePixelShader(code(BUTTON_PS), &s_button_ps)))
			{
				release(s_mask_vs);
				release(s_mask_ps);
				release(s_button_ps);
				s_shaders_failed = true;
				report("failed to create the shaders - the menu's buttons go without their faces");
			}
		}
		return s_button_ps && s_buttons.size() < MAX_BUTTONS;
	}

	void draw(IDirect3DDevice9* dev, IDirect3DSurface9* target, const game::screen::map& image)
	{
		if (!s_iris && s_buttons.empty()) {
			return;
		}
		const auto iris = std::exchange(s_iris, std::nullopt);
		const auto buttons = std::exchange(s_buttons, {});

		D3DSURFACE_DESC desc{};
		if (FAILED(target->GetDesc(&desc))) {
			return;
		}
		if (!s_state ? FAILED(dev->CreateStateBlock(D3DSBT_ALL, &s_state)) : FAILED(s_state->Capture())) {
			report("failed to save the device state");
			return;
		}
		IDirect3DSurface9 *was = nullptr, *depth = nullptr;
		dev->GetRenderTarget(0, &was);
		dev->GetDepthStencilSurface(&depth);
		dev->SetRenderTarget(0, target);        // resets the viewport to all of it
		dev->SetDepthStencilSurface(nullptr);

		dev->SetVertexShader(nullptr);
		dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
		dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
		dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
		dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
		dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
		dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
		dev->SetRenderState(D3DRS_LIGHTING, FALSE);
		dev->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
		dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
		dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
		dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
		dev->SetRenderState(D3DRS_SHADEMODE, D3DSHADE_GOURAUD);
		dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
		dev->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);
		dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
		dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
		dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
		dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
		dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);

		for (size_t i = 0; i < buttons.size(); ++i) {
			draw_button(dev, target, desc, image, buttons[i], i);
		}
		if (iris) {
			draw_iris(dev, desc, image, *iris);
		}

		if (was) {
			dev->SetRenderTarget(0, was);
		}
		dev->SetDepthStencilSurface(depth);
		s_state->Apply();                       // after the target, which touches the viewport
		release(was);
		release(depth);
	}

	void on_present()
	{
		s_iris.reset();
		s_buttons.clear();
	}

	void on_device_reset()
	{
		on_present();
		release(s_state);
		release(s_copy);
		release(s_mask);
		release(s_mask_vs);
		release(s_mask_ps);
		release(s_button_ps);
		s_shaders_failed = false;
		s_copy_w = s_copy_h = 0;
		for (auto& t : s_faces) {
			release(t);
		}
	}
}
