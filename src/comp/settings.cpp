#include "std_include.hpp"

#include "settings.hpp"
#include "shared/common/config.hpp"

namespace comp::settings
{
	namespace
	{
		uint32_t s_changes = 0;

		std::array<option, COUNT> make()
		{
			using enum kind;
			using enum takes;
			constexpr const char *PICTURE = "Track and picture", *CARS = "Cars and speed", *FLAT = "HUD and menus", *SOUND = "Sound",
				*SKY = "Weather", *TESTS = "For finding faults", *PROXY = "Proxy";
			constexpr const char* STORM = "A thunderstorm where the game has none, as percent of the lap, such as 40-70. Empty: none.";

			std::array<option, COUNT> o{ {
				{ "Ignition", "WholeTrack", PICTURE, "Whole track", "Draws all of the track at all times, not only what the game would show from here.", toggle, at_once, 1 },
				{ "Ignition", "MergeTrack", PICTURE, "Merge the track", "Joins pieces of the track that look alike, which saves most of the draw calls. Pieces a mod "
				  "replaces stay on their own. Turn it off to capture single pieces. Needs Whole track.", toggle, at_once, 1 },
				{ "Ignition", "ReplaceProps", PICTURE, "Replace things beside the track", "Trees, palms, cones, lamps and the like from an installed mod.", toggle, at_once, 1 },
				{ "Ignition", "SmoothNormals", PICTURE, "Smooth shading", "Shares normals between faces and closes the slits between pieces of the track.", toggle, next_race, 1 },
				{ "Ignition", "SmoothAngleDegrees", PICTURE, "Sharp above", "Edges that bend by more than this stay sharp.", number, next_race, 60, 0, 180, "%.0f degrees" },
				{ "Ignition", "FovScale", PICTURE, "Focal length", "1 is the game's own view. Less shows more to the sides.", number, at_once, 1, 0.5f, 2, "%.2f" },

				{ "Ignition", "GroundLift", CARS, "Lift cars out of the road", "The game leaves wheels inside the road on slopes.", toggle, at_once, 1 },
				{ "Ignition", "BodyLeanLimit", CARS, "Body lean", "How far a body may lean against its wheels. 0: as far as in the game.", number, at_once, 2, 0, 35, "%.1f degrees" },
				{ "Ignition", "RenderRateMultiplier", CARS, "Frame rate limit", "Times the game's 36 frames a second. The speed of the game stays the same.", number, at_once, 2, 1, 6, "%.1f x 36" },

				{ "Ignition", "CorrectAspect", FLAT, "Correct aspect ratio", "Keeps the 2D at 4:3 and fills the rest of a wide screen with the 3D view.", toggle, at_once, 1 },
				{ "Ignition", "HudCorners", FLAT, "HUD in the corners", "Needs Correct aspect ratio.", toggle, at_once, 1 },
				{ "Ignition", "SmoothUI", FLAT, "Smooth the 2D", "The HUD and the menus are 640 by 400 pixels. Soft blends them, Sharp follows their edges.", whole, at_once, 2, 0, 2, "%.0f",
				  "Off\0Soft\0Sharp\0" },
				{ "Ignition", "HdrLayer", FLAT, "HDR behind the 2D", "Lets the picture keep its full brightness range where textures are marked as UI in Remix.", toggle, restart, 1 },
				{ "Ignition", "MenuScene", FLAT, "3D scene behind the menu", "In place of the game's recording.", toggle, at_once, 1 },

				{ "Ignition", "SteadySound", SOUND, "Steady sound", "Refills the sound buffer from a thread of its own.", toggle, restart, 1 },
				{ "Ignition", "Music", SOUND, "Music from files", "Plays MUSIC\\Track02.ogg to Track08.ogg in place of the CD.", toggle, restart, 1 },
				{ "Ignition", "MusicVolume", SOUND, "Music volume", "", number, at_once, 100, 0, 100, "%.0f" },

				{ "Weather", "Enabled", SKY, "Weather", "Lets the sky of Remix Plus follow the game.", toggle, at_once, 1 },
				{ "Weather", "FadeSeconds", SKY, "Change takes", "How long the weather takes to change during a race.", number, at_once, 6, 0, 30, "%.0f seconds" },
				{ "Weather", "Storm_usa", SKY, "Storm, USA", STORM, text, at_once, 0 },
				{ "Weather", "Storm_caribbean", SKY, "Storm, Caribbean", STORM, text, at_once, 0 },
				{ "Weather", "Storm_brazil", SKY, "Storm, Brazil", STORM, text, at_once, 0 },
				{ "Weather", "Storm_iceland", SKY, "Storm, Iceland", STORM, text, at_once, 0 },
				{ "Weather", "Storm_japan", SKY, "Storm, Japan", STORM, text, at_once, 0 },

				{ "Ignition", "SuppressWorldRaster", TESTS, "Leave out the game's own 3D", "It would cover the traced picture.", toggle, at_once, 1 },
				{ "Ignition", "SuppressGameRaster", TESTS, "Leave out all of the game's drawing", "", toggle, at_once, 0 },
				{ "Ignition", "KeepGameUI", TESTS, "... but keep the 2D", "", toggle, at_once, 1 },
				{ "Ignition", "SuppressGameBlit", TESTS, "Leave out the game's copy to the screen", "", toggle, at_once, 0 },
				{ "Ignition", "DumpTextures", TESTS, "Write out texture pages", "The first few of the next level, to rtx_comp/texdump.", toggle, next_race, 0 },
				{ "Ignition", "LogAnimation", TESTS, "Log moving textures", "", toggle, at_once, 0 },

				{ "Remix", "Enabled", PROXY, "Load Remix", "", toggle, restart, 1 },
				{ "Remix", "DLLName", PROXY, "Remix file", "", text, restart, 0 },
				{ "Chain", "PreLoad", PROXY, "Load before", "Other files to load, with ; between them.", text, restart, 0 },
				{ "Chain", "PostLoad", PROXY, "Load after", "Other files to load, with ; between them.", text, restart, 0 },
				{ "FFP", "Enabled", PROXY, "Convert shaders", "Ignition has none.", toggle, restart, 0 },
				{ "FFP", "AlbedoStage", PROXY, "Texture stage", "For Convert shaders.", whole, restart, 0, 0, 7 },
				{ "Skinning", "Enabled", PROXY, "Skinning", "Ignition has none.", toggle, restart, 0 },
				{ "Diagnostics", "Enabled", PROXY, "Diagnostics", "Adds what the Diagnostics tab needs.", toggle, restart, 1 },
				{ "Diagnostics", "AutoCapture", PROXY, "Capture on its own", "Logs a few frames some time after the start.", toggle, restart, 0 },
			} };
			o[remix_dll].standard_text = "d3d9_remix.dll";
			o[storm_caribbean].standard_text = "60-85";
			o[storm_brazil].standard_text = "35-65";
			o[storm_japan].standard_text = "45-75";

			const auto& config = shared::common::config::get();
			for (auto& i : o)
			{
				if (i.type == text) {
					i.words = config.get_string(i.section, i.key, i.standard_text);
				}
				else {
					i.value = i.type == toggle ? (config.get_bool(i.section, i.key, i.standard != 0.0f) ? 1.0f : 0.0f)
						: std::clamp(config.get_float(i.section, i.key, i.standard), i.from, i.to);
				}
				if (i.type == whole) {
					i.value = roundf(i.value);
				}
				i.at_start = i.value;
				i.words_at_start = i.words;
			}
			return o;
		}
	}

	std::span<option> all()
	{
		static auto options = make();
		return options;
	}

	uint32_t changes() { return s_changes; }

	bool changed(option& o)
	{
		++s_changes;
		std::string written = o.words;
		if (o.type != kind::text)
		{
			written = o.type == kind::number ? std::format("{:.2f}", o.value) : std::format("{:.0f}", o.value);
			if (written.contains('.')) {
				written.erase(written.find_last_not_of('0') + 1);
			}
			if (written.ends_with('.')) {
				written.pop_back();
			}
		}
		return shared::common::config::get().set_string(o.section, o.key, written);
	}

	void restore(option& o)
	{
		o.value = o.standard;
		o.words = o.standard_text;
		changed(o);
	}
}
