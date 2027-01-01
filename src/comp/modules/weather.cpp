#include "std_include.hpp"
#include "weather.hpp"

#include "basic_sky.hpp"
#include "lights.hpp"
#include "../game/game.hpp"
#include "../game/weather.hpp"
#include "comp/settings.hpp"

namespace comp::weather
{
	namespace
	{
		/*
		 * The little of the Remix API this needs, for Remix Plus's version of it (0.1000). Its table of functions differs from
		 * NVIDIA's, which has neither game values nor a sky. Each is told by which of its entries are filled: calling the wrong one
		 * would unbalance the stack.
		 */
		using set_fn = int(__stdcall*)(const char* key, const char* value);

		struct init_info { int32_t type; void* next; uint64_t version; };
		using init_fn = int(__stdcall*)(const init_info*, void**);

		constexpr uint64_t API_VERSION = 1000ull << 16;
		constexpr size_t TABLE_ROOM = 256, SET_CONFIG = 12, SET_GAME_VALUE = 36,
			CREATE_LIGHT = 8, DESTROY_LIGHT = 10, DRAW_LIGHT = 11, APPLY_LIGHTS = 33, UPDATE_LIGHT = 34;
		constexpr size_t FILLED[] = { 1, 2, 3, 5, 7, 8, 10, 11, SET_CONFIG, SET_GAME_VALUE }, EMPTY[] = { 4, 6, 9 };
		constexpr size_t STANDARD_CREATE_LIGHT = 7, STANDARD_DESTROY_LIGHT = 8, STANDARD_DRAW_LIGHT = 9, STANDARD_SET_CONFIG = 10, STANDARD_FILLED[] = { 1, 2, 3, 4, 6, 7, 8, 9, STANDARD_SET_CONFIG }, STANDARD_EMPTY[] = { 5, 36, 40 };

		// The game must have a device and be drawing before anything may be sent.
		constexpr int FIRST_TRY = 60, BETWEEN_TRIES = 120, TRIES = 5;

		set_fn set_config = nullptr, set_game_value = nullptr;

		void say(const std::string& text, const shared::common::LOG_TYPE type)
		{
			shared::common::log("Weather", text, type, true);
		}

		// Whether Remix Plus's weather can be told what to show.
		bool connect()
		{
			static int frame = 0, tries = 0;
			if (set_config) {
				return set_game_value != nullptr;
			}
			if (tries >= TRIES || ++frame < FIRST_TRY + tries * BETWEEN_TRIES) {
				return false;
			}
			++tries;

			const auto module = shared::globals::d3d9_chain_module;
			const auto init = module ? reinterpret_cast<init_fn>(GetProcAddress(module, "remixapi_InitializeLibrary")) : nullptr;
			if (!init) {
				tries = TRIES;
				say("Remix API not available, using the built-in sky", shared::common::LOG_TYPE::LOG_TYPE_WARN);
				return false;
			}

			static void* table[TABLE_ROOM];
			memset(table, 0, sizeof(table));
			const init_info info{ 1, nullptr, API_VERSION };
			if (const int error = init(&info, table); error != 0)
			{
				if (tries == TRIES) {
					say(std::format("Remix API initialization failed with error {}{}", error, error == 11 ? ": set exposeRemixApi = True in .trex/bridge.conf" : ""),
						shared::common::LOG_TYPE::LOG_TYPE_WARN);
				}
				return false;
			}
			const auto filled = [&](const size_t i) { return table[i] != nullptr; };
			if (std::ranges::all_of(STANDARD_FILLED, filled) && std::ranges::none_of(STANDARD_EMPTY, filled))
			{
				set_config = reinterpret_cast<set_fn>(table[STANDARD_SET_CONFIG]);
				lights::connect(table[STANDARD_CREATE_LIGHT], nullptr, table[STANDARD_DESTROY_LIGHT], table[STANDARD_DRAW_LIGHT], nullptr);
				basic_sky::runtime_is(basic_sky::runtime::standard);
				say("connected to the Remix API of standard RTX Remix", shared::common::LOG_TYPE::LOG_TYPE_GREEN);
				return false;
			}
			if (!std::ranges::all_of(FILLED, filled) || std::ranges::any_of(EMPTY, filled))
			{
				tries = TRIES;
				say("unknown version of the Remix API, using the built-in sky", shared::common::LOG_TYPE::LOG_TYPE_WARN);
				return false;
			}
			basic_sky::runtime_is(basic_sky::runtime::plus);
			set_config = reinterpret_cast<set_fn>(table[SET_CONFIG]);
			set_game_value = reinterpret_cast<set_fn>(table[SET_GAME_VALUE]);
			lights::connect(table[CREATE_LIGHT], table[UPDATE_LIGHT], table[DESTROY_LIGHT], table[DRAW_LIGHT], table[APPLY_LIGHTS]);
			say("connected to the Remix API", shared::common::LOG_TYPE::LOG_TYPE_GREEN);
			return true;
		}

