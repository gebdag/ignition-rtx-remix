#pragma once

// The options of remix-comp-proxy.ini as a tab of the in-game menu.
namespace comp::settings_menu
{
	void draw();

	// The game reads the keyboard from DirectInput and would steer while someone types into a field.
	void install();
}
