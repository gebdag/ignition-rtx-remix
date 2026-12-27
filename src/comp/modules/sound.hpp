#pragma once

// Keeps the game's sound going.
//
// Ignition mixes its effects and menu music on the main thread, once a frame, into a buffer that
// Windows plays round and round, and stays only 50 ms ahead in the menu. Windows itself reads about
// 30 ms ahead, so any frame longer than some 20 ms repeats what is in the buffer. Here the mixing
// gets a thread of its own, and every other call into the mixer takes turns with it.
//
// The game also looks after its CD music: every two seconds it asks whether the CD still plays, and if
// not it stops the mixer, empties the buffer and starts the track again. With no audio CD in the
// drive that never ends, and each time tears a hole into the sound. It is told that all is well then.
namespace comp::sound
{
	void install();
}
