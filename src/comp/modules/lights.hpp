#pragma once

// The lights this adds to the scene, made with the Remix API. There is no limit to their number, unlike with Direct3D 9, which
// has eight.
namespace comp::lights
{
	// Every light keeps its number from frame to frame, by which Remix knows it again.
	enum id : uint32_t { sun = 1, beacon = 10, headlights = 100, cone_lamps = 200 };

	struct cone
	{
		D3DVECTOR direction{};
		float outer = 0.0f, inner = 0.0f;        // full angles in radians; between them it fades
	};

	// Functions from Remix's table. `update` and `apply` are missing in standard Remix.
	void connect(void* create, void* update, void* destroy, void* draw, void* apply);

	// A ball of light. At the distance `reach` hardly anything is left of it.
	void add(uint32_t id, const D3DVECTOR& at, float radius, float reach, const D3DVECTOR& colour, const cone* shape = nullptr);

	// A light from far away, going in this direction.
	void add_distant(uint32_t id, const D3DVECTOR& direction, const D3DVECTOR& radiance);

	// Once per frame, after the last one and before the frame is presented: takes away those that were not added again.
	void finish();
}
