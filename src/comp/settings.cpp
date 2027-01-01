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
			constexpr const char *GRAPHICS = "Graphics", *CARS = "Cars", *HUD = "HUD and menus", *AUDIO = "Audio", *SKY = "Weather",
				*DEBUG = "Debug", *PROXY = "Proxy";
			constexpr const char* STORM = "Adds a passing thunderstorm to this track, as a range in percent of the lap, e.g. 40-70. "
				"Empty for none. Only used when the weather is set to Default.";

			std::array<option, COUNT> o{ {
				{ "Ignition", "WholeTrack", GRAPHICS, "Disable culling", "Always renders the entire track instead of only what the camera sees.", toggle, at_once, 1 },
				{ "Ignition", "MergeTrack", GRAPHICS, "Merge draw calls", "Batches static track geometry that shares a texture. Meshes replaced by a mod are "
				  "never merged. Turn this off to capture individual track meshes.", toggle, at_once, 1 },
				{ "Ignition", "ReplaceProps", GRAPHICS, "Prop replacements", "Uses the installed mod's trees, cacti, cones, street lights and other props.", toggle, at_once, 1 },
				{ "Ignition", "WaterWaves", GRAPHICS, "Water waves", "Moves the water on the Caribbean track, if the installed mod has it. Off keeps the surface flat.", toggle, at_once, 1 },
				{ "Ignition", "SmoothNormals", GRAPHICS, "Smooth normals", "Generates vertex normals and closes gaps between track pieces.", toggle, next_race, 1 },
				{ "Ignition", "SmoothAngleDegrees", GRAPHICS, "Crease angle", "Edges sharper than this angle keep hard shading.", number, next_race, 60, 0, 180, "%.0f degrees" },
				{ "Ignition", "FovScale", GRAPHICS, "FOV scale", "1 is the original field of view. Lower values widen it.", number, at_once, 1, 0.5f, 2, "%.2f" },
				{ "Ignition", "RenderRateMultiplier", GRAPHICS, "Frame rate multiplier", "Multiplies the original 36 fps limit. Game speed is not affected.", number, at_once, 2, 1, 6, "%.1fx" },
				{ "Ignition", "SmoothMotion", GRAPHICS, "Smooth motion", "Interpolates cars, camera and moving objects between physics steps, evens out frame times and reduces input lag.", toggle, at_once, 1 },
				{ "Ignition", "Camera", GRAPHICS, "Camera", "Press Tab during a race to switch. Chase follows behind the car. Close chase is based on an unused camera in the game.",
				  whole, at_once, 0, 0, 2, "%.0f", "Original\0Chase\0Close chase\0" },

				{ "Ignition", "GroundLift", CARS, "Fix sunken wheels", "Stops wheels from sinking into the road on slopes.", toggle, at_once, 1 },
				{ "Ignition", "BodyLeanLimit", CARS, "Body roll limit", "Limits how far the car body leans, so the tyres don't clip through it. 0 uses the original behaviour.", number, at_once, 2, 0, 35, "%.1f degrees" },

				{ "Ignition", "CorrectAspect", HUD, "Correct aspect ratio", "Keeps the HUD and menus at 4:3 and extends the 3D view to the full screen.", toggle, at_once, 1 },
				{ "Ignition", "HudCorners", HUD, "Widescreen HUD", "Moves the race HUD to the corners of the screen. Requires Correct aspect ratio.", toggle, at_once, 1 },
				{ "Ignition", "SmoothUI", HUD, "HUD filtering", "Smooths the low-resolution HUD and menus instead of showing sharp pixels.", toggle, at_once, 0 },
				{ "Ignition", "HdrLayer", HUD, "HDR fix", "Keeps the full HDR range when the HUD texture is tagged as UI in Remix.", toggle, restart, 1 },
				{ "Ignition", "MenuScene", HUD, "Path traced menu", "Replaces the pre-recorded menu background with a real 3D scene.", toggle, at_once, 1 },

				{ "Ignition", "SteadySound", AUDIO, "Fix audio stutter", "", toggle, restart, 1 },
				{ "Ignition", "Music", AUDIO, "Music", "Plays the soundtrack from the MUSIC folder instead of a CD.", toggle, restart, 1 },
				{ "Ignition", "MusicVolume", AUDIO, "Music volume", "", number, at_once, 100, 0, 100, "%.0f" },

				{ "Weather", "Enabled", SKY, "Dynamic weather", "Changes the sky with the weather and time of day in the game.", toggle, at_once, 1 },
				{ "Weather", "BuiltInSky", SKY, "Built-in sky", "Sky, sun and moon for versions of Remix without the Numos sky. Automatic uses it when Numos is not active.",
					whole, at_once, 0, 0, 2, "%.0f", "Automatic\0On\0Off\0" },
				{ "Weather", "SelectScreen", SKY, "Selection screens", "Adds screens for time of day and weather to the game's menu before a race.", toggle, at_once, 1 },
				{ "Weather", "TimeOfDay", SKY, "Time of day", "The selection screen resets this to Day.", whole, at_once, 0, 0, 2, "%.0f", "Day\0Sunset\0Night\0" },
				{ "Weather", "RaceWeather", SKY, "Race weather", "The selection screen resets this to Default, the track's own weather.", whole, at_once, 0, 0, 3, "%.0f",
				  "Default\0Clear\0Fog\0Storm\0" },
				{ "Weather", "Headlights", SKY, "Headlights", "Car headlights at night and when fog or storm is selected.", toggle, at_once, 1 },
				{ "Weather", "OriginalRain", SKY, "Original raindrops", "Draws rain like the original game, as thick blue and white lines, instead of realistic rain.", toggle, at_once, 0 },
				{ "Weather", "NightBrightness", SKY, "Night brightness", "Brightness of moon, stars and night sky. Each step doubles it.", number, at_once, 9, 0, 12, "%.1f stops" },
				{ "Weather", "FadeSeconds", SKY, "Transition time", "How long weather changes take during a race.", number, at_once, 6, 0, 30, "%.0f seconds" },
				{ "Weather", "Storm_usa", SKY, "Passing storm: USA", STORM, text, at_once, 0 },
				{ "Weather", "Storm_caribbean", SKY, "Passing storm: Caribbean", STORM, text, at_once, 0 },
				{ "Weather", "Storm_brazil", SKY, "Passing storm: Brazil", STORM, text, at_once, 0 },
				{ "Weather", "Storm_iceland", SKY, "Passing storm: Iceland", STORM, text, at_once, 0 },
				{ "Weather", "Storm_japan", SKY, "Passing storm: Japan", STORM, text, at_once, 0 },

				{ "Ignition", "SuppressWorldRaster", DEBUG, "Hide original 3D rendering", "The original renderer would draw over the path traced image.", toggle, at_once, 1 },
				{ "Ignition", "SuppressGameRaster", DEBUG, "Hide all original rendering", "", toggle, at_once, 0 },
				{ "Ignition", "KeepGameUI", DEBUG, "Keep the HUD visible", "For Hide all original rendering.", toggle, at_once, 1 },
				{ "Ignition", "SuppressGameBlit", DEBUG, "Skip the final blit", "", toggle, at_once, 0 },
				{ "Ignition", "DumpTextures", DEBUG, "Dump texture pages", "Writes the first texture pages of the next track to rtx_comp/texdump.", toggle, next_race, 0 },
				{ "Ignition", "LogAnimation", DEBUG, "Log texture animation", "", toggle, at_once, 0 },

				{ "Remix", "Enabled", PROXY, "Load Remix", "", toggle, restart, 1 },
				{ "Remix", "DLLName", PROXY, "Remix DLL", "", text, restart, 0 },
				{ "Chain", "PreLoad", PROXY, "Preload DLLs", "Loaded before Remix, separated by semicolons.", text, restart, 0 },
				{ "Chain", "PostLoad", PROXY, "Postload DLLs", "Loaded after Remix, separated by semicolons.", text, restart, 0 },
				{ "FFP", "Enabled", PROXY, "FFP conversion", "Not needed for Ignition.", toggle, restart, 0 },
				{ "FFP", "AlbedoStage", PROXY, "Albedo stage", "For FFP conversion.", whole, restart, 0, 0, 7 },
				{ "Skinning", "Enabled", PROXY, "Skinning", "Not needed for Ignition.", toggle, restart, 0 },
				{ "Diagnostics", "Enabled", PROXY, "Diagnostics", "Enables the Diagnostics tab.", toggle, restart, 1 },
				{ "Diagnostics", "AutoCapture", PROXY, "Automatic diagnostic capture", "Logs a few frames shortly after startup.", toggle, restart, 0 },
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
				i.saved = i.value;
				i.words_saved = i.words;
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

	void changed() { ++s_changes; }

	void edited(option& o)
	{
		o.edited = true;
		changed();
	}

	namespace
	{
		bool write(const option& o)
		{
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
	}

	bool save()
	{
		bool all_written = true;
		for (auto& o : all())
		{
			if (!o.unsaved()) {
				continue;
			}
			if (!write(o)) {
				all_written = false;
				continue;
			}
			o.saved = o.value;
			o.words_saved = o.words;
			o.edited = false;
		}
		return all_written;
	}

	void restore(option& o)
	{
		o.value = o.standard;
		o.words = o.standard_text;
		edited(o);
	}
}