		// "from-to" in percent of the lap, for the levels to which the game gives no weather.
		struct stretch { float from = 0.0f, to = 0.0f; };

		const stretch& storm(const int32_t level)
		{
			static std::array<stretch, game::weather::LEVELS> all;
			static uint32_t seen = ~0u;
			if (std::exchange(seen, settings::changes()) != settings::changes())
			{
				all = {};
				for (const auto& o : settings::all())
				{
					const std::string_view key = o.key;
					for (size_t i = 0; i < all.size(); ++i)
					{
						float from = 0.0f, to = 0.0f;
						if (key == std::string("Storm_") + game::weather::LEVEL_NAMES[i]
							&& sscanf_s(o.words.c_str(), "%f-%f", &from, &to) == 2 && from >= 0.0f && to <= 100.0f && from < to) {
							all[i] = { from / 100.0f, to / 100.0f };
						}
					}
				}
			}
			return all[static_cast<size_t>(level)];
		}

		// A race begins in the plain weather of its level. Places with another only count once the first player has been driving
		// outside of them: the wind in the USA begins on the starting line, and the game's flag is left over from the last race
		// until it is first looked at.
		bool underway = false;
		float rain_share = 0.0f;

		// Levels where the game makes the rain or snow itself.
		bool game_has_drops()
		{
			const auto kind = game::weather::of_level();
			return kind == game::weather::kind::rain || kind == game::weather::kind::snow;
		}

		void race_begins()
		{
			underway = false;
			rain_share = chosen_sky() == sky::storm && !game_has_drops() ? 1.0f : 0.0f;
		}

		// Whether the first player drives through a stretch that the ini gives a storm. Not in Canada or Austria: the game uses the
		// place it would take for its own rain and snow.
		bool in_own_storm()
		{
			namespace wx = game::weather;
			const int32_t level = wx::level();
			if (level < 0 || game_has_drops()) {
				return false;
			}
			if (chosen_sky() != sky::standard) {
				return chosen_sky() == sky::storm;
			}
			const auto& s = storm(level);
			const float at = wx::lap_fraction();
			return s.from < s.to && at >= s.from && at < s.to;
		}

		bool enabled()
		{
			return settings::on(settings::weather);
		}

		// Whether they are where the game has its weather.
		bool in_games_own()
		{
			namespace wx = game::weather;
			return wx::of_level() != wx::kind::none && wx::value<int32_t>(wx::ADDR_g_inside) == 1;
		}

		void look_where_we_are()
		{
			constexpr float DRIVING = 0.02f, LAST_BIT = 0.95f;      // of the lap; the cars line up on either side of its end
			const float at = game::weather::lap_fraction();
			underway = underway || (at > DRIVING && at < LAST_BIT && !in_own_storm() && !in_games_own());
		}

		scene scene_now(const bool menu)
		{
			namespace wx = game::weather;
			if (menu) {
				return {};                                             // Canada is behind the menu
			}
			const auto kind = wx::of_level();
			const auto what = [&]
			{
				switch (chosen_sky())
				{
				case sky::clear: return look::clear;
				case sky::fog: return look::fog;
				case sky::storm: return kind == wx::kind::snow ? look::snow : look::storm;
				default: break;
				}
				if (!enabled() || !underway) {
					return look::usual;
				}
				if (in_games_own()) {
					return kind == wx::kind::rain ? look::storm : kind == wx::kind::snow ? look::snow : look::wind;
				}
				return in_own_storm() ? look::storm : look::usual;
			};
			return { chosen_time(), what(), wx::level() };
		}

		// The names Remix looks for among the presets' bindings, the most particular first.
		std::string names(const scene& now, const bool menu)
		{
			if (now.level < 0) {
				return "";
			}
			const std::string name = game::weather::LEVEL_NAMES[now.level];
			if (menu) {
				return "menu," + name;
			}
			constexpr const char* WHAT[] = { "", "clear", "fog", "storm", "snow", "wind" };
			const char* what = WHAT[static_cast<size_t>(now.what)];
			return now.what == look::usual ? name : std::format("{}_{},{},{}", name, what, what, name);
		}

		// Whether the game has lightning of its own right now.
		bool has_bolts(const scene& now)
		{
			return now.what == look::storm && game::weather::of_level() == game::weather::kind::rain;
		}

		bool set(const char* key, const std::string& value)
		{
			const int error = set_config(key, value.c_str());
			if (error) {
				say(std::format("failed to set {} = \"{}\", error {}", key, value, error), shared::common::LOG_TYPE::LOG_TYPE_WARN);
			}
			return error == 0;
		}

