#pragma once

// Other views of a race, switched with Tab.
//
// The game has the beginnings of a camera behind the car (0x00536B54 in 0x00435E80: 150 units behind, 100 above, 15 degrees
// down), which nothing in the released version turns on. It is fixed to the car. Here it follows smoothly and stays out of the
// ground, walls and tunnel roofs. The other view is further away and looks down more.
namespace comp::camera
{
	// Right before a race is drawn, with the cars where they will be shown: puts the player's camera in its place.
	// `ticks`: since the last frame, of 1/36 s.
	void place(double ticks);

	struct subject
	{
		double at[3];
		double heading;                 // radians, along x = cos, z = sin
		bool looks_back = false;
		bool falls = false;             // off the track: the camera stays and watches
	};
	struct view
	{
		double at[3];
		double pitch, yaw;              // 3600 to a full turn, pitch down
	};
	view follow(const subject& car, int which, double seconds);
}
