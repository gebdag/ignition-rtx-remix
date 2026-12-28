#pragma once

// Two pages in the game's own menu, after the track: the time of day of the next race, then its weather.
namespace comp::weather_select
{
	void install();

	// Once per frame: follows the settings.
	void update();
}
