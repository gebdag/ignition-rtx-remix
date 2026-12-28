#include "std_include.hpp"

#include "ui_layer.hpp"
#include "comp/game/screen_map.hpp"
#include "comp/settings.hpp"

namespace comp::ui_layer
{
	namespace
	{
		#include "ui_layer.inc"

		constexpr D3DFORMAT WIDE = D3DFMT_A16B16G16R16F;

		IDirect3DBaseTexture9* s_frame_buffer = nullptr;        // identity only, never dereferenced
		IDirect3DPixelShader9 *s_soft = nullptr, *s_sharp = nullptr;
		bool s_failed = false;

		void say(const std::string& text, const shared::common::LOG_TYPE type) {
			shared::common::log("IgnUI", text, type, true);
		}

		bool is_screen_sized(IDirect3DDevice9* dev, const UINT width, const UINT height)
		{
			IDirect3DSurface9* back = nullptr;
			D3DSURFACE_DESC desc{};
			if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) || !back) {
				return false;
			}
			const bool known = SUCCEEDED(back->GetDesc(&desc));
			back->Release();
			return known && desc.Width == width && desc.Height == height;
		}
	}

	HRESULT create_target(IDirect3DDevice9* dev, const UINT width, const UINT height, const D3DFORMAT format, const D3DMULTISAMPLE_TYPE samples,
	                      const DWORD quality, const BOOL lockable, IDirect3DSurface9** out, HANDLE* shared)
	{
		if ((format == D3DFMT_A8R8G8B8 || format == D3DFMT_X8R8G8B8) && !shared && settings::get(settings::hdr_layer).at_start != 0.0f
			&& is_screen_sized(dev, width, height))
		{
			if (SUCCEEDED(dev->CreateRenderTarget(width, height, WIDE, samples, quality, lockable, out, nullptr))) {
				say(std::format("the 2D is drawn on a {}x{} surface of floating point numbers", width, height), shared::common::LOG_TYPE::LOG_TYPE_GREEN);
				return D3D_OK;
			}
			say("no surface of floating point numbers for the 2D - HDR ends at its white", shared::common::LOG_TYPE::LOG_TYPE_WARN);
		}
		return dev->CreateRenderTarget(width, height, format, samples, quality, lockable, out, shared);
	}

	HRESULT read_target(IDirect3DDevice9* dev, IDirect3DSurface9* target, IDirect3DSurface9* to)
	{
		D3DSURFACE_DESC from{}, into{};
		if (!target || !to || FAILED(target->GetDesc(&from)) || FAILED(to->GetDesc(&into)) || from.Format != WIDE || into.Format == WIDE) {
			return dev->GetRenderTargetData(target, to);
		}
		IDirect3DSurface9* converted = nullptr;
		HRESULT hr = dev->CreateRenderTarget(from.Width, from.Height, into.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &converted, nullptr);
		if (FAILED(hr)) {
			return hr;
		}
		hr = dev->StretchRect(target, nullptr, converted, nullptr, D3DTEXF_NONE);
		if (SUCCEEDED(hr)) {
			hr = dev->GetRenderTargetData(converted, to);
		}
		converted->Release();
		return hr;
	}

	void on_update_texture(IDirect3DBaseTexture9* to)
	{
		D3DSURFACE_DESC desc{};
		if (to && to->GetType() == D3DRTYPE_TEXTURE && SUCCEEDED(static_cast<IDirect3DTexture9*>(to)->GetLevelDesc(0, &desc))
			&& desc.Width == static_cast<UINT>(game::screen::WIDTH) && desc.Height == static_cast<UINT>(game::screen::HEIGHT)) {
			s_frame_buffer = to;
		}
	}

	void on_device_reset()
	{
		s_frame_buffer = nullptr;
		for (auto* shader : { &s_soft, &s_sharp })
		{
			if (*shader) {
				(*shader)->Release();
				*shader = nullptr;
			}
		}
		s_failed = false;
	}

	smoothing::smoothing(IDirect3DDevice9* dev)
	{
		const int how = static_cast<int>(settings::value(settings::smooth_ui));
		if (how < 1 || !s_frame_buffer || s_failed) {
			return;
		}
		IDirect3DBaseTexture9* bound = nullptr;
		if (FAILED(dev->GetTexture(0, &bound)) || !bound) {
			return;
		}
		bound->Release();
		if (bound != s_frame_buffer) {
			return;
		}

		auto& shader = how == 1 ? s_soft : s_sharp;
		if (!shader && FAILED(dev->CreatePixelShader(reinterpret_cast<const DWORD*>(how == 1 ? SOFT_PS : SHARP_PS), &shader)))
		{
			shader = nullptr;
			s_failed = true;
			say("cannot make the shader that smooths the 2D", shared::common::LOG_TYPE::LOG_TYPE_ERROR);
			return;
		}

		// The wrapper's own shader gives the texture as it is; everything else about its draw stays.
		if (FAILED(dev->GetPixelShader(&m_shader))) {
			m_shader = nullptr;
			return;
		}
		m_dev = dev;
		dev->GetPixelShaderConstantF(0, m_constants, 1);
		dev->GetSamplerState(0, D3DSAMP_ADDRESSU, &m_address[0]);
		dev->GetSamplerState(0, D3DSAMP_ADDRESSV, &m_address[1]);

		namespace screen = game::screen;
		const float size[4] = { screen::WIDTH, screen::HEIGHT, 1.0f / screen::WIDTH, 1.0f / screen::HEIGHT };
		dev->SetPixelShader(shader);
		dev->SetPixelShaderConstantF(0, size, 1);
		dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
		dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
	}

	smoothing::~smoothing()
	{
		if (!m_dev) {
			return;
		}
		m_dev->SetPixelShader(m_shader);
		m_dev->SetPixelShaderConstantF(0, m_constants, 1);
		m_dev->SetSamplerState(0, D3DSAMP_ADDRESSU, m_address[0]);
		m_dev->SetSamplerState(0, D3DSAMP_ADDRESSV, m_address[1]);
		if (m_shader) {
			m_shader->Release();
		}
	}
}
