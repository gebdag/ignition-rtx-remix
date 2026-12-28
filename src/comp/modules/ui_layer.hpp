#pragma once

// The surface nGlide draws the game's 2D on, which Remix puts the traced picture into just before the first of it.
namespace comp::ui_layer
{
	// nGlide asks for a surface with 8 bits to a colour. Remix writes its high dynamic range into whatever is there, so on that
	// everything brighter than the white of the 2D is lost. With HdrLayer a screen-sized one is made of floating point numbers.
	HRESULT create_target(IDirect3DDevice9* dev, UINT width, UINT height, D3DFORMAT format, D3DMULTISAMPLE_TYPE samples, DWORD quality,
	                      BOOL lockable, IDirect3DSurface9** out, HANDLE* shared);

	// Reading a target needs the same format on both sides, which nGlide no longer gets right by itself.
	HRESULT read_target(IDirect3DDevice9* dev, IDirect3DSurface9* target, IDirect3DSurface9* to);

	// The game writes its HUD and menus into a frame buffer of 640 by 400, which reaches the screen as one texture.
	void on_update_texture(IDirect3DBaseTexture9* to);
	void on_device_reset();

	// While this exists, draws of that texture are filtered if SmoothUI is on.
	class smoothing
	{
	public:
		explicit smoothing(IDirect3DDevice9* dev);
		~smoothing();
		smoothing(const smoothing&) = delete;
		smoothing& operator=(const smoothing&) = delete;

	private:
		IDirect3DDevice9* m_dev = nullptr;          // null when there is nothing to put back
		IDirect3DPixelShader9* m_shader = nullptr;
		float m_constants[4]{};
		DWORD m_address[2]{};
	};
}
