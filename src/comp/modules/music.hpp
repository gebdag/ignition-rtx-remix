#pragma once

namespace comp::music
{
	/*
	 * Plays the game's music from files.
	 *
	 * The Windows version plays audio tracks from the CD in the drive, through MCI. GOG sells the DOS
	 * version, whose DOSBox makes a CD out of MUSIC/Track02.ogg to Track08.ogg; the Windows version
	 * finds no drive and stays silent. This answers its CD commands with those files instead.
	 */
	void install();

	// Whether the files are there and stand in for the CD.
	bool available();
}
