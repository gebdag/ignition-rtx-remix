#pragma once

#include "../game/structs.hpp"

// Even motion at any frame rate.
//
// The game moves its cars 72 times a second and nearly everything else 36 times, and draws whatever it has at the time. At
// 60 fps a car then moves on by one step in most frames and by two in every fifth. Here every frame shows the point between
// the last two steps that belongs to its time. The steps themselves, and with them the driving, stay as they are.
namespace comp::smooth_motion
{
	void install();

	// The shortest time between two frames, in the game's ticks of 1/36 s.
	void set_shortest_frame(double ticks);
	double* gate();                             // what the game compares the time since the last frame with

	struct pose
	{
		double position[3];
		double rotation[3];                     // 3600 to a full turn
	};
	// Where `obj` is to be drawn. False: where the game says.
	bool pose_of(const game::ign_object* obj, pose& out);
}
