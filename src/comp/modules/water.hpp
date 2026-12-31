#pragma once

// The surface of the sea. A mod brings water.bin with it: a mesh whose corners are moved here every frame, a strip of foam along the
// shore, and which of its props lie under the water and which float on it. Its triangles never change, so Remix updates what it has
// instead of building it again. What the water looks like is up to the mod's materials, which go by the textures used here.
namespace comp::water
{
	// Whether this asset is the bed of a sea. It comes with every piece of the track that has water, but only counts once a frame.
	bool is_bed(uint32_t asset);

	// Where the sea is in this frame. False when it is there already.
	bool place(const D3DMATRIX& world);

	// Moves something that floats with the waves under it.
	void float_on(uint32_t asset, D3DMATRIX& world);

	// Draws it where place() put it, once. The texture stage is set up for a texture times the texture factor.
	void draw(IDirect3DDevice9* dev);

	void release();
}
