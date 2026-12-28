#pragma once

#include <functional>

#include "weather.hpp"

// A sky, a sun and a moon for when Remix has none: NVIDIA's version draws no sky of its own, and Remix Plus only does with its
// Numos sky switched on. Without a light Remix puts up a fallback light, which is far too bright and has no time of day.
//
// It takes nothing but Direct3D 9. Remix takes what is drawn at the far end of the depth range for the sky, and turns a
// directional light into a distant one. Only the exposure at night and in storms needs the Remix API.
namespace comp::basic_sky
{
	// Which version of Remix this is, once that is known.
	enum class runtime { unknown, standard, plus };
	void runtime_is(runtime which);

	bool active();

	// Once per frame. `set` changes an option of Remix, and is empty without the Remix API.
	void update(const weather::scene& now, bool at_once, float seconds, const std::function<void(const char*, const std::string&)>& set);

	// Draws the sky around the camera and switches on the light with this number. The texture stage is set up for a texture times
	// the texture factor. Returns whether there is a light to switch off again.
	bool draw(IDirect3DDevice9* dev, const D3DVECTOR& camera, DWORD light);
}
