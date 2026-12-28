#pragma once

// Tells Remix which weather to show. Remix Plus binds presets of its sky to names a game reports; this reports one for every
// level, another where a level has its storm, snow or wind, and each bolt of lightning of the game.
namespace comp::weather
{
	// Once per frame, from the thread that draws.
	void update(bool menu);

	// How hard it rains, 0 to 1, where the game itself has no rain but the ini gives the level a storm.
	float own_rain();
}