		// A flash is as strong as a real one in Remix. The game's strike a few dozen metres away, where that drowns the picture, so
		// these are set to the same light at the camera whatever the distance.
		void set_flash(const daytime time, const float x, const float y, const float z)
		{
			constexpr float UNITS_PER_METER = 21.76f;      // rtx.sceneScale 0.2176
			const auto* camera = game::get_scene();
			if (!camera) {
				return;
			}
			const float dx = x - static_cast<float>(camera->cam_x), dy = y - static_cast<float>(camera->cam_y), dz = z - static_cast<float>(camera->cam_z);
			const float metres = std::max(20.0f, sqrtf(dx * dx + dy * dy + dz * dz) / UNITS_PER_METER);
			const float lux = time == daytime::night ? 30.0f : 400.0f;
			set("rtx.atmosphere.lightningLuminousIntensity", std::format("{:.0f}", lux * metres * metres));
		}

		// Remix goes from one weather to another as far as it is told to. Left alone it would take the seconds of the preset, also
		// at the start of a race.
		class transition
		{
		public:
			void show(const std::string& name, const bool at_once, const float seconds)
			{
				const float FADE = settings::value(settings::weather_fade);
				if (at_once || m_share < 0.0f || FADE <= 0.0f)
				{
					if (name != m_to) {
						set(WEATHER, name);
						say(std::format("weather: \"{}\"", name), shared::common::LOG_TYPE::LOG_TYPE_DEFAULT);
						m_to = name;
					}
					blend(1.0f);
					return;
				}
				if (name != m_to)
				{
					// In this order the picture stays as it is with each of the three. A third weather waits for the end of a
					// fade; one back to where it came from turns it round.
					if (m_share >= 1.0f)
					{
						m_from = std::exchange(m_to, name);
						set(OUTGOING, m_from);
						blend(0.0f);
						set(WEATHER, m_to);
						say(std::format("weather changing to \"{}\"", m_to), shared::common::LOG_TYPE::LOG_TYPE_DEFAULT);
					}
					else if (name == m_from)
					{
						std::swap(m_from, m_to);
						set(OUTGOING, m_from);
						set(WEATHER, m_to);
						blend(1.0f - m_share);
						say(std::format("weather changing back to \"{}\"", m_to), shared::common::LOG_TYPE::LOG_TYPE_DEFAULT);
					}
				}
				if (m_share < 1.0f) {
					blend(std::min(m_share + seconds / FADE, 1.0f));
				}
			}

			bool under_way() const { return m_share >= 0.0f && m_share < 1.0f; }

		private:
			static constexpr const char* WEATHER = "rtx.weather.gameWeather";
			static constexpr const char* OUTGOING = "rtx.weather.gameWeatherOutgoing";
			static constexpr const char* BLEND = "rtx.weather.gameWeatherBlend";

			void blend(const float share)
			{
				if (share != m_share) {
					set(BLEND, std::format("{:.4f}", share));
					m_share = share;
				}
			}

			std::string m_from, m_to = "-";
			float m_share = -1.0f;                 // of the way to m_to
		};
		transition shown;

		// The time of day, on top of whatever weather is shown: Remix's values for what a game knows of its sky. They hide the
		// player's own settings and give them back once they are gone.
		void show_time(const daytime time)
		{
			static std::string last;
			std::string now;
			if (time == daytime::sunset) {
				now = "sunElevation=12;sunRotation=140;sunIntensity=1;sunIlluminance=1.4,0.8,0.42;skyIndirectRadianceScale=1.5";
			}
			else if (time == daytime::night) {
				// A full moon in one place: the real one follows the calendar, and may not be up.
				now = std::format("sunElevation=-30;realMoonEnabled=False;moon0.enabled=True;moon0.elevation=50;moon0.rotation=200;moon0.phase=0.5;"
					"moon0.angularDiameter=1.5;moon0.color=0.5,0.75,1.4;nightGainStops={:.2f}", settings::value(settings::night_brightness));
			}
			if (now != last)
			{
				set("rtx.weather.gameSky", "True");
				set_game_value("__sky.settings", now.c_str());
				say(std::format("time of day: {}", time == daytime::day ? "day" : time == daytime::sunset ? "sunset" : "night"), shared::common::LOG_TYPE::LOG_TYPE_DEFAULT);
				last = now;
			}
		}

		using find_weather = void(__cdecl*)();
		find_weather o_find_weather = nullptr;

