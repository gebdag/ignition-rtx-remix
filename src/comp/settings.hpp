#pragma once

#include <array>
#include <span>
#include <string>

// Every option of remix-comp-proxy.ini, for the modules that follow them and the menu that changes them.
namespace comp::settings
{
	enum class kind { toggle, number, whole, text };

	// When a change made in the menu shows.
	enum class takes { at_once, next_race, restart };

	struct option
	{
		const char* section;
		const char* key;
		const char* group;       // heading in the menu
		const char* label;
		const char* help;
		kind type;
		takes effect;
		float standard;          // of a text: unused
		float from = 0.0f, to = 0.0f;
		const char* format = "%.0f";
		const char* choices = nullptr;       // of a whole number: its names, each ended by a zero
		const char* standard_text = "";

		float value = 0.0f;
		std::string words;
		float at_start = 0.0f;               // what the parts that only look once are using
		std::string words_at_start;
		float saved = 0.0f;                  // what the ini has
		std::string words_saved;
		bool edited = false;                 // in the F4 menu

		bool on() const { return value != 0.0f; }
		bool waits_for_restart() const { return effect == takes::restart && (value != at_start || words != words_at_start); }
		bool unsaved() const { return edited && (value != saved || words != words_saved); }
	};

	// In the order of the menu.
	enum id : size_t
	{
		whole_track, merge_track, replace_props, water_waves, smooth_normals, smooth_angle, fov_scale, render_rate, smooth_motion, camera,
		ground_lift, body_lean_limit,
		correct_aspect, hud_corners, smooth_ui, hdr_layer, menu_scene,
		steady_sound, music, music_volume,
		weather, basic_sky, weather_screen, time_of_day, race_weather, headlights, original_rain, night_brightness, weather_fade, storm_usa, storm_caribbean, storm_brazil, storm_iceland, storm_japan,
		suppress_world_raster, suppress_game_raster, keep_game_ui, suppress_game_blit, dump_textures, log_animation,
		remix, remix_dll, chain_before, chain_after, ffp, albedo_stage, skinning, diagnostics, auto_capture,
		COUNT
	};

	std::span<option> all();

	inline option& get(const id which) { return all()[which]; }
	inline bool on(const id which) { return get(which).on(); }
	inline float value(const id which) { return get(which).value; }

	// Counts the changes made in either menu, for whatever keeps something it worked out from an option.
	uint32_t changes();

	// After an option was changed for this session only.
	void changed();

	// The F4 menu: changes count at once, and reach the ini with save().
	void edited(option& o);
	void restore(option& o);
	bool save();
}
