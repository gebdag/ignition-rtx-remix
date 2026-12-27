#pragma once

#include "comp/game/hud_layout.hpp"
#include "comp/game/screen_map.hpp"

// Puts the game's 2D where we want it, whatever nGlide's own "Aspect ratio" option says.
//
// nGlide draws pre-transformed triangles into an offscreen surface the size of the back buffer and
// copies that across once a frame. Its aspect option only changes the scale and offset it applies
// to the vertices on the way in. Those are not read from its settings but measured: every
// grClipWindow call is answered with a SetScissorRect, and comparing the two rectangles gives the
// mapping in force. Its vertices, scissors and copies are then moved to our own mapping.
namespace comp::screen_fit
{
	// Hooks grClipWindow in the loaded glide2x.dll. Call once.
	void install();

	bool enabled();

	// Whether the race HUD's parts go to the corners of a wide screen instead of the 4:3 image's.
	bool corner_hud();

	// True while our own geometry is being submitted, whose state changes are not nGlide's.
	inline bool s_submitting = false;

	// --- called by the device proxy ---

	void on_device_reset();
	void on_present();
	void on_end_scene(IDirect3DDevice9* dev);
	void on_set_render_target(IDirect3DDevice9* dev, IDirect3DSurface9* target);
	void on_set_vertex_declaration(IDirect3DVertexDeclaration9* decl);

	// Returns the vertices to draw: either `vertices` or a corrected copy valid until the next call.
	// Moving the HUD's parts apart changes the primitive as well.
	const void* remap_draw(IDirect3DDevice9* dev, D3DPRIMITIVETYPE& type, UINT& count,
	                       const void* vertices, UINT stride);

	// Returns the rectangle to set: either `rect` or `storage`.
	const RECT* remap_scissor(IDirect3DDevice9* dev, const RECT* rect, RECT& storage);

	// Adjusts the rectangles of one of nGlide's copies, using the storage given.
	void remap_copy(IDirect3DDevice9* dev, IDirect3DSurface9* src, const RECT*& src_rect, RECT& src_storage,
	                IDirect3DSurface9* dst, const RECT*& dst_rect, RECT& dst_storage);

	// A clear is limited by the scissor, which we narrow, so one of the whole screen is widened again.
	HRESULT clear(IDirect3DDevice9* dev, DWORD count, const D3DRECT* rects, DWORD flags,
	              D3DCOLOR color, float z, DWORD stencil);

	// --- called by the injector ---

	// Size of the surface being drawn to.
	bool target_size(IDirect3DDevice9* dev, float& width, float& height);
	void on_world_submitted();
}
