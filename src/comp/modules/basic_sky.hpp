#pragma once

#include <functional>

#include "weather.hpp"

// A sky, a sun and a moon for when Remix has none: NVIDIA's version draws no sky of its own, and Remix Plus only does with its
// Numos sky switched on. Without a light Remix puts up a fallback light, which is far too bright and has no time of day.
//
// Remix takes what is drawn at the far end of the depth range for the sky. The light of the sun or moon and the exposure at night
// and in storms need the Remix API.
namespace comp::basic_sky
{
	// Which version of Remix this is, once that is known.
	enum class runtime { unknown, standard, plus };
	void runtime_is(runtime which);

	bool active();

	// Once per frame. `set` changes an option of Remix, and is empty without the Remix API.
	void update(const weather::scene& now, bool at_once, float seconds, const std::function<void(const char*, const std::string&)>& set);

	// Draws the sky around the camera and adds its light. The texture stage is set up for a texture times the texture factor.
	void draw(IDirect3DDevice9* dev, const D3DVECTOR& camera);
}
