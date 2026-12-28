#pragma once

// Tells Remix which weather to show. Remix Plus binds presets of its sky to names a game reports; this reports one for every
// level, another where a level has its storm, snow or wind, and each bolt of lightning of the game.
namespace comp::weather
{
	// What the player chose for a race, with the numbers of [Weather] TimeOfDay and RaceWeather. The first of each is what the
	// game does by itself, which is also the answer if the weather is switched off.
	enum class daytime { day, sunset, night };
	enum class sky { standard, clear, fog, storm };

	// What the sky looks like, whichever version of Remix has to show it.
	enum class look { usual, clear, fog, storm, snow, wind };
	struct scene
	{
		daytime time = daytime::day;
		look what = look::usual;
		int32_t level = 0;
		bool operator==(const scene&) const = default;
	};

	daytime chosen_time();
	sky chosen_sky();

	// Whether the cars drive with their lights on: at night, and in a chosen fog or storm.
	bool dark();

	void install();

	// While a race is being loaded: sets its weather at once, so that it is there with the first picture.
	void level_loading();

	// Once per frame, from the thread that draws. Changes during a race fade; coming from or going to the menu does not.
	void update(bool menu);

	// How hard it rains, 0 to 1, where the game itself has no rain but the level has a storm.
	float own_rain();
}