		// The game looks up whether a player is where the level has its weather. A chosen storm has it all round the lap, clear
		// sky and fog have none.
		void __cdecl hk_find_weather()
		{
			o_find_weather();
			const auto now = chosen_sky();
			const auto player = game::weather::value<int32_t>(game::weather::ADDR_g_player);
			if (now != sky::standard && player >= 0 && player < 2 && game::weather::of_level() != game::weather::kind::none) {
				reinterpret_cast<int32_t*>(game::rebase(game::weather::ADDR_g_inside))[player] = now == sky::storm ? 1 : 0;
			}
		}

		class stopwatch
		{
		public:
			// Seconds since the last call, but no jump after a pause.
			float lap()
			{
				const auto now = GetTickCount64(), before = std::exchange(m_last, now);
				return std::min(static_cast<float>(now - before) / 1000.0f, 0.25f);
			}

		private:
			ULONGLONG m_last = GetTickCount64();
		};
	}

	daytime chosen_time()
	{
		return enabled() ? static_cast<daytime>(static_cast<int>(settings::value(settings::time_of_day))) : daytime::day;
	}

	sky chosen_sky()
	{
		return enabled() ? static_cast<sky>(static_cast<int>(settings::value(settings::race_weather))) : sky::standard;
	}

	bool dark()
	{
		return chosen_time() == daytime::night || chosen_sky() == sky::fog || chosen_sky() == sky::storm;
	}

	void install()
	{
		if (MH_CreateHook(reinterpret_cast<void*>(game::rebase(game::weather::ADDR_FindWeather)), hk_find_weather,
			reinterpret_cast<void**>(&o_find_weather)) != MH_OK) {
			say("failed to hook the game's weather, it will only show in its original places", shared::common::LOG_TYPE::LOG_TYPE_WARN);
		}
	}

	float own_rain()
	{
		constexpr float SECONDS = 3.0f;           // from the first drops to all of them
		static stopwatch watch;
		const float step = watch.lap() / SECONDS;
		rain_share = std::clamp(rain_share + (enabled() && (underway || chosen_sky() == sky::storm) && in_own_storm() ? step : -step), 0.0f, 1.0f);
		return rain_share;
	}

	void level_loading()
	{
		race_begins();
		if (enabled() && set_game_value)
		{
			shown.show(names(scene_now(false), false), true, 0.0f);
			show_time(chosen_time());
		}
	}

	void update(const bool menu)
	{
		static int32_t last_place = -1;
		static bool showing = false;
		static stopwatch watch;
		const float seconds = watch.lap();
		const int32_t place = menu ? -2 : game::weather::level();
		const bool moved = std::exchange(last_place, place) != place;
		if (moved) {
			race_begins();
		}
		if (!menu) {
			look_where_we_are();
		}
		const bool plus = connect();
		const auto now = scene_now(menu);
		basic_sky::update(now, moved, seconds, set_config ? [](const char* key, const std::string& value) { set(key, value); }
			: std::function<void(const char*, const std::string&)>{});
		if (!plus) {
			return;
		}
		// Remix's haze lights the air from every lamp at every pixel, which takes most of a frame at night. So it is off, and where
		// the weather has fog, which is part of it, it goes without the lamps.
		static int haze = -1;
		const bool fog = now.what != look::usual && now.what != look::clear;
		if (const int wanted = fog || (haze > 0 && shown.under_way()); wanted != haze)
		{
			set("rtx.atmosphere.aerialPerspectiveLocalLights", "False");
			set("rtx.atmosphere.aerialPerspective", wanted ? "True" : "False");
			haze = wanted;
		}

		if (!enabled())
		{
			// Switched off in the menu: Remix would keep the last weather.
			if (std::exchange(showing, false)) {
				shown.show("", true, 0.0f);
				show_time(daytime::day);
			}
			return;
		}
		shown.show(names(now, menu), moved || !std::exchange(showing, true), seconds);
		show_time(now.time);

		// Where the game has lightning of its own the sky flashes with it, elsewhere as often as the preset says.
		static int from_game = -1;
		static daytime flashes_at = daytime::day;
		if (const int bolts = has_bolts(now); bolts != from_game || now.time != flashes_at)
		{
			set_game_value("__sky.lightningFromGame", bolts ? "1" : "0");
			if (!bolts) {
				// Remix's own strikes land more than a kilometre away. Its standard is 2e8.
				set("rtx.atmosphere.lightningLuminousIntensity", now.time == daytime::night ? "2.5e7" : "1e8");
			}
			from_game = bolts;
			flashes_at = now.time;
		}
		if (!menu)
		{
			static uint32_t strikes = 0;
			game::weather::for_each_new_bolt([&](const float x, const float y, const float z) {
				set_flash(now.time, x, y, z);
				set_game_value("__sky.lightningStrike", std::format("{} {:.0f} {:.0f} {:.0f}", ++strikes, x, y, z).c_str());
			});
		}
	}
}
