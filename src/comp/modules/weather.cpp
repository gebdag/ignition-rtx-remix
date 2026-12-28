#include "std_include.hpp"
#include "weather.hpp"

#include "../game/game.hpp"
#include "../game/weather.hpp"
#include "shared/common/config.hpp"

namespace comp::weather
{
	namespace
	{
		/*
		 * The little of the Remix API this needs, for Remix Plus's version of it (0.1000). Its table of functions differs from
		 * NVIDIA's, which has neither game values nor a sky, so the table is only used if it is filled the way Remix Plus's is:
		 * calling the wrong entry would unbalance the stack.
		 */
		using set_fn = int(__stdcall*)(const char* key, const char* value);

		struct init_info { int32_t type; void* next; uint64_t version; };
		using init_fn = int(__stdcall*)(const init_info*, void**);

		constexpr uint64_t API_VERSION = 1000ull << 16;
		constexpr size_t TABLE_ROOM = 256, SET_CONFIG = 12, SET_GAME_VALUE = 36;
		constexpr size_t FILLED[] = { 1, 2, 3, 5, 7, 8, 10, 11, SET_CONFIG, SET_GAME_VALUE }, EMPTY[] = { 4, 6, 9 };

		// The game must have a device and be drawing before anything may be sent.
		constexpr int FIRST_TRY = 60, BETWEEN_TRIES = 120, TRIES = 5;

		set_fn set_config = nullptr, set_game_value = nullptr;

		void say(const std::string& text, const shared::common::LOG_TYPE type)
		{
			shared::common::log("Weather", text, type, true);
		}

		bool connect()
		{
			static int frame = 0, tries = 0;
			if (set_config) {
				return true;
			}
			if (tries >= TRIES || ++frame < FIRST_TRY + tries * BETWEEN_TRIES) {
				return false;
			}
			++tries;

			const auto module = shared::globals::d3d9_chain_module;
			const auto init = module ? reinterpret_cast<init_fn>(GetProcAddress(module, "remixapi_InitializeLibrary")) : nullptr;
			if (!init) {
				tries = TRIES;
				say("no Remix API here, so the sky does not follow the game", shared::common::LOG_TYPE::LOG_TYPE_WARN);
				return false;
			}

			static void* table[TABLE_ROOM];
			memset(table, 0, sizeof(table));
			const init_info info{ 1, nullptr, API_VERSION };
			if (const int error = init(&info, table); error != 0)
			{
				if (tries == TRIES) {
					say(std::format("the Remix API answers {}{}", error, error == 11 ? ": set exposeRemixApi = True in .trex/bridge.conf" : ""),
						shared::common::LOG_TYPE::LOG_TYPE_WARN);
				}
				return false;
			}
			const auto filled = [&](const size_t i) { return table[i] != nullptr; };
			if (!std::ranges::all_of(FILLED, filled) || std::ranges::any_of(EMPTY, filled))
			{
				tries = TRIES;
				say("this Remix has no weather to set", shared::common::LOG_TYPE::LOG_TYPE_WARN);
				return false;
			}
			set_config = reinterpret_cast<set_fn>(table[SET_CONFIG]);
			set_game_value = reinterpret_cast<set_fn>(table[SET_GAME_VALUE]);
			say("connected to Remix", shared::common::LOG_TYPE::LOG_TYPE_GREEN);
			return true;
		}

		// "from-to" in percent of the lap, for the levels to which the game gives no weather.
		struct stretch { float from = 0.0f, to = 0.0f; };

		const stretch& storm(const int32_t level)
		{
			static const auto all = [] {
				std::array<stretch, game::weather::LEVELS> s{};
				for (int32_t i = 0; i < game::weather::LEVELS; ++i)
				{
					const auto text = shared::common::config::get().get_string("Weather", (std::string("Storm_") + game::weather::LEVEL_NAMES[i]).c_str(), "");
					float from = 0.0f, to = 0.0f;
					if (sscanf_s(text.c_str(), "%f-%f", &from, &to) == 2 && from >= 0.0f && to <= 100.0f && from < to) {
						s[static_cast<size_t>(i)] = { from / 100.0f, to / 100.0f };
					}
				}
				return s;
			}();
			return all[static_cast<size_t>(level)];
		}

		// Whether the first player drives through a stretch that the ini gives a storm. Not in Canada or Austria: the game uses the
		// place it would take for its own rain and snow.
		bool in_own_storm()
		{
			namespace wx = game::weather;
			const int32_t level = wx::level();
			const auto kind = wx::of_level();
			if (level < 0 || kind == wx::kind::rain || kind == wx::kind::snow) {
				return false;
			}
			const auto& s = storm(level);
			const float at = wx::lap_fraction();
			return s.from < s.to && at >= s.from && at < s.to;
		}

		bool enabled()
		{
			static const bool on = shared::common::config::get().get_bool("Weather", "Enabled", true);
			return on;
		}

		// The names Remix looks for among the presets' bindings, the most particular first.
		std::string names(const bool menu, bool& bolts)
		{
			namespace wx = game::weather;
			bolts = false;
			const int32_t level = menu ? 0 : wx::level();              // Canada is behind the menu
			if (level < 0) {
				return "";
			}
			const std::string name = wx::LEVEL_NAMES[level];
			if (menu) {
				return "menu," + name;
			}
			const auto kind = wx::of_level();
			if (kind != wx::kind::none && wx::value<int32_t>(wx::ADDR_g_inside) == 1)
			{
				bolts = kind == wx::kind::rain;
				const char* what = bolts ? "storm" : kind == wx::kind::snow ? "snow" : "wind";
				return std::format("{}_{},{},{}", name, what, what, name);
			}
			if (in_own_storm()) {
				return std::format("{}_storm,storm,{}", name, name);
			}
			return name;
		}
	}

	float own_rain()
	{
		constexpr float SECONDS = 3.0f;           // from the first drops to all of them
		static float share = 0.0f;
		static ULONGLONG last = GetTickCount64();
		const auto now = GetTickCount64();
		const float step = std::min(static_cast<float>(now - last) / 1000.0f, 0.25f) / SECONDS;
		last = now;
		share = std::clamp(share + (enabled() && in_own_storm() ? step : -step), 0.0f, 1.0f);
		return share;
	}

	void update(const bool menu)
	{
		if (!enabled() || !connect()) {
			return;
		}

		bool bolts = false;
		static std::string shown = "-";
		if (auto now = names(menu, bolts); now != shown)
		{
			const int error = set_config("rtx.weather.gameWeather", now.c_str());
			say(error ? std::format("Remix refuses the weather \"{}\": {}", now, error) : std::format("weather is now \"{}\"", now),
				error ? shared::common::LOG_TYPE::LOG_TYPE_WARN : shared::common::LOG_TYPE::LOG_TYPE_DEFAULT);
			shown = std::move(now);
		}

		// Where the game has lightning of its own the sky flashes with it, elsewhere as often as the preset says.
		static int from_game = -1;
		if (const int now = bolts; now != from_game) {
			set_game_value("__sky.lightningFromGame", now ? "1" : "0");
			from_game = now;
		}
		if (!menu)
		{
			static uint32_t strikes = 0;
			game::weather::for_each_new_bolt([&](const float x, const float y, const float z) {
				set_game_value("__sky.lightningStrike", std::format("{} {:.0f} {:.0f} {:.0f}", ++strikes, x, y, z).c_str());
			});
		}
	}
}
