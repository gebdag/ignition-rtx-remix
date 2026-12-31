#pragma once

#include <span>

// Falling rain: many thin streaks, soft at the edges, in a box around the camera. How many there are goes by how hard it rains.
namespace comp::rain
{
	struct lamp { D3DVECTOR centre, ahead; };

	// `focal` is in units of a picture 640 wide, `amount` from 0 to 1. The texture stage is set up for a texture times the texture factor.
	void draw(IDirect3DDevice9* dev, const D3DMATRIX& view, const D3DVECTOR& eye, float focal, float amount, std::span<const lamp> lamps);

	void release();
}
