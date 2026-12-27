#pragma once

#include "comp/game/screen_map.hpp"

// What goes over the finished picture: after the path traced image and all of the game's 2D, in the
// resolution of the screen. Collected while the game draws its frame and drawn once at the end of it.
namespace comp::overlay
{
	// A black iris over the whole screen, open to this many of the game's rows from its middle.
	void set_iris(float game_rows);

	// The mesh of a car as the scene shows it, for its outline. The position comes first in a vertex.
	struct shape
	{
		IDirect3DVertexBuffer9* vertices = nullptr;
		IDirect3DIndexBuffer9* indices = nullptr;       // without, every three vertices are a triangle
		UINT stride = 0, vertex_count = 0, triangle_count = 0;
	};

	// A window of the game's 2D with a path traced car over it.
	struct button
	{
		static constexpr int32_t SIZE = 128;

		int32_t left, top;                  // in game pixels
		std::vector<uint32_t> face;         // SIZE x SIZE of ARGB, alpha 0 where there is nothing to draw
		shape car;
		D3DXMATRIX to_window;               // from the car's own space to clip space, with the window as the screen
	};
	void add_button(button&& b);

	// Whether another button can be drawn on this device.
	bool can_draw_button(IDirect3DDevice9* dev);

	// Draws what was collected into a surface of the screen's size, where `image` is the game's 4:3 one.
	void draw(IDirect3DDevice9* dev, IDirect3DSurface9* target, const game::screen::map& image);

	void on_present();
	void on_device_reset();
}
